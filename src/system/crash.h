#pragma once
// Crash report: the core dump that ESP-IDF writes to flash after a panic, plus what it lacks:
// the time of the crash and the firmware version. Both are added at the restart after the crash.
#include <stddef.h>
#include <stdint.h>

namespace sb32::crash {

struct Report {
    bool present;
    uint32_t size;     // bytes of the raw dump (header + ELF + checksum)
    uint32_t time;     // Unix time of the crash (0 = unknown)
    char version[24];  // firmware that crashed (empty = unknown)
    char build[16];
    char task[17];
    char elfSha[17];  // start of the SHA-256 of the matching firmware.elf
};

void begin();  // once in setup()
void loop();   // adds the time as soon as the clock is valid
const Report& report();
// Raw dump as `esp-coredump --core-format raw` expects it; returns the bytes copied.
size_t read(size_t offset, uint8_t* buf, size_t len);
void erase();

}  // namespace sb32::crash
