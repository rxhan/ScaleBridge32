#pragma once
// Drives uploads from the persistent queue, token checks and test uploads.
// All HTTPS work happens in loop(); web handlers only post requests here.
#include <stddef.h>
#include <stdint.h>

#include "runalyze/client.h"
#include "scale/measurement.h"

namespace sb32::uploader {

// NoRead: token accepted but lacks "Health Weight: Read" (only the check needs it, uploads go on).
// NoWrite: token accepted but lacks "Health Weight: Write" (uploads of this person wait for a new token).
enum class TokenState : uint8_t { Unknown, Valid, Invalid, Error, NoRead, NoWrite };

struct TokenStatus {
    TokenState state;
    int http;
    uint32_t checkedAt;  // Unix time
    char message[64];
    bool bpForbidden;  // token lacks the write permission for blood pressure; weighings go on
};

struct RecentMeasurement {
    Measurement m;
    uint8_t status;  // 0 queued, 1 uploaded, 2 rejected, 3 ignored (no token/inactive)
};

struct Status {
    uint32_t uploaded;
    uint32_t failed;
    uint32_t lastSuccess;  // Unix time
    int lastHttp;
    char lastError[96];
    uint32_t nextAttemptInS;
    bool busy;
};

void begin();
void loop();

constexpr size_t kRecent = 20;  // weighings and blood pressure together

// Called by the BLE sink: filter (active + token), queue, remember.
void submit(const Measurement* list, size_t n);

Status status();
TokenStatus tokenStatus(uint8_t person);
size_t recent(RecentMeasurement* out, size_t cap);  // newest first

// Asynchronous requests from the web UI (executed in loop()).
bool requestTokenCheck(uint8_t person);
bool requestTestUpload(uint8_t person, uint16_t weight10g);
void tokenChanged(uint8_t person);
void retryNow();  // retry queued measurements without waiting for the backoff  // reset state, retry queued entries

}  // namespace sb32::uploader
