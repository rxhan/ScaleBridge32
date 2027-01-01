#include "web/server.h"

#include <ArduinoJson.h>
#include <AsyncJson.h>
#include <ESPAsyncWebServer.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <esp_chip_info.h>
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
#include "net/mqtt.h"
#include "net/net.h"
#include "runalyze/uploader.h"
#include "storage/upload_queue.h"
#include "system/led.h"
#include "system/crash.h"
#include "system/log.h"
#include "system/ota.h"
#include "system/power.h"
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
volatile bool g_ledReload = false;
volatile bool g_applyTz = false;
volatile bool g_applyNtp = false;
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
        res->addHeader("Content-Security-Policy", a->csp);  // with hashes of the inlined blocks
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
    if (m.isBp()) {
        o["systolic"] = m.systolic;
        o["diastolic"] = m.diastolic;
        if (m.pulse) o["pulse"] = m.pulse;
        o["irregular"] = m.irregularPulse();
        return;
    }
    o["weight"] = m.weight10g / 100.0;
    if (m.hasFat()) o["fat"] = m.fatPermille / 10.0;
    if (m.hasWater()) o["water"] = m.waterPermille / 10.0;
    if (m.hasMuscle()) o["muscle"] = m.musclePermille / 10.0;
    if (m.hasBone()) o["bone"] = m.bone100g / 10.0;
    if (m.kcal) o["kcal"] = m.kcal;
}

void addPowerStatus(JsonObject o);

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
    b["bp"] = c.bpMac;
    b["bpLastContact"] = config::lastBpContact();
    if (ble::bpBattery() >= 0) b["bpBattery"] = ble::bpBattery();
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
    uploader::RecentMeasurement rec[uploader::kRecent];
    size_t n = uploader::recent(rec, uploader::kRecent);
    JsonArray arr = d["recent"].to<JsonArray>();
    JsonArray bpArr = d["recentBp"].to<JsonArray>();
    for (size_t i = 0; i < n; ++i) {
        JsonObject o = (rec[i].m.isBp() ? bpArr : arr).add<JsonObject>();
        addMeasurement(o, rec[i].m);
        o["status"] = rec[i].status;
        const char* name = (rec[i].m.person >= 1 && rec[i].m.person <= 8) ? c.persons[rec[i].m.person - 1].name : "";
        o["name"] = name;
    }
    addPowerStatus(d["power"].to<JsonObject>());
    mqtt::Status ms = mqtt::status();
    JsonObject mq = d["mqtt"].to<JsonObject>();
    mq["enabled"] = ms.enabled;
    mq["persistent"] = ms.persistent;
    mq["connected"] = ms.connected;
    mq["lastError"] = ms.lastError;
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

// "" -> 0 (unset); otherwise a dotted IPv4 address
bool parseIp(JsonVariant v, uint32_t& out) {
    if (v.isNull()) return true;  // not sent: keep
    const char* s = v.as<const char*>();
    if (!s) return false;
    if (!s[0]) {
        out = 0;
        return true;
    }
    IPAddress a;
    if (!a.fromString(s)) return false;
    out = static_cast<uint32_t>(a);
    return true;
}

String ipStr(uint32_t v) {
    return v ? IPAddress(v).toString() : String("");
}

bool validMask(uint32_t m) {
    IPAddress a(m);
    uint32_t h = (uint32_t(a[0]) << 24) | (uint32_t(a[1]) << 16) | (uint32_t(a[2]) << 8) | a[3];
    return h != 0 && ((~h + 1) & ~h) == 0;  // contiguous ones from the top: 255.255.255.0 etc.
}

void addNetDetails(JsonObject n) {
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
        IPAddress d2 = WiFi.dnsIP(1);
        if (static_cast<uint32_t>(d2)) n["dns2"] = d2.toString();
    }
    n["mac"] = WiFi.macAddress();
    n["hostname"] = config::get().hostname;
    n["ap"] = net::apActive();
    n["staticFallback"] = net::staticFallback();
    n["timeValid"] = net::timeValid();
    n["time"] = net::now();
    n["lastSync"] = net::lastTimeSync();
    n["tz"] = config::get().tzName;
}

void apiWifiGet(AsyncWebServerRequest* req) {
    const Config& c = config::get();
    JsonDocument d;
    d["ssid"] = c.wifiSsid;
    d["hostname"] = c.hostname;
    d["ipStatic"] = c.ipStatic;
    d["ip"] = ipStr(c.ipAddr);
    d["mask"] = ipStr(c.ipMask);
    d["gateway"] = ipStr(c.ipGateway);
    d["dns1"] = ipStr(c.dns1);
    d["dns2"] = ipStr(c.dns2);
    JsonArray ntp = d["ntp"].to<JsonArray>();
    for (const auto& s : c.ntp) ntp.add(s);
    addNetDetails(d["net"].to<JsonObject>());
    sendJson(req, d);
}

