#include "runalyze/uploader.h"

#include <Arduino.h>
#include <string.h>

#include <atomic>

#include "ble/scale_client.h"
#include "config/config.h"
#include "net/net.h"
#include "storage/upload_queue.h"
#include "system/log.h"

namespace sb32::uploader {
namespace {

const char* TAG = "upload";
constexpr uint32_t kBackoffBaseMs = 30000;
constexpr uint32_t kBackoffMaxMs = 3600000;
constexpr size_t kTokenCap = 160;

TokenStatus g_tok[bs44x::kMaxPersons + 1];
RecentMeasurement g_recent[kRecent];
size_t g_recentCount = 0;
size_t g_recentNext = 0;
Status g_st;
uint32_t g_nextAttemptMs = 0;
uint8_t g_failStreak = 0;

std::atomic<uint16_t> g_checkMask{0};  // bit p = token check requested (set by web task)
std::atomic<bool> g_testReq{false};
uint8_t g_testPerson = 0;
uint16_t g_testWeight = 0;

bool personActive(uint8_t p) {
    return p >= 1 && p <= bs44x::kMaxPersons && config::get().persons[p - 1].enabled && config::hasToken(p);
}

void setRecentStatus(const Measurement& m, uint8_t status) {
    for (size_t i = 0; i < g_recentCount; ++i) {
        if (g_recent[i].m.person == m.person && g_recent[i].m.kind == m.kind && g_recent[i].m.timestamp == m.timestamp)
            g_recent[i].status = status;
    }
}

void addRecent(const Measurement& m, uint8_t status) {
    g_recent[g_recentNext] = {m, status};
    g_recentNext = (g_recentNext + 1) % kRecent;
    if (g_recentCount < kRecent) ++g_recentCount;
}

void setToken(uint8_t p, const runalyze::Response& r, bool upload) {
    TokenStatus& t = g_tok[p];
    t.http = r.http;
    t.checkedAt = net::now();
    strncpy(t.message, r.message, sizeof t.message - 1);
    t.message[sizeof t.message - 1] = 0;
    if (r.result == runalyze::Result::Ok)
        t.state = TokenState::Valid;
    else if (r.result == runalyze::Result::AuthError)
        t.state = TokenState::Invalid;
    else if (r.result == runalyze::Result::Forbidden)
        t.state = upload ? TokenState::NoWrite : TokenState::NoRead;
    else
        t.state = TokenState::Error;
}

void noteResult(const runalyze::Response& r) {
    g_st.lastHttp = r.http;
    if (r.result == runalyze::Result::Ok) {
        g_st.lastError[0] = 0;
    } else {
        snprintf(g_st.lastError, sizeof g_st.lastError, "%s: %.80s", runalyze::resultName(r.result), r.message);
    }
}

void backoff() {
    if (g_failStreak < 8) ++g_failStreak;
    uint32_t ms = kBackoffBaseMs << (g_failStreak - 1);
    if (ms > kBackoffMaxMs) ms = kBackoffMaxMs;
    g_nextAttemptMs = millis() + ms;
    LOGW(TAG, "upload failed, next attempt in %lu s", (unsigned long)(ms / 1000));
}

// Returns true if a unit of work was done.
bool doTokenCheck() {
    for (uint8_t p = 1; p <= bs44x::kMaxPersons; ++p) {
        const uint16_t bit = static_cast<uint16_t>(1u << p);
        if (!(g_checkMask.fetch_and(static_cast<uint16_t>(~bit)) & bit)) continue;
        char token[kTokenCap];
        if (!config::getToken(p, token, sizeof token)) {
            runalyze::Response r{runalyze::Result::AuthError, 0, "kein Token gespeichert"};
            setToken(p, r, false);
            return true;
        }
        runalyze::Response r = runalyze::checkToken(token);
        memset(token, 0, sizeof token);
        setToken(p, r, false);
        g_tok[p].bpForbidden = false;  // the permissions may have been changed: try again
        g_nextAttemptMs = millis();
        return true;
    }
    return false;
}

bool doTestUpload() {
    if (!g_testReq.exchange(false)) return false;
    char token[kTokenCap];
    if (!config::getToken(g_testPerson, token, sizeof token)) return true;
    Measurement m{};
    m.timestamp = net::now();
    m.person = g_testPerson;
    m.weight10g = g_testWeight;
    LOGI(TAG, "test upload for person %u requested", g_testPerson);
    runalyze::Response r = runalyze::postMeasurement(token, m);
    memset(token, 0, sizeof token);
    noteResult(r);
    if (r.result == runalyze::Result::Ok || r.result == runalyze::Result::AuthError ||
        r.result == runalyze::Result::Forbidden)
        setToken(g_testPerson, r, true);
    if (r.result == runalyze::Result::Ok) {
        g_st.lastSuccess = net::now();
        addRecent(m, 1);
    }
    return true;
}

bool doQueue() {
    if (static_cast<int32_t>(millis() - g_nextAttemptMs) < 0) return false;
    queue::Entry e;
    for (size_t i = 0; i < queue::count(); ++i) {
        if (!queue::at(i, e)) return false;
        uint8_t p = e.m.person;
        if (!personActive(p)) {
            LOGW(TAG, "dropping queued measurement of person %u (inactive or no token)", p);
            setRecentStatus(e.m, 3);
            queue::remove(i);
            return true;
        }
        if (g_tok[p].state == TokenState::Invalid || g_tok[p].state == TokenState::NoWrite) continue;  // new token
        if (e.m.isBp() && g_tok[p].bpForbidden) continue;

        char token[kTokenCap];
        config::getToken(p, token, sizeof token);
        runalyze::Response r = runalyze::postMeasurement(token, e.m);
        memset(token, 0, sizeof token);
        noteResult(r);
        switch (r.result) {
            case runalyze::Result::Ok:
                queue::remove(i);
                ++g_st.uploaded;
                g_st.lastSuccess = net::now();
                setRecentStatus(e.m, 1);
                setToken(p, r, true);
                g_failStreak = 0;
                g_nextAttemptMs = millis() + 1000;  // be gentle with the API
                break;
            case runalyze::Result::AuthError:
                setToken(p, r, true);
                LOGE(TAG, "token of person %u rejected (invalid or expired) – please renew it", p);
                break;
            case runalyze::Result::Forbidden:
                if (e.m.isBp()) {  // separate permission: do not block the weighings of this person
                    g_tok[p].bpForbidden = true;
                    LOGE(TAG, "token of person %u lacks the write permission for blood pressure", p);
                    break;
                }
                setToken(p, r, true);
                LOGE(TAG, "token of person %u lacks the permission \"Health Weight: Write\"", p);
                break;
            case runalyze::Result::ClientError:
                LOGE(TAG, "measurement rejected by Runalyze (HTTP %d), dropped", r.http);
                queue::remove(i);
                ++g_st.failed;
                setRecentStatus(e.m, 2);
                break;
            default:
                if (e.attempts < 255) ++e.attempts;
                queue::update(i, e);
                ++g_st.failed;
                backoff();
                break;
        }
        return true;
    }
    return false;
}

bool workPending() {
    if (g_checkMask || g_testReq) return true;
    if (!queue::count()) return false;
    return static_cast<int32_t>(millis() - g_nextAttemptMs) >= 0;
}

}  // namespace

void begin() {
    memset(g_tok, 0, sizeof g_tok);
    memset(&g_st, 0, sizeof g_st);
    queue::begin();
}

void loop() {
    net::require(net::UserUpload, workPending());  // Wi-Fi-off mode: switch Wi-Fi on for the upload
    if (!net::staConnected() || !net::timeValid() || ble::sessionActive() || !workPending()) {
        g_st.busy = false;
        if (!ble::sessionActive()) ble::pause(ble::PauseUpload, false);
        return;
    }
    // separate BLE scanning and TLS in time (RAM, radio air time)
    ble::pause(ble::PauseUpload, true);
    if (!ble::radioOff()) return;  // wait until the BLE stack is shut down

    g_st.busy = true;
    if (doTokenCheck() || doTestUpload() || doQueue()) return;
    // Everything left waits for a new token or permission. Without this pause the BLE stack would stay
    // shut down for good; a new token, a new measurement or "retry" ends it early.
    if (static_cast<int32_t>(millis() - g_nextAttemptMs) >= 0) g_nextAttemptMs = millis() + kBackoffMaxMs;
}

void submit(const Measurement* list, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        const Measurement& m = list[i];
        if (!personActive(m.person)) {
            LOGI(TAG, "measurement of person %u ignored (inactive or no token)", m.person);
            addRecent(m, 3);
            continue;
        }
        if (queue::push(m)) {
            if (m.timestamp > config::lastQueued(m.person, m.kind))
                config::setLastQueued(m.person, m.timestamp, m.kind);
            addRecent(m, 0);
        } else {
            LOGE(TAG, "could not queue measurement");
        }
    }
    g_nextAttemptMs = millis();  // try right away
    g_failStreak = 0;
}

