#include "system/power.h"

#include <Arduino.h>
#include <driver/gpio.h>
#include <esp_sleep.h>
#include <time.h>

#include <atomic>

#include "ble/scale_client.h"
#include "config/config.h"
#include "net/mqtt.h"
#include "net/net.h"
#include "runalyze/uploader.h"
#include "storage/upload_queue.h"
#include "system/led.h"
#include "system/log.h"
#include "system/ota.h"
#include "system/sysinfo.h"
#include "update/fwupdate.h"
#if SOC_RTCIO_INPUT_OUTPUT_SUPPORTED
#include <driver/rtc_io.h>
#endif

namespace sb32::power {
namespace {

const char* TAG = "power";
constexpr uint32_t kGraceMs = 5 * 60 * 1000UL;        // Wi-Fi after a cold boot / after web use
constexpr uint32_t kMaintenanceMs = 90 * 1000UL;      // timer wake-up into a sleep slot
constexpr uint32_t kMaxWorkHoldMs = 3 * 60 * 1000UL;  // uploads/MQTT may delay sleep this long
constexpr uint32_t kSettleMs = 5000;                  // nothing must hold for this long before sleeping
constexpr uint32_t kSlotS = 15 * 60;

Wake g_wake = Wake::ColdBoot;
std::atomic<uint32_t> g_lastWeb{0};  // millis of the last web UI request (0 = none)
uint32_t g_pinUntil = 0;             // pin wake window end (millis), 0 = none
uint32_t g_freeSince = 0;            // nothing holds the device since (millis), 0 = something holds
uint32_t g_workHoldSince = 0;        // uploads/MQTT hold the device since (millis)
const char* g_lastHold = "";
int8_t g_pin = -1;

// in sleep slots the device wakes at least this often (clock, queue, and a chance to reach the web UI)
uint32_t maintenanceEveryS() {
    uint8_t h = config::get().wakeEveryH;
    return (h >= 1 && h <= 24 ? h : 6) * 3600UL;
}

bool pinActive() {
    if (g_pin < 0) return false;
    return digitalRead(g_pin) == (config::get().wakeHigh ? HIGH : LOW);
}

bool localTime(struct tm& tm) {
    if (!net::timeValid()) return false;
    time_t t = time(nullptr);
    localtime_r(&t, &tm);
    return true;
}

// Slot index in the week (0 = Monday 00:00) and seconds until the next slot boundary.
bool weekSlot(int& slot, uint32_t& toBoundaryS) {
    struct tm tm;
    if (!localTime(tm)) return false;
    int wd = (tm.tm_wday + 6) % 7;
    slot = wd * kSlotsPerDay + tm.tm_hour * 4 + tm.tm_min / 15;
    toBoundaryS = kSlotS - ((tm.tm_min % 15) * 60 + tm.tm_sec);
    return true;
}

bool weekSlotAwake(int weekSlotIndex) {
    weekSlotIndex %= 7 * kSlotsPerDay;
    return config::scheduleSlot(weekSlotIndex / kSlotsPerDay, weekSlotIndex % kSlotsPerDay);
}

// Seconds until the next awake slot starts (0 = none in the whole week).
uint32_t secondsToAwake() {
    int slot;
    uint32_t toBoundary;
    if (!weekSlot(slot, toBoundary)) return 0;
    for (int k = 1; k <= 7 * kSlotsPerDay; ++k)
        if (weekSlotAwake(slot + k)) return toBoundary + (k - 1) * kSlotS;
    return 0;
}

// Seconds of deep sleep from now: next awake slot, maintenance wake-up or a waiting automatic update.
uint32_t sleepSeconds() {
    uint32_t s = secondsToAwake();
    if (!s || s > maintenanceEveryS()) s = maintenanceEveryS();
    uint32_t u = update::autoWakeInS();
    return u && u < s ? u : s;
}

bool scheduleActive() {
    return config::get().scheduleEnabled && net::timeValid();
}

bool currentSlotAwake() {
    if (!scheduleActive()) return true;
    int slot;
    uint32_t b;
    return !weekSlot(slot, b) || weekSlotAwake(slot);
}

bool within(uint32_t sinceMs, uint32_t windowMs) {
    return sinceMs && millis() - sinceMs < windowMs;
}

// Why the device must stay awake right now (nullptr = it may sleep).
const char* holdReason() {
    if (!config::hasWifi() || !config::hasAdminPassword()) return "setup";
    if (!net::timeValid()) return "clock not set";
    if (g_wake == Wake::ColdBoot && millis() < kGraceMs) return "boot";
    if (within(g_lastWeb, kGraceMs)) return "web";
    if (g_pinUntil && static_cast<int32_t>(g_pinUntil - millis()) > 0) return "wake pin";
    if (pinActive()) return "contact closed";
    if (ble::sessionActive()) return "scale";
    if (ota::busy() || update::holdAwake() || ota::info().pendingVerify) return "update";
    if (g_wake == Wake::Timer && millis() < kMaintenanceMs) return "maintenance";
    bool work = (queue::count() && uploader::status().nextAttemptInS < 60) || mqtt::pending();
    if (work) {
        if (!g_workHoldSince) g_workHoldSince = millis();
        if (millis() - g_workHoldSince < kMaxWorkHoldMs) return queue::count() ? "upload" : "mqtt";
    } else {
        g_workHoldSince = 0;
    }
    return nullptr;
}

void configurePin() {
    const Config& c = config::get();
    g_pin = (c.wakePin >= 0 && validWakePin(c.wakePin)) ? c.wakePin : -1;
    if (c.wakePin >= 0 && g_pin < 0) LOGW(TAG, "GPIO %d cannot wake this chip from deep sleep", c.wakePin);
    if (g_pin >= 0) pinMode(g_pin, c.wakeHigh ? INPUT_PULLDOWN : INPUT_PULLUP);
}

void sleepNow(uint32_t seconds) {
    const Config& c = config::get();
    if (seconds)
        LOGI(TAG, "deep sleep for %lu min%s", (unsigned long)(seconds + 59) / 60,
             g_pin >= 0 ? " or until the contact" : "");
    else
        LOGI(TAG, "deep sleep until the contact closes");
    mqtt::beforeSleep();
    led::beforeSleep();
    net::shutdown();
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    if (seconds) esp_sleep_enable_timer_wakeup(static_cast<uint64_t>(seconds) * 1000000ULL);
    if (g_pin >= 0) {
        gpio_num_t pin = static_cast<gpio_num_t>(g_pin);
#if SOC_PM_SUPPORT_EXT0_WAKEUP
        // ESP32 / ESP32-S3: RTC IO keeps its pull resistor during deep sleep
        rtc_gpio_init(pin);
        rtc_gpio_set_direction(pin, RTC_GPIO_MODE_INPUT_ONLY);
        if (c.wakeHigh) {
            rtc_gpio_pullup_dis(pin);
            rtc_gpio_pulldown_en(pin);
        } else {
            rtc_gpio_pulldown_dis(pin);
            rtc_gpio_pullup_en(pin);
        }
        esp_sleep_enable_ext0_wakeup(pin, c.wakeHigh ? 1 : 0);
#elif SOC_GPIO_SUPPORT_DEEPSLEEP_WAKEUP
        // ESP32-C3: GPIO 0-5 are powered in deep sleep
        if (c.wakeHigh) {
            gpio_pullup_dis(pin);
            gpio_pulldown_en(pin);
        } else {
            gpio_pulldown_dis(pin);
            gpio_pullup_en(pin);
        }
        esp_deep_sleep_enable_gpio_wakeup(1ULL << g_pin,
                                          c.wakeHigh ? ESP_GPIO_WAKEUP_GPIO_HIGH : ESP_GPIO_WAKEUP_GPIO_LOW);
#endif
    }
    if (!seconds && g_pin < 0) {
        LOGE(TAG, "no wake-up source, staying awake");
        return;
    }
    delay(50);  // let the log drain
    esp_deep_sleep_start();
}

}  // namespace

void begin() {
    switch (esp_sleep_get_wakeup_cause()) {
        case ESP_SLEEP_WAKEUP_UNDEFINED:
            g_wake = Wake::ColdBoot;
            break;
        case ESP_SLEEP_WAKEUP_TIMER:
            g_wake = Wake::Timer;
            break;
        case ESP_SLEEP_WAKEUP_EXT0:
        case ESP_SLEEP_WAKEUP_EXT1:
        case ESP_SLEEP_WAKEUP_GPIO:
            g_wake = Wake::Pin;
            break;
        default:
            g_wake = Wake::Other;
            break;
    }
    const Config& c = config::get();
#if SOC_PM_SUPPORT_EXT0_WAKEUP
    if (c.wakePin >= 0 && validWakePin(c.wakePin)) rtc_gpio_deinit(static_cast<gpio_num_t>(c.wakePin));
#endif
    configurePin();
    if (g_wake == Wake::Pin) g_pinUntil = millis() + c.wakeAwakeS * 1000UL;
    if (g_wake != Wake::ColdBoot) LOGI(TAG, "woke up: %s", wakeName(g_wake));
    if (c.scheduleEnabled || c.wifiOff)
        LOGI(TAG, "power saving: schedule %s, Wi-Fi %s, wake pin %d", c.scheduleEnabled ? "on" : "off",
             c.wifiOff ? "only when needed" : "always on", g_pin);
}

void loop() {
    // contact closed while awake: same as a pin wake-up (stay awake, scan for the scale)
    static bool wasActive = false;
    bool active = pinActive();
    if (active && !wasActive) {
        g_pinUntil = millis() + config::get().wakeAwakeS * 1000UL;
        LOGI(TAG, "wake contact closed");
    }
    wasActive = active;

    if (!config::get().scheduleEnabled || currentSlotAwake()) {
        g_freeSince = 0;
        g_workHoldSince = 0;
        g_lastHold = "";
        return;
    }
    const char* hold = holdReason();
    if (hold) {
        if (strcmp(hold, g_lastHold) != 0) LOGD(TAG, "sleep slot, staying awake: %s", hold);
        g_lastHold = hold;
        g_freeSince = 0;
        return;
    }
    g_lastHold = "";
    if (!g_freeSince) g_freeSince = sysinfo::stampNow();
    if (millis() - g_freeSince < kSettleMs) return;
    sleepNow(sleepSeconds());
    g_freeSince = 0;  // only reached if sleeping was impossible
}

Wake wake() {
    return g_wake;
}

const char* wakeName(Wake w) {
    switch (w) {
        case Wake::ColdBoot:
            return "boot";
        case Wake::Timer:
            return "timer";
        case Wake::Pin:
            return "pin";
        case Wake::Other:
            return "other";
    }
    return "?";
}

Status status() {
    Status s{};
    s.wake = g_wake;
    s.scheduleActive = scheduleActive();
    s.slotAwake = currentSlotAwake();
    s.pinActive = pinActive();
    uint32_t grace = 0;
    if (g_wake == Wake::ColdBoot && millis() < kGraceMs) grace = (kGraceMs - millis()) / 1000;
    uint32_t web = g_lastWeb;
    if (within(web, kGraceMs)) {
        uint32_t w = (kGraceMs - (millis() - web)) / 1000;
        if (w > grace) grace = w;
    }
    s.wifiGraceS = grace;
    if (s.scheduleActive && !s.slotAwake) {
        s.holdReason = holdReason();
        s.nextWakeInS = sleepSeconds();
    } else if (s.scheduleActive) {
        int slot;
        uint32_t toBoundary;
        if (weekSlot(slot, toBoundary)) {
            for (int k = 1; k <= 7 * kSlotsPerDay; ++k)
                if (!weekSlotAwake(slot + k)) {
                    s.sleepInS = toBoundary + (k - 1) * kSlotS;
                    break;
                }
        }
    }
    return s;
}

bool slotAwake() {
    return currentSlotAwake();
}

void webActivity() {
    g_lastWeb = sysinfo::stampNow();
}

bool wifiGrace() {
    if (g_wake == Wake::ColdBoot && millis() < kGraceMs) return true;
    if (g_wake == Wake::Timer && millis() < kMaintenanceMs) return true;  // short visit: reachable
    return within(g_lastWeb, kGraceMs);
}

bool validWakePin(int pin) {
    if (pin < 0 || pin >= GPIO_NUM_MAX) return false;
    return esp_sleep_is_valid_wakeup_gpio(static_cast<gpio_num_t>(pin));
}

}  // namespace sb32::power
