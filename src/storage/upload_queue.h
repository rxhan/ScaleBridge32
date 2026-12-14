#pragma once
// Persistent FIFO ring buffer of measurements waiting for upload (LittleFS).
// File layout: Header + kCapacity fixed-size slots. When full, the oldest
// entry is overwritten.
#include <stddef.h>
#include <stdint.h>

#include "scale/measurement.h"

namespace sb32::queue {

constexpr size_t kCapacity = 100;

struct Entry {
    Measurement m;
    uint8_t attempts;
    uint8_t reserved[3];
};
static_assert(sizeof(Entry) == 24, "Entry layout is persisted");

bool begin();
size_t count();
// Append; returns false only on I/O error. Drops the oldest entry when full.
bool push(const Measurement& m);
// Read entry i (0 = oldest).
bool at(size_t i, Entry& out);
// Update attempts of entry i.
bool update(size_t i, const Entry& e);
// Remove entry i (0 = oldest), keeping order.
bool remove(size_t i);
void clear();

}  // namespace sb32::queue
