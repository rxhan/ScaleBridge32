#pragma once
// Wi-Fi station, access point (setup), mDNS and NTP.
#include <stddef.h>
#include <stdint.h>

namespace sb32::net {

void begin();
void loop();

bool staConnected();
bool apActive();
const char* apSsid();      // "ScaleBridge32-XXXX"
const char* apIp();
const char* ssid();        // configured / connected SSID
int rssi();
const char* ip();          // current STA IP or AP IP
bool timeValid();          // NTP synced at least once
uint32_t now();            // Unix time UTC (0 if not valid)
void applyTimezone();      // after config change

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
