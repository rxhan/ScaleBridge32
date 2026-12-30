#pragma once
// Builds the Runalyze bodyComposition and bloodPressure JSON bodies. Pure, unit-tested natively.
#include <stddef.h>
#include <stdint.h>

#include "scale/measurement.h"

namespace sb32::runalyze {

// Formats a Unix timestamp as "YYYY-MM-DDTHH:MM:SSZ" (needs 21 bytes).
void formatIsoUtc(uint32_t unixTime, char out[21]);

// Formats local time with its UTC offset: "YYYY-MM-DDTHH:MM:SS+01:00" (needs 26 bytes).
// offset 0 gives the "Z" form of formatIsoUtc.
void formatIsoOffset(uint32_t unixTime, int32_t utcOffsetS, char out[26]);

// Offset of local time from UTC in seconds, from the broken-down local time of `unixTime`.
int32_t utcOffsetFrom(uint32_t unixTime, int year, unsigned month, unsigned day, unsigned hour, unsigned min,
                      unsigned sec);

// Writes the JSON body for POST /api/v1/metrics/bodyComposition.
// date_time is local time with offset: Runalyze uses the wall-clock part and ignores the zone,
// so a UTC "Z" time would show up shifted by the UTC offset.
// Only fields the scale delivered are included. Bone mass (kg) is converted
// to bone_percentage = bone / weight * 100. Returns the length, or 0 if the
// buffer is too small.
size_t buildBodyCompositionJson(const Measurement& m, char* out, size_t cap, int32_t utcOffsetS = 0);

// Body for POST /api/v1/metrics/bloodPressure (heart_rate only if delivered). Same rules.
size_t buildBloodPressureJson(const Measurement& m, char* out, size_t cap, int32_t utcOffsetS = 0);

}  // namespace sb32::runalyze
