#include "runalyze/client.h"

#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <string.h>
#include <time.h>

#include "runalyze/payload.h"
#include "system/log.h"
#include "system/sysinfo.h"
#include "system/version.h"

namespace sb32::runalyze {
namespace {

const char* TAG = "runalyze";
const char* kUrlBody = "https://runalyze.com/api/v1/metrics/bodyComposition";
const char* kUrlBp = "https://runalyze.com/api/v1/metrics/bloodPressure";
constexpr uint32_t kTimeoutMs = 15000;

Result classify(int code) {
    if (code >= 200 && code < 300) return Result::Ok;
    if (code == 401) return Result::AuthError;
    if (code == 403) return Result::Forbidden;
    if (code == 429) return Result::RateLimited;
    if (code >= 400 && code < 500) return Result::ClientError;
    if (code >= 500) return Result::ServerError;
    return Result::NetworkError;
}

// Extracts "message":"..." from a small JSON error body, else copies the start.
void extractMessage(const char* body, char* out, size_t cap) {
    out[0] = 0;
    const char* p = strstr(body, "\"message\"");
    if (p) {
        p = strchr(p + 9, '"');
        if (p) {
            ++p;
            size_t n = 0;
            while (*p && *p != '"' && n + 1 < cap) out[n++] = *p++;
            out[n] = 0;
            return;
        }
    }
    // no JSON message: skip a leading chunk-size line ("84\r\n") of a chunked response
    const char* q = body;
    while (isxdigit(static_cast<unsigned char>(*q))) ++q;
    if (q != body && q[0] == '\r' && q[1] == '\n') body = q + 2;
    strncpy(out, body, cap - 1);
    out[cap - 1] = 0;
    for (char* c = out; *c; ++c) {
        if (*c == '\r' || *c == '\n') *c = ' ';
    }
}

Response request(const char* method, const char* url, const char* token, const char* body) {
    Response r{Result::NetworkError, 0, ""};
    sysinfo::logHeap("before TLS");
    NetworkClientSecure tls;
    tls.useBuiltinCACertBundle();  // real certificate verification, no setInsecure()
    tls.setTimeout(kTimeoutMs / 1000);
    HTTPClient http;
    http.setConnectTimeout(kTimeoutMs);
    http.setTimeout(kTimeoutMs);
    http.setReuse(false);
    if (!http.begin(tls, url)) {
        snprintf(r.message, sizeof r.message, "begin failed");
        return r;
    }
    char ua[48];
    snprintf(ua, sizeof ua, "%s/%s", kProductName, kVersion);
    http.setUserAgent(ua);
    http.addHeader("token", token);
    http.addHeader("Accept", "application/json");

    int code;
    if (body) {
        http.addHeader("Content-Type", "application/json");
        code = http.sendRequest(method, reinterpret_cast<uint8_t*>(const_cast<char*>(body)), strlen(body));
    } else {
        code = http.sendRequest(method);
    }
    r.http = code;
    r.result = classify(code);
    if (code < 0) {
        snprintf(r.message, sizeof r.message, "%s", HTTPClient::errorToString(code).c_str());
        char tlsErr[64];
        if (tls.lastError(tlsErr, sizeof tlsErr) != 0) LOGW(TAG, "TLS: %s", tlsErr);
    } else if (r.result != Result::Ok || body) {
        // error details, or the stored time of a new entry: read a small prefix of the body
        // (raw stream, may be chunk-encoded)
        char buf[160] = {0};
        NetworkClient* s = http.getStreamPtr();
        size_t n = 0;
        uint32_t until = millis() + 2000;
        while (s && n + 1 < sizeof buf && millis() < until && (s->connected() || s->available())) {
            int c = s->read();
            if (c < 0) {
                delay(5);
                continue;
            }
            buf[n++] = static_cast<char>(c);
        }
        buf[n] = 0;
        if (r.result != Result::Ok) {
            extractMessage(buf, r.message, sizeof r.message);
        } else if (const char* dt = strstr(buf, "\"date_time\":\"")) {
            // shows how Runalyze stored the time (it keeps the wall-clock part)
            dt += 13;
            const char* e = strchr(dt, '"');
            if (e) snprintf(r.message, sizeof r.message, "stored as %.*s", static_cast<int>(e - dt), dt);
        }
    }
    http.end();
    sysinfo::logHeap("after TLS");
    return r;
}

}  // namespace

const char* resultName(Result r) {
    switch (r) {
        case Result::Ok:
            return "ok";
        case Result::AuthError:
            return "auth";
        case Result::Forbidden:
            return "forbidden";
        case Result::ClientError:
            return "rejected";
        case Result::RateLimited:
            return "rate-limited";
        case Result::ServerError:
            return "server";
        case Result::NetworkError:
            return "network";
    }
    return "?";
}

bool retryable(Result r) {
    return r == Result::RateLimited || r == Result::ServerError || r == Result::NetworkError;
}

Response postMeasurement(const char* token, const Measurement& m) {
    char body[256];
    // local time of the measurement (TZ setting, incl. daylight saving at that moment)
    time_t t = static_cast<time_t>(m.timestamp);
    struct tm lt;
    localtime_r(&t, &lt);
    int32_t off =
        utcOffsetFrom(m.timestamp, lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday, lt.tm_hour, lt.tm_min, lt.tm_sec);
    size_t len = m.isBp() ? buildBloodPressureJson(m, body, sizeof body, off)
                          : buildBodyCompositionJson(m, body, sizeof body, off);
    if (!len) {
        Response r{Result::ClientError, 0, "payload too large"};
        return r;
    }
    LOGD(TAG, "POST %s", body);
    Response r = request("POST", m.isBp() ? kUrlBp : kUrlBody, token, body);
    LOGI(TAG, "upload %s P%u %lu: HTTP %d (%s) %s", m.isBp() ? "blood pressure" : "weight", m.person,
         (unsigned long)m.timestamp, r.http, resultName(r.result), r.message);
    return r;
}

Response checkToken(const char* token) {
    Response r = request("GET", kUrlBody, token, nullptr);
    LOGI(TAG, "token check: HTTP %d (%s) %s", r.http, resultName(r.result), r.message);
    return r;
}

}  // namespace sb32::runalyze
