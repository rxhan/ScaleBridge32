#include "system/log.h"

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <stdarg.h>
#include <time.h>

namespace sb32::log {
namespace {

constexpr size_t kRingSize = 4096;
constexpr size_t kLineMax = 256;

char g_ring[kRingSize];
uint32_t g_head = 0;  // total bytes ever written
Level g_level = Level::Info;
SemaphoreHandle_t g_mutex = nullptr;

void ringPut(const char* s, size_t n) {
    for (size_t i = 0; i < n; ++i) g_ring[(g_head + i) % kRingSize] = s[i];
    g_head += n;
}

}  // namespace

void begin(Level level) {
    if (!g_mutex) g_mutex = xSemaphoreCreateMutex();
    g_level = level;
    Serial.begin(115200);
#if ARDUINO_USB_CDC_ON_BOOT
    // Native USB: do not block when no host is listening; mirror to UART0
    // so boards with a USB-UART bridge on UART0 show the log as well.
    Serial.setTxTimeoutMs(0);
    Serial0.begin(115200);
#endif
}

void setLevel(Level level) {
    g_level = level;
}
Level level() {
    return g_level;
}

const char* levelName(Level l) {
    switch (l) {
        case Level::None:
            return "none";
        case Level::Error:
            return "error";
        case Level::Warn:
            return "warn";
        case Level::Info:
            return "info";
        case Level::Debug:
            return "debug";
        case Level::Verbose:
            return "verbose";
    }
    return "?";
}

Level levelFromInt(int v) {
    if (v < 0) v = 0;
    if (v > 5) v = 5;
    return static_cast<Level>(v);
}

void write(Level lvl, const char* tag, const char* fmt, ...) {
    static const char kLetters[] = "-EWIDV";
    char line[kLineMax];
    size_t n;

    time_t now = time(nullptr);
    if (now > 1600000000) {  // wall clock valid (NTP)
        struct tm tm;
        localtime_r(&now, &tm);
        n = snprintf(line, sizeof line, "%02d:%02d:%02d %c %s: ", tm.tm_hour, tm.tm_min, tm.tm_sec,
                     kLetters[static_cast<int>(lvl)], tag);
    } else {
        uint32_t ms = millis();
        n = snprintf(line, sizeof line, "+%lu.%03lu %c %s: ", (unsigned long)(ms / 1000), (unsigned long)(ms % 1000),
                     kLetters[static_cast<int>(lvl)], tag);
    }
    if (n >= sizeof line) n = sizeof line - 1;

    va_list ap;
    va_start(ap, fmt);
    int m = vsnprintf(line + n, sizeof line - n, fmt, ap);
    va_end(ap);
    if (m < 0) m = 0;
    n += static_cast<size_t>(m);
    if (n > sizeof line - 2) n = sizeof line - 2;
    line[n++] = '\n';
    line[n] = 0;

    if (g_mutex) xSemaphoreTake(g_mutex, portMAX_DELAY);
    Serial.write(reinterpret_cast<const uint8_t*>(line), n);
#if ARDUINO_USB_CDC_ON_BOOT
    Serial0.write(reinterpret_cast<const uint8_t*>(line), n);
#endif
    ringPut(line, n);
    if (g_mutex) xSemaphoreGive(g_mutex);
}

uint32_t head() {
    return g_head;
}

size_t read(uint32_t& pos, char* out, size_t cap) {
    if (cap == 0) return 0;
    if (g_mutex) xSemaphoreTake(g_mutex, portMAX_DELAY);
    uint32_t h = g_head;
    if (pos > h) pos = h;  // reader from a previous boot / bogus value
    bool skipped = false;
    if (h - pos > kRingSize) {
        pos = h - kRingSize;
        skipped = true;
    }
    // after skipping, drop the partial first line
    if (skipped) {
        while (pos < h && g_ring[pos % kRingSize] != '\n') ++pos;
        if (pos < h) ++pos;
    }
    size_t avail = h - pos;
    size_t take = avail < cap ? avail : cap;
    // only hand out whole lines
    size_t lastNl = 0;
    for (size_t i = 0; i < take; ++i) {
        char c = g_ring[(pos + i) % kRingSize];
        out[i] = c;
        if (c == '\n') lastNl = i + 1;
    }
    pos += lastNl;
    if (g_mutex) xSemaphoreGive(g_mutex);
    return lastNl;
}

}  // namespace sb32::log
