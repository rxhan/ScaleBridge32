#include "update/fwupdate.h"

#include <Arduino.h>
#include <HTTPClient.h>
#include <NetworkClient.h>
#include <NetworkClientSecure.h>
#include <Update.h>
#include <esp_random.h>
#include <mbedtls/sha256.h>
#include <string.h>
#include <time.h>

#include <atomic>

#include "ble/scale_client.h"
#include "config/config.h"
#include "net/net.h"
#include "storage/upload_queue.h"
#include "system/log.h"
#include "system/ota.h"
#include "system/power.h"
#include "system/sysinfo.h"
#include "system/version.h"
#include "update/autoplan.h"
#include "update/manifest.h"

#ifndef SB32_UPDATE_MANIFEST_URL
#define SB32_UPDATE_MANIFEST_URL "https://github.com/rxhan/ScaleBridge32/releases/latest/download/ota.json"
#endif

namespace sb32::update {
namespace {

const char* TAG = "update";
constexpr uint32_t kFirstCheckMs = 3 * 60 * 1000UL;        // after boot
constexpr uint32_t kCheckIntervalMs = 24 * 3600 * 1000UL;  // + up to 1 h jitter
constexpr uint32_t kRetryMs = 3600 * 1000UL;               // after a failed check
constexpr uint32_t kIoTimeoutMs = 30000;                   // no data for this long = abort
constexpr size_t kManifestMax = 4096;
constexpr size_t kChunk = 4096;
constexpr uint32_t kWakeCheckMs = 15 * 1000UL;             // overdue check after a wake-up from deep sleep
constexpr uint32_t kInstallMaxMs = 10 * 60 * 1000UL;       // a download that takes longer is aborted
constexpr uint32_t kNightMaxMs = 15 * 60 * 1000UL;         // an automatic update keeps a sleeper awake this long
constexpr uint32_t kNightRetryMs = 60 * 1000UL;
constexpr uint8_t kNightTries = 3;
#ifdef SB32_UPDATE_ALLOW_HTTP
constexpr bool kAllowHttp = true;  // development only: test against a local server
#else
constexpr bool kAllowHttp = false;
#endif

portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;
Status g_st{};
Manifest g_manifest{};
bool g_haveManifest = false;
bool g_newer = false;  // the known manifest is newer than the running firmware
std::atomic<bool> g_checkReq{false};
std::atomic<bool> g_installReq{false};
std::atomic<bool> g_busy{false};
uint32_t g_nextCheckMs = 0;
char g_env[16];
// survives deep sleep: with a sleep schedule the device boots several times a day
RTC_DATA_ATTR uint32_t s_lastCheck = 0;
RTC_DATA_ATTR char s_known[24] = "";     // newer release found by the last check
RTC_DATA_ATTR uint32_t s_nightDone = 0;  // nightId() of the night in which a sleeping device gave up
uint8_t g_nightTries = 0;
uint32_t g_nightSince = 0;    // automatic update keeps the device awake since (millis), 0 = not
uint32_t g_nightRetryAt = 0;  // no new attempt before (millis), 0 = at once
bool g_installAuto = false;   // g_installReq was set by the automatic update, not by the user
bool g_awaitConfirm = false;  // started as the installed update; cleared once the image is confirmed

void setState(State s) {
    portENTER_CRITICAL(&g_mux);
    g_st.state = s;
    if (s != State::Error) g_st.error[0] = 0;
    portEXIT_CRITICAL(&g_mux);
}

void setError(const char* fmt, ...) {
    char msg[sizeof g_st.error];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    portENTER_CRITICAL(&g_mux);
    g_st.state = State::Error;
    memcpy(g_st.error, msg, sizeof msg);
    portEXIT_CRITICAL(&g_mux);
    LOGW(TAG, "%s", msg);
}

// HTTP(S) GET with redirects (GitHub release downloads redirect to a CDN host).
struct Request {
    NetworkClientSecure tls;
    NetworkClient plain;
    HTTPClient http;

