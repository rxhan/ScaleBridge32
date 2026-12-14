#include "system/sysinfo.h"

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_system.h>
#include <esp_timer.h>

#include "system/log.h"
#include "system/version.h"

namespace sb32::sysinfo {

static const char* TAG = "sys";

Heap heap() {
    Heap h;
    h.free = heap_caps_get_free_size(MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
    h.minFree = heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
    h.largestBlock = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
    return h;
}

void logHeap(const char* where) {
    Heap h = heap();
    LOGI(TAG, "heap [%s]: free=%lu min=%lu largest=%lu", where, (unsigned long)h.free, (unsigned long)h.minFree,
         (unsigned long)h.largestBlock);
}

const char* chipModel() {
    return ESP.getChipModel();
}

const char* resetReason() {
    switch (esp_reset_reason()) {
        case ESP_RST_POWERON:
            return "power-on";
        case ESP_RST_EXT:
            return "external";
        case ESP_RST_SW:
            return "software";
        case ESP_RST_PANIC:
            return "panic";
        case ESP_RST_INT_WDT:
            return "int-watchdog";
        case ESP_RST_TASK_WDT:
            return "task-watchdog";
        case ESP_RST_WDT:
            return "watchdog";
        case ESP_RST_DEEPSLEEP:
            return "deep-sleep";
        case ESP_RST_BROWNOUT:
            return "brownout";
        case ESP_RST_SDIO:
            return "sdio";
        case ESP_RST_USB:
            return "usb";
        case ESP_RST_JTAG:
            return "jtag";
        default:
            return "unknown";
    }
}

uint32_t uptimeSeconds() {
    return static_cast<uint32_t>(esp_timer_get_time() / 1000000ULL);
}

void logBootBanner() {
    LOGI(TAG, "%s %s (%s) env=%s", kProductName, kVersion, kBuild, kEnv);
    LOGI(TAG, "chip=%s rev=%u cores=%u cpu=%luMHz flash=%luKB reset=%s", chipModel(), (unsigned)ESP.getChipRevision(),
         (unsigned)ESP.getChipCores(), (unsigned long)ESP.getCpuFreqMHz(),
         (unsigned long)(ESP.getFlashChipSize() / 1024), resetReason());
    logHeap("boot");
}

}  // namespace sb32::sysinfo
