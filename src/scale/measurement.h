#pragma once
// One measurement of one person: a weighing (weight + optional body composition) or a blood
// pressure reading. Stored as integers so it can be persisted byte-for-byte in the upload queue.
#include <stdint.h>

namespace sb32 {

enum class Kind : uint8_t { Body = 0, BloodPressure = 1 };

struct Measurement {
    uint32_t timestamp;  // Unix time, UTC
    uint8_t person;      // 1..8
    Kind kind;           // selects the names below; the storage is shared
    union {
        uint16_t weight10g;  // > 0
        uint16_t systolic;   // mmHg
    };
    union {
        uint16_t fatPermille;  // 0 = not delivered
        uint16_t diastolic;    // mmHg
    };
    union {
        uint16_t waterPermille;  // 0 = not delivered
        uint16_t pulse;          // 1/min, 0 = not delivered
    };
    union {
        uint16_t musclePermille;  // 0 = not delivered
        uint16_t bpStatus;        // Measurement Status flags of characteristic 0x2A35
    };
    uint16_t bone100g;  // 0 = not delivered
    uint16_t kcal;      // 0 = not delivered

    bool isBp() const { return kind == Kind::BloodPressure; }
    bool irregularPulse() const { return isBp() && (bpStatus & 0x0004); }
    float weightKg() const { return weight10g / 100.0f; }
    bool hasFat() const { return fatPermille != 0; }
    bool hasWater() const { return waterPermille != 0; }
    bool hasMuscle() const { return musclePermille != 0; }
    bool hasBone() const { return bone100g != 0; }
};
static_assert(sizeof(Measurement) == 20, "Measurement layout is persisted, keep it stable");

}  // namespace sb32
