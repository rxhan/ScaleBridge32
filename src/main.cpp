// ScaleBridge32 – Medisana BS44x → Runalyze bridge
#include <Arduino.h>
#include <LittleFS.h>

#include "ble/scale_client.h"
#include "config/config.h"
#include "net/mqtt.h"
#include "net/net.h"
#include "runalyze/uploader.h"
#include "system/crash.h"
#include "system/led.h"
#include "system/log.h"
#include "system/ota.h"
#include "system/power.h"
#include "system/sysinfo.h"
#include "update/fwupdate.h"
#include "web/server.h"

static const char* TAG = "main";

static void onMeasurements(const sb32::Measurement* list, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        const sb32::Measurement& m = list[i];
        time_t t = m.timestamp;
        struct tm tm;
        localtime_r(&t, &tm);
        // no strftime(): on the classic ESP32 it is placed in IRAM (PSRAM cache workaround)
        char when[48];
        snprintf(when, sizeof when, "%04d-%02d-%02d %02d:%02d:%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                 tm.tm_hour, tm.tm_min, tm.tm_sec);
        if (m.isBp()) {
            LOGI(TAG, "blood pressure P%u %s: %u/%u mmHg pulse %u%s", m.person, when, m.systolic, m.diastolic, m.pulse,
                 m.irregularPulse() ? " (irregular)" : "");
            continue;
        }
        LOGI(TAG, "measurement P%u %s: %u.%02u kg fat %u.%u%% water %u.%u%% muscle %u.%u%% bone %u.%u kg %u kcal",
             m.person, when, m.weight10g / 100, m.weight10g % 100, m.fatPermille / 10, m.fatPermille % 10,
             m.waterPermille / 10, m.waterPermille % 10, m.musclePermille / 10, m.musclePermille % 10, m.bone100g / 10,
             m.bone100g % 10, m.kcal);
    }
    sb32::uploader::submit(list, n);
    sb32::mqtt::publishMeasurements(list, n);
    if (n) sb32::led::notifyMeasurement();
}

void setup() {
    sb32::log::begin(sb32::log::Level::Info);
    delay(200);  // give USB-CDC a moment to enumerate
    sb32::sysinfo::logBootBanner();

    if (LittleFS.begin(true, "/fs", 8, "littlefs")) {
        LOGI(TAG, "LittleFS: %u/%u bytes used", (unsigned)LittleFS.usedBytes(), (unsigned)LittleFS.totalBytes());
    } else {
        LOGE(TAG, "LittleFS mount failed");
    }

    sb32::config::begin();
    sb32::net::applyTimezone();  // log timestamps in local time from here on
    sb32::log::setLevel(sb32::log::levelFromInt(sb32::config::get().logLevel));
    sb32::crash::begin();
    sb32::power::begin();
    sb32::led::begin();
    sb32::net::begin();
    sb32::sysinfo::logHeap("after Wi-Fi init");
    sb32::uploader::begin();
    sb32::ble::begin(onMeasurements);
    sb32::ota::begin();
    sb32::update::begin();
    sb32::mqtt::begin();
    sb32::web::begin();
    sb32::sysinfo::logHeap("setup done");
}

void loop() {
    sb32::net::loop();
    sb32::ble::loop();
    sb32::uploader::loop();
    sb32::update::loop();
    sb32::mqtt::loop();
    sb32::web::loop();
    sb32::ota::loop();
    sb32::led::loop();
    sb32::crash::loop();
    sb32::power::loop();

#ifdef SB32_TEST_CRASH
    // test build only: one crash after the image has confirmed itself, to check the crash report
    if (millis() > 90000 && esp_reset_reason() != ESP_RST_PANIC) {
        LOGE(TAG, "SB32_TEST_CRASH: deliberate crash");
        delay(100);
        abort();
    }
#endif
#ifdef SB32_TEST_ROLLBACK
    // test build only: crash 20 s after boot so the bootloader rolls back the update
    if (millis() > 20000) {
        LOGE(TAG, "SB32_TEST_ROLLBACK: deliberate crash");
        delay(100);
        abort();
    }
#endif

    // heap trend for long-term tests: every 10 min at info, every minute at debug
    static uint32_t lastBeat = 0;
    static uint8_t beats = 0;
    if (millis() - lastBeat >= 60000) {
        lastBeat = millis();
        if (++beats >= 10 || sb32::log::enabled(sb32::log::Level::Debug)) {
            beats = 0;
            sb32::sysinfo::logHeap("heartbeat");
        }
    }
    delay(5);
}
