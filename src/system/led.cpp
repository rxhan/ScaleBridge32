#include "system/led.h"

#include <Arduino.h>
#include <driver/gpio.h>

#include <atomic>

#include "config/config.h"
#include "system/sysinfo.h"

// WS2812 support uses the RMT driver, which places ~2.5 KB in IRAM; the classic ESP32 has none to
// spare and its boards carry plain LEDs.
#if defined(CONFIG_IDF_TARGET_ESP32)
#define SB32_LED_RGB 0
#else
#define SB32_LED_RGB 1
#endif

namespace sb32::led {
namespace {

constexpr uint32_t kBlinkMs = 60000;
constexpr uint32_t kHalfPeriodMs = 400;
constexpr uint8_t kRgbLevel = 40;  // WS2812 brightness (0-255): bright enough, not glaring

int8_t g_pin = -1;
int8_t g_state = -1;  // last written state, -1 = unknown
std::atomic<uint32_t> g_blinkSince{0};

void write(bool on) {
    if (g_pin < 0 || g_state == static_cast<int8_t>(on)) return;
    const Config& c = config::get();
#if SB32_LED_RGB
    if (c.ledType == static_cast<uint8_t>(LedType::Rgb)) {
        rgbLedWrite(g_pin, 0, 0, on ? kRgbLevel : 0);
        g_state = on;
        return;
    }
#endif
    digitalWrite(g_pin, (on != c.ledActiveLow) ? HIGH : LOW);
    g_state = on;
}

}  // namespace

void begin() {
    reconfigure();
}

void reconfigure() {
    const Config& c = config::get();
    if (g_pin >= 0 && g_pin != c.ledPin) {
        write(false);
        gpio_hold_dis(static_cast<gpio_num_t>(g_pin));
        pinMode(g_pin, INPUT);
    }
    // mode "off" leaves the pin alone: the default GPIO may be wired differently on other boards
    bool used = c.ledMode != static_cast<uint8_t>(LedMode::Off);
    g_pin = (used && c.ledPin >= 0 && c.ledPin < GPIO_NUM_MAX) ? c.ledPin : -1;
    g_state = -1;
    if (g_pin < 0) return;
    gpio_hold_dis(static_cast<gpio_num_t>(g_pin));  // held off during the last deep sleep
    if (!SB32_LED_RGB || c.ledType != static_cast<uint8_t>(LedType::Rgb)) pinMode(g_pin, OUTPUT);
    write(false);
}

void loop() {
    if (g_pin < 0) return;
    switch (static_cast<LedMode>(config::get().ledMode)) {
        case LedMode::On:
            write(true);
            break;
        case LedMode::Measurement: {
            uint32_t since = g_blinkSince;
            uint32_t age = millis() - since;
            write(since && age < kBlinkMs && (age / kHalfPeriodMs) % 2 == 0);
            if (since && age >= kBlinkMs) g_blinkSince = 0;
            break;
        }
        default:
            write(false);
            break;
    }
}

void notifyMeasurement() {
    g_blinkSince = sysinfo::stampNow();
}

void beforeSleep() {
    if (g_pin < 0) return;
    write(false);
    if (config::get().ledType != static_cast<uint8_t>(LedType::Rgb)) {
        // keep the level during deep sleep, otherwise an active-low LED may glow
        gpio_hold_en(static_cast<gpio_num_t>(g_pin));
        gpio_deep_sleep_hold_en();
    }
}

}  // namespace sb32::led
