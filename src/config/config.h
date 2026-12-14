#pragma once
// Persistent configuration (NVS / Preferences).
// Namespaces: "sb32" settings, "sb32tok" Runalyze tokens, "sb32st" runtime state.
// Tokens and passwords are write-only from the outside: there is no API that
// returns them to the web UI, and they are never logged.
#include <stddef.h>
#include <stdint.h>

#include "scale/bs44x.h"

namespace sb32 {

struct PersonConfig {
    bool enabled;
    char name[24];
};

struct Config {
    // network
    char wifiSsid[33];
    char wifiPass[65];
    char hostname[33];
    // web admin: salted SHA-256 (hex) of the admin password
    char adminSalt[17];
    char adminHash[65];
    // scale
    char scaleMac[18];      // "aa:bb:cc:dd:ee:ff" or empty = not paired
    uint8_t epoch;          // bs44x::Epoch as configured (Auto = detect)
    uint8_t detectedEpoch;  // bs44x::Epoch learned from data
    uint16_t backfillDays;  // first contact: take history up to N days old
    // time
    char tzName[40];   // e.g. "Europe/Berlin" (display only)
    char tzPosix[48];  // e.g. "CET-1CEST,M3.5.0,M10.5.0/3"
    // logging
    uint8_t logLevel;  // sb32::log::Level
    // firmware updates from GitHub releases
    bool updateCheck;  // look for new releases once a day
    bool autoUpdate;   // install them automatically at night
    PersonConfig persons[bs44x::kMaxPersons];
};

namespace config {

void begin();
Config& get();
bool save();
void factoryReset();  // erases all three namespaces

bool hasWifi();
bool hasAdminPassword();
void setAdminPassword(const char* pw);
bool checkAdminPassword(const char* pw);

bool hasToken(uint8_t person);  // person 1..8
bool getToken(uint8_t person, char* out, size_t cap);
bool setToken(uint8_t person, const char* token);  // empty/null = delete

// The epoch to use for the next time sync (configured > detected > name guess > 2010).
bs44x::Epoch effectiveEpoch(const char* advertisedName);
void setDetectedEpoch(bs44x::Epoch e);

// runtime state
uint32_t lastQueued(uint8_t person);  // newest measurement time handed to the uploader
void setLastQueued(uint8_t person, uint32_t ts);
uint32_t lastScaleContact();
void setLastScaleContact(uint32_t ts);
// GitHub updater: version being installed (set before the reboot) and a version that was rolled back
void getUpdateState(char* pending, size_t pendingCap, char* failed, size_t failedCap);
void setUpdateState(const char* pending, const char* failed);
uint32_t bootCount();  // incremented once per boot in begin()

}  // namespace config
}  // namespace sb32
