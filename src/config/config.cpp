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
    c.epoch = static_cast<uint8_t>(bs44x::Epoch::Auto);
    c.detectedEpoch = static_cast<uint8_t>(bs44x::Epoch::Auto);
    c.backfillDays = 7;
    copy(c.tzName, sizeof c.tzName, "Europe/Berlin");
    copy(c.tzPosix, sizeof c.tzPosix, "CET-1CEST,M3.5.0,M10.5.0/3");
    c.logLevel = 3;  // info
    c.updateCheck = true;
    c.autoUpdate = false;
    for (uint8_t i = 0; i < bs44x::kMaxPersons; ++i) {
        c.persons[i].enabled = false;
        snprintf(c.persons[i].name, sizeof c.persons[i].name, "Person %u", i + 1);
    }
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
        if (p.isKey("asalt")) p.getString("asalt", g_cfg.adminSalt, sizeof g_cfg.adminSalt);
        if (p.isKey("ahash")) p.getString("ahash", g_cfg.adminHash, sizeof g_cfg.adminHash);
        if (p.isKey("smac")) p.getString("smac", g_cfg.scaleMac, sizeof g_cfg.scaleMac);
        g_cfg.epoch = p.getUChar("epoch", g_cfg.epoch);
        g_cfg.detectedEpoch = p.getUChar("depoch", g_cfg.detectedEpoch);
        g_cfg.backfillDays = p.getUShort("backfill", g_cfg.backfillDays);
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
    p.putString("asalt", g_cfg.adminSalt);
    p.putString("ahash", g_cfg.adminHash);
    p.putString("smac", g_cfg.scaleMac);
    p.putUChar("epoch", g_cfg.epoch);
    p.putUChar("depoch", g_cfg.detectedEpoch);
    p.putUShort("backfill", g_cfg.backfillDays);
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

uint32_t lastQueued(uint8_t person) {
    Preferences p;
    if (!p.begin(NS_ST, true)) return 0;
    char k[6];
    snprintf(k, sizeof k, "q%u", person);
    uint32_t v = p.getULong(k, 0);
    p.end();
    return v;
}

void setLastQueued(uint8_t person, uint32_t ts) {
    Preferences p;
    if (!p.begin(NS_ST, false)) return;
    char k[6];
    snprintf(k, sizeof k, "q%u", person);
    p.putULong(k, ts);
    p.end();
}

uint32_t lastScaleContact() {
    Preferences p;
    if (!p.begin(NS_ST, true)) return 0;
    uint32_t v = p.getULong("contact", 0);
    p.end();
    return v;
}

void setLastScaleContact(uint32_t ts) {
    Preferences p;
    if (!p.begin(NS_ST, false)) return;
    p.putULong("contact", ts);
    p.end();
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