    int get(const char* url) {
        char ua[48];
        snprintf(ua, sizeof ua, "%s/%s", kProductName, kVersion);
        http.setUserAgent(ua);
        http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
        http.setTimeout(15000);
        http.setConnectTimeout(15000);
        bool ok;
        if (strncmp(url, "https://", 8) == 0) {
            tls.useBuiltinCACertBundle();  // real certificate verification, no setInsecure()
            tls.setTimeout(15);
            ok = http.begin(tls, url);
        } else if (kAllowHttp && strncmp(url, "http://", 7) == 0) {
            ok = http.begin(plain, url);
        } else {
            return HTTPC_ERROR_CONNECTION_REFUSED;
        }
        if (!ok) return HTTPC_ERROR_CONNECTION_REFUSED;
        return http.GET();
    }
    ~Request() { http.end(); }
};

// Reads up to `want` bytes; returns fewer only on timeout / closed connection.
size_t readSome(NetworkClient* s, uint8_t* buf, size_t want) {
    size_t n = 0;
    uint32_t last = millis();
    while (n < want && millis() - last < kIoTimeoutMs) {
        int avail = s->available();
        if (avail > 0) {
            int r = s->read(buf + n, want - n < static_cast<size_t>(avail) ? want - n : avail);
            if (r > 0) {
                n += r;
                last = millis();
                continue;
            }
        }
        if (!s->connected() && !s->available()) break;
        delay(2);
    }
    return n;
}

void scheduleNext(uint32_t baseMs) {
    g_nextCheckMs = millis() + baseMs + (baseMs >= kCheckIntervalMs ? esp_random() % 3600000UL : 0);
    if (!g_nextCheckMs) g_nextCheckMs = 1;
}

void doCheck() {
    setState(State::Checking);
    sysinfo::logHeap("before update check");
    const char* url = manifestUrl();
    LOGI(TAG, "checking %s", url);
    char* body = static_cast<char*>(malloc(kManifestMax + 1));
    if (!body) {
        setError("out of memory");
        scheduleNext(kRetryMs);
        return;
    }
    size_t len = 0;
    int code;
    {
        Request rq;
        code = rq.get(url);
        if (code == HTTP_CODE_OK) {
            int size = rq.http.getSize();
            if (size > static_cast<int>(kManifestMax)) {
                code = -1000;
            } else {
                len = readSome(rq.http.getStreamPtr(), reinterpret_cast<uint8_t*>(body),
                               size > 0 ? static_cast<size_t>(size) : kManifestMax);
            }
        }
    }
    body[len] = 0;
    sysinfo::logHeap("after update check");
    if (code == HTTP_CODE_NOT_FOUND) {
        free(body);
        g_haveManifest = false;
        g_newer = false;
        s_known[0] = 0;
        portENTER_CRITICAL(&g_mux);
        g_st.state = State::NoRelease;
        g_st.latest[0] = 0;
        g_st.lastCheck = s_lastCheck = net::now();
        portEXIT_CRITICAL(&g_mux);
        LOGI(TAG, "no release published yet");
        scheduleNext(kCheckIntervalMs);
        return;
    }
    if (code != HTTP_CODE_OK) {
        free(body);
        if (code == -1000)
            setError("manifest too large");
        else if (code < 0)
            setError("check failed: %s", HTTPClient::errorToString(code).c_str());
        else
            setError("check failed: HTTP %d", code);
        scheduleNext(kRetryMs);
        return;
    }
    Manifest m;
    char err[64];
    bool ok = parseManifest(body, len, g_env, m, err, sizeof err, kAllowHttp);
    free(body);
    if (!ok) {
        setError("%s", err);
        scheduleNext(kRetryMs);
        return;
    }
    Version cur, latest;
    parseVersion(kVersion, cur);
    parseVersion(m.version, latest);
    bool newer = compareVersions(latest, cur) > 0;
    g_manifest = m;
    g_haveManifest = true;
    g_newer = newer;
    snprintf(s_known, sizeof s_known, "%s", newer ? m.version : "");
    portENTER_CRITICAL(&g_mux);
    g_st.state = newer ? State::Available : State::UpToDate;
    g_st.error[0] = 0;
    memcpy(g_st.latest, m.version, sizeof g_st.latest);
    memcpy(g_st.notesUrl, m.notesUrl, sizeof g_st.notesUrl);
    memcpy(g_st.published, m.published, sizeof g_st.published);
    g_st.size = m.build.size;
    g_st.lastCheck = s_lastCheck = net::now();
    portEXIT_CRITICAL(&g_mux);
    LOGI(TAG, "latest release %s, running %s: %s", m.version, kVersion, newer ? "update available" : "up to date");
    scheduleNext(kCheckIntervalMs);
}

void doInstall() {
    if (!g_haveManifest) return setError("no release known, check first");
    if (ota::info().pendingVerify) return setError("running firmware not confirmed yet, try again in a minute");
    if (!ota::claim()) return setError("another update is running");
    const Build& b = g_manifest.build;
    portENTER_CRITICAL(&g_mux);
    g_st.state = State::Downloading;
    g_st.error[0] = 0;
    g_st.done = 0;
    g_st.size = b.size;
    portEXIT_CRITICAL(&g_mux);
    LOGI(TAG, "installing %s (%lu bytes)", g_manifest.version, (unsigned long)b.size);
    sysinfo::logHeap("before update download");

    uint8_t* buf = static_cast<uint8_t*>(malloc(kChunk));
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts(&sha, 0);
    bool ok = false;
    char err[80] = "";
    uint32_t started = millis();
    {
        Request rq;
        int code = buf ? rq.get(b.url) : -1;
        int len = code == HTTP_CODE_OK ? rq.http.getSize() : 0;
        if (!buf) {
            snprintf(err, sizeof err, "out of memory");
        } else if (code != HTTP_CODE_OK) {
            snprintf(err, sizeof err, "download failed: %s",
                     code < 0 ? HTTPClient::errorToString(code).c_str() : String(code).c_str());
        } else if (len > 0 && static_cast<uint32_t>(len) != b.size) {
            snprintf(err, sizeof err, "size mismatch (%d, expected %lu)", len, (unsigned long)b.size);
        } else {
            NetworkClient* s = rq.http.getStreamPtr();
            uint32_t done = 0;
            ok = true;
            while (ok && done < b.size) {
                if (millis() - started > kInstallMaxMs) {
                    snprintf(err, sizeof err, "download too slow, aborted after %lu bytes", (unsigned long)done);
                    ok = false;
                    break;
                }
                size_t want = b.size - done < kChunk ? b.size - done : kChunk;
                size_t n = readSome(s, buf, want);
                if (n != want) {
                    snprintf(err, sizeof err, "download interrupted after %lu bytes", (unsigned long)(done + n));
                    ok = false;
                    break;
                }
                if (done == 0) {
                    if (!ota::checkImageHeader(buf, n, err, sizeof err)) {
                        ok = false;
                        break;
                    }
                    if (!Update.begin(b.size, U_FLASH)) {
                        snprintf(err, sizeof err, "%s", Update.errorString());
                        ok = false;
                        break;
                    }
                }
                mbedtls_sha256_update(&sha, buf, n);
                if (Update.write(buf, n) != n) {
                    snprintf(err, sizeof err, "flash write: %s", Update.errorString());
                    ok = false;
                    break;
                }
                done += n;
                portENTER_CRITICAL(&g_mux);
                g_st.done = done;
                portEXIT_CRITICAL(&g_mux);
            }
        }
    }
    free(buf);
    uint8_t digest[32];
    mbedtls_sha256_finish(&sha, digest);
    mbedtls_sha256_free(&sha);
    if (ok && memcmp(digest, b.sha256, sizeof digest) != 0) {
        snprintf(err, sizeof err, "SHA-256 mismatch, image discarded");
        ok = false;
    }
    if (ok && !Update.end(true)) {
        snprintf(err, sizeof err, "activate: %s", Update.errorString());
        ok = false;
    }
    sysinfo::logHeap("after update download");
    if (!ok) {
        ota::release();  // aborts the unfinished image
        setError("%s", err);
        return;
    }
    char pending[24], failed[24];
    config::getUpdateState(pending, sizeof pending, failed, sizeof failed);
    config::setUpdateState(g_manifest.version, failed);
    setState(State::Installed);
    LOGI(TAG, "%s written and verified in %lu s, rebooting", g_manifest.version,
         (unsigned long)((millis() - started) / 1000));
    ota::scheduleReboot(2000);  // the claim stays: no other update until the reboot
}

bool checkEnabled() {
    return config::get().updateCheck || config::get().autoUpdate;  // automatic installs need the check
}

bool localNow(struct tm& tm) {
    if (!net::timeValid()) return false;
    time_t t = time(nullptr);
    localtime_r(&t, &tm);
    return true;
}

// A newer release is known and may be installed without asking.
bool autoWanted() {
    return config::get().autoUpdate && wantsAutoInstall(s_known, kVersion, g_st.failedVersion) &&
           !ota::info().pendingVerify;  // the running image must have confirmed itself
}

// Inside the window; a sleeping device that gave up tonight waits for the next night.
bool autoWindowOpen() {
    struct tm tm;
    if (!localNow(tm) || !inAutoWindow(tm)) return false;
    return power::slotAwake() || s_nightDone != nightId(tm);
}

bool scheduledCheckDue() {
    return checkEnabled() && static_cast<int32_t>(millis() - g_nextCheckMs) >= 0;
}

bool autoInstallDue() {
    return autoWanted() && g_st.state == State::Available && !queue::count() && autoWindowOpen();
}

// In the window the release found earlier has to be looked up again: its download URL and checksum
// do not survive deep sleep. A failed attempt is repeated only where the device would go to sleep
// again; a device that is awake anyway follows the normal check interval.
bool nightCheckDue() {
    if (!autoWanted() || !autoWindowOpen()) return false;
    if (g_nightRetryAt && static_cast<int32_t>(millis() - g_nightRetryAt) < 0) return false;
    return g_st.state == State::Idle || (g_st.state == State::Error && !power::slotAwake());
}

void endNight(const char* why) {
    struct tm tm;
    if (localNow(tm)) s_nightDone = nightId(tm);
    g_nightSince = 0;
    g_nightTries = 0;
    g_nightRetryAt = 0;
    if (g_installAuto) g_installReq = g_installAuto = false;
    LOGW(TAG, "automatic update postponed to the next night: %s", why);
}

// Sleep slot only: limits how long and how often an automatic update is tried per night.
void watchNight() {
    bool active = !power::slotAwake() && (g_installAuto || (autoWanted() && autoWindowOpen()));
    if (!active) {
        g_nightSince = 0;
        return;
    }
    if (!g_nightSince) {
        g_nightSince = sysinfo::stampNow();
        LOGI(TAG, "staying awake for the automatic update to %s", s_known);
    }
    if (g_nightTries >= kNightTries)
        endNight("too many failed attempts");
    else if (millis() - g_nightSince > kNightMaxMs)
        endNight("time limit reached");
}

void countNightFailure() {
    if (g_st.state != State::Error || !g_nightSince) return;
    ++g_nightTries;
    g_nightRetryAt = millis() + kNightRetryMs;
    if (!g_nightRetryAt) g_nightRetryAt = 1;
}

}  // namespace

void begin() {
    // build environment without the "-ota" suffix of the development envs
    snprintf(g_env, sizeof g_env, "%s", kEnv);
    if (char* p = strstr(g_env, "-ota")) *p = 0;

    char pending[24], failed[24];
    config::getUpdateState(pending, sizeof pending, failed, sizeof failed);
    if (pending[0]) {
        if (strcmp(pending, kVersion) == 0) {
            // keep the marker until the image is confirmed: a crash before that rolls back, and the
            // previous firmware then finds a marker that does not match its own version
            LOGI(TAG, "update to %s started, waiting for confirmation", pending);
            g_awaitConfirm = true;
        } else {
            LOGW(TAG, "update to %s did not start and was rolled back; it will not be installed automatically",
                 pending);
            snprintf(failed, sizeof failed, "%s", pending);
            config::setUpdateState("", failed);
        }
    }
    if (failed[0]) {
        Version f, cur;
        if (parseVersion(failed, f) && parseVersion(kVersion, cur) && compareVersions(f, cur) <= 0) {
            failed[0] = 0;  // a newer or the same version runs now: the block is obsolete
            config::setUpdateState(g_awaitConfirm ? kVersion : "", failed);
        }
    }
    memcpy(g_st.failedVersion, failed, sizeof g_st.failedVersion);
    uint32_t now = net::now();
    if (s_lastCheck && now >= s_lastCheck && now - s_lastCheck < kCheckIntervalMs / 1000) {
        // woke up from deep sleep: keep the daily rhythm instead of checking 3 min after every wake-up
        g_st.lastCheck = s_lastCheck;
        g_nextCheckMs = millis() + (kCheckIntervalMs / 1000 - (now - s_lastCheck)) * 1000;
    } else {
        // After a timer wake-up the device may sleep again soon: check early. After a contact wake-up
        // the scale comes first (the check pauses BLE).
        power::Wake w = power::wake();
        scheduleNext(w == power::Wake::Timer ? kWakeCheckMs : kFirstCheckMs);
    }
}

void loop() {
    if (g_awaitConfirm && !ota::info().pendingVerify) {
        g_awaitConfirm = false;
        char pending[24], failed[24];
        config::getUpdateState(pending, sizeof pending, failed, sizeof failed);
        if (strcmp(failed, kVersion) == 0) failed[0] = 0;  // this version works after all
        config::setUpdateState("", failed);
        portENTER_CRITICAL(&g_mux);
        memcpy(g_st.failedVersion, failed, sizeof g_st.failedVersion);
        portEXIT_CRITICAL(&g_mux);
        LOGI(TAG, "update to %s confirmed", kVersion);
    }
    watchNight();
    bool wantCheck = g_checkReq || scheduledCheckDue() || nightCheckDue();
    if (!g_installReq && autoInstallDue()) {
        LOGI(TAG, "automatic update to %s", g_manifest.version);
        g_installAuto = true;
        g_installReq = true;
    }
    bool want = wantCheck || g_installReq;
    net::require(net::UserUpdate, want);  // Wi-Fi-off mode: switch Wi-Fi on for the check
    static uint32_t waitNetSince = 0;
    if (!want || !net::staConnected() || !net::timeValid() || ble::sessionActive() || ota::busy()) {
        if (!g_busy) ble::pause(ble::PauseUpdate, false);
        if (want && !net::staConnected()) {
            if (!waitNetSince) waitNetSince = sysinfo::stampNow();
            // no network within 2 min: postpone a scheduled check (requests from the UI stay)
            if (millis() - waitNetSince > 120000 && !g_checkReq && !g_installReq) {
                scheduleNext(kRetryMs);
                net::require(net::UserUpdate, false);
                waitNetSince = 0;
            }
        } else {
            waitNetSince = 0;
        }
        return;
    }
    waitNetSince = 0;
    // TLS needs the heap of the BLE stack: wait until it is shut down
    ble::pause(ble::PauseUpdate, true);
    if (!ble::radioOff()) return;

    g_busy = true;
    if (g_installReq) {
        g_installReq = false;
        g_installAuto = false;
        doInstall();
    } else {
        g_checkReq = false;
        doCheck();
    }
    countNightFailure();
    g_busy = false;
    ble::pause(ble::PauseUpdate, false);
}

Status status() {
    portENTER_CRITICAL(&g_mux);
    Status s = g_st;
    portEXIT_CRITICAL(&g_mux);
    if (checkEnabled()) {
        int32_t d = static_cast<int32_t>(g_nextCheckMs - millis());
        s.nextCheckIn = d > 0 ? static_cast<uint32_t>(d) / 1000 : 0;
    }
    return s;
}

const char* stateName(State s) {
    switch (s) {
        case State::Idle:
            return "idle";
        case State::Checking:
            return "checking";
        case State::UpToDate:
            return "upToDate";
        case State::Available:
            return "available";
        case State::NoRelease:
            return "noRelease";
        case State::Downloading:
            return "downloading";
        case State::Installed:
            return "installed";
        case State::Error:
            return "error";
    }
    return "?";
}

const char* manifestUrl() {
    return SB32_UPDATE_MANIFEST_URL;
}

bool requestCheck() {
    if (g_busy || g_installReq) return false;
    g_checkReq = true;
    return true;
}

bool requestInstall() {
    // also after a failed attempt: the known release can be retried without a new check
    if (!installable()) return false;
    g_installAuto = false;
    g_installReq = true;
    return true;
}

bool installable() {
    return !g_busy && g_haveManifest && g_newer && (g_st.state == State::Available || g_st.state == State::Error);
}

bool busy() {
    return g_busy || g_checkReq || g_installReq;
}

bool holdAwake() {
    return busy() || g_nightSince || scheduledCheckDue();
}

uint32_t autoWakeInS() {
    struct tm tm;
    if (!autoWanted() || !localNow(tm)) return 0;
    return secondsToAutoWindow(tm);
}

}  // namespace sb32::update
