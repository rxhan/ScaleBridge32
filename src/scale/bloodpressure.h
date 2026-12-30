#pragma once
// Bluetooth SIG Blood Pressure Profile as used by the Medisana BW 360 connect (AOJ-35C) – pure,
// hardware-independent decoding. See docs/protocol-bw360.md.
#include <stddef.h>
#include <stdint.h>

#include "scale/measurement.h"

namespace sb32::bp {

constexpr uint16_t kServiceUuid = 0x1810;      // Blood Pressure Service
constexpr uint16_t kCharMeasurement = 0x2A35;  // indicate
constexpr uint16_t kTimeServiceUuid = 0x1805;  // Current Time Service
constexpr uint16_t kCharCurrentTime = 0x2A2B;  // read / write
constexpr uint16_t kBatteryServiceUuid = 0x180F;
constexpr uint16_t kCharBattery = 0x2A19;

constexpr uint8_t kUsers = 2;
constexpr uint32_t kClockTolerance = 60;  // s; larger deviations are corrected

// Times of the device are wall-clock times without a zone. `wall` counts seconds since
// 1970-01-01 00:00 *local time* (0 = no valid time).
struct Record {
    uint32_t wall;
    uint8_t user;  // 1 or 2
    uint16_t systolic, diastolic;
    uint16_t pulse;   // 0 = not delivered
    uint16_t status;  // Measurement Status flags
};

bool parseMeasurement(const uint8_t* data, size_t len, Record& out);
// 7-byte Date Time (year LE, month, day, h, m, s) -> wall seconds, 0 if invalid.
uint32_t parseDateTime(const uint8_t* data, size_t len);
// 10-byte Current Time value for 0x2A2B.
void buildCurrentTime(uint32_t wall, uint8_t out[10]);

// Offset of local time from UTC (s) at a given Unix time.
using OffsetFn = int32_t (*)(uint32_t unixTime);
uint32_t wallToUnix(uint32_t wall, OffsetFn offset);

// True if the advertised name is a known blood pressure monitor.
bool nameLooksLikeBp(const char* name);

// Collects the records of one connection. The monitor replays everything it has not sent yet, grouped
// by user, oldest first.
class Session {
  public:
    static constexpr size_t kCapacity = 128;

    void reset();
    // Clock of the monitor as read during the connection (deviceWall 0 = unknown) and our own.
    void setClock(uint32_t deviceWall, uint32_t unixNow);
    bool onRecord(const uint8_t* data, size_t len);

    size_t count() const { return n_; }
    size_t duplicates() const { return dup_; }
    // Records merge() dropped because no plausible time could be determined.
    size_t undated() const { return undated_; }

    // Assigns persons (persons[user - 1], 0 = ignore) and real times; emits only records newer than
    // last[person], sorted by time.
    size_t merge(const uint8_t persons[kUsers], const uint32_t* last, OffsetFn offset, Measurement* out, size_t cap);

  private:
    uint32_t resolveTime(size_t i, OffsetFn offset) const;

    Record rec_[kCapacity];
    size_t n_ = 0;
    size_t dup_ = 0;
    size_t undated_ = 0;
    uint32_t deviceWall_ = 0;
    uint32_t now_ = 0;
};

}  // namespace sb32::bp
