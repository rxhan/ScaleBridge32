#pragma once
#include <Arduino.h>
#include <stddef.h>
#include <stdint.h>

namespace sb32::sysinfo {

struct Heap {
    uint32_t free;
    uint32_t minFree;       // low-water mark since boot
    uint32_t largestBlock;  // largest allocatable block (fragmentation)
};

Heap heap();
// Logs heap state at Info level with a label, e.g. "after BLE init".
void logHeap(const char* where);
const char* chipModel();
const char* resetReason();
uint32_t uptimeSeconds();
// millis() as a "set" marker that is never 0 (0 = unset). Never in the future: millis() - stamp
// must not underflow (millis() | 1 would be 1 ms ahead on even values).
inline uint32_t stampNow() {
    uint32_t m = static_cast<uint32_t>(millis());
    return m ? m : 1;  // m == 0 only during the very first millisecond after boot
}
void logBootBanner();

}  // namespace sb32::sysinfo
