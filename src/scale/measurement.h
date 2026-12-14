#pragma once
// One merged measurement (weight + optional body composition) of one person.
// Stored as integers so it can be persisted byte-for-byte in the upload queue.
#include <stdint.h>

namespace sb32 {

struct Measurement {
    uint32_t timestamp;       // Unix time, UTC
    uint8_t person;           // 1..8
    uint8_t reserved;
    uint16_t weight10g;       // > 0
    uint16_t fatPermille;     // 0 = not delivered
    uint16_t waterPermille;   // 0 = not delivered
    uint16_t musclePermille;  // 0 = not delivered
    uint16_t bone100g;        // 0 = not delivered
    uint16_t kcal;            // 0 = not delivered

    float weightKg() const { return weight10g / 100.0f; }
    bool hasFat() const { return fatPermille != 0; }
    bool hasWater() const { return waterPermille != 0; }
    bool hasMuscle() const { return musclePermille != 0; }
    bool hasBone() const { return bone100g != 0; }
};
static_assert(sizeof(Measurement) == 20, "Measurement layout is persisted, keep it stable");

}  // namespace sb32
