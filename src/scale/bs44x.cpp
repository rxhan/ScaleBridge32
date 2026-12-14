#include "scale/bs44x.h"

#include <ctype.h>
#include <string.h>

namespace sb32::bs44x {
namespace {

uint16_t u16le(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (p[1] << 8));
}
uint32_t u32le(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}
uint16_t field12(const uint8_t* p) {
    uint16_t v = u16le(p) & 0x0FFF;
    return v == 0x0FFF ? 0 : v;  // all ones = not delivered
}
bool validPerson(uint8_t p) {
    return p >= 1 && p <= kMaxPersons;
}

bool startsWithNoCase(const char* s, const char* prefix) {
    for (; *prefix; ++s, ++prefix) {
        if (!*s || tolower(static_cast<unsigned char>(*s)) != tolower(static_cast<unsigned char>(*prefix)))
            return false;
    }
    return true;
}

}  // namespace

bool parsePerson(const uint8_t* d, size_t len, PersonRecord& out) {
    if (!d || len < 9 || d[0] != kMarkerPerson || !validPerson(d[2])) return false;
    out.person = d[2];
    out.gender = d[4];
    out.age = d[5];
    out.heightCm = d[6];
    out.activity = d[8];
    return true;
}

bool parseWeight(const uint8_t* d, size_t len, WeightRecord& out) {
    if (!d || len < 14 || d[0] != kMarkerWeight || !validPerson(d[13])) return false;
    uint16_t w = u16le(d + 1);
    if (w == 0 || w == 0xFFFF) return false;
    out.weight10g = w;
    out.rawTime = u32le(d + 5);
    out.person = d[13];
    return true;
}

bool parseBody(const uint8_t* d, size_t len, BodyRecord& out) {
    if (!d || len < 16 || d[0] != kMarkerBody || !validPerson(d[5])) return false;
    out.rawTime = u32le(d + 1);
    out.person = d[5];
    uint16_t kcal = u16le(d + 6);
    out.kcal = (kcal == 0xFFFF) ? 0 : kcal;
    out.fatPermille = field12(d + 8);
    out.waterPermille = field12(d + 10);
    out.musclePermille = field12(d + 12);
    out.bone100g = field12(d + 14);
    return true;
}

size_t buildTimeSync(uint32_t unixNow, Epoch epoch, uint8_t out[5]) {
    uint32_t t;
    if (epoch == Epoch::Unix) {
        t = unixNow;
    } else if (epoch == Epoch::Y2010) {
        if (unixNow < kEpoch2010Offset) return 0;
        t = unixNow - kEpoch2010Offset;
    } else {
        return 0;
    }
    out[0] = kCmdTimeSync;
    out[1] = static_cast<uint8_t>(t);
    out[2] = static_cast<uint8_t>(t >> 8);
    out[3] = static_cast<uint8_t>(t >> 16);
    out[4] = static_cast<uint8_t>(t >> 24);
    return 5;
}

uint32_t plausibleMax(uint32_t unixNow) {
    if (unixNow < kClockValidAfter) return kPlausibleMaxNoClock;
    return unixNow + 2u * 86400u;
}

uint32_t toUnix(uint32_t raw, Epoch epoch) {
    switch (epoch) {
        case Epoch::Unix:
            return raw;
        case Epoch::Y2010: {
            uint64_t t = static_cast<uint64_t>(raw) + kEpoch2010Offset;
            return t > 0xFFFFFFFFULL ? 0 : static_cast<uint32_t>(t);
        }
        default:
            return 0;
    }
}

Epoch detectEpoch(uint32_t raw, uint32_t unixNow) {
    const uint32_t hi = plausibleMax(unixNow);
    auto plausible = [&](uint32_t t) { return t >= kPlausibleMin && t <= hi; };
    bool u = plausible(raw);
    uint32_t y = toUnix(raw, Epoch::Y2010);
    bool y10 = y != 0 && plausible(y);
    if (u && !y10) return Epoch::Unix;
    if (y10 && !u) return Epoch::Y2010;
    return Epoch::Auto;
}

Epoch epochFromName(const char* name) {
    if (!name) return Epoch::Auto;
    if (startsWithNoCase(name, "013197") || startsWithNoCase(name, "013198") || startsWithNoCase(name, "0202B6"))
        return Epoch::Y2010;
    if (startsWithNoCase(name, "0203B")) return Epoch::Unix;
    return Epoch::Auto;
}

bool nameLooksLikeBs44x(const char* name) {
    if (!name) return false;
    return startsWithNoCase(name, "013197") || startsWithNoCase(name, "013198") || startsWithNoCase(name, "0202B6") ||
           startsWithNoCase(name, "0203B");
}

}  // namespace sb32::bs44x
