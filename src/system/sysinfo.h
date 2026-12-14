#pragma once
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
void logBootBanner();

}  // namespace sb32::sysinfo
