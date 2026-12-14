#pragma once
// Lightweight thread-safe logger: serial output + in-RAM ring buffer that the
// web UI streams via Server-Sent Events. Never log tokens or passwords.
#include <stddef.h>
#include <stdint.h>

namespace sb32::log {

enum class Level : uint8_t { None = 0, Error = 1, Warn = 2, Info = 3, Debug = 4, Verbose = 5 };

void begin(Level level);
void setLevel(Level level);
Level level();
inline bool enabled(Level l) {
    return static_cast<uint8_t>(l) <= static_cast<uint8_t>(level());
}
const char* levelName(Level l);
Level levelFromInt(int v);

void write(Level level, const char* tag, const char* fmt, ...) __attribute__((format(printf, 3, 4)));

// Ring buffer access. `pos` is a running byte counter owned by the reader;
// start with pos = 0 to get everything still buffered. Returns bytes copied
// (always whole lines). If the reader fell behind, it skips ahead.
size_t read(uint32_t& pos, char* out, size_t cap);
uint32_t head();

}  // namespace sb32::log

#define SB32_LOG(lvl, tag, ...)                                               \
    do {                                                                      \
        if (sb32::log::enabled(lvl)) sb32::log::write(lvl, tag, __VA_ARGS__); \
    } while (0)
#define LOGE(tag, ...) SB32_LOG(sb32::log::Level::Error, tag, __VA_ARGS__)
#define LOGW(tag, ...) SB32_LOG(sb32::log::Level::Warn, tag, __VA_ARGS__)
#define LOGI(tag, ...) SB32_LOG(sb32::log::Level::Info, tag, __VA_ARGS__)
#define LOGD(tag, ...) SB32_LOG(sb32::log::Level::Debug, tag, __VA_ARGS__)
#define LOGV(tag, ...) SB32_LOG(sb32::log::Level::Verbose, tag, __VA_ARGS__)
