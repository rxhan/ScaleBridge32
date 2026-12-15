#pragma once
// Collects the records of one BLE session and merges them into measurements.
// Pure logic, no BLE / Arduino dependencies (unit-tested natively).
#include <stddef.h>
#include <stdint.h>

#include "scale/bs44x.h"
#include "scale/measurement.h"

namespace sb32 {

class ScaleSession {
  public:
    static constexpr size_t kCapacity = 64;  // records per type and session

    // `epoch` is the configured / persisted epoch (Auto = detect).
    void reset(bs44x::Epoch epoch, uint32_t unixNow);
    // clock became valid during the session (NTP arrived after connecting)
    void setNow(uint32_t unixNow) { now_ = unixNow; }

    // Feed raw indication payloads. Return true if the record was accepted.
    bool onWeight(const uint8_t* data, size_t len);
    bool onBody(const uint8_t* data, size_t len);
    bool onPerson(const uint8_t* data, size_t len);

    // Epoch in use after the records seen so far (may still be Auto).
    bs44x::Epoch epoch() const { return epoch_; }
    // True if detection contradicted the configured epoch (needs re-sync).
    bool epochCorrected() const { return epochCorrected_; }

    size_t weightCount() const { return nWeights_; }
    size_t bodyCount() const { return nBodies_; }
    size_t duplicateCount() const { return duplicates_; }

    // Merge into `out` (sorted by time ascending). Only measurements with a
    // plausible timestamp newer than lastUploaded[person] and not older than
    // minTime are emitted. lastUploaded is indexed 1..8 (index 0 unused).
    // Body values outside plausible ranges are dropped.
    size_t merge(const uint32_t lastUploaded[bs44x::kMaxPersons + 1], uint32_t minTime, Measurement* out,
                 size_t cap) const;

    const bs44x::PersonRecord* person(uint8_t id) const;

  private:
    bs44x::Epoch resolveEpoch(uint32_t raw) const;

    bs44x::Epoch epoch_ = bs44x::Epoch::Auto;
    bs44x::Epoch configured_ = bs44x::Epoch::Auto;
    bool epochCorrected_ = false;
    uint32_t now_ = 0;
    bs44x::WeightRecord weights_[kCapacity];
    bs44x::BodyRecord bodies_[kCapacity];
    bs44x::PersonRecord persons_[bs44x::kMaxPersons];
    bool hasPerson_[bs44x::kMaxPersons] = {};
    size_t nWeights_ = 0;
    size_t nBodies_ = 0;
    size_t duplicates_ = 0;
};

// Drops implausible body values in place (sets them to 0 = not delivered).
void sanitizeBody(Measurement& m);

}  // namespace sb32
