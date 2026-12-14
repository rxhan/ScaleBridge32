#include "web/server.h"

#include <ArduinoJson.h>
#include <AsyncJson.h>
#include <ESPAsyncWebServer.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <esp_chip_info.h>
#include <esp_core_dump.h>
#include <esp_mac.h>
#include <esp_random.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <nvs.h>
#include <string.h>

#include <memory>
#include <new>

#include "ble/scale_client.h"
#include "config/config.h"
#include "net/net.h"
#include "runalyze/uploader.h"
#include "storage/upload_queue.h"
#include "system/log.h"
#include "system/ota.h"
#include "system/sysinfo.h"
#include "system/version.h"
#include "update/fwupdate.h"
#include "web/generated/web_assets.h"

namespace sb32::web {
namespace {

const char* TAG = "web";
constexpr size_t kSessions = 4;
constexpr uint32_t kSessionIdleMs = 7UL * 24 * 3600 * 1000;
constexpr size_t kMinPasswordLen = 8;

AsyncWebServer g_server(80);
AsyncEventSource g_events("/api/events");

struct Session {
    char token[33];
    uint32_t lastUsed;
};
Session g_sessions[kSessions];
uint32_t g_lockUntil = 0;
uint8_t g_failedLogins = 0;
portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;

// deferred actions (executed in loop())
volatile uint32_t g_rebootAt = 0;
volatile bool g_wifiReconnect = false;
volatile bool g_bleReload = false;
volatile bool g_applyTz = false;
volatile bool g_factoryReset = false;
uint32_t g_logPos = 0;

// ------------------------------------------------------------------ helpers
void sendJson(AsyncWebServerRequest* req, const JsonDocument& doc, int code = 200) {
    AsyncResponseStream* res = req->beginResponseStream("application/json");
    res->setCode(code);
    res->addHeader("Cache-Control", "no-store");
    serializeJson(doc, *res);
    req->send(res);
}

void sendOk(AsyncWebServerRequest* req) {
    JsonDocument d;
    d["ok"] = true;
    sendJson(req, d);
}

void sendError(AsyncWebServerRequest* req, int code, const char* msg) {
    JsonDocument d;
    d["ok"] = false;
    d["error"] = msg;
    sendJson(req, d, code);
}

void copyStr(char* dst, size_t cap, const char* src) {
    strncpy(dst, src ? src : "", cap - 1);
    dst[cap - 1] = 0;
}

const char* cookieToken(AsyncWebServerRequest* req) {
    static thread_local char buf[33];
    const AsyncWebHeader* h = req->getHeader("Cookie");
    if (!h) return nullptr;
    const char* c = strstr(h->value().c_str(), "sb32=");
    if (!c) return nullptr;
    c += 5;
    size_t n = 0;
    while (c[n] && c[n] != ';' && n < 32) {
        buf[n] = c[n];
        ++n;
    }
    buf[n] = 0;
    return n == 32 ? buf : nullptr;
}

bool sessionValid(AsyncWebServerRequest* req) {
    const char* t = cookieToken(req);
    if (!t) return false;
    bool ok = false;
    portENTER_CRITICAL(&g_mux);
    for (auto& s : g_sessions) {
        if (s.token[0] && strcmp(s.token, t) == 0) {
            if (millis() - s.lastUsed > kSessionIdleMs) {
                s.token[0] = 0;
            } else {
                s.lastUsed = millis();
                ok = true;
            }
            break;
        }
    }
    portEXIT_CRITICAL(&g_mux);
    return ok;
}

void newSession(char out[33]) {
    for (int i = 0; i < 4; ++i) snprintf(out + 8 * i, 9, "%08lx", (unsigned long)esp_random());
    portENTER_CRITICAL(&g_mux);
    Session* slot = &g_sessions[0];
    for (auto& s : g_sessions) {
        if (!s.token[0]) {
            slot = &s;
            break;
        }
        if (s.lastUsed < slot->lastUsed) slot = &s;
    }
    memcpy(slot->token, out, 33);
    slot->lastUsed = millis();
    portEXIT_CRITICAL(&g_mux);
}

void dropSessions() {
    portENTER_CRITICAL(&g_mux);
    memset(g_sessions, 0, sizeof g_sessions);
    portEXIT_CRITICAL(&g_mux);
}

bool setupMode() {
    return !config::hasAdminPassword();
}

// Paths reachable without a session.
bool isPublic(const String& url) {
    return url == "/api/session" || url == "/api/login" || url == "/api/setup" ||
           (setupMode() && (url == "/api/wifi/scan" || url == "/api/status"));
}

// ------------------------------------------------------------------ static files / captive portal
const Asset* findAsset(const String& path) {
    String p = (path == "/") ? String("/index.html") : path;
    for (size_t i = 0; i < kAssetCount; ++i)
        if (p == kAssets[i].path) return &kAssets[i];
    return nullptr;
}

void serveAsset(AsyncWebServerRequest* req, const Asset* a) {
    const AsyncWebHeader* inm = req->getHeader("If-None-Match");
    if (inm && inm->value() == a->etag) {
        req->send(304);
        return;
    }
    AsyncWebServerResponse* res = req->beginResponse(200, a->mime, a->data, a->len);
    res->addHeader("Content-Encoding", "gzip");
    res->addHeader("Cache-Control", "no-cache");
    res->addHeader("ETag", a->etag);
    res->addHeader("X-Content-Type-Options", "nosniff");
    res->addHeader("Referrer-Policy", "no-referrer");
    if (strstr(a->mime, "text/html")) {
        res->addHeader("X-Frame-Options", "DENY");
        res->addHeader("Content-Security-Policy",
                       "default-src 'self'; style-src 'self'; script-src 'self'; img-src 'self' data:; "
                       "connect-src 'self'; frame-ancestors 'none'");
    }
    req->send(res);
}

void onNotFound(AsyncWebServerRequest* req) {
    // captive portal: in AP mode send every foreign host to our setup page
    // Only for clients of the setup AP: requests via the home network IP must not
    // be redirected to 192.168.4.1 while the AP lingers after reconnecting.
    if (net::apActive() && req->client()->localIP().toString() == net::apIp()) {
        const String& host = req->host();
        if (host.length() && host != net::apIp() && !host.startsWith(config::get().hostname)) {
            String url = String("http://") + net::apIp() + "/";
            req->redirect(url.c_str());
            return;
        }
    }
    if (req->url().startsWith("/api/")) {
        sendError(req, 404, "not found");
        return;
    }
    const Asset* a = findAsset(req->url());
    if (!a) a = findAsset("/");  // single page app
    serveAsset(req, a);
}

// ------------------------------------------------------------------ API: session
void apiSession(AsyncWebServerRequest* req) {
    JsonDocument d;
    d["authenticated"] = !setupMode() && sessionValid(req);
    d["setup"] = setupMode();
    d["ap"] = net::apActive();
    d["version"] = kVersion;
    d["hostname"] = config::get().hostname;
    sendJson(req, d);
}

void apiLogin(AsyncWebServerRequest* req, JsonVariant& json) {
    if (setupMode()) return sendError(req, 409, "setup required");
    if (static_cast<int32_t>(millis() - g_lockUntil) < 0) return sendError(req, 429, "too many attempts, wait");
    const char* pw = json["password"] | "";
    if (!config::checkAdminPassword(pw)) {
        if (g_failedLogins < 6) ++g_failedLogins;
        g_lockUntil = millis() + (1000UL << g_failedLogins);  // 2 s ... 64 s
        LOGW(TAG, "failed login from %s", req->client()->remoteIP().toString().c_str());
        return sendError(req, 401, "wrong password");
    }
    g_failedLogins = 0;
    char token[33];
    newSession(token);
    AsyncWebServerResponse* res = req->beginResponse(200, "application/json", "{\"ok\":true}");
    char cookie[96];
    snprintf(cookie, sizeof cookie, "sb32=%s; Path=/; HttpOnly; SameSite=Strict; Max-Age=604800", token);
    res->addHeader("Set-Cookie", cookie);
    req->send(res);
    LOGI(TAG, "login from %s", req->client()->remoteIP().toString().c_str());
}

void apiLogout(AsyncWebServerRequest* req) {
    const char* t = cookieToken(req);
    if (t) {
        portENTER_CRITICAL(&g_mux);
        for (auto& s : g_sessions)
            if (strcmp(s.token, t) == 0) s.token[0] = 0;
        portEXIT_CRITICAL(&g_mux);
    }
    AsyncWebServerResponse* res = req->beginResponse(200, "application/json", "{\"ok\":true}");
    res->addHeader("Set-Cookie", "sb32=; Path=/; HttpOnly; SameSite=Strict; Max-Age=0");
    req->send(res);
}

void apiSetup(AsyncWebServerRequest* req, JsonVariant& json) {
    if (!setupMode()) return sendError(req, 409, "already set up");
    const char* pw = json["password"] | "";
    if (strlen(pw) < kMinPasswordLen) return sendError(req, 400, "password too short");
    Config& c = config::get();
    config::setAdminPassword(pw);
    const char* ssid = json["ssid"] | "";
    if (ssid[0]) {
        copyStr(c.wifiSsid, sizeof c.wifiSsid, ssid);
        copyStr(c.wifiPass, sizeof c.wifiPass, json["wifiPassword"] | "");
        g_wifiReconnect = true;
    }
    const char* host = json["hostname"] | "";
    if (host[0]) copyStr(c.hostname, sizeof c.hostname, host);
    config::save();
    LOGI(TAG, "initial setup completed");
    char token[33];
    newSession(token);
    AsyncWebServerResponse* res = req->beginResponse(200, "application/json", "{\"ok\":true}");
    char cookie[96];
    snprintf(cookie, sizeof cookie, "sb32=%s; Path=/; HttpOnly; SameSite=Strict; Max-Age=604800", token);
    res->addHeader("Set-Cookie", cookie);
    req->send(res);
}

void apiPassword(AsyncWebServerRequest* req, JsonVariant& json) {
    if (!config::checkAdminPassword(json["current"] | "")) return sendError(req, 403, "wrong password");
    const char* pw = json["new"] | "";
    if (strlen(pw) < kMinPasswordLen) return sendError(req, 400, "password too short");
    config::setAdminPassword(pw);
    config::save();
    dropSessions();
    LOGI(TAG, "admin password changed, all sessions closed");
    sendOk(req);
}

// ------------------------------------------------------------------ API: status
void addMeasurement(JsonObject o, const Measurement& m) {
    o["person"] = m.person;
    o["time"] = m.timestamp;
    o["weight"] = m.weight10g / 100.0;
    if (m.hasFat()) o["fat"] = m.fatPermille / 10.0;
    if (m.hasWater()) o["water"] = m.waterPermille / 10.0;
    if (m.hasMuscle()) o["muscle"] = m.musclePermille / 10.0;
    if (m.hasBone()) o["bone"] = m.bone100g / 10.0;
    if (m.kcal) o["kcal"] = m.kcal;
}

void apiStatus(AsyncWebServerRequest* req) {
    JsonDocument d;
    const Config& c = config::get();
    d["version"] = kVersion;
    d["build"] = kBuild;
    d["env"] = kEnv;
    d["chip"] = sysinfo::chipModel();
    d["uptime"] = sysinfo::uptimeSeconds();
    d["resetReason"] = sysinfo::resetReason();
    sysinfo::Heap h = sysinfo::heap();
    JsonObject heap = d["heap"].to<JsonObject>();
    heap["free"] = h.free;
    heap["min"] = h.minFree;
    heap["largest"] = h.largestBlock;
    JsonObject w = d["wifi"].to<JsonObject>();
    w["connected"] = net::staConnected();
    w["ssid"] = c.wifiSsid;
    w["rssi"] = net::rssi();
    w["ip"] = net::ip();
    w["hostname"] = c.hostname;
    w["ap"] = net::apActive();
    w["apSsid"] = net::apSsid();
    d["time"] = net::now();
    d["timeValid"] = net::timeValid();
    JsonObject b = d["ble"].to<JsonObject>();
    b["state"] = ble::stateName();
    b["scale"] = c.scaleMac;
    b["lastContact"] = config::lastScaleContact();
    uploader::Status us = uploader::status();
    JsonObject u = d["upload"].to<JsonObject>();
    u["queued"] = queue::count();
    u["capacity"] = queue::kCapacity;
    u["uploaded"] = us.uploaded;
    u["failed"] = us.failed;
    u["lastSuccess"] = us.lastSuccess;
    u["lastHttp"] = us.lastHttp;
    u["lastError"] = us.lastError;
    u["nextAttemptIn"] = us.nextAttemptInS;
    u["busy"] = us.busy;
    uploader::RecentMeasurement rec[10];
    size_t n = uploader::recent(rec, 10);
    JsonArray arr = d["recent"].to<JsonArray>();
    for (size_t i = 0; i < n; ++i) {
        JsonObject o = arr.add<JsonObject>();
        addMeasurement(o, rec[i].m);
        o["status"] = rec[i].status;
        const char* name = (rec[i].m.person >= 1 && rec[i].m.person <= 8) ? c.persons[rec[i].m.person - 1].name : "";
        o["name"] = name;
    }
    sendJson(req, d);
}

// ------------------------------------------------------------------ API: Wi-Fi
void apiWifiScan(AsyncWebServerRequest* req) {
    if (req->method() == HTTP_POST) {
        net::startScan();
        return sendOk(req);
    }
    JsonDocument d;
    d["running"] = net::scanRunning();
    net::ScanResult r[20];
    size_t n = net::scanResults(r, 20);
    JsonArray a = d["networks"].to<JsonArray>();
    for (size_t i = 0; i < n; ++i) {
        JsonObject o = a.add<JsonObject>();
        o["ssid"] = r[i].ssid;
        o["rssi"] = r[i].rssi;
        o["secure"] = r[i].secure;
    }
    sendJson(req, d);
}

bool validHostname(const char* h) {
    size_t n = strlen(h);
    if (n < 1 || n > 32) return false;
    for (size_t i = 0; i < n; ++i) {
        char ch = h[i];
        if (!(isalnum(static_cast<unsigned char>(ch)) || ch == '-')) return false;
    }
    return h[0] != '-' && h[n - 1] != '-';
}

void apiWifiSave(AsyncWebServerRequest* req, JsonVariant& json) {
    Config& c = config::get();
    const char* host = json["hostname"] | c.hostname;
    if (!validHostname(host)) return sendError(req, 400, "invalid hostname");
    const char* ssid = json["ssid"] | "";
    if (ssid[0]) {
        copyStr(c.wifiSsid, sizeof c.wifiSsid, ssid);
        // keep the stored password if the field was left empty for the same network
        if (json["password"].is<const char*>() &&
            (json["password"].as<const char*>()[0] || json["clearPassword"] | false))
            copyStr(c.wifiPass, sizeof c.wifiPass, json["password"]);
    }
    copyStr(c.hostname, sizeof c.hostname, host);
    config::save();
    g_wifiReconnect = true;
    sendOk(req);
}

// ------------------------------------------------------------------ API: scale
const char* epochName(uint8_t e) {
    return e == 1 ? "unix" : e == 2 ? "2010" : "auto";
}
uint8_t epochFromString(const char* s) {
    if (!strcmp(s, "unix")) return 1;
    if (!strcmp(s, "2010")) return 2;
    return 0;
}

void toHex(const uint8_t* d, size_t n, char* out) {
    static const char kHex[] = "0123456789abcdef";
    for (size_t i = 0; i < n; ++i) {
        out[2 * i] = kHex[d[i] >> 4];
        out[2 * i + 1] = kHex[d[i] & 15];
    }
    out[2 * n] = 0;
}

void apiScale(AsyncWebServerRequest* req) {
    JsonDocument d;
    const Config& c = config::get();
    d["mac"] = c.scaleMac;
    d["epoch"] = epochName(c.epoch);
    d["detectedEpoch"] = epochName(c.detectedEpoch);
    d["backfillDays"] = c.backfillDays;
    d["lastContact"] = config::lastScaleContact();
    d["state"] = ble::stateName();
    d["discovery"] = ble::discoveryRunning();
    // ~3 KB: on the heap, not on the AsyncTCP task stack
    std::unique_ptr<ble::DiscoveredDevice[]> dev(new (std::nothrow) ble::DiscoveredDevice[ble::kMaxDiscovered]);
    size_t n = dev ? ble::discovered(dev.get(), ble::kMaxDiscovered) : 0;
    JsonArray a = d["devices"].to<JsonArray>();
    const uint32_t now = millis();
    char hex[2 * ble::kMaxAdvData + 1];
    for (size_t i = 0; i < n; ++i) {
        const ble::DiscoveredDevice& e = dev[i];
        JsonObject o = a.add<JsonObject>();
        o["addr"] = e.addr;
        o["name"] = e.name;
        o["rssi"] = e.rssi;
        o["bs44x"] = e.bs44x;
        o["addrType"] = e.addrType;
        o["advType"] = e.advType;
        o["packets"] = e.packets;
        o["age"] = (now - e.lastSeen) / 1000;  // seconds since the last report
        toHex(e.adv, e.advLen, hex);
        o["adv"] = hex;  // copied by ArduinoJson (char array)
        toHex(e.sr, e.srLen, hex);
        o["sr"] = hex;
    }
    sendJson(req, d);
}

bool validMac(const char* s) {
    if (!s[0]) return true;  // empty = unpair
    if (strlen(s) != 17) return false;
    for (int i = 0; i < 17; ++i) {
        if (i % 3 == 2) {
            if (s[i] != ':') return false;
        } else if (!isxdigit(static_cast<unsigned char>(s[i]))) {
            return false;
        }
    }
    return true;
}

void apiScaleSave(AsyncWebServerRequest* req, JsonVariant& json) {
    Config& c = config::get();
    const char* mac = json["mac"] | c.scaleMac;
    if (!validMac(mac)) return sendError(req, 400, "invalid MAC address");
    int days = json["backfillDays"] | static_cast<int>(c.backfillDays);
    if (days < 0 || days > 365) return sendError(req, 400, "invalid backfill");
    if (strcasecmp(mac, c.scaleMac) != 0) {
        copyStr(c.scaleMac, sizeof c.scaleMac, mac);
        for (char* p = c.scaleMac; *p; ++p) *p = static_cast<char>(tolower(*p));
        c.detectedEpoch = 0;  // new scale: detect again
    }
    if (json["epoch"].is<const char*>()) c.epoch = epochFromString(json["epoch"]);
    c.backfillDays = static_cast<uint16_t>(days);
    config::save();
    g_bleReload = true;
    sendOk(req);
}

void apiScaleDiscover(AsyncWebServerRequest* req) {
    ble::startDiscovery(15000);
    sendOk(req);
}

// ------------------------------------------------------------------ API: persons / Runalyze
const char* tokenStateName(uploader::TokenState s) {
    switch (s) {
        case uploader::TokenState::Valid:
            return "valid";
        case uploader::TokenState::Invalid:
            return "invalid";
        case uploader::TokenState::Error:
            return "error";
        case uploader::TokenState::NoRead:
            return "noRead";
        case uploader::TokenState::NoWrite:
            return "noWrite";
        default:
            return "unknown";
    }
}

void apiPersons(AsyncWebServerRequest* req) {
    JsonDocument d;
    const Config& c = config::get();
    JsonArray a = d["persons"].to<JsonArray>();
    for (uint8_t p = 1; p <= bs44x::kMaxPersons; ++p) {
        JsonObject o = a.add<JsonObject>();
        o["id"] = p;
        o["name"] = c.persons[p - 1].name;
        o["enabled"] = c.persons[p - 1].enabled;
        o["hasToken"] = config::hasToken(p);  // the token itself is never returned
        uploader::TokenStatus t = uploader::tokenStatus(p);
        o["tokenState"] = tokenStateName(t.state);
        o["tokenHttp"] = t.http;
        o["tokenMessage"] = t.message;
        o["tokenChecked"] = t.checkedAt;
        o["lastQueued"] = config::lastQueued(p);
    }
    sendJson(req, d);
}

void apiPersonSave(AsyncWebServerRequest* req, JsonVariant& json) {
    int p = json["id"] | 0;
    if (p < 1 || p > bs44x::kMaxPersons) return sendError(req, 400, "invalid person");
    PersonConfig& pc = config::get().persons[p - 1];
    if (json["name"].is<const char*>()) copyStr(pc.name, sizeof pc.name, json["name"]);
    if (json["enabled"].is<bool>()) pc.enabled = json["enabled"];
    config::save();
    if (json["clearToken"] | false) {
        config::setToken(p, "");
        uploader::tokenChanged(p);
    } else if (json["token"].is<const char*>() && json["token"].as<const char*>()[0]) {
        const char* tok = json["token"];
        if (strlen(tok) > 150) return sendError(req, 400, "token too long");
        config::setToken(p, tok);
        uploader::tokenChanged(p);
    }
    sendOk(req);
}

void apiPersonCheck(AsyncWebServerRequest* req, JsonVariant& json) {
    int p = json["id"] | 0;
    if (!config::hasToken(p)) return sendError(req, 400, "no token stored");
    if (!uploader::requestTokenCheck(p)) return sendError(req, 400, "invalid person");
    sendOk(req);
}

void apiPersonTest(AsyncWebServerRequest* req, JsonVariant& json) {
    int p = json["id"] | 0;
    float kg = json["weight"] | 0.0f;
    if (!(json["confirm"] | false)) return sendError(req, 400, "confirmation required");
    if (!config::hasToken(p)) return sendError(req, 400, "no token stored");
    if (!net::timeValid()) return sendError(req, 409, "no valid time yet");
    if (!uploader::requestTestUpload(p, static_cast<uint16_t>(kg * 100.0f + 0.5f)))
        return sendError(req, 400, "invalid weight");
    sendOk(req);
}

// ------------------------------------------------------------------ API: system
void macStr(esp_mac_type_t type, char out[18]) {
    uint8_t m[6] = {};
    esp_read_mac(m, type);
    snprintf(out, 18, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
}

// Hardware, memory, storage and network details for the System page (local UI only).
void addSystemDetails(JsonDocument& d) {
    char buf[18];
    JsonObject hw = d["hw"].to<JsonObject>();
    esp_chip_info_t ci;
    esp_chip_info(&ci);
    hw["model"] = sysinfo::chipModel();
    hw["revision"] = ci.revision / 100.0f;
    hw["cores"] = ci.cores;
    hw["cpuMHz"] = getCpuFrequencyMhz();
    hw["flashKB"] = ESP.getFlashChipSize() / 1024;
    hw["flashMHz"] = ESP.getFlashChipSpeed() / 1000000;
    hw["psramKB"] = ESP.getPsramSize() / 1024;
#if SOC_TEMP_SENSOR_SUPPORTED
    hw["tempC"] = temperatureRead();
#endif
    macStr(ESP_MAC_WIFI_STA, buf);
    hw["macWifi"] = buf;
    macStr(ESP_MAC_WIFI_SOFTAP, buf);
    hw["macAp"] = buf;
    macStr(ESP_MAC_BT, buf);
    hw["macBt"] = buf;

    JsonObject sw = d["sw"].to<JsonObject>();
    sw["idf"] = esp_get_idf_version();
    sw["arduino"] = ESP_ARDUINO_VERSION_STR;
    sw["compiler"] = __VERSION__;
    sw["built"] = __DATE__ " " __TIME__;
    sw["appKB"] = ESP.getSketchSize() / 1024;
    sw["bootCount"] = config::bootCount();
    sw["uptime"] = sysinfo::uptimeSeconds();
    sw["resetReason"] = sysinfo::resetReason();
    sw["tasks"] = uxTaskGetNumberOfTasks();
    sw["coredump"] = esp_core_dump_image_check() == ESP_OK;

    sysinfo::Heap h = sysinfo::heap();
    JsonObject mem = d["mem"].to<JsonObject>();
    mem["total"] = ESP.getHeapSize();
    mem["free"] = h.free;
    mem["min"] = h.minFree;
    mem["largest"] = h.largestBlock;

    JsonObject st = d["storage"].to<JsonObject>();
    st["fsUsed"] = LittleFS.usedBytes();
    st["fsTotal"] = LittleFS.totalBytes();
    nvs_stats_t ns;
    if (nvs_get_stats(nullptr, &ns) == ESP_OK) {
        st["nvsUsed"] = ns.used_entries;
        st["nvsTotal"] = ns.total_entries;
    }
    st["queue"] = queue::count();

    JsonObject n = d["net"].to<JsonObject>();
    n["connected"] = net::staConnected();
    if (net::staConnected()) {
        n["ssid"] = WiFi.SSID();
        n["bssid"] = WiFi.BSSIDstr();
        n["channel"] = WiFi.channel();
        n["rssi"] = WiFi.RSSI();
        n["ip"] = WiFi.localIP().toString();
        n["gateway"] = WiFi.gatewayIP().toString();
        n["subnet"] = WiFi.subnetMask().toString();
        n["dns"] = WiFi.dnsIP().toString();
    }
    n["hostname"] = config::get().hostname;
    n["ap"] = net::apActive();
    n["timeValid"] = net::timeValid();
    n["time"] = net::now();
    n["tz"] = config::get().tzName;
}

void apiUpdate(AsyncWebServerRequest* req) {
    update::Status s = update::status();
    JsonDocument d;
    d["current"] = kVersion;
    d["state"] = update::stateName(s.state);
    d["latest"] = s.latest;
    d["notesUrl"] = s.notesUrl;
    d["published"] = s.published;
    d["lastCheck"] = s.lastCheck;
    d["nextCheckIn"] = s.nextCheckIn;
    d["size"] = s.size;
    d["done"] = s.done;
    d["error"] = s.error;
    d["failedVersion"] = s.failedVersion;
    d["source"] = update::manifestUrl();
    d["installable"] = update::installable();
    d["updateCheck"] = config::get().updateCheck;
    d["autoUpdate"] = config::get().autoUpdate;
    sendJson(req, d);
}

void apiUpdateCheck(AsyncWebServerRequest* req) {
    if (!update::requestCheck()) return sendError(req, 409, "update busy");
    sendOk(req);
}

void apiUpdateInstall(AsyncWebServerRequest* req) {
    if (ota::busy()) return sendError(req, 409, "another update is running");
    if (ota::info().pendingVerify)
        return sendError(req, 409, "running firmware not confirmed yet, try again in a minute");
    if (!update::requestInstall()) return sendError(req, 409, "no newer release known");
    LOGI(TAG, "update installation requested from the web UI");
    sendOk(req);
}

void apiSystem(AsyncWebServerRequest* req) {
    JsonDocument d;
    const Config& c = config::get();
    d["tzName"] = c.tzName;
    d["tzPosix"] = c.tzPosix;
    d["logLevel"] = c.logLevel;
    d["version"] = kVersion;
    d["build"] = kBuild;
    d["env"] = kEnv;
    d["chip"] = sysinfo::chipModel();
    ota::Info oi = ota::info();
    JsonObject o = d["ota"].to<JsonObject>();
    o["running"] = oi.runningPartition;
    o["next"] = oi.nextPartition;
    o["maxSize"] = oi.maxSize;
    o["pendingVerify"] = oi.pendingVerify;
    o["rolledBack"] = oi.rolledBack;
    d["updateCheck"] = c.updateCheck;
    d["autoUpdate"] = c.autoUpdate;
    addSystemDetails(d);
    sendJson(req, d);
}

void apiSystemSave(AsyncWebServerRequest* req, JsonVariant& json) {
    Config& c = config::get();
    if (json["tzPosix"].is<const char*>()) {
        const char* tz = json["tzPosix"];
        if (!tz[0] || strlen(tz) >= sizeof c.tzPosix) return sendError(req, 400, "invalid time zone");
        copyStr(c.tzPosix, sizeof c.tzPosix, tz);
        copyStr(c.tzName, sizeof c.tzName, json["tzName"] | "");
        g_applyTz = true;
    }
    if (json["logLevel"].is<int>()) {
        int l = json["logLevel"];
        if (l < 0 || l > 5) return sendError(req, 400, "invalid log level");
        c.logLevel = static_cast<uint8_t>(l);
        log::setLevel(log::levelFromInt(l));
    }
    if (json["updateCheck"].is<bool>()) c.updateCheck = json["updateCheck"];
    if (json["autoUpdate"].is<bool>()) c.autoUpdate = json["autoUpdate"];
    config::save();
    sendOk(req);
}

void apiReboot(AsyncWebServerRequest* req) {
    LOGW(TAG, "reboot requested via web UI");
    g_rebootAt = millis() + 1000;
    sendOk(req);
}

void apiFactoryReset(AsyncWebServerRequest* req, JsonVariant& json) {
    if (strcmp(json["confirm"] | "", "RESET") != 0) return sendError(req, 400, "confirmation required");
    g_factoryReset = true;
    sendOk(req);
}

void apiExport(AsyncWebServerRequest* req) {
    bool secrets = req->hasParam("secrets") && req->getParam("secrets")->value() == "1";
    const Config& c = config::get();
    JsonDocument d;
    d["format"] = "scalebridge32-config";
    d["formatVersion"] = 1;
    d["firmware"] = kVersion;
    d["includesSecrets"] = secrets;
    JsonObject w = d["wifi"].to<JsonObject>();
    w["ssid"] = c.wifiSsid;
    if (secrets) w["password"] = c.wifiPass;
    d["hostname"] = c.hostname;
    JsonObject s = d["scale"].to<JsonObject>();
    s["mac"] = c.scaleMac;
    s["epoch"] = epochName(c.epoch);
    s["backfillDays"] = c.backfillDays;
    JsonObject t = d["time"].to<JsonObject>();
    t["tzName"] = c.tzName;
    t["tzPosix"] = c.tzPosix;
    d["logLevel"] = c.logLevel;
    JsonObject u = d["update"].to<JsonObject>();
    u["check"] = c.updateCheck;
    u["auto"] = c.autoUpdate;
    JsonArray a = d["persons"].to<JsonArray>();
    for (uint8_t p = 1; p <= bs44x::kMaxPersons; ++p) {
        JsonObject o = a.add<JsonObject>();
        o["id"] = p;
        o["name"] = c.persons[p - 1].name;
        o["enabled"] = c.persons[p - 1].enabled;
        if (secrets) {
            char tok[160];
            if (config::getToken(p, tok, sizeof tok)) o["token"] = tok;
            memset(tok, 0, sizeof tok);
        }
    }
    LOGI(TAG, "configuration exported%s", secrets ? " (including secrets)" : "");
    AsyncResponseStream* res = req->beginResponseStream("application/json");
    res->addHeader("Content-Disposition", "attachment; filename=\"scalebridge32-config.json\"");
    res->addHeader("Cache-Control", "no-store");
    serializeJsonPretty(d, *res);
    req->send(res);
}

void apiImport(AsyncWebServerRequest* req, JsonVariant& json) {
    if (strcmp(json["format"] | "", "scalebridge32-config") != 0)
        return sendError(req, 400, "not a ScaleBridge32 export");
    Config& c = config::get();
    if (json["wifi"]["ssid"].is<const char*>() && json["wifi"]["ssid"].as<const char*>()[0]) {
        copyStr(c.wifiSsid, sizeof c.wifiSsid, json["wifi"]["ssid"]);
        if (json["wifi"]["password"].is<const char*>())
            copyStr(c.wifiPass, sizeof c.wifiPass, json["wifi"]["password"]);
        g_wifiReconnect = true;
    }
    if (json["hostname"].is<const char*>() && validHostname(json["hostname"]))
        copyStr(c.hostname, sizeof c.hostname, json["hostname"]);
    if (json["scale"]["mac"].is<const char*>() && validMac(json["scale"]["mac"]))
        copyStr(c.scaleMac, sizeof c.scaleMac, json["scale"]["mac"]);
    if (json["scale"]["epoch"].is<const char*>()) c.epoch = epochFromString(json["scale"]["epoch"]);
    if (json["scale"]["backfillDays"].is<int>()) c.backfillDays = json["scale"]["backfillDays"];
    if (json["time"]["tzPosix"].is<const char*>()) {
        copyStr(c.tzPosix, sizeof c.tzPosix, json["time"]["tzPosix"]);
        copyStr(c.tzName, sizeof c.tzName, json["time"]["tzName"] | "");
        g_applyTz = true;
    }
    if (json["logLevel"].is<int>()) c.logLevel = json["logLevel"];
    if (json["update"]["check"].is<bool>()) c.updateCheck = json["update"]["check"];
    if (json["update"]["auto"].is<bool>()) c.autoUpdate = json["update"]["auto"];
    int tokens = 0;
    JsonArray persons = json["persons"].as<JsonArray>();
    for (JsonObject o : persons) {
        int p = o["id"] | 0;
        if (p < 1 || p > bs44x::kMaxPersons) continue;
        if (o["name"].is<const char*>()) copyStr(c.persons[p - 1].name, sizeof c.persons[p - 1].name, o["name"]);
        if (o["enabled"].is<bool>()) c.persons[p - 1].enabled = o["enabled"];
        if (o["token"].is<const char*>() && o["token"].as<const char*>()[0]) {
            config::setToken(p, o["token"]);
            uploader::tokenChanged(p);
            ++tokens;
        }
    }
    config::save();
    g_bleReload = true;
    LOGI(TAG, "configuration imported (%d token(s))", tokens);
    sendOk(req);
}

// ------------------------------------------------------------------ middleware
void authMiddleware(AsyncWebServerRequest* req, ArMiddlewareNext next) {
    const String& url = req->url();
    if (!url.startsWith("/api/")) return next();
    // CSRF protection: state-changing requests must carry our custom header,
    // which browsers do not send cross-origin without CORS approval.
    if (req->method() != HTTP_GET && !req->hasHeader("X-SB32")) {
        req->send(403, "application/json", "{\"ok\":false,\"error\":\"missing X-SB32 header\"}");
        return;
    }
    if (isPublic(url) || (!setupMode() && sessionValid(req))) return next();
    req->send(401, "application/json", "{\"ok\":false,\"error\":\"login required\"}");
}

// All API routes match exactly: the library's default matcher also accepts sub-paths, so
// "/api/persons" would otherwise swallow "/api/persons/check".
void onJson(const char* uri, ArJsonRequestHandlerFunction fn) {
    auto* h = new AsyncCallbackJsonWebHandler(AsyncURIMatcher::exact(uri), fn);
    h->setMethod(HTTP_POST);
    h->setMaxContentLength(4096);
    g_server.addHandler(h);
}

}  // namespace

bool authorized(AsyncWebServerRequest* req) {
    return req->hasHeader("X-SB32") && !setupMode() && sessionValid(req);
}

void begin() {
    g_server.addMiddleware(authMiddleware);

    g_server.on(AsyncURIMatcher::exact("/api/session"), HTTP_GET, apiSession);
    onJson("/api/login", apiLogin);
    g_server.on(AsyncURIMatcher::exact("/api/logout"), HTTP_POST, apiLogout);
    onJson("/api/setup", apiSetup);
    onJson("/api/password", apiPassword);
    g_server.on(AsyncURIMatcher::exact("/api/status"), HTTP_GET, apiStatus);
    g_server.on(AsyncURIMatcher::exact("/api/wifi/scan"), HTTP_GET | HTTP_POST, apiWifiScan);
    onJson("/api/wifi", apiWifiSave);
    g_server.on(AsyncURIMatcher::exact("/api/scale"), HTTP_GET, apiScale);
    onJson("/api/scale", apiScaleSave);
    g_server.on(AsyncURIMatcher::exact("/api/scale/discover"), HTTP_POST, apiScaleDiscover);
    g_server.on(AsyncURIMatcher::exact("/api/persons"), HTTP_GET, apiPersons);
    onJson("/api/persons", apiPersonSave);
    onJson("/api/persons/check", apiPersonCheck);
    onJson("/api/persons/test", apiPersonTest);
    g_server.on(AsyncURIMatcher::exact("/api/system"), HTTP_GET, apiSystem);
    onJson("/api/system", apiSystemSave);
    g_server.on(AsyncURIMatcher::exact("/api/reboot"), HTTP_POST, apiReboot);
    g_server.on(AsyncURIMatcher::exact("/api/update"), HTTP_GET, apiUpdate);
    g_server.on(AsyncURIMatcher::exact("/api/update/check"), HTTP_POST, apiUpdateCheck);
    g_server.on(AsyncURIMatcher::exact("/api/update/install"), HTTP_POST, apiUpdateInstall);
    onJson("/api/factory-reset", apiFactoryReset);
    g_server.on(AsyncURIMatcher::exact("/api/config/export"), HTTP_GET, apiExport);
    onJson("/api/config/import", apiImport);
    ota::registerWeb(g_server);

    g_events.onConnect([](AsyncEventSourceClient* client) {
        // send the buffered log as one message per line
        char buf[512];
        uint32_t pos = 0;
        size_t n;
        while ((n = log::read(pos, buf, sizeof buf - 1)) > 0) {
            buf[n] = 0;
            client->send(buf, "log", 0, 3000);
        }
    });
    g_events.authorizeConnect([](AsyncWebServerRequest* req) { return !setupMode() && sessionValid(req); });
    g_server.addHandler(&g_events);

    // well-known captive portal probes
    for (const char* probe : {"/generate_204", "/gen_204", "/hotspot-detect.html", "/connecttest.txt", "/ncsi.txt",
                              "/redirect", "/fwlink", "/library/test/success.html"}) {
        g_server.on(probe, HTTP_GET, [](AsyncWebServerRequest* req) {
            String url = String("http://") + net::apIp() + "/";
            req->redirect(url.c_str());
        });
    }
    g_server.onNotFound(onNotFound);
    g_server.begin();
    g_logPos = log::head();
    LOGI(TAG, "web server started");
}

void loop() {
    if (g_wifiReconnect) {
        g_wifiReconnect = false;
        net::reconnect();
    }
    if (g_bleReload) {
        g_bleReload = false;
        ble::reloadConfig();
    }
    if (g_applyTz) {
        g_applyTz = false;
        net::applyTimezone();
    }
    if (g_factoryReset) {
        g_factoryReset = false;
        config::factoryReset();
        queue::clear();
        g_rebootAt = millis() + 1500;
    }
    if (g_rebootAt && static_cast<int32_t>(millis() - g_rebootAt) >= 0) {
        LOGW(TAG, "restarting");
        delay(200);
        ESP.restart();
    }

    // live log: push new lines to connected browsers
    if (g_events.count() == 0) {
        g_logPos = log::head();
        return;
    }
    if (g_events.avgPacketsWaiting() > 8) return;  // slow client, try later
    char buf[512];
    size_t n = log::read(g_logPos, buf, sizeof buf - 1);
    if (n) {
        buf[n] = 0;
        g_events.send(buf, "log", 0, 3000);
    }
}

}  // namespace sb32::web
