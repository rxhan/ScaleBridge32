#pragma once
// Status LED: off, on, or blinking for 60 s after new measurements (config::LedMode).
// Plain LEDs (active high or low) and a single WS2812 RGB LED (shown blue) are supported.
#include <stdint.h>

namespace sb32::led {

void begin();  // after config::begin()
void loop();
void reconfigure();        // after the settings changed
void notifyMeasurement();  // starts the 60 s blink in mode Measurement
void beforeSleep();        // LED off and kept off during deep sleep

}  // namespace sb32::led
