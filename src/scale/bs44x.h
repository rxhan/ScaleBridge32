#pragma once
// Medisana BS44x BLE protocol – pure, hardware-independent decoding.
// See docs/protocol-bs44x.md for the byte layouts and their sources.
#include <stddef.h>
#include <stdint.h>

namespace sb32::bs44x {

// 16-bit UUIDs on the Bluetooth base UUID
constexpr uint16_t kServiceUuid = 0x78B2;
constexpr uint16_t kCharWeight = 0x8A21;
constexpr uint16_t kCharBody = 0x8A22;
constexpr uint16_t kCharCommand = 0x8A81;
constexpr uint16_t kCharPerson = 0x8A82;

constexpr uint8_t kMarkerPerson = 0x84;
constexpr uint8_t kMarkerWeight = 0x1D;
constexpr uint8_t kMarkerBody = 0x6F;
constexpr uint8_t kCmdTimeSync = 0x02;

constexpr uint32_t kEpoch2010Offset = 1262304000UL;      // 2010-01-01T00:00:00Z
constexpr uint32_t kPlausibleMin = 1420070400UL;         // 2015-01-01T00:00:00Z
constexpr uint32_t kPlausibleMaxNoClock = 2208988800UL;  // 2040-01-01T00:00:00Z
constexpr uint32_t kClockValidAfter = 1600000000UL;      // anything earlier = no NTP yet

constexpr uint8_t kMaxPersons = 8;

enum class Epoch : uint8_t { Auto = 0, Unix = 1, Y2010 = 2 };

struct PersonRecord {
    uint8_t person;  // 1..8
    uint8_t gender;  // 1 = male, 2 = female
    uint8_t age;     // years
    uint8_t heightCm;
    uint8_t activity;  // 0 = normal, 3 = high
};

struct WeightRecord {
    uint8_t person;      // 1..8
    uint32_t rawTime;    // scale epoch
    uint16_t weight10g;  // weight in units of 10 g
};

// Body values are kept raw (lower 12 bits, unit 0.1 % or 0.1 kg). 0 = not delivered.
struct BodyRecord {
    uint8_t person;
    uint32_t rawTime;
    uint16_t kcal;
    uint16_t fatPermille;
    uint16_t waterPermille;
    uint16_t musclePermille;
    uint16_t bone100g;
};

bool parsePerson(const uint8_t* data, size_t len, PersonRecord& out);
bool parseWeight(const uint8_t* data, size_t len, WeightRecord& out);
bool parseBody(const uint8_t* data, size_t len, BodyRecord& out);

// Builds the 5-byte time-sync command. `epoch` must be Unix or Y2010.
// Returns the number of bytes written (5) or 0 on invalid input.
size_t buildTimeSync(uint32_t unixNow, Epoch epoch, uint8_t out[5]);

// Upper bound of plausible measurement times for a given current time.
uint32_t plausibleMax(uint32_t unixNow);
// Classifies a raw scale timestamp. Returns Unix or Y2010 if exactly one
// interpretation is plausible, Auto otherwise.
Epoch detectEpoch(uint32_t rawTime, uint32_t unixNow);
// Converts a raw timestamp to Unix time. Returns 0 if epoch is Auto or the
// result would overflow.
uint32_t toUnix(uint32_t rawTime, Epoch epoch);
// Guess the epoch from the advertised device name (openScale heuristics).
Epoch epochFromName(const char* name);
// True if the advertised name looks like a BS44x scale.
bool nameLooksLikeBs44x(const char* name);

}  // namespace sb32::bs44x
