#pragma once
// Optional MQTT publishing with Home Assistant discovery.
//
// Topics (base = Config::mqttTopic):
//   <base>/availability   online / offline (retained; only with a persistent connection)
//   <base>/state          device state as JSON (retained)
//   <base>/person/<n>     latest measurement of scale user n as JSON (retained)
//   <base>/measurement    every new measurement as JSON (not retained)
//
// Without TLS the connection is kept open while Wi-Fi is up. With TLS (~45 KB heap) it is opened
// only to publish, with the BLE stack paused, like the Runalyze upload.
#include <stddef.h>
#include <stdint.h>

#include "scale/measurement.h"

namespace sb32::mqtt {

struct Status {
    bool enabled;
    bool persistent;  // keeps the connection open (no TLS)
    bool connected;
    uint32_t published;    // messages since boot
    uint32_t lastPublish;  // Unix time
    char lastError[80];
    bool testRunning;
    int8_t testResult;  // -1 none, 0 failed, 1 ok
};

void begin();
void loop();
void reconfigure();  // settings saved: reconnect and publish the discovery again
void publishMeasurements(const Measurement* list, size_t n);
bool pending();      // measurements waiting to be published
void beforeSleep();  // say goodbye before deep sleep
bool requestTest();  // connect and publish the state once (result in status())
Status status();

}  // namespace sb32::mqtt
