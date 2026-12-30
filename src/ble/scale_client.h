#pragma once
// BLE central for the Medisana BS44x scale and a BW 360 connect blood pressure monitor
// (one connection at a time): scan, connect, subscribe, time sync,
// collect records, merge into measurements. Runs from the Arduino loop;
// NimBLE callbacks only copy data into a FreeRTOS queue.
#include <stddef.h>
#include <stdint.h>

#include "scale/measurement.h"

namespace sb32::ble {

enum class State : uint8_t { Off, Scanning, Connecting, Receiving, Cooldown, Paused };

constexpr size_t kMaxDiscovered = 24;
constexpr size_t kMaxAdvData = 31;  // legacy advertising / scan response payload

struct DiscoveredDevice {
    char addr[18];
    char name[24];
    int8_t rssi;
    bool bs44x;         // advertises service 0x78B2 or a known BS44x name prefix
    bool bp;            // advertises the Blood Pressure Service or a known monitor name
    uint8_t addrType;   // BLE_ADDR_PUBLIC (0) / BLE_ADDR_RANDOM (1)
    uint8_t advType;    // HCI advertising report type (0 = connectable undirected, ...)
    uint16_t packets;   // advertising reports received during the discovery
    uint32_t lastSeen;  // millis() of the last report
    uint8_t advLen;
    uint8_t srLen;
    uint8_t adv[kMaxAdvData];  // raw advertising data (AD structures)
    uint8_t sr[kMaxAdvData];   // raw scan response data
};

// Called from loop() context after a session with the new measurements
// (already filtered against what was handed over before).
using MeasurementSink = void (*)(const Measurement* list, size_t n);

void begin(MeasurementSink sink);
void loop();

State state();
const char* stateName();

// Stop scanning while TLS uploads or OTA updates run. Each reason is a bit;
// scanning resumes when no reason is left. A running session is finished first.
enum PauseReason : uint8_t { PauseUpload = 1, PauseOta = 2, PauseUpdate = 4, PauseMqtt = 8 };
void pause(PauseReason reason, bool paused);
bool sessionActive();
bool radioOff();  // BLE stack shut down (paused, or cooldown with a pause request): heap free for TLS

// UI discovery: actively scan for `ms`, collecting nearby devices.
void startDiscovery(uint32_t ms);
bool discoveryRunning();
size_t discovered(DiscoveredDevice* out, size_t cap);

// Battery level of the blood pressure monitor in %, -1 = not read since boot.
int bpBattery();

// Re-read MAC / epoch from config (after the user changed them).
void reloadConfig();

}  // namespace sb32::ble
