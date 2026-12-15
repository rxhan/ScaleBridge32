#pragma once
// Wi-Fi station, access point (setup), mDNS and NTP.
#include <stddef.h>
#include <stdint.h>

namespace sb32::net {

void begin();
void loop();

bool staConnected();
bool apActive();
const char* apSsid();  // "ScaleBridge32-XXXX"
const char* apIp();
const char* ssid();  // configured / connected SSID
int rssi();
const char* ip();         // current STA IP or AP IP
bool timeValid();         // NTP synced at least once
uint32_t now();           // Unix time UTC (0 if not valid)
void applyTimezone();     // after config change
void applyTimeServers();  // NTP servers and time zone, after config change
void noteWebAccess();     // a web/API request arrived over the station: the IP settings work
bool staticFallback();    // fixed IP did not work, DHCP is used until the next restart

// Wi-Fi-off mode: modules announce that they need the network (uploads, MQTT, update check).
// Outside these requests (and the boot / web grace of system/power) Wi-Fi is switched off.
enum User : uint8_t { UserUpload = 1, UserMqtt = 2, UserUpdate = 4, UserTest = 8 };
void require(User u, bool on);
bool radioOn();           // Wi-Fi driver running (false while switched off for power saving)
void shutdown();          // before deep sleep
uint32_t lastTimeSync();  // Unix time of the last NTP sync (kept during deep sleep)

// Reconnect with the credentials currently in config (after the user changed them).
void reconnect();

// Asynchronous Wi-Fi scan for the web UI.
void startScan();
bool scanRunning();
struct ScanResult {
    char ssid[33];
    int8_t rssi;
    bool secure;
};
size_t scanResults(ScanResult* out, size_t cap);

}  // namespace sb32::net
