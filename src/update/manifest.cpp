#include "update/manifest.h"

#include <ArduinoJson.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace sb32::update {
namespace {

void setErr(char* err, size_t cap, const char* msg) {
    if (err && cap) snprintf(err, cap, "%s", msg);
}

bool copyField(char* dst, size_t cap, const char* src) {
    if (!src) {
        dst[0] = 0;
        return false;
    }
    size_t n = strlen(src);
    if (n >= cap) return false;
    memcpy(dst, src, n + 1);
    return true;
}

bool parseHex32(const char* s, uint8_t* out) {
    if (!s || strlen(s) != 64) return false;
    for (int i = 0; i < 32; ++i) {
        char b[3] = {s[2 * i], s[2 * i + 1], 0};
        if (!isxdigit(static_cast<unsigned char>(b[0])) || !isxdigit(static_cast<unsigned char>(b[1]))) return false;
        out[i] = static_cast<uint8_t>(strtoul(b, nullptr, 16));
    }
    return true;
}

}  // namespace

bool parseVersion(const char* s, Version& out) {
    memset(&out, 0, sizeof out);
    if (!s) return false;
    if (*s == 'v' || *s == 'V') ++s;
    unsigned long parts[3];
    for (int i = 0; i < 3; ++i) {
        if (!isdigit(static_cast<unsigned char>(*s))) return false;
        char* end;
        parts[i] = strtoul(s, &end, 10);
        if (parts[i] > 65535) return false;
        s = end;
        if (i < 2) {
            if (*s != '.') return false;
            ++s;
        }
    }
    out.major = static_cast<uint16_t>(parts[0]);
    out.minor = static_cast<uint16_t>(parts[1]);
    out.patch = static_cast<uint16_t>(parts[2]);
    if (*s == '-') {
        ++s;
        size_t n = 0;
        while (s[n] && s[n] != '+' && s[n] != ' ' && n + 1 < sizeof out.pre) {
            out.pre[n] = s[n];
            ++n;
        }
        out.pre[n] = 0;
        if (!n) return false;
    }
    return true;
}

int compareVersions(const Version& a, const Version& b) {
    if (a.major != b.major) return a.major < b.major ? -1 : 1;
    if (a.minor != b.minor) return a.minor < b.minor ? -1 : 1;
    if (a.patch != b.patch) return a.patch < b.patch ? -1 : 1;
    if (!a.pre[0] && !b.pre[0]) return 0;
    if (!a.pre[0]) return 1;  // release > pre-release
    if (!b.pre[0]) return -1;
    int c = strcmp(a.pre, b.pre);
    return c < 0 ? -1 : (c > 0 ? 1 : 0);
}

bool parseManifest(const char* json, size_t len, const char* env, Manifest& out, char* err, size_t errCap,
                   bool allowHttp) {
    memset(&out, 0, sizeof out);
    JsonDocument doc;
    if (deserializeJson(doc, json, len)) {
        setErr(err, errCap, "manifest is not valid JSON");
        return false;
    }
    Version v;
    if (!copyField(out.version, sizeof out.version, doc["version"]) || !parseVersion(out.version, v)) {
        setErr(err, errCap, "manifest has no valid version");
        return false;
    }
    copyField(out.notesUrl, sizeof out.notesUrl, doc["notes"]);
    copyField(out.published, sizeof out.published, doc["published"]);
    JsonObject b = doc["builds"][env];
    if (b.isNull()) {
        setErr(err, errCap, "release has no build for this chip");
        return false;
    }
    const char* url = b["url"];
    bool https = url && strncmp(url, "https://", 8) == 0;
    bool http = allowHttp && url && strncmp(url, "http://", 7) == 0;
    if (!(https || http) || !copyField(out.build.url, sizeof out.build.url, url)) {
        setErr(err, errCap, "build URL missing or not https");
        return false;
    }
    uint32_t size = b["size"] | 0u;
    if (size < 1024) {
        setErr(err, errCap, "build size missing");
        return false;
    }
    out.build.size = size;
    if (!parseHex32(b["sha256"], out.build.sha256)) {
        setErr(err, errCap, "build sha256 missing or invalid");
        return false;
    }
    return true;
}

}  // namespace sb32::update
