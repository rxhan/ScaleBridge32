#include "scale/session.h"

#include <string.h>

namespace sb32 {

using namespace bs44x;

void ScaleSession::reset(Epoch epoch, uint32_t unixNow) {
    epoch_ = epoch;
    configured_ = epoch;
    epochCorrected_ = false;
    now_ = unixNow;
    nWeights_ = nBodies_ = duplicates_ = 0;
    memset(hasPerson_, 0, sizeof hasPerson_);
}

// Learn the epoch from each plausible timestamp; a clear detection overrides
// the configured value (and is reported via epochCorrected()).
Epoch ScaleSession::resolveEpoch(uint32_t raw) const {
    return detectEpoch(raw, now_);
}

bool ScaleSession::onWeight(const uint8_t* data, size_t len) {
    WeightRecord r;
    if (!parseWeight(data, len, r)) return false;
    for (size_t i = 0; i < nWeights_; ++i) {
        if (weights_[i].person == r.person && weights_[i].rawTime == r.rawTime) {
            ++duplicates_;
            return false;
        }
    }
    Epoch e = resolveEpoch(r.rawTime);
    if (e != Epoch::Auto && e != epoch_) {
        if (configured_ != Epoch::Auto) epochCorrected_ = true;
        epoch_ = e;
    }
    if (nWeights_ < kCapacity) {
        weights_[nWeights_++] = r;
    } else {
        // keep the newest records: replace the oldest raw timestamp
        size_t oldest = 0;
        for (size_t i = 1; i < nWeights_; ++i)
            if (weights_[i].rawTime < weights_[oldest].rawTime) oldest = i;
        if (r.rawTime <= weights_[oldest].rawTime) return false;
        weights_[oldest] = r;
    }
    return true;
}

bool ScaleSession::onBody(const uint8_t* data, size_t len) {
    BodyRecord r;
    if (!parseBody(data, len, r)) return false;
    for (size_t i = 0; i < nBodies_; ++i) {
        if (bodies_[i].person == r.person && bodies_[i].rawTime == r.rawTime) {
            ++duplicates_;
            return false;
        }
    }
    if (nBodies_ < kCapacity) {
        bodies_[nBodies_++] = r;
    } else {
        size_t oldest = 0;
        for (size_t i = 1; i < nBodies_; ++i)
            if (bodies_[i].rawTime < bodies_[oldest].rawTime) oldest = i;
        if (r.rawTime <= bodies_[oldest].rawTime) return false;
        bodies_[oldest] = r;
    }
    return true;
}

bool ScaleSession::onPerson(const uint8_t* data, size_t len) {
    PersonRecord r;
    if (!parsePerson(data, len, r)) return false;
    persons_[r.person - 1] = r;
    hasPerson_[r.person - 1] = true;
    return true;
}

const PersonRecord* ScaleSession::person(uint8_t id) const {
    if (id < 1 || id > kMaxPersons || !hasPerson_[id - 1]) return nullptr;
    return &persons_[id - 1];
}

void sanitizeBody(Measurement& m) {
    auto clamp = [](uint16_t& v, uint16_t lo, uint16_t hi) {
        if (v < lo || v > hi) v = 0;
    };
    clamp(m.fatPermille, 10, 750);
    clamp(m.waterPermille, 200, 800);
    clamp(m.musclePermille, 100, 750);
    clamp(m.bone100g, 5, 80);
}

size_t ScaleSession::merge(const uint32_t lastUploaded[kMaxPersons + 1], uint32_t minTime, Measurement* out,
                           size_t cap) const {
    size_t n = 0;
    const uint32_t hi = plausibleMax(now_);
    for (size_t i = 0; i < nWeights_ && n < cap; ++i) {
        const WeightRecord& w = weights_[i];
        uint32_t ts = toUnix(w.rawTime, epoch_);
        if (ts < kPlausibleMin || ts > hi) continue;  // also rejects epoch Auto (ts = 0)
        if (ts <= lastUploaded[w.person] || ts < minTime) continue;

        Measurement m{};
        m.timestamp = ts;
        m.person = w.person;
        m.weight10g = w.weight10g;
        for (size_t j = 0; j < nBodies_; ++j) {
            const BodyRecord& b = bodies_[j];
            if (b.person == w.person && b.rawTime == w.rawTime) {
                m.fatPermille = b.fatPermille;
                m.waterPermille = b.waterPermille;
                m.musclePermille = b.musclePermille;
                m.bone100g = b.bone100g;
                m.kcal = b.kcal;
                break;
            }
        }
        sanitizeBody(m);
        out[n++] = m;
    }
    // insertion sort by timestamp (n is small)
    for (size_t i = 1; i < n; ++i) {
        Measurement t = out[i];
        size_t j = i;
        while (j > 0 && out[j - 1].timestamp > t.timestamp) {
            out[j] = out[j - 1];
            --j;
        }
        out[j] = t;
    }
    return n;
}

}  // namespace sb32
