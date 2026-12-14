#pragma once
// Release manifest (ota.json, published with every GitHub release) and version comparison.
// Hardware independent: unit tested with `pio test -e native`.
#include <stddef.h>
#include <stdint.h>

namespace sb32::update {

struct Version {
    uint16_t major, minor, patch;
    char pre[24];  // pre-release suffix without '-', empty for a release
};

// Accepts "1.2.3", "v1.2.3", "1.2.3-rc.1"; build suffixes ("+...", " (abc)") are ignored.
bool parseVersion(const char* s, Version& out);
// <0: a older than b, 0: equal, >0: newer. A pre-release is older than the release.
int compareVersions(const Version& a, const Version& b);

struct Build {
    char url[224];
    uint32_t size;
    uint8_t sha256[32];
};

struct Manifest {
    char version[24];
    char notesUrl[160];
    char published[24];
    Build build;  // for the requested environment
};

// Parses ota.json and picks the build for `env` (e.g. "esp32c3"). Only https URLs are accepted
// unless allowHttp is set (development tests against a local server).
bool parseManifest(const char* json, size_t len, const char* env, Manifest& out, char* err, size_t errCap,
                   bool allowHttp = false);

}  // namespace sb32::update
