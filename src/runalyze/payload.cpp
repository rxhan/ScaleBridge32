#include "runalyze/payload.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

namespace sb32::runalyze {

// Civil date from days since 1970-01-01 (H. Hinnant's algorithm, public domain).
static void civilFromDays(int64_t z, int& y, unsigned& m, unsigned& d) {
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t yy = static_cast<int64_t>(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp < 10 ? mp + 3 : mp - 9;
    y = static_cast<int>(yy + (m <= 2));
}

void formatIsoUtc(uint32_t t, char out[21]) {
    int y;
    unsigned mo, d;
    civilFromDays(t / 86400, y, mo, d);
    uint32_t s = t % 86400;
    char tmp[48];  // uint32 time ends in 2106, but the compiler cannot know the year has 4 digits
    snprintf(tmp, sizeof tmp, "%04d-%02u-%02uT%02u:%02u:%02uZ", y, mo, d, (unsigned)(s / 3600), (unsigned)(s / 60 % 60),
             (unsigned)(s % 60));
    memcpy(out, tmp, 20);
    out[20] = 0;
}

__attribute__((format(printf, 4, 5))) static void appendf(char* out, size_t cap, size_t& n, const char* fmt, ...) {
    if (n >= cap) return;
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(out + n, cap - n, fmt, ap);
    va_end(ap);
    n = (r < 0) ? cap : n + static_cast<size_t>(r);
}

size_t buildBodyCompositionJson(const Measurement& m, char* out, size_t cap) {
    char ts[21];
    formatIsoUtc(m.timestamp, ts);
    size_t n = 0;
    appendf(out, cap, n, "{\"date_time\":\"%s\",\"weight\":%u.%02u", ts, m.weight10g / 100u, m.weight10g % 100u);
    if (m.hasFat()) appendf(out, cap, n, ",\"fat_percentage\":%u.%u", m.fatPermille / 10u, m.fatPermille % 10u);
    if (m.hasWater()) appendf(out, cap, n, ",\"water_percentage\":%u.%u", m.waterPermille / 10u, m.waterPermille % 10u);
    if (m.hasMuscle())
        appendf(out, cap, n, ",\"muscle_percentage\":%u.%u", m.musclePermille / 10u, m.musclePermille % 10u);
    if (m.hasBone() && m.weight10g > 0) {
        // bone% * 10 = bone100g * 100 (g/10g ratio) * 1000 / weight10g, rounded
        uint32_t pm = (static_cast<uint32_t>(m.bone100g) * 10000u + m.weight10g / 2u) / m.weight10g;
        appendf(out, cap, n, ",\"bone_percentage\":%u.%u", (unsigned)(pm / 10u), (unsigned)(pm % 10u));
    }
    appendf(out, cap, n, "}");
    if (n >= cap) return 0;
    return n;
}

}  // namespace sb32::runalyze
