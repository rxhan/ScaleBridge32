#include "system/ota.h"

#include <Arduino.h>
#include <ESPAsyncWebServer.h>
#include <Update.h>
#include <esp_ota_ops.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <string.h>

#include "ble/scale_client.h"
#include "config/config.h"
#include "net/net.h"
#include "system/log.h"
#include "web/server.h"

#ifdef SB32_ARDUINO_OTA
#include <ArduinoOTA.h>
#if __has_include("secrets.h")
#include "secrets.h"
#endif
#ifndef SB32_DEV_OTA_PASSWORD
#define SB32_DEV_OTA_PASSWORD ""
#endif
#endif

// Keep a freshly installed image in PENDING_VERIFY state; ota::loop() confirms
// it once the firmware has proven to run. If it crashes or reboots before that,
// the bootloader rolls back to the previous image.
extern "C" bool verifyRollbackLater() {
    return true;
}

namespace sb32::ota {
namespace {

const char* TAG = "ota";
constexpr uint32_t kStableAfterMs = 60000;      // minimum runtime before confirming
constexpr uint32_t kNetworkGraceMs = 300000;    // confirm without network after 5 min
constexpr uint8_t kImageMagic = 0xE9;           // esp_image_header_t.magic
constexpr uint32_t kAppDescMagic = 0xABCD5432;  // esp_app_desc_t.magic_word
constexpr size_t kAppDescOffset = 24 + 8;       // image header + first segment header

bool g_pending = false;
bool g_rolledBack = false;
volatile bool g_active = false;
bool g_error = false;
char g_errorMsg[80];
uint32_t g_written = 0;
uint32_t g_rebootAt = 0;
volatile uint32_t g_lastChunkMs = 0;
constexpr uint32_t kUploadStallMs = 30000;  // aborted upload (browser closed) -> release
AsyncWebServerRequest* g_owner = nullptr;
bool g_external = false;  // Update claimed by the GitHub updater
// Serialises every use of Update and the upload state between the async_tcp task (upload chunks)
// and the loop task (stall watchdog). Update.abort() from another task while a chunk is being
// written frees the buffer under the writer's feet (store access fault in Updater::_writeBuffer).
SemaphoreHandle_t g_mux = nullptr;

struct Lock {
    bool held;
    explicit Lock(TickType_t wait = portMAX_DELAY) : held(g_mux && xSemaphoreTake(g_mux, wait) == pdTRUE) {}
    ~Lock() {
        if (held) xSemaphoreGive(g_mux);
    }
};

void fail(const char* msg) {
    if (!g_error) {
        g_error = true;
        snprintf(g_errorMsg, sizeof g_errorMsg, "%s", msg);
        LOGE(TAG, "update failed: %s", msg);
    }
    if (Update.isRunning()) Update.abort();
}

}  // namespace
bool checkImageHeader(const uint8_t* d, size_t len, char* err, size_t cap);
namespace {

bool validateHeader(const uint8_t* d, size_t len) {
    char err[80];
    if (checkImageHeader(d, len, err, sizeof err)) return true;
    fail(err);
    return false;
}

void onUploadLocked(AsyncWebServerRequest* req, const String& filename, size_t index, uint8_t* data, size_t len,
                    bool final) {
    if (index == 0) {
        if (!web::authorized(req)) return;  // the middleware rejects the request afterwards
        if (g_active) {
            if (g_owner != req) return;
        }
        g_lastChunkMs = millis();  // before g_active: the stall check must never see a stale time
        g_owner = req;
        g_error = false;
        g_errorMsg[0] = 0;
        g_written = 0;
        g_active = true;
        // the other slot holds the last confirmed firmware: keep it until this one is confirmed
        if (g_pending) return fail("running firmware not confirmed yet, try again in a minute");
        const esp_partition_t* next = esp_ota_get_next_update_partition(nullptr);
        if (!next) return fail("no OTA partition");
        if (req->contentLength() > next->size + 4096) return fail("image larger than OTA partition");
        LOGI(TAG, "upload of '%s' (%u bytes) started", filename.c_str(), (unsigned)req->contentLength());
        if (!validateHeader(data, len)) return;
        if (!Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH)) return fail(Update.errorString());
    }
    if (g_owner != req || g_error) return;
    g_lastChunkMs = millis();
    if (len && Update.write(data, len) != len) return fail(Update.errorString());
    g_written += len;
    if (final) {
        if (!Update.end(true)) return fail(Update.errorString());
        LOGI(TAG, "update written (%lu bytes), rebooting", (unsigned long)g_written);
    }
}

void onUpload(AsyncWebServerRequest* req, const String& filename, size_t index, uint8_t* data, size_t len, bool final) {
    Lock lock;
    onUploadLocked(req, filename, index, data, len, final);
}

void onDone(AsyncWebServerRequest* req) {
    Lock lock;
    // only reached after the auth middleware passed
    if (g_external) {
        req->send(409, "application/json", "{\"ok\":false,\"error\":\"an update from GitHub is running\"}");
        return;
    }
    if (g_owner != req) {
        req->send(400, "application/json", "{\"ok\":false,\"error\":\"no firmware received\"}");
        return;
    }
    g_owner = nullptr;
    if (g_error || !Update.isFinished()) {
        if (!g_error) fail("upload incomplete");
        char body[128];
        snprintf(body, sizeof body, "{\"ok\":false,\"error\":\"%s\"}", g_errorMsg);
        req->send(400, "application/json", body);
        g_active = false;
        return;
    }
    req->send(200, "application/json", "{\"ok\":true}");
    g_rebootAt = millis() + 1500;
}

}  // namespace

