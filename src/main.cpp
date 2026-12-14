// ScaleBridge32 – Medisana BS44x → Runalyze bridge
#include <Arduino.h>
#include <LittleFS.h>

#include "ble/scale_client.h"
#include "config/config.h"
#include "net/net.h"
#include "system/log.h"
#include "system/sysinfo.h"

static const char* TAG = "main";

static void onMeasurements(const sb32::Measurement* list, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        const sb32::Measurement& m = list[i];
        time_t t = m.timestamp;
        struct tm tm;
        localtime_r(&t, &tm);
        char when[24];
        strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", &tm);
        LOGI(TAG, "measurement P%u %s: %u.%02u kg fat %u.%u%% water %u.%u%% muscle %u.%u%% bone %u.%u kg %u kcal",
             m.person, when, m.weight10g / 100, m.weight10g % 100, m.fatPermille / 10, m.fatPermille % 10,
             m.waterPermille / 10, m.waterPermille % 10, m.musclePermille / 10, m.musclePermille % 10,
             m.bone100g / 10, m.bone100g % 10, m.kcal);
    }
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
    sb32::log::setLevel(sb32::log::levelFromInt(sb32::config::get().logLevel));
    sb32::net::begin();
    sb32::sysinfo::logHeap("after Wi-Fi init");
    sb32::ble::begin(onMeasurements);
    sb32::sysinfo::logHeap("setup done");
}

void loop() {
    sb32::net::loop();
    sb32::ble::loop();

    static uint32_t lastBeat = 0;
    if (millis() - lastBeat >= 60000) {
        lastBeat = millis();
        sb32::sysinfo::logHeap("heartbeat");
    }
    delay(5);
}
