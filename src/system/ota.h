#pragma once
// Firmware updates: web upload (with image validation) and app rollback.
#include <stddef.h>
#include <stdint.h>

class AsyncWebServer;

namespace sb32::ota {

struct Info {
    char runningPartition[17];
    char nextPartition[17];
    uint32_t maxSize;
    bool pendingVerify;  // running image not yet confirmed (rollback armed)
    bool rolledBack;     // last boot rolled back to this image
};

void begin();   // call early in setup()
void loop();    // confirms the image once the firmware runs stable
Info info();
void registerWeb(AsyncWebServer& server);

}  // namespace sb32::ota
