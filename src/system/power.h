#pragma once
// Power saving: weekly sleep schedule (deep sleep), wake-up by timer or by a contact on a GPIO,
// and the "grace" windows in which Wi-Fi stays on even in Wi-Fi-off mode (5 min after a cold
// boot, 5 min after the last use of the web UI). Everything is optional; with the defaults the
// device never sleeps and Wi-Fi stays on.
#include <stdint.h>

namespace sb32::power {

enum class Wake : uint8_t { ColdBoot, Timer, Pin, Other };

struct Status {
    Wake wake;
    bool scheduleActive;     // schedule enabled and the clock is valid
    bool slotAwake;          // the current slot is an awake slot (true without schedule)
    uint32_t sleepInS;       // seconds until deep sleep (0 = no sleep planned)
    uint32_t nextWakeInS;    // when sleeping now: seconds until the timer wake-up (0 = pin only)
    uint32_t wifiGraceS;     // remaining Wi-Fi grace (boot / web use)
    const char* holdReason;  // why the device does not sleep yet (nullptr = nothing holds it)
    bool pinActive;          // the wake contact is closed right now
};

void begin();  // early in setup(), after config::begin()
void loop();
Wake wake();
const char* wakeName(Wake w);
Status status();
// The current slot is an awake slot (always true without a schedule or a valid clock).
bool slotAwake();

// Called by the web server for every request of a logged-in UI session (any task).
void webActivity();
// Wi-Fi must stay on regardless of Wi-Fi-off mode (boot grace or recent web use).
bool wifiGrace();

// True if `pin` can wake this chip from deep sleep.
bool validWakePin(int pin);

}  // namespace sb32::power
