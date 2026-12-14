// ScaleBridge32 – Medisana BS44x → Runalyze bridge
#include <Arduino.h>
#include <LittleFS.h>

#include "system/log.h"
#include "system/sysinfo.h"

static const char* TAG = "main";

void setup() {
    sb32::log::begin(sb32::log::Level::Info);
    delay(200);  // give USB-CDC a moment to enumerate
    sb32::sysinfo::logBootBanner();

    if (LittleFS.begin(true, "/fs", 8, "littlefs")) {
        LOGI(TAG, "LittleFS: %u/%u bytes used", (unsigned)LittleFS.usedBytes(), (unsigned)LittleFS.totalBytes());
    } else {
        LOGE(TAG, "LittleFS mount failed");
    }
    sb32::sysinfo::logHeap("setup done");
}

void loop() {
    static uint32_t lastBeat = 0;
    if (millis() - lastBeat >= 60000) {
        lastBeat = millis();
        sb32::sysinfo::logHeap("heartbeat");
    }
    delay(10);
}
