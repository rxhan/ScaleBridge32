#pragma once
// Persistent configuration (NVS / Preferences).
// Namespaces: "sb32" settings, "sb32tok" Runalyze tokens, "sb32st" runtime state.
// Tokens and passwords are write-only from the outside: there is no API that
// returns them to the web UI, and they are never logged.
#include <stddef.h>
#include <stdint.h>

#include "scale/bs44x.h"
#include "scale/measurement.h"

namespace sb32 {

struct PersonConfig {
    bool enabled;
    char name[24];
};

// Weekly schedule: 7 days (Monday first) x 96 slots of 15 minutes, one bit each (1 = awake).
constexpr int kSlotsPerDay = 96;
constexpr int kScheduleBytes = 7 * kSlotsPerDay / 8;

enum class LedMode : uint8_t { Off = 0, On = 1, Measurement = 2 };  // Measurement: blink 60 s
enum class LedType : uint8_t { Plain = 0, Rgb = 1 };                // Rgb: one WS2812 (shown blue)

struct Config {
    // network
    char wifiSsid[33];
    char wifiPass[65];
    char hostname[33];
    // IP settings (addresses in network byte order as IPAddress uses them; 0 = unset)
    bool ipStatic;  // fixed address instead of DHCP
    uint32_t ipAddr, ipMask, ipGateway;
    uint32_t dns1, dns2;  // own DNS servers (also with DHCP); 0 = from DHCP
    // time servers (NTP); empty = unused
    char ntp[3][48];
    // web admin: salted SHA-256 (hex) of the admin password
    char adminSalt[17];
    char adminHash[65];
    // scale
    char scaleMac[18];      // "aa:bb:cc:dd:ee:ff" or empty = not paired
    uint8_t epoch;          // bs44x::Epoch as configured (Auto = detect)
    uint8_t detectedEpoch;  // bs44x::Epoch learned from data
    uint16_t backfillDays;  // first contact: take history up to N days old
    // blood pressure monitor
    char bpMac[18];       // like scaleMac; empty = none (never adopted automatically)
    uint8_t bpPerson[2];  // person (1..8) of monitor user 1 / 2; 0 = ignore
    // time
    char tzName[40];   // e.g. "Europe/Berlin" (display only)
    char tzPosix[48];  // e.g. "CET-1CEST,M3.5.0,M10.5.0/3"
    // logging
    uint8_t logLevel;  // sb32::log::Level
    // firmware updates from GitHub releases
    bool updateCheck;  // look for new releases once a day
    bool autoUpdate;   // install them automatically at night
    PersonConfig persons[bs44x::kMaxPersons];
    // power saving (all optional, off by default)
    bool scheduleEnabled;              // deep sleep in slots marked 0
    uint8_t schedule[kScheduleBytes];  // see kSlotsPerDay
    bool wifiOff;                      // Wi-Fi only when needed (and 5 min after boot / web use)
    int8_t wakePin;                    // -1 = none; contact that wakes the device from deep sleep
    bool wakeHigh;                     // wake level: true = high (pull-down), false = low (pull-up)
    uint16_t wakeAwakeS;               // stay awake this long after a pin wake-up
    uint8_t wakeEveryH;                // in sleep slots: wake at least every N hours for a short visit
    // status LED
    int8_t ledPin;  // -1 = none
    uint8_t ledType;
    bool ledActiveLow;
    uint8_t ledMode;
    // MQTT (password: write-only secret)
    bool mqttEnabled;
    char mqttHost[64];
    uint16_t mqttPort;
    bool mqttTls;  // verified TLS: public CA bundle, or the custom CA in LittleFS (mqttCustomCa)
    bool mqttCustomCa;
    char mqttUser[48];
    char mqttTopic[48];  // base topic, e.g. "scalebridge32"
    bool mqttDiscovery;  // Home Assistant MQTT discovery
    char mqttDiscoveryPrefix[24];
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

// Other write-only secrets (namespace "sb32tok"): "mqpw" MQTT password, "apik" SHA-256 of the API key.
bool hasSecret(const char* key);
bool getSecret(const char* key, char* out, size_t cap);
bool setSecret(const char* key, const char* value);  // empty/null = delete
// REST API key: only its salted hash is stored; the key itself is shown once when created.
bool hasApiKey();
void setApiKey(const char* key);  // null = revoke
bool checkApiKey(const char* key);

bool scheduleSlot(uint8_t weekday, uint8_t slot);  // weekday 0 = Monday

// The epoch to use for the next time sync (configured > detected > name guess > 2010).
bs44x::Epoch effectiveEpoch(const char* advertisedName);
void setDetectedEpoch(bs44x::Epoch e);

// runtime state
// newest measurement time handed to the uploader, separately for weighings and blood pressure
uint32_t lastQueued(uint8_t person, Kind kind = Kind::Body);
void setLastQueued(uint8_t person, uint32_t ts, Kind kind = Kind::Body);
uint32_t lastScaleContact();
void setLastScaleContact(uint32_t ts);
uint32_t lastBpContact();
void setLastBpContact(uint32_t ts);
// GitHub updater: version being installed (set before the reboot) and a version that was rolled back
void getUpdateState(char* pending, size_t pendingCap, char* failed, size_t failedCap);
void setUpdateState(const char* pending, const char* failed);
uint32_t bootCount();  // incremented once per boot in begin()

}  // namespace config
}  // namespace sb32
