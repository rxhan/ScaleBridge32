#include "ble/scale_client.h"

#include <Arduino.h>
#include <NimBLEDevice.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <string.h>

#include "config/config.h"
#include "net/net.h"
#include "runalyze/payload.h"
#include "scale/bloodpressure.h"
#include "scale/bs44x.h"
#include "scale/session.h"
#include "system/log.h"
#include "system/sysinfo.h"

namespace sb32::ble {
namespace {

const char* TAG = "ble";

// timing (ms)
constexpr uint32_t kConnectTimeout = 10000;
constexpr uint32_t kIdleEnd = 5000;       // no new record for this long -> done
constexpr uint32_t kNoDataEnd = 20000;    // nothing at all after sync -> give up
constexpr uint32_t kSessionMax = 90000;   // hard limit for one session
constexpr uint32_t kWaitTimeMax = 20000;  // no clock yet: wait this long for NTP before giving up
constexpr uint32_t kCooldownOk = 60000;   // scale keeps advertising for a while
constexpr uint32_t kCooldownFail = 3000;
constexpr uint32_t kBpSessionMax = 480000;  // the monitor replays up to 2 x 199 records, about one per second
constexpr uint32_t kBpNoDataEnd = 15000;
constexpr uint16_t kScanIntervalMs = 160;
constexpr uint16_t kScanWindowMs = 80;  // 50 % duty, leaves air time for Wi-Fi

struct Frame {
    uint16_t uuid;
    uint8_t len;
    uint8_t data[20];
};

QueueHandle_t g_frames = nullptr;
NimBLERemoteCharacteristic* g_cmd = nullptr;  // valid while connected
bool g_syncPending = false;
uint32_t g_syncAt = 0;  // millis of the time sync (or connect)
MeasurementSink g_sink = nullptr;
State g_state = State::Off;
volatile uint8_t g_pauseMask = 0;
uint32_t g_stateSince = 0;
uint32_t g_cooldownMs = 0;
uint8_t g_failures = 0;

// target, written by the scan callback, consumed by loop()
volatile bool g_found = false;
char g_foundAddr[18];
uint8_t g_foundType = 0;
char g_foundName[24];

uint8_t g_mac[6];
bool g_haveMac = false;
uint8_t g_bpMac[6];
bool g_haveBp = false;
volatile bool g_foundBp = false;  // g_found is the blood pressure monitor

// The devices keep advertising for a while after a session: ignore each one until its time
// (millis, 0 = none), without keeping the other one waiting. Expired in loop().
volatile uint32_t g_scaleHoldUntil = 0;
volatile uint32_t g_bpHoldUntil = 0;
bp::Session g_bp;
bool g_bpSession = false;  // the current session is with the monitor
int g_bpBattery = -1;

// discovery
volatile bool g_discovery = false;
uint32_t g_discoveryUntil = 0;
DiscoveredDevice g_disc[kMaxDiscovered];
size_t g_discCount = 0;
portMUX_TYPE g_discMux = portMUX_INITIALIZER_UNLOCKED;

NimBLEClient* g_client = nullptr;
bool g_stackUp = false;  // NimBLE initialised
volatile bool g_discRestart = false;
volatile bool g_disconnected = false;
ScaleSession g_session;
Measurement g_out[ScaleSession::kCapacity];
uint32_t g_sessionStart = 0;
uint32_t g_lastFrame = 0;
size_t g_frameCount = 0;

const NimBLEUUID kService(bs44x::kServiceUuid);
const NimBLEUUID kBpService(bp::kServiceUuid);

bool parseMac(const char* s, uint8_t out[6]) {
    unsigned v[6];
    if (!s || sscanf(s, "%x:%x:%x:%x:%x:%x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) return false;
    for (int i = 0; i < 6; ++i) out[i] = static_cast<uint8_t>(v[i]);
    return true;
}

// NimBLE stores addresses little-endian: val[0] is the last byte of "aa:bb:..:ff".
bool addrEquals(const NimBLEAddress& a, const uint8_t mac[6]) {
    const uint8_t* v = a.getVal();
    for (int i = 0; i < 6; ++i)
        if (v[5 - i] != mac[i]) return false;
    return true;
}

bool looksLikeBs44x(const NimBLEAdvertisedDevice* d) {
    if (d->isAdvertisingService(kService)) return true;
    return d->haveName() && bs44x::nameLooksLikeBs44x(d->getName().c_str());
}

bool looksLikeBp(const NimBLEAdvertisedDevice* d) {
    if (d->isAdvertisingService(kBpService)) return true;
    return d->haveName() && bp::nameLooksLikeBp(d->getName().c_str());
}

uint32_t holdUntil(uint32_t ms) {
    uint32_t t = millis() + ms;
    return t ? t : 1;
}

void expireHold(volatile uint32_t& t) {
    if (t && static_cast<int32_t>(millis() - t) >= 0) t = 0;
}

int32_t utcOffset(uint32_t unixTime) {
    time_t t = static_cast<time_t>(unixTime);
    struct tm lt;
    localtime_r(&t, &lt);
    return runalyze::utcOffsetFrom(unixTime, lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday, lt.tm_hour, lt.tm_min,
                                   lt.tm_sec);
}

void setState(State s) {
    if (s == g_state) return;
    g_state = s;
    g_stateSince = millis();
    LOGD(TAG, "state -> %s", stateName());
}

void startScan();

class ScanCallbacks : public NimBLEScanCallbacks {
    void onResult(const NimBLEAdvertisedDevice* d) override {
        if (g_discovery) {
            std::string addr = d->getAddress().toString();
            portENTER_CRITICAL(&g_discMux);
            size_t i = 0;
            for (; i < g_discCount; ++i)
                if (strcmp(g_disc[i].addr, addr.c_str()) == 0) break;
            if (i == g_discCount && g_discCount < kMaxDiscovered) {
                memset(&g_disc[i], 0, sizeof g_disc[i]);
                strncpy(g_disc[i].addr, addr.c_str(), sizeof g_disc[i].addr - 1);
                ++g_discCount;
            }
            if (i < g_discCount) {
                DiscoveredDevice& e = g_disc[i];
                e.rssi = d->getRSSI();
                if (d->haveName() && !e.name[0]) strncpy(e.name, d->getName().c_str(), sizeof e.name - 1);
                if (looksLikeBs44x(d)) e.bs44x = true;
                if (looksLikeBp(d)) e.bp = true;
                e.addrType = d->getAddress().getType();
                e.advType = d->getAdvType();
                if (e.packets < 0xFFFF) ++e.packets;
                e.lastSeen = millis();
                // payload = advertising data followed by the scan response (if any); keep the latest
                // non-empty part of each, so a passive report does not wipe a known scan response
                const std::vector<uint8_t>& pl = d->getPayload();
                size_t advLen = d->getAdvLength() < pl.size() ? d->getAdvLength() : pl.size();
                if (advLen) {
                    e.advLen = static_cast<uint8_t>(advLen < kMaxAdvData ? advLen : kMaxAdvData);
                    memcpy(e.adv, pl.data(), e.advLen);
                }
                if (pl.size() > advLen) {
                    size_t srLen = pl.size() - advLen;
                    e.srLen = static_cast<uint8_t>(srLen < kMaxAdvData ? srLen : kMaxAdvData);
                    memcpy(e.sr, pl.data() + advLen, e.srLen);
                }
            }
            portEXIT_CRITICAL(&g_discMux);
        }
        if (g_found || g_state != State::Scanning) return;

        bool match = false;
        const bool isBp = g_haveBp && addrEquals(d->getAddress(), g_bpMac);
        if (isBp) {
            match = !g_bpHoldUntil;
        } else if (g_scaleHoldUntil) {
            match = false;
        } else if (g_haveMac) {
            match = addrEquals(d->getAddress(), g_mac);
        } else if (!g_discovery && looksLikeBs44x(d)) {
            match = true;  // auto-adopt the first BS44x seen
        }
        if (!match) return;
        std::string addr = d->getAddress().toString();
        strncpy(g_foundAddr, addr.c_str(), sizeof g_foundAddr - 1);
        g_foundAddr[sizeof g_foundAddr - 1] = 0;
        g_foundType = d->getAddress().getType();
        g_foundName[0] = 0;
        if (d->haveName()) {
            strncpy(g_foundName, d->getName().c_str(), sizeof g_foundName - 1);
            g_foundName[sizeof g_foundName - 1] = 0;
        }
        g_foundBp = isBp;
        g_found = true;
    }

    void onScanEnd(const NimBLEScanResults&, int reason) override { LOGD(TAG, "scan ended (%d)", reason); }
} g_scanCallbacks;

class ClientCallbacks : public NimBLEClientCallbacks {
    void onConnect(NimBLEClient*) override { g_disconnected = false; }
    void onDisconnect(NimBLEClient*, int reason) override {
        g_disconnected = true;
        LOGD(TAG, "disconnected (reason 0x%x)", reason);
    }
} g_clientCallbacks;

void onIndication(NimBLERemoteCharacteristic* chr, uint8_t* data, size_t len, bool) {
    Frame f;
    f.uuid = 0;
    const NimBLEUUID& u = chr->getUUID();
    if (u == NimBLEUUID(bs44x::kCharWeight))
        f.uuid = bs44x::kCharWeight;
    else if (u == NimBLEUUID(bs44x::kCharBody))
        f.uuid = bs44x::kCharBody;
    else if (u == NimBLEUUID(bs44x::kCharPerson))
        f.uuid = bs44x::kCharPerson;
    else if (u == NimBLEUUID(bp::kCharMeasurement))
        f.uuid = bp::kCharMeasurement;
    f.len = static_cast<uint8_t>(len > sizeof f.data ? sizeof f.data : len);
    memcpy(f.data, data, f.len);
    if (xQueueSend(g_frames, &f, 0) != pdTRUE) LOGW(TAG, "indication queue full, frame dropped");
}

void startScan() {
    NimBLEScan* scan = NimBLEDevice::getScan();
    // active scan only when we still need names / service UUIDs (scan responses)
    scan->setActiveScan(g_discovery || !g_haveMac);
    if (!scan->isScanning()) {
        if (!scan->start(0, false, true)) {
            LOGE(TAG, "scan start failed");
            return;
        }
    }
    setState(State::Scanning);
}

void stopScan() {
    if (!g_stackUp) return;
    NimBLEScan* scan = NimBLEDevice::getScan();
    if (scan->isScanning()) scan->stop();
}

void hexdump(const char* what, const uint8_t* d, size_t n) {
    if (!log::enabled(log::Level::Debug)) return;
    char buf[3 * 20 + 1];
    size_t k = 0;
    for (size_t i = 0; i < n && i < 20; ++i) k += snprintf(buf + k, sizeof buf - k, "%02x ", d[i]);
    buf[k] = 0;
    LOGD(TAG, "%s: %s", what, buf);
}

bool sendTimeSync();

void endBpSession(const char* why) {
    if (g_client && g_client->isConnected()) g_client->disconnect();
    Frame f;
    while (xQueueReceive(g_frames, &f, 0) == pdTRUE) {
        if (f.uuid == bp::kCharMeasurement) g_bp.onRecord(f.data, f.len);
    }
    LOGI(TAG, "blood pressure session ended (%s): %u frames, %u records, %u duplicates, %lu ms", why,
         (unsigned)g_frameCount, (unsigned)g_bp.count(), (unsigned)g_bp.duplicates(),
         (unsigned long)(millis() - g_sessionStart));

    const uint32_t now = net::now();
    if (now) config::setLastBpContact(now);
    if (g_bp.count()) {
        uint32_t last[bs44x::kMaxPersons + 1] = {0};
        const uint32_t backfillFrom = now - static_cast<uint32_t>(config::get().backfillDays) * 86400u;
        for (uint8_t p = 1; p <= bs44x::kMaxPersons; ++p) {
            last[p] = config::lastQueued(p, Kind::BloodPressure);
            if (!last[p]) last[p] = backfillFrom;  // first contact: limited history
        }
        size_t n = g_bp.merge(config::get().bpPerson, last, utcOffset, g_out, ScaleSession::kCapacity);
        if (g_bp.undated()) LOGW(TAG, "%u reading(s) without a plausible time dropped", (unsigned)g_bp.undated());
        LOGI(TAG, "%u new blood pressure reading(s)", (unsigned)n);
        if (n && g_sink) g_sink(g_out, n);
    }
    g_failures = 0;
    g_bpHoldUntil = holdUntil(kCooldownOk);
    g_cooldownMs = kCooldownFail;
    setState(State::Cooldown);
    sysinfo::logHeap("after BLE session");
}

void endSession(const char* why) {
    if (g_bpSession) return endBpSession(why);
    g_cmd = nullptr;
    g_syncPending = false;
    if (g_client && g_client->isConnected()) g_client->disconnect();

    // drain anything still queued
    Frame f;
    while (xQueueReceive(g_frames, &f, 0) == pdTRUE) {
        if (f.uuid == bs44x::kCharWeight)
            g_session.onWeight(f.data, f.len);
        else if (f.uuid == bs44x::kCharBody)
            g_session.onBody(f.data, f.len);
        else if (f.uuid == bs44x::kCharPerson)
            g_session.onPerson(f.data, f.len);
    }

    LOGI(TAG, "session ended (%s): %u frames, %u weight, %u body, %u duplicates, %lu ms", why, (unsigned)g_frameCount,
         (unsigned)g_session.weightCount(), (unsigned)g_session.bodyCount(), (unsigned)g_session.duplicateCount(),
         (unsigned long)(millis() - g_sessionStart));

    if (g_session.epoch() != bs44x::Epoch::Auto) {
        if (g_session.epochCorrected()) LOGW(TAG, "scale epoch differs from configuration, using detected value");
        config::setDetectedEpoch(g_session.epoch());
    }

    uint32_t now = net::now();
    if (now) config::setLastScaleContact(now);

    if (g_session.weightCount() > 0) {
        uint32_t last[bs44x::kMaxPersons + 1] = {0};
        uint32_t backfillFrom = now ? now - static_cast<uint32_t>(config::get().backfillDays) * 86400u : 0;
        for (uint8_t p = 1; p <= bs44x::kMaxPersons; ++p) {
            last[p] = config::lastQueued(p);
            if (last[p] == 0 && backfillFrom) last[p] = backfillFrom - 1;  // first contact: limited history
        }
        size_t n = g_session.merge(last, 0, g_out, ScaleSession::kCapacity);
        LOGI(TAG, "%u new measurement(s)", (unsigned)n);
        if (n && g_sink) g_sink(g_out, n);
    }

    g_failures = 0;
    g_cooldownMs = g_frameCount ? kCooldownOk : kCooldownFail;
    if (g_haveBp) {  // only the scale has to wait: people often take their blood pressure right after weighing
        g_scaleHoldUntil = holdUntil(g_cooldownMs);
        g_cooldownMs = kCooldownFail;
    }
    setState(State::Cooldown);
    sysinfo::logHeap("after BLE session");
}

void failConnect(const char* why) {
    g_cmd = nullptr;
    g_syncPending = false;
    LOGW(TAG, "connect to %s failed: %s", g_foundAddr, why);
    if (g_client && g_client->isConnected()) g_client->disconnect();
    ++g_failures;
    g_cooldownMs = g_failures >= 3 ? 30000 : kCooldownFail;
    if (g_failures >= 3) g_failures = 0;
    setState(State::Cooldown);
}

bool subscribe(NimBLERemoteService* svc, uint16_t uuid, bool required) {
    NimBLERemoteCharacteristic* c = svc->getCharacteristic(NimBLEUUID(uuid));
    if (!c) {
        if (required) LOGW(TAG, "characteristic 0x%04x missing", uuid);
        return !required;
    }
    if (!c->canIndicate() && !c->canNotify()) {
        LOGW(TAG, "characteristic 0x%04x cannot indicate", uuid);
        return !required;
    }
    bool ok = c->subscribe(!c->canIndicate(), onIndication, true);
    if (!ok) LOGW(TAG, "subscribe 0x%04x failed", uuid);
    return ok || !required;
}

// Reads the clock of the monitor (needed to date its records) and sets it if it is wrong.
// Returns false if the clock exists but could not be read.
bool syncBpClock() {
    const uint32_t now = net::now();
    uint32_t deviceWall = 0;
    NimBLERemoteService* svc = g_client->getService(NimBLEUUID(bp::kTimeServiceUuid));
    NimBLERemoteCharacteristic* chr = svc ? svc->getCharacteristic(NimBLEUUID(bp::kCharCurrentTime)) : nullptr;
    if (chr && chr->canRead()) {
        NimBLEAttValue v = chr->readValue();
        if (!v.length()) return false;
        deviceWall = bp::parseDateTime(v.data(), v.length());
    }
    g_bp.setClock(deviceWall, now);
    if (!chr) {
        LOGW(TAG, "monitor has no clock characteristic");
        return true;
    }
    const uint32_t wall = now + static_cast<uint32_t>(utcOffset(now));
    const int32_t drift = static_cast<int32_t>(deviceWall - wall);
    if (deviceWall && static_cast<uint32_t>(abs(drift)) <= bp::kClockTolerance) return true;
    uint8_t buf[10];
    bp::buildCurrentTime(wall, buf);
    bool ok = chr->writeValue(buf, sizeof buf, true);
    if (deviceWall)
        LOGI(TAG, "clock of the monitor was off by %ld s, %s", (long)drift, ok ? "set" : "setting it failed");
    else
        LOGI(TAG, "clock of the monitor was not set, %s", ok ? "set now" : "setting it failed");
    return true;
}

void connectBp() {
    LOGI(TAG, "blood pressure monitor %s seen (name '%s'), connecting", g_foundAddr, g_foundName);
    g_bp.reset();
    NimBLEAddress addr(std::string(g_foundAddr), g_foundType);
    if (!g_client->connect(addr, true, false, true)) return failConnect("no connection");
    NimBLERemoteService* svc = g_client->getService(kBpService);
    if (!svc) return failConnect("service 0x1810 not found");
    // Clock first: the records start with the subscription and are sent only once. If anything fails
    // before that, they stay in the monitor for the next attempt.
    if (!syncBpClock()) return failConnect("clock not readable");
    g_sessionStart = g_lastFrame = g_syncAt = millis();
    if (!subscribe(svc, bp::kCharMeasurement, true)) return failConnect("subscribe failed");
    setState(State::Receiving);
    NimBLERemoteService* bat = g_client->getService(NimBLEUUID(bp::kBatteryServiceUuid));
    NimBLERemoteCharacteristic* lvl = bat ? bat->getCharacteristic(NimBLEUUID(bp::kCharBattery)) : nullptr;
    if (lvl && lvl->canRead()) {
        NimBLEAttValue v = lvl->readValue();
        if (v.length() && v.data()[0] <= 100) g_bpBattery = v.data()[0];
    }
}

void runConnect() {
    g_bpSession = g_foundBp;
    if (g_bpSession && !net::now()) {
        // The monitor sends each record only once and its clock is often wrong: without our own
        // clock the times would be lost. It keeps unsent records, so simply wait for NTP.
        LOGI(TAG, "blood pressure monitor seen, but no valid time (NTP) yet: waiting");
        g_bpHoldUntil = holdUntil(kCooldownFail);
        return;
    }
    setState(State::Connecting);
    stopScan();

    if (!g_bpSession && !g_haveMac) {
        // auto-adopt the first BS44x scale we see
        strncpy(config::get().scaleMac, g_foundAddr, sizeof config::get().scaleMac - 1);
        config::save();
        g_haveMac = parseMac(g_foundAddr, g_mac);
        LOGI(TAG, "scale %s (%s) adopted automatically", g_foundAddr, g_foundName[0] ? g_foundName : "no name");
    }
    if (!g_bpSession) LOGI(TAG, "scale %s seen (name '%s'), connecting", g_foundAddr, g_foundName);
    sysinfo::logHeap("before BLE connect");

    if (!g_client) {
        g_client = NimBLEDevice::createClient();
        g_client->setClientCallbacks(&g_clientCallbacks, false);
        g_client->setConnectTimeout(kConnectTimeout);
    }
    xQueueReset(g_frames);
    g_disconnected = false;
    g_frameCount = 0;
    if (g_bpSession) return connectBp();
    g_session.reset(config::effectiveEpoch(g_foundName), net::now());

    NimBLEAddress addr(std::string(g_foundAddr), g_foundType);
    if (!g_client->connect(addr, true, false, true)) return failConnect("no connection");

    NimBLERemoteService* svc = g_client->getService(kService);
    if (!svc) return failConnect("service 0x78B2 not found");
    if (!subscribe(svc, bs44x::kCharWeight, true) || !subscribe(svc, bs44x::kCharBody, true))
        return failConnect("subscribe failed");
    subscribe(svc, bs44x::kCharPerson, false);

    g_sessionStart = g_lastFrame = g_syncAt = millis();
    setState(State::Receiving);

    g_cmd = svc->getCharacteristic(NimBLEUUID(bs44x::kCharCommand));
    if (!g_cmd) return failConnect("command characteristic missing");
    // The scale sends its stored measurements only after the time sync. Right after power-on the
    // scale may be found before NTP: keep the connection and send the sync once the clock is set.
    g_syncPending = true;
    if (!sendTimeSync()) LOGI(TAG, "no valid time (NTP) yet: time sync waits for the clock");
}

bool sendTimeSync() {
    uint32_t now = net::now();
    if (!now || !g_cmd) return false;
    g_syncPending = false;
    g_session.setNow(now);
    uint8_t buf[5];
    bs44x::Epoch e = g_session.epoch();
    if (!bs44x::buildTimeSync(now, e, buf)) return false;
    if (!g_cmd->writeValue(buf, sizeof buf, true)) {
        LOGW(TAG, "time sync write failed");
    } else {
        LOGI(TAG, "time sync sent (epoch %s)", e == bs44x::Epoch::Unix ? "unix" : "2010");
    }
    g_lastFrame = millis();  // idle and no-data timers count from the sync
    g_syncAt = g_lastFrame;
    return true;
}

void runReceiving() {
    Frame f;
    while (xQueueReceive(g_frames, &f, 0) == pdTRUE) {
        ++g_frameCount;
        g_lastFrame = millis();
        bool ok = false;
        switch (f.uuid) {
            case bs44x::kCharWeight:
                hexdump("weight", f.data, f.len);
                ok = g_session.onWeight(f.data, f.len);
                break;
            case bs44x::kCharBody:
                hexdump("body", f.data, f.len);
                ok = g_session.onBody(f.data, f.len);
                break;
            case bs44x::kCharPerson:
                hexdump("person", f.data, f.len);
                ok = g_session.onPerson(f.data, f.len);
                break;
        }
        if (f.uuid == bp::kCharMeasurement) {
            hexdump("blood pressure", f.data, f.len);
            ok = g_bp.onRecord(f.data, f.len);
        }
        if (!ok) LOGD(TAG, "frame 0x%04x ignored (invalid or duplicate)", f.uuid);
    }
    if (g_disconnected) return endSession("device disconnected");
    if (g_syncPending && !sendTimeSync()) {
        if (millis() - g_sessionStart > kWaitTimeMax) return endSession("no clock (NTP)");
        return;  // waiting for the clock: idle timers do not run yet
    }
    uint32_t now = millis();
    if (g_frameCount && now - g_lastFrame > kIdleEnd) return endSession("idle");
    if (!g_frameCount && now - g_syncAt > (g_bpSession ? kBpNoDataEnd : kNoDataEnd)) return endSession("no data");
    if (now - g_sessionStart > (g_bpSession ? kBpSessionMax : kSessionMax)) return endSession("time limit");
}

}  // namespace

// The NimBLE host and controller hold ~64 KB of heap. While paused (HTTPS upload, OTA) the whole
// stack is shut down so the TLS handshake has enough room, and brought up again afterwards.
void stackUp() {
    if (g_stackUp) return;
    NimBLEDevice::init("");
    NimBLEScan* scan = NimBLEDevice::getScan();
    scan->setScanCallbacks(&g_scanCallbacks, true);  // want duplicates: see the scale on every wake-up
    scan->setMaxResults(0);                          // do not store results
    scan->setInterval(kScanIntervalMs);
    scan->setWindow(kScanWindowMs);
    g_stackUp = true;
}

void stackDown() {
    if (!g_stackUp) return;
    stopScan();
    if (g_client) {
        NimBLEDevice::deleteClient(g_client);
        g_client = nullptr;
    }
    NimBLEDevice::deinit(true);
    g_stackUp = false;
    LOGD(TAG, "BLE stack stopped");
}

void enterPaused() {
    stopScan();
    stackDown();
    setState(State::Paused);
}

void begin(MeasurementSink sink) {
    g_sink = sink;
    g_frames = xQueueCreate(32, sizeof(Frame));
    stackUp();
    reloadConfig();
    startScan();
    sysinfo::logHeap("after BLE init");
}

void reloadConfig() {
    g_haveMac = parseMac(config::get().scaleMac, g_mac);
    g_haveBp = parseMac(config::get().bpMac, g_bpMac);
    if (g_haveBp) LOGI(TAG, "waiting for blood pressure monitor %s", config::get().bpMac);
    if (g_haveMac)
        LOGI(TAG, "waiting for scale %s", config::get().scaleMac);
    else
        LOGI(TAG, "no scale paired: the first BS44x seen will be adopted");
    if (g_state == State::Scanning) {
        stopScan();
        startScan();
    }
}

void loop() {
    expireHold(g_scaleHoldUntil);
    expireHold(g_bpHoldUntil);
    if (g_discRestart && !sessionActive()) {
        g_discRestart = false;
        if (g_state == State::Scanning || g_state == State::Cooldown || g_state == State::Off) {
            stopScan();
            stackUp();
            startScan();  // active scan, also out of cooldown
        }  // when paused, the scan resumes as active scan as soon as the pause ends
    }
    if (g_discovery && static_cast<int32_t>(millis() - g_discoveryUntil) >= 0) {
        g_discovery = false;
        LOGI(TAG, "discovery finished: %u device(s)", (unsigned)g_discCount);
        if (g_state == State::Scanning) {
            stopScan();
            startScan();  // back to passive
        }
    }

    switch (g_state) {
        case State::Scanning:
            if (g_pauseMask) {
                enterPaused();
            } else if (g_found) {
                runConnect();
                g_found = false;
            }
            break;
        case State::Receiving:
            runReceiving();
            break;
        case State::Cooldown:
            // the stack (~60 KB) must be down before an upload's TLS handshake: do not wait for the
            // end of the cooldown, which only keeps us from reconnecting to the scale too early
            if (g_pauseMask && g_stackUp) stackDown();
            if (millis() - g_stateSince >= g_cooldownMs) {
                g_found = false;
                if (g_pauseMask) {
                    enterPaused();
                } else {
                    stackUp();
                    startScan();
                }
            }
            break;
        case State::Paused:
            if (!g_pauseMask) {
                stackUp();
                startScan();
            }
            break;
        default:
            break;
    }
}

State state() {
    return g_state;
}

const char* stateName() {
    switch (g_state) {
        case State::Off:
            return "off";
        case State::Scanning:
            return "scanning";
        case State::Connecting:
            return "connecting";
        case State::Receiving:
            return "receiving";
        case State::Cooldown:
            return "cooldown";
        case State::Paused:
            return "paused";
    }
    return "?";
}

void pause(PauseReason reason, bool paused) {
    if (paused)
        g_pauseMask |= reason;
    else
        g_pauseMask &= static_cast<uint8_t>(~reason);
}
bool radioOff() {
    return !g_stackUp && (g_state == State::Paused || g_state == State::Cooldown);
}
bool sessionActive() {
    return g_state == State::Connecting || g_state == State::Receiving;
}

int bpBattery() {
    return g_bpBattery;
}

void startDiscovery(uint32_t ms) {
    portENTER_CRITICAL(&g_discMux);
    g_discCount = 0;
    portEXIT_CRITICAL(&g_discMux);
    g_discoveryUntil = millis() + ms;
    g_discovery = true;
    LOGI(TAG, "discovery started for %lu s", (unsigned long)(ms / 1000));
    g_discRestart = true;  // loop() restarts the scan as active scan (runs in the web task here)
}

bool discoveryRunning() {
    return g_discovery;
}

size_t discovered(DiscoveredDevice* out, size_t cap) {
    portENTER_CRITICAL(&g_discMux);
    size_t n = g_discCount < cap ? g_discCount : cap;
    memcpy(out, g_disc, n * sizeof(DiscoveredDevice));
    portEXIT_CRITICAL(&g_discMux);
    return n;
}

}  // namespace sb32::ble
