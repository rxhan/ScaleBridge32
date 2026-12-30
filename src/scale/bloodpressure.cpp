#include "scale/bloodpressure.h"

#include <string.h>

#include "scale/bs44x.h"
#include "scale/civil.h"

namespace sb32::bp {
namespace {

uint16_t u16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

// IEEE 11073 SFLOAT (4-bit exponent, 12-bit mantissa, both signed), rounded. Returns 0 for NaN,
// infinity, reserved, negative and absurdly large values.
uint16_t sfloat(uint16_t raw, float scale = 1.0f) {
    if (raw >= 0x07FE && raw <= 0x0802) return 0;
    int mant = raw & 0x0FFF;
    if (mant & 0x0800) mant -= 0x1000;
    int exp = raw >> 12;
    if (exp & 8) exp -= 16;
    float v = static_cast<float>(mant) * scale;
    for (; exp > 0; --exp) v *= 10.0f;
    for (; exp < 0; ++exp) v /= 10.0f;
    return v <= 0 || v > 10000.0f ? 0 : static_cast<uint16_t>(v + 0.5f);
}

}  // namespace

uint32_t parseDateTime(const uint8_t* d, size_t len) {
    if (len < 7) return 0;
    int y = u16(d);
    unsigned mo = d[2], day = d[3];
    if (y < 2015 || y > 2105 || mo < 1 || mo > 12 || day < 1 || d[4] > 23 || d[5] > 59 || d[6] > 59) return 0;
    int64_t days = daysFromCivil(y, mo, day);
    int y2;
    unsigned mo2, day2;
    civilFromDays(days, y2, mo2, day2);
    if (mo2 != mo || day2 != day) return 0;  // e.g. 31 February
    return static_cast<uint32_t>(days * 86400 + d[4] * 3600 + d[5] * 60 + d[6]);
}

void buildCurrentTime(uint32_t wall, uint8_t out[10]) {
    int y;
    unsigned mo, d;
    uint32_t days = wall / 86400, s = wall % 86400;
    civilFromDays(days, y, mo, d);
    out[0] = static_cast<uint8_t>(y & 0xFF);
    out[1] = static_cast<uint8_t>(y >> 8);
    out[2] = static_cast<uint8_t>(mo);
    out[3] = static_cast<uint8_t>(d);
    out[4] = static_cast<uint8_t>(s / 3600);
    out[5] = static_cast<uint8_t>(s / 60 % 60);
    out[6] = static_cast<uint8_t>(s % 60);
    out[7] = static_cast<uint8_t>((days + 3) % 7 + 1);  // 1970-01-01 was a Thursday; 1 = Monday
    out[8] = 0;                                         // 1/256 s
    out[9] = 1;                                         // adjust reason: manual time update
}

bool parseMeasurement(const uint8_t* d, size_t len, Record& r) {
    if (!d || len < 7) return false;
    const uint8_t flags = d[0];
    const size_t need =
        7u + (flags & 0x02 ? 7 : 0) + (flags & 0x04 ? 2 : 0) + (flags & 0x08 ? 1 : 0) + (flags & 0x10 ? 2 : 0);
    if (len < need) return false;
    const float scale = flags & 0x01 ? 7.50062f : 1.0f;  // kPa -> mmHg
    r = Record{};
    r.systolic = sfloat(u16(d + 1), scale);
    r.diastolic = sfloat(u16(d + 3), scale);
    size_t o = 7;  // 5..6: mean arterial pressure, not used
    if (flags & 0x02) {
        r.wall = parseDateTime(d + o, 7);
        o += 7;
    }
    if (flags & 0x04) {
        r.pulse = sfloat(u16(d + o));
        o += 2;
    }
    r.user = 1;  // no or unknown user ID: first user
    if (flags & 0x08) {
        if (d[o] < kUsers) r.user = static_cast<uint8_t>(d[o] + 1);
        ++o;
    }
    if (flags & 0x10) r.status = u16(d + o);
    if (r.pulse < 20 || r.pulse > 250) r.pulse = 0;
    return r.systolic >= 40 && r.systolic <= 300 && r.diastolic >= 20 && r.diastolic < r.systolic;
}

uint32_t wallToUnix(uint32_t wall, OffsetFn offset) {
    if (!wall) return 0;
    uint32_t t = wall - static_cast<uint32_t>(offset(wall));
    return wall - static_cast<uint32_t>(offset(t));  // second pass: right side of a DST change
}

bool nameLooksLikeBp(const char* name) {
    return name &&
           (strncmp(name, "AOJ-35", 6) == 0 || strncmp(name, "BW 360", 6) == 0 || strncmp(name, "BW360", 5) == 0);
}

void Session::reset() {
    n_ = dup_ = undated_ = 0;
    deviceWall_ = now_ = 0;
}

void Session::setClock(uint32_t deviceWall, uint32_t unixNow) {
    deviceWall_ = deviceWall;
    now_ = unixNow;
}

bool Session::onRecord(const uint8_t* data, size_t len) {
    Record r;
    if (!parseMeasurement(data, len, r)) return false;
    for (size_t i = 0; i < n_; ++i) {
        const Record& o = rec_[i];
        if (r.wall && o.user == r.user && o.wall == r.wall) {
            ++dup_;
            return false;
        }
    }
    if (n_ == kCapacity) {  // keep the newest; preserves the order of arrival
        size_t oldest = 0;
        for (size_t i = 1; i < n_; ++i)
            if (rec_[i].wall < rec_[oldest].wall) oldest = i;
        if (r.wall <= rec_[oldest].wall) return false;
        memmove(rec_ + oldest, rec_ + oldest + 1, (n_ - oldest - 1) * sizeof(Record));
        --n_;
    }
    rec_[n_++] = r;
    return true;
}

// The clock of the monitor is often wrong (after a battery change it starts at some past date). As
// long as it has been running since the measurement, the *age* of a record is still right.
uint32_t Session::resolveTime(size_t i, OffsetFn offset) const {
    const Record& r = rec_[i];
    if (!r.wall) return i + 1 == n_ ? now_ : 0;  // undated: only the last one can be "just now"
    if (deviceWall_) {
        const uint32_t nowWall = now_ + static_cast<uint32_t>(offset(now_));
        const uint32_t drift = deviceWall_ > nowWall ? deviceWall_ - nowWall : nowWall - deviceWall_;
        // a record later than the clock itself was taken before the clock was reset: its time is
        // the better guess
        if (drift > kClockTolerance && r.wall <= deviceWall_ + 5) {
            uint32_t age = r.wall < deviceWall_ ? deviceWall_ - r.wall : 0;
            return age < now_ ? now_ - age : 0;
        }
    }
    return wallToUnix(r.wall, offset);
}

size_t Session::merge(const uint8_t persons[kUsers], const uint32_t* last, OffsetFn offset, Measurement* out,
                      size_t cap) {
    // the same record sent twice may differ by a few seconds after a clock correction
    constexpr uint32_t kSameReading = 20;
    size_t n = 0;
    undated_ = 0;
    for (size_t i = 0; i < n_; ++i) {
        const Record& r = rec_[i];
        const uint8_t p = persons[r.user - 1];
        if (p < 1 || p > bs44x::kMaxPersons) continue;
        const uint32_t ts = resolveTime(i, offset);
        if (ts < bs44x::kPlausibleMin || ts > now_ + 2 * kClockTolerance) {
            ++undated_;
            continue;
        }
        if (last[p] && ts <= last[p] + kSameReading) continue;
        Measurement m{};
        m.timestamp = ts;
        m.person = p;
        m.kind = Kind::BloodPressure;
        m.systolic = r.systolic;
        m.diastolic = r.diastolic;
        m.pulse = r.pulse;
        m.bpStatus = r.status;
        // insert sorted by time; when full, the oldest falls out
        if (n == cap) {
            if (!cap || ts <= out[0].timestamp) continue;
            memmove(out, out + 1, (n - 1) * sizeof(Measurement));
            --n;
        }
        size_t j = n++;
        for (; j > 0 && out[j - 1].timestamp > ts; --j) out[j] = out[j - 1];
        out[j] = m;
    }
    return n;
}

}  // namespace sb32::bp
