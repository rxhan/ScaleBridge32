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

void begin();  // call early in setup()
void loop();   // confirms the image once the firmware runs stable
Info info();
void registerWeb(AsyncWebServer& server);

// Shared with the GitHub updater (update/fwupdate):
bool checkImageHeader(const uint8_t* d, size_t len, char* err, size_t cap);
bool claim();    // exclusive use of the Update library; false while a web upload or reboot is pending
void release();  // aborts an unfinished Update and frees the claim
bool busy();     // web upload, GitHub update or reboot in progress
void scheduleReboot(uint32_t delayMs);

}  // namespace sb32::ota
