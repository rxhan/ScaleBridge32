#include "config/config.h"

#include <Preferences.h>
#include <esp_random.h>
#include <mbedtls/sha256.h>
#include <string.h>

#include "system/log.h"

#if __has_include("secrets.h")
#include "secrets.h"
#define SB32_HAVE_SECRETS 1
#endif

namespace sb32::config {
namespace {

const char* TAG = "cfg";
const char* NS_CFG = "sb32";
const char* NS_TOK = "sb32tok";
const char* NS_ST = "sb32st";
uint32_t g_boots = 0;
Config g_cfg;

void copy(char* dst, size_t cap, const char* src) {
    strncpy(dst, src ? src : "", cap - 1);
    dst[cap - 1] = 0;
}

void setDefaults(Config& c) {
    memset(&c, 0, sizeof c);
    copy(c.hostname, sizeof c.hostname, "scalebridge32");
    copy(c.ntp[0], sizeof c.ntp[0], "pool.ntp.org");
    copy(c.ntp[1], sizeof c.ntp[1], "time.cloudflare.com");
    copy(c.ntp[2], sizeof c.ntp[2], "time.google.com");
    c.epoch = static_cast<uint8_t>(bs44x::Epoch::Auto);
    c.detectedEpoch = static_cast<uint8_t>(bs44x::Epoch::Auto);
    c.backfillDays = 7;
    c.bpPerson[0] = 1;
    c.bpPerson[1] = 2;
    copy(c.tzName, sizeof c.tzName, "Europe/Berlin");
    copy(c.tzPosix, sizeof c.tzPosix, "CET-1CEST,M3.5.0,M10.5.0/3");
    c.logLevel = 3;  // info
    c.updateCheck = true;
    c.autoUpdate = false;
    for (uint8_t i = 0; i < bs44x::kMaxPersons; ++i) {
        c.persons[i].enabled = false;
        snprintf(c.persons[i].name, sizeof c.persons[i].name, "Person %u", i + 1);
    }
    memset(c.schedule, 0xFF, sizeof c.schedule);  // always awake
    c.wakePin = -1;
    c.wakeAwakeS = 120;
    c.wakeEveryH = 6;
#if defined(CONFIG_IDF_TARGET_ESP32C3)
    c.ledPin = 8;  // blue LED of the common C3 SuperMini / DevKitM boards (active low)
    c.ledActiveLow = true;
#elif defined(CONFIG_IDF_TARGET_ESP32S3)
    c.ledPin = 48;  // RGB LED of the ESP32-S3-DevKitC-1 v1.0 (v1.1: GPIO 38)
    c.ledType = static_cast<uint8_t>(LedType::Rgb);
#else
    c.ledPin = 2;  // blue LED of most ESP32 DevKit boards
#endif
    c.ledMode = static_cast<uint8_t>(LedMode::Off);
    c.mqttPort = 1883;
    copy(c.mqttTopic, sizeof c.mqttTopic, "scalebridge32");
    c.mqttDiscovery = true;
    copy(c.mqttDiscoveryPrefix, sizeof c.mqttDiscoveryPrefix, "homeassistant");
}

void tokenKey(uint8_t person, char key[6]) {
    snprintf(key, 6, "t%u", person);
}

void hashPassword(const char* salt, const char* pw, char outHex[65]) {
    uint8_t digest[32];
    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
    mbedtls_sha256_starts(&ctx, 0);
    mbedtls_sha256_update(&ctx, reinterpret_cast<const uint8_t*>(salt), strlen(salt));
    mbedtls_sha256_update(&ctx, reinterpret_cast<const uint8_t*>(pw), strlen(pw));
    mbedtls_sha256_finish(&ctx, digest);
    mbedtls_sha256_free(&ctx);
    for (int i = 0; i < 32; ++i) sprintf(outHex + 2 * i, "%02x", digest[i]);
    outHex[64] = 0;
}

}  // namespace

void begin() {
    setDefaults(g_cfg);
    Preferences p;
    // make sure all namespaces exist, read-only opens fail (and log) otherwise
    for (const char* ns : {NS_CFG, NS_TOK, NS_ST}) {
        if (p.begin(ns, false)) p.end();
    }
    if (p.begin(NS_CFG, true)) {
        if (p.isKey("ssid")) p.getString("ssid", g_cfg.wifiSsid, sizeof g_cfg.wifiSsid);
        if (p.isKey("wpass")) p.getString("wpass", g_cfg.wifiPass, sizeof g_cfg.wifiPass);
        if (p.isKey("host")) p.getString("host", g_cfg.hostname, sizeof g_cfg.hostname);
        g_cfg.ipStatic = p.getBool("ipst", false);
        g_cfg.ipAddr = p.getULong("ip", 0);
        g_cfg.ipMask = p.getULong("ipmask", 0);
        g_cfg.ipGateway = p.getULong("ipgw", 0);
        g_cfg.dns1 = p.getULong("dns1", 0);
        g_cfg.dns2 = p.getULong("dns2", 0);
        if (p.isKey("ntp1")) p.getString("ntp1", g_cfg.ntp[0], sizeof g_cfg.ntp[0]);
        if (p.isKey("ntp2")) p.getString("ntp2", g_cfg.ntp[1], sizeof g_cfg.ntp[1]);
        if (p.isKey("ntp3")) p.getString("ntp3", g_cfg.ntp[2], sizeof g_cfg.ntp[2]);
        if (p.isKey("asalt")) p.getString("asalt", g_cfg.adminSalt, sizeof g_cfg.adminSalt);
        if (p.isKey("ahash")) p.getString("ahash", g_cfg.adminHash, sizeof g_cfg.adminHash);
        if (p.isKey("smac")) p.getString("smac", g_cfg.scaleMac, sizeof g_cfg.scaleMac);
        g_cfg.epoch = p.getUChar("epoch", g_cfg.epoch);
        g_cfg.detectedEpoch = p.getUChar("depoch", g_cfg.detectedEpoch);
        g_cfg.backfillDays = p.getUShort("backfill", g_cfg.backfillDays);
        if (p.isKey("bmac")) p.getString("bmac", g_cfg.bpMac, sizeof g_cfg.bpMac);
        g_cfg.bpPerson[0] = p.getUChar("bp1", g_cfg.bpPerson[0]);
        g_cfg.bpPerson[1] = p.getUChar("bp2", g_cfg.bpPerson[1]);
        for (uint8_t& bpP : g_cfg.bpPerson)
            if (bpP > bs44x::kMaxPersons) bpP = 0;
        if (p.isKey("tzn")) p.getString("tzn", g_cfg.tzName, sizeof g_cfg.tzName);
        if (p.isKey("tzp")) p.getString("tzp", g_cfg.tzPosix, sizeof g_cfg.tzPosix);
        g_cfg.logLevel = p.getUChar("log", g_cfg.logLevel);
        g_cfg.updateCheck = p.getBool("updchk", g_cfg.updateCheck);
        g_cfg.autoUpdate = p.getBool("updauto", g_cfg.autoUpdate);
        for (uint8_t i = 0; i < bs44x::kMaxPersons; ++i) {
            char k[6];
            snprintf(k, sizeof k, "pe%u", i + 1);
            g_cfg.persons[i].enabled = p.getBool(k, false);
            snprintf(k, sizeof k, "pn%u", i + 1);
            if (p.isKey(k)) p.getString(k, g_cfg.persons[i].name, sizeof g_cfg.persons[i].name);
        }
        g_cfg.scheduleEnabled = p.getBool("sched_on", false);
        if (p.isKey("sched") && p.getBytesLength("sched") == sizeof g_cfg.schedule)
            p.getBytes("sched", g_cfg.schedule, sizeof g_cfg.schedule);
        g_cfg.wifiOff = p.getBool("wifioff", false);
        g_cfg.wakePin = p.getChar("wpin", g_cfg.wakePin);
        g_cfg.wakeHigh = p.getBool("whigh", false);
        g_cfg.wakeAwakeS = p.getUShort("wawake", g_cfg.wakeAwakeS);
        g_cfg.wakeEveryH = p.getUChar("wevery", g_cfg.wakeEveryH);
        if (g_cfg.wakeEveryH < 1 || g_cfg.wakeEveryH > 24) g_cfg.wakeEveryH = 6;
        g_cfg.ledPin = p.getChar("lpin", g_cfg.ledPin);
        g_cfg.ledType = p.getUChar("ltype", g_cfg.ledType);
        g_cfg.ledActiveLow = p.getBool("llow", g_cfg.ledActiveLow);
        g_cfg.ledMode = p.getUChar("lmode", g_cfg.ledMode);
        g_cfg.mqttEnabled = p.getBool("mq_on", false);
        if (p.isKey("mq_host")) p.getString("mq_host", g_cfg.mqttHost, sizeof g_cfg.mqttHost);
        g_cfg.mqttPort = p.getUShort("mq_port", g_cfg.mqttPort);
        g_cfg.mqttTls = p.getBool("mq_tls", false);
        g_cfg.mqttCustomCa = p.getBool("mq_ca", false);
        if (p.isKey("mq_user")) p.getString("mq_user", g_cfg.mqttUser, sizeof g_cfg.mqttUser);
        if (p.isKey("mq_topic")) p.getString("mq_topic", g_cfg.mqttTopic, sizeof g_cfg.mqttTopic);
        g_cfg.mqttDiscovery = p.getBool("mq_disc", g_cfg.mqttDiscovery);
        if (p.isKey("mq_dpre")) p.getString("mq_dpre", g_cfg.mqttDiscoveryPrefix, sizeof g_cfg.mqttDiscoveryPrefix);
        p.end();
    }
#ifdef SB32_HAVE_SECRETS
    // development defaults, only where NVS holds nothing
    bool applied = false;
    if (!g_cfg.wifiSsid[0] && SB32_DEV_WIFI_SSID[0]) {
        copy(g_cfg.wifiSsid, sizeof g_cfg.wifiSsid, SB32_DEV_WIFI_SSID);
        copy(g_cfg.wifiPass, sizeof g_cfg.wifiPass, SB32_DEV_WIFI_PASS);
        applied = true;
    }
    if (!g_cfg.scaleMac[0] && SB32_DEV_SCALE_MAC[0]) {
        copy(g_cfg.scaleMac, sizeof g_cfg.scaleMac, SB32_DEV_SCALE_MAC);
        applied = true;
    }
    if (!hasAdminPassword() && SB32_DEV_ADMIN_PASSWORD[0]) {
        setAdminPassword(SB32_DEV_ADMIN_PASSWORD);
        applied = true;
    }
    if (!hasToken(1) && SB32_DEV_RUNALYZE_TOKEN_P1[0]) {
        setToken(1, SB32_DEV_RUNALYZE_TOKEN_P1);
        g_cfg.persons[0].enabled = true;
        applied = true;
    }
    if (applied) LOGW(TAG, "development defaults from secrets.h applied where NVS was empty");
#endif
    {
        Preferences st;
        if (st.begin(NS_ST, false)) {
            g_boots = st.getULong("boots", 0) + 1;
            st.putULong("boots", g_boots);
            st.end();
        }
    }
    LOGI(TAG, "loaded: wifi=%s scale=%s epoch=%u/%u", g_cfg.wifiSsid[0] ? "set" : "none",
         g_cfg.scaleMac[0] ? g_cfg.scaleMac : "-", g_cfg.epoch, g_cfg.detectedEpoch);
}

Config& get() {
    return g_cfg;
}

bool save() {
    Preferences p;
    if (!p.begin(NS_CFG, false)) {
        LOGE(TAG, "NVS open failed");
        return false;
    }
    p.putString("ssid", g_cfg.wifiSsid);
    p.putString("wpass", g_cfg.wifiPass);
    p.putString("host", g_cfg.hostname);
    p.putBool("ipst", g_cfg.ipStatic);
    p.putULong("ip", g_cfg.ipAddr);
    p.putULong("ipmask", g_cfg.ipMask);
    p.putULong("ipgw", g_cfg.ipGateway);
    p.putULong("dns1", g_cfg.dns1);
    p.putULong("dns2", g_cfg.dns2);
    p.putString("ntp1", g_cfg.ntp[0]);
    p.putString("ntp2", g_cfg.ntp[1]);
    p.putString("ntp3", g_cfg.ntp[2]);
    p.putString("asalt", g_cfg.adminSalt);
    p.putString("ahash", g_cfg.adminHash);
    p.putString("smac", g_cfg.scaleMac);
    p.putUChar("epoch", g_cfg.epoch);
    p.putUChar("depoch", g_cfg.detectedEpoch);
    p.putUShort("backfill", g_cfg.backfillDays);
    p.putString("bmac", g_cfg.bpMac);
    p.putUChar("bp1", g_cfg.bpPerson[0]);
    p.putUChar("bp2", g_cfg.bpPerson[1]);
    p.putString("tzn", g_cfg.tzName);
    p.putString("tzp", g_cfg.tzPosix);
    p.putUChar("log", g_cfg.logLevel);
    p.putBool("updchk", g_cfg.updateCheck);
    p.putBool("updauto", g_cfg.autoUpdate);
    for (uint8_t i = 0; i < bs44x::kMaxPersons; ++i) {
        char k[6];
        snprintf(k, sizeof k, "pe%u", i + 1);
        p.putBool(k, g_cfg.persons[i].enabled);
        snprintf(k, sizeof k, "pn%u", i + 1);
        p.putString(k, g_cfg.persons[i].name);
    }
    p.putBool("sched_on", g_cfg.scheduleEnabled);
    p.putBytes("sched", g_cfg.schedule, sizeof g_cfg.schedule);
    p.putBool("wifioff", g_cfg.wifiOff);
    p.putChar("wpin", g_cfg.wakePin);
    p.putBool("whigh", g_cfg.wakeHigh);
    p.putUShort("wawake", g_cfg.wakeAwakeS);
    p.putUChar("wevery", g_cfg.wakeEveryH);
    p.putChar("lpin", g_cfg.ledPin);
    p.putUChar("ltype", g_cfg.ledType);
    p.putBool("llow", g_cfg.ledActiveLow);
    p.putUChar("lmode", g_cfg.ledMode);
    p.putBool("mq_on", g_cfg.mqttEnabled);
    p.putString("mq_host", g_cfg.mqttHost);
    p.putUShort("mq_port", g_cfg.mqttPort);
    p.putBool("mq_tls", g_cfg.mqttTls);
    p.putBool("mq_ca", g_cfg.mqttCustomCa);
    p.putString("mq_user", g_cfg.mqttUser);
    p.putString("mq_topic", g_cfg.mqttTopic);
    p.putBool("mq_disc", g_cfg.mqttDiscovery);
    p.putString("mq_dpre", g_cfg.mqttDiscoveryPrefix);
    p.end();
    LOGI(TAG, "configuration saved");
    return true;
}

void factoryReset() {
    Preferences p;
    for (const char* ns : {NS_CFG, NS_TOK, NS_ST}) {
        if (p.begin(ns, false)) {
            p.clear();
            p.end();
        }
    }
    setDefaults(g_cfg);
    LOGW(TAG, "factory reset: all settings, tokens and state erased");
}

bool hasWifi() {
    return g_cfg.wifiSsid[0] != 0;
}
bool hasAdminPassword() {
    return g_cfg.adminHash[0] != 0;
}

void setAdminPassword(const char* pw) {
    uint32_t r[2] = {esp_random(), esp_random()};
    snprintf(g_cfg.adminSalt, sizeof g_cfg.adminSalt, "%08lx%08lx", (unsigned long)r[0], (unsigned long)r[1]);
    hashPassword(g_cfg.adminSalt, pw, g_cfg.adminHash);
}

bool checkAdminPassword(const char* pw) {
    if (!hasAdminPassword() || !pw) return false;
    char h[65];
    hashPassword(g_cfg.adminSalt, pw, h);
    // constant-time compare
    uint8_t diff = 0;
    for (int i = 0; i < 64; ++i) diff |= static_cast<uint8_t>(h[i] ^ g_cfg.adminHash[i]);
    return diff == 0;
}

bool hasToken(uint8_t person) {
    if (person < 1 || person > bs44x::kMaxPersons) return false;
    Preferences p;
    if (!p.begin(NS_TOK, true)) return false;
    char k[6];
    tokenKey(person, k);
    bool has = p.isKey(k) && p.getString(k, String()).length() > 0;
    p.end();
    return has;
}

bool getToken(uint8_t person, char* out, size_t cap) {
    if (person < 1 || person > bs44x::kMaxPersons || cap == 0) return false;
    out[0] = 0;
    Preferences p;
    if (!p.begin(NS_TOK, true)) return false;
    char k[6];
    tokenKey(person, k);
    size_t n = p.isKey(k) ? p.getString(k, out, cap) : 0;
    p.end();
    return n > 0 && out[0];
}

bool setToken(uint8_t person, const char* token) {
    if (person < 1 || person > bs44x::kMaxPersons) return false;
    Preferences p;
    if (!p.begin(NS_TOK, false)) return false;
    char k[6];
    tokenKey(person, k);
    if (token && token[0]) {
        p.putString(k, token);
        LOGI(TAG, "token for person %u stored", person);
    } else {
        p.remove(k);
        LOGI(TAG, "token for person %u removed", person);
    }
    p.end();
    return true;
}

bool hasSecret(const char* key) {
    Preferences p;
    if (!p.begin(NS_TOK, true)) return false;
    bool has = p.isKey(key) && p.getString(key, String()).length() > 0;
    p.end();
    return has;
}

bool getSecret(const char* key, char* out, size_t cap) {
    if (!cap) return false;
    out[0] = 0;
    Preferences p;
    if (!p.begin(NS_TOK, true)) return false;
    size_t n = p.isKey(key) ? p.getString(key, out, cap) : 0;
    p.end();
    return n > 0 && out[0];
}

bool setSecret(const char* key, const char* value) {
    Preferences p;
    if (!p.begin(NS_TOK, false)) return false;
    if (value && value[0])
        p.putString(key, value);
    else if (p.isKey(key))
        p.remove(key);
    p.end();
    return true;
}

bool hasApiKey() {
    return hasSecret("apik");
}

void setApiKey(const char* key) {
    if (!key || !key[0]) {
        setSecret("apik", nullptr);
        LOGI(TAG, "API key revoked");
        return;
    }
    uint32_t r[2] = {esp_random(), esp_random()};
    char salt[17], hash[65], stored[17 + 65];
    snprintf(salt, sizeof salt, "%08lx%08lx", (unsigned long)r[0], (unsigned long)r[1]);
    hashPassword(salt, key, hash);
    snprintf(stored, sizeof stored, "%s:%s", salt, hash);
    setSecret("apik", stored);
    LOGI(TAG, "API key created");
}

bool checkApiKey(const char* key) {
    if (!key || !key[0]) return false;
    char stored[17 + 65];
    if (!getSecret("apik", stored, sizeof stored) || strlen(stored) != 16 + 1 + 64) return false;
    stored[16] = 0;
    char h[65];
    hashPassword(stored, key, h);
    uint8_t diff = 0;
    for (int i = 0; i < 64; ++i) diff |= static_cast<uint8_t>(h[i] ^ stored[17 + i]);
    return diff == 0;
}

bool scheduleSlot(uint8_t weekday, uint8_t slot) {
    if (weekday > 6 || slot >= kSlotsPerDay) return true;
    unsigned bit = weekday * kSlotsPerDay + slot;
    return (g_cfg.schedule[bit / 8] >> (bit % 8)) & 1;
}

bs44x::Epoch effectiveEpoch(const char* advertisedName) {
    auto e = static_cast<bs44x::Epoch>(g_cfg.epoch);
    if (e != bs44x::Epoch::Auto) return e;
    e = static_cast<bs44x::Epoch>(g_cfg.detectedEpoch);
    if (e != bs44x::Epoch::Auto) return e;
    e = bs44x::epochFromName(advertisedName);
    if (e != bs44x::Epoch::Auto) return e;
    return bs44x::Epoch::Y2010;  // BS444 default per keptenkurk/BS440 and openScale
}

void setDetectedEpoch(bs44x::Epoch e) {
    if (static_cast<uint8_t>(e) == g_cfg.detectedEpoch || e == bs44x::Epoch::Auto) return;
    g_cfg.detectedEpoch = static_cast<uint8_t>(e);
    Preferences p;
    if (p.begin(NS_CFG, false)) {
        p.putUChar("depoch", g_cfg.detectedEpoch);
        p.end();
    }
    LOGI(TAG, "detected scale epoch: %s", e == bs44x::Epoch::Unix ? "unix" : "2010");
}

namespace {

uint32_t readState(const char* key) {
    Preferences p;
    if (!p.begin(NS_ST, true)) return 0;
    uint32_t v = p.getULong(key, 0);
    p.end();
    return v;
}

void writeState(const char* key, uint32_t v) {
    Preferences p;
    if (!p.begin(NS_ST, false)) return;
    p.putULong(key, v);
    p.end();
}

void queuedKey(uint8_t person, Kind kind, char k[6]) {
    snprintf(k, 6, "%c%u", kind == Kind::BloodPressure ? 'b' : 'q', person);
}

}  // namespace

uint32_t lastQueued(uint8_t person, Kind kind) {
    char k[6];
    queuedKey(person, kind, k);
    return readState(k);
}

void setLastQueued(uint8_t person, uint32_t ts, Kind kind) {
    char k[6];
    queuedKey(person, kind, k);
    writeState(k, ts);
}

uint32_t lastScaleContact() {
    return readState("contact");
}

void setLastScaleContact(uint32_t ts) {
    writeState("contact", ts);
}

uint32_t lastBpContact() {
    return readState("bpcontact");
}

void setLastBpContact(uint32_t ts) {
    writeState("bpcontact", ts);
}

void getUpdateState(char* pending, size_t pendingCap, char* failed, size_t failedCap) {
    pending[0] = failed[0] = 0;
    Preferences p;
    if (!p.begin(NS_ST, true)) return;
    if (p.isKey("upend")) p.getString("upend", pending, pendingCap);
    if (p.isKey("ufail")) p.getString("ufail", failed, failedCap);
    p.end();
}

void setUpdateState(const char* pending, const char* failed) {
    Preferences p;
    if (!p.begin(NS_ST, false)) return;
    p.putString("upend", pending ? pending : "");
    p.putString("ufail", failed ? failed : "");
    p.end();
}

uint32_t bootCount() {
    return g_boots;
}

}  // namespace sb32::config
