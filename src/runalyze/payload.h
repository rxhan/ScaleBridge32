#pragma once
// Builds the Runalyze bodyComposition JSON body. Pure, unit-tested natively.
#include <stddef.h>
#include <stdint.h>

#include "scale/measurement.h"

namespace sb32::runalyze {

// Formats a Unix timestamp as "YYYY-MM-DDTHH:MM:SSZ" (needs 21 bytes).
void formatIsoUtc(uint32_t unixTime, char out[21]);

// Writes the JSON body for POST /api/v1/metrics/bodyComposition.
// Only fields the scale delivered are included. Bone mass (kg) is converted
// to bone_percentage = bone / weight * 100. Returns the length, or 0 if the
// buffer is too small.
size_t buildBodyCompositionJson(const Measurement& m, char* out, size_t cap);

}  // namespace sb32::runalyze