// Checks the first bytes of a firmware file: must be an application image
// (not a merged factory image or bootloader) for the chip we are running on.
bool checkImageHeader(const uint8_t* d, size_t len, char* err, size_t cap) {
    if (len < kAppDescOffset + 4) {
        snprintf(err, cap, "file too small");
        return false;
    }
    if (d[0] != kImageMagic) {
        snprintf(err, cap, "not an ESP firmware image");
        return false;
    }
    uint16_t chip = static_cast<uint16_t>(d[12] | (d[13] << 8));
    if (chip != CONFIG_IDF_FIRMWARE_CHIP_ID) {
        snprintf(err, cap, "image is for another chip (id %u, this is %u)", chip,
                 (unsigned)CONFIG_IDF_FIRMWARE_CHIP_ID);
        return false;
    }
    uint32_t magic = d[kAppDescOffset] | (d[kAppDescOffset + 1] << 8) | (d[kAppDescOffset + 2] << 16) |
                     (static_cast<uint32_t>(d[kAppDescOffset + 3]) << 24);
    if (magic != kAppDescMagic) {
        snprintf(err, cap, "not an application image (factory/merged .bin?)");
        return false;
    }
    // note: esp_app_desc_t.version holds the framework build id in Arduino builds, not ours
    LOGI(TAG, "image header ok (chip id %u)", chip);
    return true;
}

bool claim() {
    Lock lock;
    if (g_active || g_rebootAt) return false;
    g_active = true;
    g_external = true;
    g_owner = nullptr;
    return true;
}

void release() {
    Lock lock;
    if (!g_external) return;
    if (Update.isRunning()) Update.abort();
    g_external = false;
    g_active = false;
}

bool busy() {
    return g_active || g_rebootAt;
}

void scheduleReboot(uint32_t delayMs) {
    g_rebootAt = millis() + delayMs;
    if (!g_rebootAt) g_rebootAt = 1;
}

void begin() {
    if (!g_mux) g_mux = xSemaphoreCreateMutex();
    const esp_partition_t* run = esp_ota_get_running_partition();
    esp_ota_img_states_t st;
    if (run && esp_ota_get_state_partition(run, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) {
        g_pending = true;
        LOGW(TAG, "new firmware in partition %s is on probation (rollback armed)", run->label);
    }
    if (esp_ota_get_last_invalid_partition()) {
        g_rolledBack = true;
        LOGW(TAG, "a previous update failed to start and was rolled back");
    }
#ifdef SB32_ARDUINO_OTA
    ArduinoOTA.setHostname(config::get().hostname);
    if (SB32_DEV_OTA_PASSWORD[0]) ArduinoOTA.setPassword(SB32_DEV_OTA_PASSWORD);
    ArduinoOTA.onStart([]() {
        ble::pause(ble::PauseOta, true);
        LOGI(TAG, "ArduinoOTA update started");
    });
    ArduinoOTA.onError([](ota_error_t e) {
        ble::pause(ble::PauseOta, false);
        LOGE(TAG, "ArduinoOTA error %u", e);
    });
    ArduinoOTA.setMdnsEnabled(false);  // mDNS is handled by net
    ArduinoOTA.begin();
    LOGW(TAG, "ArduinoOTA enabled (development build)");
#endif
}

void loop() {
#ifdef SB32_ARDUINO_OTA
    if (net::staConnected()) ArduinoOTA.handle();
#endif
    if (g_active && !g_rebootAt) {
        Lock lock(0);  // busy writing a chunk = not stalled
        const uint32_t last = g_lastChunkMs;
        if (lock.held && g_active && g_owner && static_cast<int32_t>(millis() - last) > (int32_t)kUploadStallMs) {
            LOGW(TAG, "upload stalled, aborting");
            if (Update.isRunning()) Update.abort();
            g_owner = nullptr;
            g_active = false;
        }
    }
    ble::pause(ble::PauseOta, g_active);
    if (g_rebootAt && static_cast<int32_t>(millis() - g_rebootAt) >= 0) {
        delay(100);
        ESP.restart();
    }
    if (g_pending) {
        uint32_t up = millis();
        bool netOk = net::staConnected() || (!config::hasWifi() && net::apActive());
        if (up >= kStableAfterMs && (netOk || up >= kNetworkGraceMs)) {
            if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
                LOGI(TAG, "firmware confirmed after %lu s, rollback cancelled", (unsigned long)(up / 1000));
            } else {
                LOGE(TAG, "could not confirm firmware");
            }
            g_pending = false;
        }
    }
}

Info info() {
    Info i{};
    const esp_partition_t* run = esp_ota_get_running_partition();
    const esp_partition_t* next = esp_ota_get_next_update_partition(nullptr);
    if (run) strncpy(i.runningPartition, run->label, sizeof i.runningPartition - 1);
    if (next) {
        strncpy(i.nextPartition, next->label, sizeof i.nextPartition - 1);
        i.maxSize = next->size;
    }
    i.pendingVerify = g_pending;
    i.rolledBack = g_rolledBack;
    return i;
}

void registerWeb(AsyncWebServer& server) {
    server.on(AsyncURIMatcher::exact("/api/ota"), HTTP_POST, onDone, onUpload);
}

}  // namespace sb32::ota
