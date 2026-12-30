#include "net/mqtt.h"

#include <Arduino.h>
#include <LittleFS.h>
#include <NetworkClient.h>
#include <NetworkClientSecure.h>
#include <Preferences.h>
#include <PubSubClient.h>
#include <esp_mac.h>
#include <string.h>
#include <time.h>

#include <atomic>

#include "ble/scale_client.h"
#include "config/config.h"
#include "net/net.h"
#include "runalyze/uploader.h"
#include "storage/upload_queue.h"
#include "system/log.h"
#include "system/power.h"
#include "system/sysinfo.h"
#include "system/version.h"

namespace sb32::mqtt {
namespace {

const char* TAG = "mqtt";
const char* kCaPath = "/mqtt-ca.pem";
constexpr size_t kMaxPending = 16;
constexpr uint32_t kStateEveryMs = 5 * 60 * 1000UL;  // persistent connection
constexpr uint32_t kBackoffMinMs = 15000, kBackoffMaxMs = 15 * 60 * 1000UL;

NetworkClient g_plain;
NetworkClientSecure* g_tls = nullptr;
char* g_ca = nullptr;  // custom CA (PEM), kept while the TLS client exists
PubSubClient g_mq;

portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;
Measurement g_pending[kMaxPending];
size_t g_pendingCount = 0;
Status g_st{};
std::atomic<bool> g_testReq{false};
std::atomic<bool> g_reconfigure{false};
bool g_discoveryDone = false;  // published (or found unchanged) since boot / last reconfigure
uint32_t g_nextTryMs = 0;
uint32_t g_backoffMs = kBackoffMinMs;
uint32_t g_lastStateMs = 0;
char g_id[8];  // last three MAC bytes, hex
char g_base[64];

bool configured() {
    const Config& c = config::get();
    return c.mqttEnabled && c.mqttHost[0] && c.mqttTopic[0];
}

bool persistent() {
    return !config::get().mqttTls;
}

void setError(const char* fmt, ...) {
    char msg[sizeof g_st.lastError];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    portENTER_CRITICAL(&g_mux);
    memcpy(g_st.lastError, msg, sizeof msg);
    portEXIT_CRITICAL(&g_mux);
}

bool pub(const char* topic, const char* payload, bool retain) {
    bool ok = g_mq.publish(topic, payload, retain);
    if (ok) {
        ++g_st.published;
        g_st.lastPublish = net::now();
    } else {
        LOGW(TAG, "publish to %s failed", topic);
    }
    return ok;
}

// Copy with JSON string escaping (person names are user input).
void jsonStr(char* out, size_t cap, const char* s) {
    size_t n = 0;
    for (; *s && n + 2 < cap; ++s) {
        char ch = *s;
        if (ch == '"' || ch == '\\') out[n++] = '\\';
        out[n++] = static_cast<uint8_t>(ch) < 0x20 ? ' ' : ch;
    }
    out[n] = 0;
}

// UTC date without gmtime_r(): on the classic ESP32 newlib's time functions sit in the nearly full
// IRAM (PSRAM cache workaround). Days-to-civil algorithm by Howard Hinnant.
void isoUtc(uint32_t ts, char out[48]) {
    uint32_t days = ts / 86400, secs = ts % 86400;
    int32_t z = static_cast<int32_t>(days) + 719468;
    int32_t era = z / 146097;
    uint32_t doe = static_cast<uint32_t>(z - era * 146097);
    uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    uint32_t mp = (5 * doy + 2) / 153;
    uint32_t d = doy - (153 * mp + 2) / 5 + 1;
    uint32_t m = mp < 10 ? mp + 3 : mp - 9;
    int32_t y = static_cast<int32_t>(yoe) + era * 400 + (m <= 2);
    snprintf(out, 48, "%04ld-%02lu-%02luT%02lu:%02lu:%02luZ", (long)y, (unsigned long)m, (unsigned long)d,
             (unsigned long)(secs / 3600), (unsigned long)(secs / 60 % 60), (unsigned long)(secs % 60));
}

// JSON with values in the units Home Assistant expects (kg, %, kcal); absent values are omitted.
void measurementJson(const Measurement& m, char* out, size_t cap) {
    char when[48];
    isoUtc(m.timestamp, when);
    char name[52];
    jsonStr(name, sizeof name, config::get().persons[m.person - 1].name);
    if (m.isBp()) {
        int k = snprintf(out, cap,
                         "{\"person\":%u,\"name\":\"%s\",\"time\":\"%s\",\"timestamp\":%lu,\"systolic\":%u,"
                         "\"diastolic\":%u,\"irregular\":%s",
                         m.person, name, when, (unsigned long)m.timestamp, m.systolic, m.diastolic,
                         m.irregularPulse() ? "true" : "false");
        if (m.pulse) k += snprintf(out + k, cap - k, ",\"pulse\":%u", m.pulse);
        snprintf(out + k, cap - k, "}");
        return;
    }
    int n = snprintf(out, cap, "{\"person\":%u,\"name\":\"%s\",\"time\":\"%s\",\"timestamp\":%lu,\"weight\":%u.%02u",
                     m.person, name, when, (unsigned long)m.timestamp, m.weight10g / 100, m.weight10g % 100);
    auto add = [&](const char* key, uint16_t v, unsigned div) {
        if (!v || n < 0 || static_cast<size_t>(n) >= cap) return;
        n += snprintf(out + n, cap - n, ",\"%s\":%u.%u", key, v / div, v % div);
    };
    add("fat", m.fatPermille, 10);
    add("water", m.waterPermille, 10);
    add("muscle", m.musclePermille, 10);
    add("bone", m.bone100g, 10);
    if (m.kcal && n > 0 && static_cast<size_t>(n) < cap) n += snprintf(out + n, cap - n, ",\"kcal\":%u", m.kcal);
    if (n > 0 && static_cast<size_t>(n) < cap - 1) snprintf(out + n, cap - n, "}");
}

void publishState() {
    char topic[96], body[384];
    snprintf(topic, sizeof topic, "%s/state", g_base);
    uploader::Status u = uploader::status();
    snprintf(body, sizeof body,
             "{\"version\":\"%s\",\"ip\":\"%s\",\"rssi\":%d,\"uptime\":%lu,\"heap\":%lu,\"wake\":\"%s\","
             "\"scale\":\"%s\",\"lastContact\":%lu,\"queue\":%u,\"uploaded\":%lu,\"lastUpload\":%lu,"
             "\"lastHttp\":%d}",
             kVersion, net::ip(), net::rssi(), (unsigned long)sysinfo::uptimeSeconds(),
             (unsigned long)sysinfo::heap().free, power::wakeName(power::wake()), ble::stateName(),
             (unsigned long)config::lastScaleContact(), (unsigned)queue::count(), (unsigned long)u.uploaded,
             (unsigned long)u.lastSuccess, u.lastHttp);
    pub(topic, body, true);
    g_lastStateMs = sysinfo::stampNow();
}

// ---------------------------------------------------------------- Home Assistant discovery
struct SensorDef {
    const char* key;     // object id suffix and JSON key
    const char* name;    // entity name (German UI, English keys)
    const char* unit;    // nullptr = none
    const char* dclass;  // device_class or nullptr
    bool diagnostic;
};

const SensorDef kPersonSensors[] = {
    {"weight", "Gewicht", "kg", "weight", false},
    {"fat", "Körperfett", "%", nullptr, false},
    {"water", "Körperwasser", "%", nullptr, false},
    {"muscle", "Muskelanteil", "%", nullptr, false},
    {"bone", "Knochenmasse", "kg", "weight", false},
    {"kcal", "Grundumsatz", "kcal", nullptr, false},
    {"time", "Letzte Messung", nullptr, "timestamp", false},
};
// published for the persons of the blood pressure monitor, state topic <base>/person/<n>/bloodpressure
const SensorDef kBpSensors[] = {
    {"systolic", "Blutdruck systolisch", "mmHg", "pressure", false},
    {"diastolic", "Blutdruck diastolisch", "mmHg", "pressure", false},
    {"pulse", "Puls", "bpm", nullptr, false},
    {"bp_time", "Letzte Blutdruckmessung", nullptr, "timestamp", false},
};
const SensorDef kDeviceSensors[] = {
    {"rssi", "WLAN-Signal", "dBm", "signal_strength", true},
    {"queue", "Upload-Puffer", nullptr, nullptr, true},
    {"lastContact", "Letzter Waagenkontakt", nullptr, "timestamp", true},
    {"version", "Firmware", nullptr, nullptr, true},
};

bool bpActive(uint8_t person) {
    const Config& c = config::get();
    return c.bpMac[0] && (c.bpPerson[0] == person || c.bpPerson[1] == person);
}

uint32_t fnv(uint32_t h, const char* s) {
    for (; *s; ++s) h = (h ^ static_cast<uint8_t>(*s)) * 16777619u;
    return (h ^ 0xFF) * 16777619u;
}

uint32_t discoveryHash() {
    const Config& c = config::get();
    uint32_t h = 2166136261u;
    h = fnv(h, kVersion);
    h = fnv(h, c.mqttTopic);
    h = fnv(h, c.mqttDiscoveryPrefix);
    h = fnv(h, c.mqttDiscovery ? "1" : "0");
    h = fnv(h, persistent() ? "p" : "o");
    h = fnv(h, c.hostname);
    for (uint8_t i = 0; i < bs44x::kMaxPersons; ++i) {
        h = fnv(h, c.persons[i].enabled ? "1" : "0");
        h = fnv(h, c.persons[i].name);
        h = fnv(h, bpActive(i + 1) ? "1" : "0");
    }
    return h;
}

void sensorConfig(const SensorDef& s, int person, bool remove, bool bp = false) {
    const Config& c = config::get();
    char obj[32], topic[128];
    if (person)
        snprintf(obj, sizeof obj, "p%d_%s", person, s.key);
    else
        snprintf(obj, sizeof obj, "%s", s.key);
    snprintf(topic, sizeof topic, "%s/sensor/sb32_%s/%s/config", c.mqttDiscoveryPrefix, g_id, obj);
    if (remove) {
        pub(topic, "", true);
        return;
    }
    char body[768], stateTopic[96], tmpl[64], name[80];
    if (person) {
        snprintf(stateTopic, sizeof stateTopic, "%s/person/%d%s", g_base, person, bp ? "/bloodpressure" : "");
        char pn[52];
        jsonStr(pn, sizeof pn, c.persons[person - 1].name);
        snprintf(name, sizeof name, "%s %s", pn, s.name);
    } else {
        snprintf(stateTopic, sizeof stateTopic, "%s/state", g_base);
        snprintf(name, sizeof name, "%s", s.name);
    }
    if (!strcmp(s.key, "lastContact"))
        snprintf(tmpl, sizeof tmpl, "{{ (value_json.lastContact | int) | timestamp_utc ~ '+00:00' }}");
    else
        snprintf(tmpl, sizeof tmpl, "{{ value_json.%s }}", strcmp(s.key, "bp_time") ? s.key : "time");
    int n = snprintf(body, sizeof body,
                     "{\"name\":\"%s\",\"uniq_id\":\"sb32_%s_%s\",\"obj_id\":\"scalebridge32_%s_%s\","
                     "\"stat_t\":\"%s\",\"val_tpl\":\"%s\"",
                     name, g_id, obj, g_id, obj, stateTopic, tmpl);
    if (s.unit) n += snprintf(body + n, sizeof body - n, ",\"unit_of_meas\":\"%s\"", s.unit);
    if (s.dclass) n += snprintf(body + n, sizeof body - n, ",\"dev_cla\":\"%s\"", s.dclass);
    if (s.unit && strcmp(s.key, "kcal") != 0) n += snprintf(body + n, sizeof body - n, ",\"stat_cla\":\"measurement\"");
    if (s.diagnostic) n += snprintf(body + n, sizeof body - n, ",\"ent_cat\":\"diagnostic\"");
    if (!person && persistent()) n += snprintf(body + n, sizeof body - n, ",\"avty_t\":\"%s/availability\"", g_base);
    snprintf(body + n, sizeof body - n,
             ",\"dev\":{\"ids\":[\"sb32_%s\"],\"name\":\"ScaleBridge32\",\"mf\":\"ScaleBridge32\","
             "\"mdl\":\"BS44x-Bridge (%s)\",\"sw\":\"%s\",\"cu\":\"http://%s.local/\"}}",
             g_id, sysinfo::chipModel(), kVersion, c.hostname);
    pub(topic, body, true);
}

uint32_t storedDiscoveryHash() {
    Preferences p;
    uint32_t stored = 0;
    if (p.begin("sb32st", true)) {
        stored = p.getULong("mq_dh", 0);
        p.end();
    }
    return stored;
}

void publishDiscovery() {
    const Config& c = config::get();
    uint32_t h = discoveryHash();
    if (storedDiscoveryHash() == h) {
        g_discoveryDone = true;
        return;
    }
    Preferences p;
    bool remove = !c.mqttDiscovery;
    // removals only if something may have been published before (not on the very first run)
    bool published = storedDiscoveryHash() != 0;
    if (!remove || published)
        for (const SensorDef& s : kDeviceSensors) sensorConfig(s, 0, remove);
    for (uint8_t i = 1; i <= bs44x::kMaxPersons; ++i) {
        bool off = remove || !c.persons[i - 1].enabled;
        if (off && !published) continue;
        for (const SensorDef& s : kPersonSensors) sensorConfig(s, i, off);
        for (const SensorDef& s : kBpSensors) sensorConfig(s, i, off || !bpActive(i), true);
    }
    if (p.begin("sb32st", false)) {
        p.putULong("mq_dh", h);
        p.end();
    }
    g_discoveryDone = true;
    LOGI(TAG, "Home Assistant discovery %s", remove ? "removed" : "published");
}

// ---------------------------------------------------------------- connection
void dropTls() {
    // PubSubClient keeps a pointer to its client: point it at the plain client before the TLS client
    // is freed, otherwise the next connected()/disconnect() calls into freed memory
    g_mq.setClient(g_plain);
    if (g_tls) {
        delete g_tls;
        g_tls = nullptr;
    }
    free(g_ca);
    g_ca = nullptr;
}

bool connect() {
    const Config& c = config::get();
    snprintf(g_base, sizeof g_base, "%s", c.mqttTopic);  // settings may have changed a moment ago
    if (c.mqttTls) {
        dropTls();
        g_tls = new (std::nothrow) NetworkClientSecure();
        if (!g_tls) {
            setError("out of memory");
            return false;
        }
        if (c.mqttCustomCa) {
            File f = LittleFS.open(kCaPath, "r");
            size_t len = f ? f.size() : 0;
            g_ca = len ? static_cast<char*>(malloc(len + 1)) : nullptr;
            if (!g_ca) {
                setError("custom CA certificate missing");
                dropTls();
                return false;
            }
            f.read(reinterpret_cast<uint8_t*>(g_ca), len);
            g_ca[len] = 0;
            f.close();
            g_tls->setCACert(g_ca);
        } else {
            g_tls->useBuiltinCACertBundle();  // public CAs: certificate is always verified
        }
        g_tls->setTimeout(10);
        g_mq.setClient(*g_tls);
    } else {
        g_mq.setClient(g_plain);
    }
    g_mq.setServer(c.mqttHost, c.mqttPort);
    g_mq.setBufferSize(1024);
    g_mq.setSocketTimeout(10);
    g_mq.setKeepAlive(60);
    char clientId[32], willTopic[96], pass[96];
    snprintf(clientId, sizeof clientId, "scalebridge32-%s", g_id);
    snprintf(willTopic, sizeof willTopic, "%s/availability", g_base);
    bool havePass = config::getSecret("mqpw", pass, sizeof pass);
    const char* user = c.mqttUser[0] ? c.mqttUser : nullptr;
    LOGI(TAG, "connecting to %s:%u%s", c.mqttHost, c.mqttPort, c.mqttTls ? " (TLS)" : "");
    bool ok = persistent() ? g_mq.connect(clientId, user, havePass ? pass : nullptr, willTopic, 0, true, "offline")
                           : g_mq.connect(clientId, user, havePass ? pass : nullptr);
    memset(pass, 0, sizeof pass);
    if (!ok) {
        int st = g_mq.state();
        const char* why = st == 4    ? "bad user name or password"
                          : st == 5  ? "not authorised"
                          : st == -2 ? "connection failed"
                          : st == -4 ? "timeout"
                                     : "refused";
        char tlsErr[64] = "";
        if (c.mqttTls && g_tls && st == -2 && g_tls->lastError(tlsErr, sizeof tlsErr) != 0 && tlsErr[0])
            setError("%s", strstr(tlsErr, "X509")
                               ? "TLS: server certificate not trusted (CA certificate, host name, date)"
                               : tlsErr);
        else
            setError("connect failed: %s (%d)", why, st);
        LOGW(TAG, "%s", g_st.lastError);
        if (c.mqttTls) dropTls();
        return false;
    }
    setError("%s", "");
    if (persistent()) pub(willTopic, "online", true);
    return true;
}

void disconnect(bool sayOffline) {
    if (g_mq.connected()) {
        if (sayOffline && persistent()) {
            char t[96];
            snprintf(t, sizeof t, "%s/availability", g_base);
            pub(t, "offline", true);
        }
        g_mq.disconnect();
    }
    g_plain.stop();
    dropTls();
}

// Publish everything that is waiting; returns false on a publish error.
bool flush() {
    if (!g_discoveryDone) publishDiscovery();
    publishState();
    while (true) {
        Measurement m;
        portENTER_CRITICAL(&g_mux);
        bool have = g_pendingCount > 0;
        if (have) m = g_pending[0];
        portEXIT_CRITICAL(&g_mux);
        if (!have) break;
        char topic[96], body[256];
        measurementJson(m, body, sizeof body);
        snprintf(topic, sizeof topic, "%s/person/%u%s", g_base, m.person, m.isBp() ? "/bloodpressure" : "");
        bool ok = pub(topic, body, true);
        snprintf(topic, sizeof topic, "%s/%s", g_base, m.isBp() ? "bloodpressure" : "measurement");
        ok = pub(topic, body, false) && ok;
        if (!ok) return false;
        portENTER_CRITICAL(&g_mux);
        memmove(g_pending, g_pending + 1, (g_pendingCount - 1) * sizeof(Measurement));
        --g_pendingCount;
        portEXIT_CRITICAL(&g_mux);
    }
    return true;
}

void failed() {
    g_nextTryMs = millis() + g_backoffMs;
    g_backoffMs = g_backoffMs * 2 < kBackoffMaxMs ? g_backoffMs * 2 : kBackoffMaxMs;
}

void finishTest(bool ok) {
    if (!g_st.testRunning) return;
    g_st.testRunning = false;
    g_st.testResult = ok ? 1 : 0;
    LOGI(TAG, "connection test %s", ok ? "ok" : "failed");
}

}  // namespace

void begin() {
    uint8_t mac[6] = {};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(g_id, sizeof g_id, "%02x%02x%02x", mac[3], mac[4], mac[5]);
    snprintf(g_base, sizeof g_base, "%s", config::get().mqttTopic);
    g_st.testResult = -1;
    g_discoveryDone = storedDiscoveryHash() == discoveryHash();
}

void loop() {
    if (g_reconfigure) {
        g_reconfigure = false;
        disconnect(true);
        Preferences p;  // settings saved: publish the discovery again (also onto a new broker)
        if (p.begin("sb32st", false)) {
            // 1 = "published before, send again": keeps removals of disabled users working
            if (p.getULong("mq_dh", 0)) p.putULong("mq_dh", 1);
            p.end();
        }
        snprintf(g_base, sizeof g_base, "%s", config::get().mqttTopic);
        g_discoveryDone = storedDiscoveryHash() == discoveryHash();  // unchanged: nothing to publish
        g_nextTryMs = 0;
        g_backoffMs = kBackoffMinMs;
    }
    g_st.enabled = configured();
    g_st.persistent = persistent();
    if (g_testReq) {
        g_testReq = false;
        g_st.testRunning = true;
        g_st.testResult = -1;
        g_nextTryMs = 0;
    }
    if (!configured()) {
        net::require(net::UserMqtt, false);
        if (g_mq.connected()) disconnect(true);
        finishTest(false);
        g_st.connected = false;
        return;
    }
    bool work = pending() || g_st.testRunning || !g_discoveryDone;
    net::require(net::UserMqtt, pending() || g_st.testRunning);  // Wi-Fi-off mode: Wi-Fi for new values
    bool due = static_cast<int32_t>(millis() - g_nextTryMs) >= 0;

    if (persistent()) {
        if (!net::staConnected()) {
            g_st.connected = false;
            return;
        }
        if (g_mq.connected()) {
            g_mq.loop();
            if (work || millis() - g_lastStateMs > kStateEveryMs) {
                if (!flush()) disconnect(false);
                finishTest(true);
            }
        } else if (due && !ble::sessionActive()) {
            if (connect() && flush()) {
                g_backoffMs = kBackoffMinMs;
                finishTest(true);
            } else {
                disconnect(false);
                failed();
                finishTest(false);
            }
        }
        g_st.connected = g_mq.connected();
        return;
    }

    // TLS: short connection with the BLE stack paused (heap)
    g_st.connected = false;
    if (!work || !due || !net::staConnected() || !net::timeValid() || ble::sessionActive()) {
        if (!ble::sessionActive()) ble::pause(ble::PauseMqtt, false);
        return;
    }
    ble::pause(ble::PauseMqtt, true);
    if (!ble::radioOff()) return;
    sysinfo::logHeap("before MQTT TLS");
    bool ok = connect() && flush();
    sysinfo::logHeap("after MQTT TLS");
    disconnect(false);
    if (ok) {
        g_backoffMs = kBackoffMinMs;
    } else {
        failed();
    }
    finishTest(ok);
    ble::pause(ble::PauseMqtt, false);
}

void reconfigure() {
    g_reconfigure = true;
}

void publishMeasurements(const Measurement* list, size_t n) {
    if (!config::get().mqttEnabled) return;
    portENTER_CRITICAL(&g_mux);
    for (size_t i = 0; i < n; ++i) {
        const Measurement& m = list[i];
        if (m.person < 1 || m.person > bs44x::kMaxPersons || !config::get().persons[m.person - 1].enabled) continue;
        if (g_pendingCount == kMaxPending) {  // keep the newest
            memmove(g_pending, g_pending + 1, (kMaxPending - 1) * sizeof(Measurement));
            --g_pendingCount;
        }
        g_pending[g_pendingCount++] = m;
    }
    portEXIT_CRITICAL(&g_mux);
    g_nextTryMs = 0;  // try right away
}

bool pending() {
    return g_pendingCount > 0 && configured();
}

void beforeSleep() {
    disconnect(true);
}

bool requestTest() {
    if (!configured()) return false;
    g_testReq = true;
    return true;
}

Status status() {
    portENTER_CRITICAL(&g_mux);
    Status s = g_st;
    portEXIT_CRITICAL(&g_mux);
    return s;
}

}  // namespace sb32::mqtt
