#pragma once
// BLE central for the Medisana BS44x: scan, connect, subscribe, time sync,
// collect records, merge into measurements. Runs from the Arduino loop;
// NimBLE callbacks only copy data into a FreeRTOS queue.
#include <stddef.h>
#include <stdint.h>

#include "scale/measurement.h"

namespace sb32::ble {

enum class State : uint8_t { Off, Scanning, Connecting, Receiving, Cooldown, Paused };

struct DiscoveredDevice {
    char addr[18];
    char name[24];
    int8_t rssi;
    bool bs44x;  // advertises service 0x78B2 or a known BS44x name prefix
};

// Called from loop() context after a session with the new measurements
// (already filtered against what was handed over before).
using MeasurementSink = void (*)(const Measurement* list, size_t n);

void begin(MeasurementSink sink);
void loop();

State state();
const char* stateName();

// Stop scanning (e.g. while a TLS upload runs on a low-RAM chip).
// Ignored while a session is in progress.
void pause(bool paused);
bool sessionActive();

// UI discovery: actively scan for `ms`, collecting nearby devices.
void startDiscovery(uint32_t ms);
bool discoveryRunning();
size_t discovered(DiscoveredDevice* out, size_t cap);

// Re-read MAC / epoch from config (after the user changed them).
void reloadConfig();

}  // namespace sb32::ble
