#pragma once
// Wi-Fi station, access point (setup), mDNS and NTP.
#include <stdint.h>

namespace sb32::net {

void begin();
void loop();

bool staConnected();
bool apActive();
int rssi();
const char* ip();          // current STA IP or AP IP
bool timeValid();          // NTP synced at least once
uint32_t now();            // Unix time UTC (0 if not valid)
void applyTimezone();      // after config change

// Reconnect with the credentials currently in config (after the user changed them).
void reconnect();

}  // namespace sb32::net
