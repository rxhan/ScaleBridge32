#pragma once
// When does an automatic update run? Time window and "is this version wanted" rules.
// Hardware independent: unit tested with `pio test -e native`.
#include <stdint.h>
#include <time.h>

namespace sb32::update {

constexpr int kAutoFromHour = 2, kAutoToHour = 5;  // local time window for automatic installs

bool inAutoWindow(const struct tm& local);
// Identifies the night of a time inside the window (never 0).
uint32_t nightId(const struct tm& local);
// Seconds until shortly after the next window start. Inside the window this is the next night.
// Ignores DST changes: they shift the wake-up by one hour at most, which stays inside the window.
uint32_t secondsToAutoWindow(const struct tm& local);
// `known` (newest release seen) is newer than `running` and not the version that was rolled back.
bool wantsAutoInstall(const char* known, const char* running, const char* failed);

}  // namespace sb32::update