void apiWifiSave(AsyncWebServerRequest* req, JsonVariant& json) {
    Config& c = config::get();
    const char* host = json["hostname"] | c.hostname;
    if (!validHostname(host)) return sendError(req, 400, "invalid hostname");
    // IP settings: validate everything before changing anything
    bool ipStatic = json["ipStatic"] | c.ipStatic;
    uint32_t ip = c.ipAddr, mask = c.ipMask, gw = c.ipGateway, d1 = c.dns1, d2 = c.dns2;
    if (!parseIp(json["ip"], ip) || !parseIp(json["mask"], mask) || !parseIp(json["gateway"], gw) ||
        !parseIp(json["dns1"], d1) || !parseIp(json["dns2"], d2))
        return sendError(req, 400, "invalid IP address");
    if (ipStatic) {
        if (!ip || !gw || !validMask(mask))
            return sendError(req, 400, "fixed IP needs address, subnet mask and gateway");
        if ((ip & mask) != (gw & mask)) return sendError(req, 400, "gateway is not in the subnet");
    }
    if (!d1 && d2) return sendError(req, 400, "set the first DNS server first");
    JsonArray ntp = json["ntp"];
    if (ntp) {
        if (ntp.size() > 3) return sendError(req, 400, "at most 3 time servers");
        for (JsonVariant v : ntp) {
            const char* s = v | "";
            if (strlen(s) >= sizeof c.ntp[0] || strpbrk(s, " /\\:\"'"))
                return sendError(req, 400, "invalid time server");
        }
    }
    bool ipChanged = ipStatic != c.ipStatic || ip != c.ipAddr || mask != c.ipMask || gw != c.ipGateway ||
                     d1 != c.dns1 || d2 != c.dns2;
    c.ipStatic = ipStatic;
    c.ipAddr = ip;
    c.ipMask = mask;
    c.ipGateway = gw;
    c.dns1 = d1;
    c.dns2 = d2;
    if (ntp) {
        for (size_t i = 0; i < 3; ++i) copyStr(c.ntp[i], sizeof c.ntp[i], i < ntp.size() ? (ntp[i] | "") : "");
        g_applyNtp = true;
    }
    const char* ssid = json["ssid"] | "";
    if (ssid[0]) {
        copyStr(c.wifiSsid, sizeof c.wifiSsid, ssid);
        // keep the stored password if the field was left empty for the same network
        if (json["password"].is<const char*>() &&
            (json["password"].as<const char*>()[0] || json["clearPassword"] | false))
            copyStr(c.wifiPass, sizeof c.wifiPass, json["password"]);
    }
    bool hostChanged = strcmp(host, c.hostname) != 0;
    copyStr(c.hostname, sizeof c.hostname, host);
    config::save();
    // reconnect only if something of the connection changed (a reconnect drops this page briefly)
    if (ssid[0] || ipChanged || hostChanged) g_wifiReconnect = true;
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
    JsonObject bp = d["bp"].to<JsonObject>();
    bp["mac"] = c.bpMac;
    bp["person1"] = c.bpPerson[0];
    bp["person2"] = c.bpPerson[1];
    bp["lastContact"] = config::lastBpContact();
    if (ble::bpBattery() >= 0) bp["battery"] = ble::bpBattery();
    JsonArray names = d["persons"].to<JsonArray>();
    for (const PersonConfig& pc : c.persons) names.add(pc.name);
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
        o["bp"] = e.bp;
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
    if (mac[0] && strcasecmp(mac, c.bpMac) == 0)
        return sendError(req, 400, "address already used by the blood pressure monitor");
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

void lowerMac(char* dst, size_t cap, const char* mac) {
    copyStr(dst, cap, mac);
    for (char* p = dst; *p; ++p) *p = static_cast<char>(tolower(static_cast<unsigned char>(*p)));
}

// Blood pressure monitor: { mac, person1, person2 } (person 0 = ignore this user of the monitor)
void apiBpSave(AsyncWebServerRequest* req, JsonVariant& json) {
    Config& c = config::get();
    const char* mac = json["mac"] | c.bpMac;
    int p1 = json["person1"] | static_cast<int>(c.bpPerson[0]);
    int p2 = json["person2"] | static_cast<int>(c.bpPerson[1]);
    if (!validMac(mac)) return sendError(req, 400, "invalid MAC address");
    if (mac[0] && strcasecmp(mac, c.scaleMac) == 0) return sendError(req, 400, "address already used by the scale");
    if (p1 < 0 || p1 > bs44x::kMaxPersons || p2 < 0 || p2 > bs44x::kMaxPersons)
        return sendError(req, 400, "invalid person");
    if (strcasecmp(mac, c.bpMac) != 0) lowerMac(c.bpMac, sizeof c.bpMac, mac);
    c.bpPerson[0] = static_cast<uint8_t>(p1);
    c.bpPerson[1] = static_cast<uint8_t>(p2);
    config::save();
    g_bleReload = true;
    mqtt::reconfigure();  // Home Assistant entities depend on the assignment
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
        o["bpForbidden"] = t.bpForbidden;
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
    const crash::Report& cr = crash::report();
    sw["coredump"] = cr.present;
    if (cr.present) {
        JsonObject o = d["crash"].to<JsonObject>();
        o["time"] = cr.time;
        o["version"] = cr.version;
        o["build"] = cr.build;
        o["task"] = cr.task;
        o["elfSha"] = cr.elfSha;
        o["size"] = cr.size;
    }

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

// ------------------------------------------------------------------ API: power saving, LED
void scheduleHex(char out[2 * kScheduleBytes + 1]) {
    toHex(config::get().schedule, kScheduleBytes, out);
}

bool parseScheduleHex(const char* s, uint8_t out[kScheduleBytes]) {
    if (!s || strlen(s) != 2 * kScheduleBytes) return false;
    for (int i = 0; i < kScheduleBytes; ++i) {
        unsigned v;
        char b[3] = {s[2 * i], s[2 * i + 1], 0};
        if (!isxdigit(static_cast<unsigned char>(b[0])) || !isxdigit(static_cast<unsigned char>(b[1]))) return false;
        sscanf(b, "%2x", &v);
        out[i] = static_cast<uint8_t>(v);
    }
    return true;
}

void addPowerStatus(JsonObject o) {
    power::Status s = power::status();
    o["wake"] = power::wakeName(s.wake);
    o["scheduleActive"] = s.scheduleActive;
    o["slotAwake"] = s.slotAwake;
    o["sleepIn"] = s.sleepInS;
    o["nextWakeIn"] = s.nextWakeInS;
    o["wifiGrace"] = s.wifiGraceS;
    o["hold"] = s.holdReason ? s.holdReason : "";
    o["pinActive"] = s.pinActive;
    o["wifiOn"] = net::radioOn();
}

void apiPower(AsyncWebServerRequest* req) {
    const Config& c = config::get();
    JsonDocument d;
    d["scheduleEnabled"] = c.scheduleEnabled;
    char hex[2 * kScheduleBytes + 1];
    scheduleHex(hex);
    d["schedule"] = hex;
    d["wifiOff"] = c.wifiOff;
    d["wakePin"] = c.wakePin;
    d["wakeHigh"] = c.wakeHigh;
    d["wakeAwake"] = c.wakeAwakeS;
    d["wakeEvery"] = c.wakeEveryH;
    d["ledPin"] = c.ledPin;
    d["ledType"] = c.ledType == static_cast<uint8_t>(LedType::Rgb) ? "rgb" : "plain";
    d["ledActiveLow"] = c.ledActiveLow;
    d["ledMode"] = c.ledMode == static_cast<uint8_t>(LedMode::On)            ? "on"
                   : c.ledMode == static_cast<uint8_t>(LedMode::Measurement) ? "measurement"
                                                                             : "off";
    JsonArray pins = d["wakePins"].to<JsonArray>();
    for (int i = 0; i < GPIO_NUM_MAX; ++i)
        if (power::validWakePin(i)) pins.add(i);
    addPowerStatus(d["status"].to<JsonObject>());
    sendJson(req, d);
}

void apiPowerSave(AsyncWebServerRequest* req, JsonVariant& json) {
    Config& c = config::get();
    if (json["schedule"].is<const char*>() && !parseScheduleHex(json["schedule"], c.schedule))
        return sendError(req, 400, "invalid schedule");
    if (json["scheduleEnabled"].is<bool>()) c.scheduleEnabled = json["scheduleEnabled"];
    if (json["wifiOff"].is<bool>()) c.wifiOff = json["wifiOff"];
    if (json["wakePin"].is<int>()) {
        int pin = json["wakePin"];
        if (pin >= 0 && !power::validWakePin(pin)) return sendError(req, 400, "this GPIO cannot wake the chip");
        c.wakePin = static_cast<int8_t>(pin < 0 ? -1 : pin);
    }
    if (json["wakeHigh"].is<bool>()) c.wakeHigh = json["wakeHigh"];
    if (json["wakeAwake"].is<int>()) {
        int s = json["wakeAwake"];
        if (s < 30 || s > 3600) return sendError(req, 400, "awake time 30-3600 s");
        c.wakeAwakeS = static_cast<uint16_t>(s);
    }
    if (json["wakeEvery"].is<int>()) {
        int hrs = json["wakeEvery"];
        if (hrs < 1 || hrs > 24) return sendError(req, 400, "wake interval 1-24 h");
        c.wakeEveryH = static_cast<uint8_t>(hrs);
    }
    if (json["ledPin"].is<int>()) {
        int pin = json["ledPin"];
        if (pin >= GPIO_NUM_MAX) return sendError(req, 400, "invalid GPIO");
        c.ledPin = static_cast<int8_t>(pin < 0 ? -1 : pin);
    }
    if (json["ledType"].is<const char*>())
        c.ledType = static_cast<uint8_t>(strcmp(json["ledType"], "rgb") == 0 ? LedType::Rgb : LedType::Plain);
    if (json["ledActiveLow"].is<bool>()) c.ledActiveLow = json["ledActiveLow"];
    if (json["ledMode"].is<const char*>()) {
        const char* m = json["ledMode"];
        c.ledMode = static_cast<uint8_t>(!strcmp(m, "on")            ? LedMode::On
                                         : !strcmp(m, "measurement") ? LedMode::Measurement
                                                                     : LedMode::Off);
    }
    if (c.ledPin >= 0 && c.ledPin == c.wakePin) return sendError(req, 400, "LED and wake contact need different GPIOs");
    if (c.scheduleEnabled && c.wakePin < 0) {
        bool any = false;
        for (uint8_t b : c.schedule) any |= b != 0;
        if (!any) return sendError(req, 400, "no awake slot and no wake contact: the device would never wake up");
    }
    config::save();
    g_ledReload = true;
    sendOk(req);
}

// ------------------------------------------------------------------ API: MQTT
void apiMqtt(AsyncWebServerRequest* req) {
    const Config& c = config::get();
    JsonDocument d;
    d["enabled"] = c.mqttEnabled;
    d["host"] = c.mqttHost;
    d["port"] = c.mqttPort;
    d["tls"] = c.mqttTls;
    d["customCa"] = c.mqttCustomCa;
    d["hasCa"] = LittleFS.exists("/mqtt-ca.pem");
    d["user"] = c.mqttUser;
    d["hasPassword"] = config::hasSecret("mqpw");  // the password itself is never returned
    d["topic"] = c.mqttTopic;
    d["discovery"] = c.mqttDiscovery;
    d["discoveryPrefix"] = c.mqttDiscoveryPrefix;
    mqtt::Status s = mqtt::status();
    JsonObject st = d["status"].to<JsonObject>();
    st["connected"] = s.connected;
    st["persistent"] = s.persistent;
    st["published"] = s.published;
    st["lastPublish"] = s.lastPublish;
    st["lastError"] = s.lastError;
    st["testRunning"] = s.testRunning;
    st["testResult"] = s.testResult;
    sendJson(req, d);
}

bool validTopic(const char* t) {
    size_t n = strlen(t);
    if (!n || n >= 48 || t[0] == '/' || t[n - 1] == '/') return false;
    for (; *t; ++t)
        if (*t == '#' || *t == '+' || *t == ' ' || static_cast<uint8_t>(*t) < 0x21) return false;
    return true;
}

void apiMqttSave(AsyncWebServerRequest* req, JsonVariant& json) {
    Config& c = config::get();
    if (json["host"].is<const char*>()) {
        const char* h = json["host"];
        if (strlen(h) >= sizeof c.mqttHost || strchr(h, ' ') || strchr(h, '/'))
            return sendError(req, 400, "invalid host");
        copyStr(c.mqttHost, sizeof c.mqttHost, h);
    }
    if (json["port"].is<int>()) {
        int port = json["port"];
        if (port < 1 || port > 65535) return sendError(req, 400, "invalid port");
        c.mqttPort = static_cast<uint16_t>(port);
    }
    if (json["topic"].is<const char*>()) {
        if (!validTopic(json["topic"]))
            return sendError(req, 400, "invalid topic (no #, +, spaces, leading/trailing /)");
        copyStr(c.mqttTopic, sizeof c.mqttTopic, json["topic"]);
    }
    if (json["discoveryPrefix"].is<const char*>()) {
        if (!validTopic(json["discoveryPrefix"])) return sendError(req, 400, "invalid discovery prefix");
        copyStr(c.mqttDiscoveryPrefix, sizeof c.mqttDiscoveryPrefix, json["discoveryPrefix"]);
    }
    if (json["user"].is<const char*>()) copyStr(c.mqttUser, sizeof c.mqttUser, json["user"]);
    if (json["enabled"].is<bool>()) c.mqttEnabled = json["enabled"];
    if (json["tls"].is<bool>()) c.mqttTls = json["tls"];
    if (json["customCa"].is<bool>()) c.mqttCustomCa = json["customCa"];
    if (json["discovery"].is<bool>()) c.mqttDiscovery = json["discovery"];
    if (c.mqttEnabled && !c.mqttHost[0]) return sendError(req, 400, "host required");
    if (c.mqttTls && c.mqttCustomCa && !LittleFS.exists("/mqtt-ca.pem"))
        return sendError(req, 400, "upload the CA certificate first");
    // password: write-only; empty = keep, "clearPassword" removes it
    if (json["clearPassword"] | false) config::setSecret("mqpw", nullptr);
    if (json["password"].is<const char*>() && json["password"].as<const char*>()[0]) {
        if (strlen(json["password"]) > 95) return sendError(req, 400, "password too long");
        config::setSecret("mqpw", json["password"]);
    }
    config::save();
    mqtt::reconfigure();
    sendOk(req);
}

void apiMqttCa(AsyncWebServerRequest* req, JsonVariant& json) {
    if (json["remove"] | false) {
        LittleFS.remove("/mqtt-ca.pem");
        config::get().mqttCustomCa = false;
        config::save();
        mqtt::reconfigure();
        return sendOk(req);
    }
    const char* pem = json["pem"] | "";
    size_t n = strlen(pem);
    if (n < 100 || n > 6000 || !strstr(pem, "-----BEGIN CERTIFICATE-----"))
        return sendError(req, 400, "not a PEM certificate");
    File f = LittleFS.open("/mqtt-ca.pem", "w");
    if (!f || f.write(reinterpret_cast<const uint8_t*>(pem), n) != n) return sendError(req, 500, "write failed");
    f.close();
    LOGI(TAG, "MQTT CA certificate stored (%u bytes)", (unsigned)n);
    mqtt::reconfigure();
    sendOk(req);
}

void apiMqttTest(AsyncWebServerRequest* req) {
    if (!mqtt::requestTest()) return sendError(req, 409, "MQTT is not enabled or has no host");
    sendOk(req);
}

// ------------------------------------------------------------------ API key (for /api/v1)
void apiKeyGet(AsyncWebServerRequest* req) {
    JsonDocument d;
    d["exists"] = config::hasApiKey();
    sendJson(req, d);
}

void apiKeySave(AsyncWebServerRequest* req, JsonVariant& json) {
    const char* action = json["action"] | "";
    if (!strcmp(action, "revoke")) {
        config::setApiKey(nullptr);
        return sendOk(req);
    }
    if (strcmp(action, "create") != 0) return sendError(req, 400, "action must be create or revoke");
    char key[41] = "sb32_";
    for (int i = 0; i < 4; ++i) snprintf(key + 5 + 8 * i, 9, "%08lx", (unsigned long)esp_random());
    config::setApiKey(key);
    JsonDocument d;
    d["ok"] = true;
    d["key"] = key;  // shown exactly once
    sendJson(req, d);
    memset(key, 0, sizeof key);
}

// ------------------------------------------------------------------ REST API v1 (API key)
void apiV1Status(AsyncWebServerRequest* req) {
    const Config& c = config::get();
    JsonDocument d;
    d["version"] = kVersion;
    d["uptime"] = sysinfo::uptimeSeconds();
    d["time"] = net::now();
    JsonObject w = d["wifi"].to<JsonObject>();
    w["rssi"] = net::rssi();
    w["ip"] = net::ip();
    JsonObject b = d["scale"].to<JsonObject>();
    b["state"] = ble::stateName();
    b["lastContact"] = config::lastScaleContact();
    if (c.bpMac[0]) {
        JsonObject bp = d["bloodPressure"].to<JsonObject>();
        bp["lastContact"] = config::lastBpContact();
        if (ble::bpBattery() >= 0) bp["battery"] = ble::bpBattery();
    }
    uploader::Status us = uploader::status();
    JsonObject u = d["upload"].to<JsonObject>();
    u["queued"] = queue::count();
    u["uploaded"] = us.uploaded;
    u["failed"] = us.failed;
    u["lastSuccess"] = us.lastSuccess;
    u["lastHttp"] = us.lastHttp;
    addPowerStatus(d["power"].to<JsonObject>());
    mqtt::Status ms = mqtt::status();
    JsonObject m = d["mqtt"].to<JsonObject>();
    m["enabled"] = ms.enabled;
    m["connected"] = ms.connected;
    m["lastPublish"] = ms.lastPublish;
    JsonArray persons = d["persons"].to<JsonArray>();
    for (uint8_t p = 1; p <= bs44x::kMaxPersons; ++p) {
        if (!c.persons[p - 1].enabled) continue;
        JsonObject o = persons.add<JsonObject>();
        o["id"] = p;
        o["name"] = c.persons[p - 1].name;
    }
    sendJson(req, d);
}

void apiV1Measurements(AsyncWebServerRequest* req) {
    const Config& c = config::get();
    uploader::RecentMeasurement rec[uploader::kRecent];
    size_t n = uploader::recent(rec, uploader::kRecent);
    JsonDocument d;
    JsonArray arr = d["measurements"].to<JsonArray>();  // weighings only, as before
    JsonArray bpArr = d["bloodPressure"].to<JsonArray>();
    for (size_t i = 0; i < n; ++i) {
        uint8_t p = rec[i].m.person;
        if (p < 1 || p > bs44x::kMaxPersons || !c.persons[p - 1].enabled) continue;
        JsonObject o = (rec[i].m.isBp() ? bpArr : arr).add<JsonObject>();
        addMeasurement(o, rec[i].m);
        o["name"] = c.persons[p - 1].name;
        o["uploaded"] = rec[i].status == 1;
    }
    sendJson(req, d);
}

void apiV1Upload(AsyncWebServerRequest* req) {
    uploader::retryNow();
    sendOk(req);
}

void apiV1Reboot(AsyncWebServerRequest* req) {
    LOGW(TAG, "restart requested via API");
    g_rebootAt = millis() + 1000;
    sendOk(req);
}

bool apiKeyValid(AsyncWebServerRequest* req) {
    const char* key = nullptr;
    String v;
    if (req->hasHeader("Authorization")) {
        v = req->header("Authorization");
        if (v.startsWith("Bearer ")) key = v.c_str() + 7;
    } else if (req->hasHeader("X-Api-Key")) {
        v = req->header("X-Api-Key");
        key = v.c_str();
    }
    return key && config::checkApiKey(key);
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

void apiCoredump(AsyncWebServerRequest* req) {
    const crash::Report& cr = crash::report();
    if (!cr.present) return sendError(req, 404, "no crash report");
    AsyncWebServerResponse* res =
        req->beginResponse("application/octet-stream", cr.size,
                           [](uint8_t* buf, size_t max, size_t index) { return crash::read(index, buf, max); });
    char cd[112];
    snprintf(cd, sizeof cd, "attachment; filename=\"scalebridge32-crash-%s-%s-%s.bin\"", kEnv,
             cr.version[0] ? cr.version : "unknown", cr.elfSha);
    res->addHeader("Content-Disposition", cd);
    res->addHeader("Cache-Control", "no-store");
    req->send(res);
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
    JsonObject nw = d["network"].to<JsonObject>();
    nw["ipStatic"] = c.ipStatic;
    nw["ip"] = ipStr(c.ipAddr);
    nw["mask"] = ipStr(c.ipMask);
    nw["gateway"] = ipStr(c.ipGateway);
    nw["dns1"] = ipStr(c.dns1);
    nw["dns2"] = ipStr(c.dns2);
    JsonArray ntpA = nw["ntp"].to<JsonArray>();
    for (const auto& srv : c.ntp) ntpA.add(srv);
    JsonObject s = d["scale"].to<JsonObject>();
    s["mac"] = c.scaleMac;
    s["epoch"] = epochName(c.epoch);
    s["backfillDays"] = c.backfillDays;
    JsonObject bp = d["bloodPressure"].to<JsonObject>();
    bp["mac"] = c.bpMac;
    bp["person1"] = c.bpPerson[0];
    bp["person2"] = c.bpPerson[1];
    JsonObject t = d["time"].to<JsonObject>();
    t["tzName"] = c.tzName;
    t["tzPosix"] = c.tzPosix;
    d["logLevel"] = c.logLevel;
    JsonObject u = d["update"].to<JsonObject>();
    u["check"] = c.updateCheck;
    u["auto"] = c.autoUpdate;
    JsonObject pw = d["power"].to<JsonObject>();
    pw["scheduleEnabled"] = c.scheduleEnabled;
    char hex[2 * kScheduleBytes + 1];
    scheduleHex(hex);
    pw["schedule"] = hex;
    pw["wifiOff"] = c.wifiOff;
    pw["wakePin"] = c.wakePin;
    pw["wakeHigh"] = c.wakeHigh;
    pw["wakeAwake"] = c.wakeAwakeS;
    pw["wakeEvery"] = c.wakeEveryH;
    JsonObject ld = d["led"].to<JsonObject>();
    ld["pin"] = c.ledPin;
    ld["type"] = c.ledType;
    ld["activeLow"] = c.ledActiveLow;
    ld["mode"] = c.ledMode;
    JsonObject mq = d["mqtt"].to<JsonObject>();
    mq["enabled"] = c.mqttEnabled;
    mq["host"] = c.mqttHost;
    mq["port"] = c.mqttPort;
    mq["tls"] = c.mqttTls;
    mq["user"] = c.mqttUser;
    if (secrets) {
        char pass[96];
        if (config::getSecret("mqpw", pass, sizeof pass)) mq["password"] = pass;
        memset(pass, 0, sizeof pass);
    }
    mq["topic"] = c.mqttTopic;
    mq["discovery"] = c.mqttDiscovery;
    mq["discoveryPrefix"] = c.mqttDiscoveryPrefix;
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
    JsonObject nw = json["network"];
    if (nw) {
        uint32_t ip = c.ipAddr, mask = c.ipMask, gw = c.ipGateway, d1 = c.dns1, d2 = c.dns2;
        bool st = nw["ipStatic"] | false;
        if (parseIp(nw["ip"], ip) && parseIp(nw["mask"], mask) && parseIp(nw["gateway"], gw) &&
            parseIp(nw["dns1"], d1) && parseIp(nw["dns2"], d2) &&
            (!st || (ip && gw && validMask(mask) && (ip & mask) == (gw & mask)))) {
            c.ipStatic = st;
            c.ipAddr = ip;
            c.ipMask = mask;
            c.ipGateway = gw;
            c.dns1 = d1;
            c.dns2 = d2;
            g_wifiReconnect = true;
        }
        JsonArray ntp = nw["ntp"];
        if (ntp && ntp.size() <= 3) {
            for (size_t i = 0; i < 3; ++i) copyStr(c.ntp[i], sizeof c.ntp[i], i < ntp.size() ? (ntp[i] | "") : "");
            g_applyNtp = true;
        }
    }
    if (json["scale"]["mac"].is<const char*>() && validMac(json["scale"]["mac"]))
        copyStr(c.scaleMac, sizeof c.scaleMac, json["scale"]["mac"]);
    if (json["scale"]["epoch"].is<const char*>()) c.epoch = epochFromString(json["scale"]["epoch"]);
    if (json["scale"]["backfillDays"].is<int>()) c.backfillDays = json["scale"]["backfillDays"];
    JsonObject bp = json["bloodPressure"];
    if (bp) {
        if (bp["mac"].is<const char*>() && validMac(bp["mac"])) lowerMac(c.bpMac, sizeof c.bpMac, bp["mac"]);
        const char* keys[] = {"person1", "person2"};
        for (int i = 0; i < 2; ++i)
            if (bp[keys[i]].is<int>())
                c.bpPerson[i] = static_cast<uint8_t>(constrain(bp[keys[i]].as<int>(), 0, bs44x::kMaxPersons));
    }
    if (json["time"]["tzPosix"].is<const char*>()) {
        copyStr(c.tzPosix, sizeof c.tzPosix, json["time"]["tzPosix"]);
        copyStr(c.tzName, sizeof c.tzName, json["time"]["tzName"] | "");
        g_applyTz = true;
    }
    if (json["logLevel"].is<int>()) c.logLevel = json["logLevel"];
    if (json["update"]["check"].is<bool>()) c.updateCheck = json["update"]["check"];
    if (json["update"]["auto"].is<bool>()) c.autoUpdate = json["update"]["auto"];
    JsonObject pw = json["power"];
    if (pw) {
        if (pw["schedule"].is<const char*>()) parseScheduleHex(pw["schedule"], c.schedule);
        if (pw["scheduleEnabled"].is<bool>()) c.scheduleEnabled = pw["scheduleEnabled"];
        if (pw["wifiOff"].is<bool>()) c.wifiOff = pw["wifiOff"];
        if (pw["wakePin"].is<int>()) {
            int pin = pw["wakePin"];
            c.wakePin = static_cast<int8_t>(pin >= 0 && power::validWakePin(pin) ? pin : -1);
        }
        if (pw["wakeHigh"].is<bool>()) c.wakeHigh = pw["wakeHigh"];
        if (pw["wakeAwake"].is<int>()) c.wakeAwakeS = constrain(pw["wakeAwake"].as<int>(), 30, 3600);
        if (pw["wakeEvery"].is<int>()) c.wakeEveryH = constrain(pw["wakeEvery"].as<int>(), 1, 24);
    }
    JsonObject ld = json["led"];
    if (ld) {
        if (ld["pin"].is<int>()) c.ledPin = static_cast<int8_t>(constrain(ld["pin"].as<int>(), -1, GPIO_NUM_MAX - 1));
        if (ld["type"].is<int>()) c.ledType = ld["type"].as<int>() == 1 ? 1 : 0;
        if (ld["activeLow"].is<bool>()) c.ledActiveLow = ld["activeLow"];
        if (ld["mode"].is<int>()) c.ledMode = static_cast<uint8_t>(constrain(ld["mode"].as<int>(), 0, 2));
        g_ledReload = true;
    }
    JsonObject mq = json["mqtt"];
    if (mq) {
        if (mq["host"].is<const char*>()) copyStr(c.mqttHost, sizeof c.mqttHost, mq["host"]);
        if (mq["port"].is<int>()) c.mqttPort = static_cast<uint16_t>(constrain(mq["port"].as<int>(), 1, 65535));
        if (mq["tls"].is<bool>()) c.mqttTls = mq["tls"];
        if (mq["user"].is<const char*>()) copyStr(c.mqttUser, sizeof c.mqttUser, mq["user"]);
        if (mq["password"].is<const char*>() && mq["password"].as<const char*>()[0])
            config::setSecret("mqpw", mq["password"]);
        if (mq["topic"].is<const char*>() && validTopic(mq["topic"]))
            copyStr(c.mqttTopic, sizeof c.mqttTopic, mq["topic"]);
        if (mq["discovery"].is<bool>()) c.mqttDiscovery = mq["discovery"];
        if (mq["discoveryPrefix"].is<const char*>() && validTopic(mq["discoveryPrefix"]))
            copyStr(c.mqttDiscoveryPrefix, sizeof c.mqttDiscoveryPrefix, mq["discoveryPrefix"]);
        if (mq["enabled"].is<bool>()) c.mqttEnabled = mq["enabled"].as<bool>() && c.mqttHost[0];
        c.mqttCustomCa = false;  // the CA file is not part of the export
        mqtt::reconfigure();
    }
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
    // a request over the home network proves that the IP settings work (static IP safety net)
    if (!net::apActive() || req->client()->localIP().toString() != net::apIp()) net::noteWebAccess();
    if (url.startsWith("/api/v1/")) {
        // REST API: API key instead of the session cookie (no cookie, so no CSRF header needed).
        // Its use does not keep Wi-Fi on in Wi-Fi-off mode, unlike the web UI.
        if (apiKeyValid(req)) return next();
        LOGW(TAG, "API request with invalid key from %s", req->client()->remoteIP().toString().c_str());
        req->send(401, "application/json", "{\"ok\":false,\"error\":\"invalid API key\"}");
        return;
    }
    if (!url.startsWith("/api/")) {
        power::webActivity();  // page and assets of the web UI
        return next();
    }
    // CSRF protection: state-changing requests must carry our custom header,
    // which browsers do not send cross-origin without CORS approval.
    if (req->method() != HTTP_GET && !req->hasHeader("X-SB32")) {
        req->send(403, "application/json", "{\"ok\":false,\"error\":\"missing X-SB32 header\"}");
        return;
    }
    if (!setupMode() && sessionValid(req)) {
        power::webActivity();  // keeps Wi-Fi on for another 5 minutes in Wi-Fi-off mode
        return next();
    }
    if (isPublic(url)) return next();
    req->send(401, "application/json", "{\"ok\":false,\"error\":\"login required\"}");
}

// All API routes match exactly: the library's default matcher also accepts sub-paths, so
// "/api/persons" would otherwise swallow "/api/persons/check".
void onJson(const char* uri, ArJsonRequestHandlerFunction fn, size_t maxLen = 4096) {
    auto* h = new AsyncCallbackJsonWebHandler(AsyncURIMatcher::exact(uri), fn);
    h->setMethod(HTTP_POST);
    h->setMaxContentLength(maxLen);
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
    g_server.on(AsyncURIMatcher::exact("/api/wifi"), HTTP_GET, apiWifiGet);
    onJson("/api/wifi", apiWifiSave);
    g_server.on(AsyncURIMatcher::exact("/api/scale"), HTTP_GET, apiScale);
    onJson("/api/scale", apiScaleSave);
    onJson("/api/bp", apiBpSave);
    g_server.on(AsyncURIMatcher::exact("/api/scale/discover"), HTTP_POST, apiScaleDiscover);
    g_server.on(AsyncURIMatcher::exact("/api/persons"), HTTP_GET, apiPersons);
    onJson("/api/persons", apiPersonSave);
    onJson("/api/persons/check", apiPersonCheck);
    onJson("/api/persons/test", apiPersonTest);
    g_server.on(AsyncURIMatcher::exact("/api/system"), HTTP_GET, apiSystem);
    onJson("/api/system", apiSystemSave);
    g_server.on(AsyncURIMatcher::exact("/api/coredump"), HTTP_GET, apiCoredump);
    onJson("/api/power", apiPowerSave);
    onJson("/api/mqtt", apiMqttSave);
    onJson("/api/mqtt/ca", apiMqttCa, 8192);
    onJson("/api/apikey", apiKeySave);
    g_server.on(AsyncURIMatcher::exact("/api/reboot"), HTTP_POST, apiReboot);
    g_server.on(AsyncURIMatcher::exact("/api/power"), HTTP_GET, apiPower);
    g_server.on(AsyncURIMatcher::exact("/api/mqtt"), HTTP_GET, apiMqtt);
    g_server.on(AsyncURIMatcher::exact("/api/mqtt/test"), HTTP_POST, apiMqttTest);
    g_server.on(AsyncURIMatcher::exact("/api/apikey"), HTTP_GET, apiKeyGet);
    g_server.on(AsyncURIMatcher::exact("/api/v1/status"), HTTP_GET, apiV1Status);
    g_server.on(AsyncURIMatcher::exact("/api/v1/measurements"), HTTP_GET, apiV1Measurements);
    g_server.on(AsyncURIMatcher::exact("/api/v1/upload"), HTTP_POST, apiV1Upload);
    g_server.on(AsyncURIMatcher::exact("/api/v1/reboot"), HTTP_POST, apiV1Reboot);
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
    if (g_applyNtp) {
        g_applyNtp = false;
        net::applyTimeServers();
    }
    if (g_ledReload) {
        g_ledReload = false;
        led::reconfigure();
    }
    if (g_factoryReset) {
        g_factoryReset = false;
        config::factoryReset();
        crash::erase();  // may contain remains of secrets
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