Status status() {
    Status s = g_st;
    int32_t d = static_cast<int32_t>(g_nextAttemptMs - millis());
    s.nextAttemptInS = (queue::count() && d > 0) ? static_cast<uint32_t>(d) / 1000 : 0;
    return s;
}

TokenStatus tokenStatus(uint8_t p) {
    if (p < 1 || p > bs44x::kMaxPersons) return TokenStatus{};
    return g_tok[p];
}

size_t recent(RecentMeasurement* out, size_t cap) {
    size_t n = 0;
    for (size_t k = 0; k < g_recentCount && n < cap; ++k) {
        size_t idx = (g_recentNext + kRecent - 1 - k) % kRecent;
        out[n++] = g_recent[idx];
    }
    return n;
}

bool requestTokenCheck(uint8_t p) {
    if (p < 1 || p > bs44x::kMaxPersons) return false;
    g_checkMask.fetch_or(static_cast<uint16_t>(1u << p));
    return true;
}

bool requestTestUpload(uint8_t p, uint16_t weight10g) {
    if (p < 1 || p > bs44x::kMaxPersons || weight10g < 1000 || weight10g > 25000) return false;
    g_testPerson = p;
    g_testWeight = weight10g;
    g_testReq = true;
    return true;
}

void retryNow() {
    g_nextAttemptMs = millis();
    g_failStreak = 0;
}

void tokenChanged(uint8_t p) {
    if (p < 1 || p > bs44x::kMaxPersons) return;
    g_tok[p] = TokenStatus{};
    g_nextAttemptMs = millis();
    g_failStreak = 0;
}

}  // namespace sb32::uploader
