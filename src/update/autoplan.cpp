#include "update/autoplan.h"

#include <string.h>

#include "update/manifest.h"

namespace sb32::update {

bool inAutoWindow(const struct tm& t) {
    return t.tm_hour >= kAutoFromHour && t.tm_hour < kAutoToHour;
}

uint32_t nightId(const struct tm& t) {
    return static_cast<uint32_t>(t.tm_year) * 400u + static_cast<uint32_t>(t.tm_yday) + 1u;
}

uint32_t secondsToAutoWindow(const struct tm& t) {
    constexpr int32_t kDay = 24 * 3600;
    constexpr int32_t kTarget = kAutoFromHour * 3600 + 60;  // a minute of margin for the sleep timer
    int32_t now = t.tm_hour * 3600 + t.tm_min * 60 + t.tm_sec;
    if (now < kAutoFromHour * 3600) return static_cast<uint32_t>(kTarget - now);
    return static_cast<uint32_t>(kTarget + kDay - now);
}

bool wantsAutoInstall(const char* known, const char* running, const char* failed) {
    Version k, r;
    if (!known || !known[0] || !parseVersion(known, k) || !parseVersion(running, r)) return false;
    if (failed && failed[0] && strcmp(failed, known) == 0) return false;
    return compareVersions(k, r) > 0;
}

}  // namespace sb32::update
