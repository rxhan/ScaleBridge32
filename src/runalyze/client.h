#pragma once
// Runalyze Personal API client (HTTPS with certificate verification via the
// ESP x509 bundle). Blocking: call from the main loop only, never from a web
// handler.
#include <stddef.h>
#include <stdint.h>

#include "scale/measurement.h"

namespace sb32::runalyze {

enum class Result : uint8_t {
    Ok,
    AuthError,     // 401: token invalid or expired
    Forbidden,     // 403: token valid, but the required permission is missing
    ClientError,   // other 4xx except 429: request rejected, do not retry
    RateLimited,   // 429
    ServerError,   // 5xx
    NetworkError,  // DNS, TCP, TLS, timeout
};

struct Response {
    Result result;
    int http;          // HTTP status or negative HTTPClient error
    char message[96];  // short server message / error text (never contains the token)
};

const char* resultName(Result r);
bool retryable(Result r);

// bodyComposition or bloodPressure, depending on m.kind
Response postMeasurement(const char* token, const Measurement& m);
Response checkToken(const char* token);

}  // namespace sb32::runalyze
