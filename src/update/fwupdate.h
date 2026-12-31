#pragma once
// Firmware updates from GitHub releases: daily check, install on request, optional nightly auto-update.
// The release publishes ota.json (see update/manifest.h); the app image is streamed into the inactive
// OTA slot, verified (image header, chip, size, SHA-256) and activated; the rollback of system/ota
// protects against images that do not start.
#include <stddef.h>
#include <stdint.h>

namespace sb32::update {

enum class State : uint8_t {
    Idle,  // not checked yet
    Checking,
    UpToDate,
    Available,  // a newer release exists
    NoRelease,  // the repository has no release (manifest 404)
    Downloading,
    Installed,  // written and activated, reboot pending
    Error,
};

struct Status {
    State state;
    char latest[24];     // version of the newest release (if known)
    char notesUrl[160];  // release page
    char published[24];
    uint32_t lastCheck;    // Unix time of the last successful check
    uint32_t nextCheckIn;  // seconds until the next automatic check (0 = disabled / unknown)
    uint32_t size;         // image size of the release for this chip
    uint32_t done;         // bytes downloaded
    char error[96];
    char failedVersion[24];  // a version that was rolled back: never installed automatically again
};

void begin();  // after config, net and ota
void loop();   // runs checks/downloads in the loop task (blocking while the download runs)
Status status();
const char* stateName(State s);
const char* manifestUrl();

bool requestCheck();  // false while busy
bool requestInstall();
bool installable();  // a newer release is known and no update is running
bool busy();

// Sleep schedule: an automatic update or a due check needs the device awake right now (time limited).
bool holdAwake();
// Seconds until the device should wake up for a waiting automatic update (0 = nothing waiting).
uint32_t autoWakeInS();

}  // namespace sb32::update
