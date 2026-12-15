#include "net/net.h"

#include <DNSServer.h>
#include <ESPmDNS.h>
#include <WiFi.h>
#include <esp_mac.h>
#include <esp_sntp.h>
#include <time.h>

#include <atomic>

#include "config/config.h"
#include "scale/bs44x.h"
#include "system/log.h"
#include "system/power.h"
#include "system/sysinfo.h"

namespace sb32::net {
namespace {

const char* TAG = "net";
bool g_timeValid = false;
bool g_mdns = false;
uint32_t g_lastAttempt = 0;
uint32_t g_backoffMs = 5000;
volatile bool g_connecting = false;  // a WiFi.begin() attempt is in progress
char g_ip[16] = "0.0.0.0";
// static IP safety net: if a fixed address does not work (no NTP and no web access within
// kStaticCheckMs after connecting), fall back to DHCP until the next restart
constexpr uint32_t kStaticCheckMs = 3 * 60 * 1000UL;
bool g_staticFallback = false;
bool g_staticUsed = false;       // current connection uses the fixed address
uint32_t g_connectedAt = 0;      // millis of the last GOT_IP
volatile bool g_proven = false;  // NTP sync or web access since GOT_IP
char g_apSsid[24] = "";
char g_apIp[16] = "192.168.4.1";
DNSServer* g_dns = nullptr;
bool g_ap = false;
uint32_t g_staLostSince = 0;                // millis when STA was last seen disconnected (0 = connected)
uint32_t g_apStopAt = 0;                    // stop the AP this long after STA came up
constexpr uint32_t kApFallbackMs = 180000;  // no STA for 3 min -> start setup AP
constexpr uint32_t kApLingerMs = 120000;    // keep AP after STA connected (setup page shows new IP)
volatile bool g_scanRequested = false;
std::atomic<uint32_t> g_need{
    0};                   // 32 bit: 8-bit atomics pull newlib helpers into IRAM (ESP32)               // net::User bits
bool g_radioOff = false;  // switched off for power saving
uint32_t g_timeTryMs = 0;                     // Wi-Fi switched on for a time sync at (millis)
constexpr uint32_t kResyncS = 12 * 3600UL;    // Wi-Fi-off mode: refresh the clock twice a day
constexpr uint32_t kTimeTryMs = 90 * 1000UL;  // give NTP this long, then retry in an hour
constexpr uint32_t kTimeRetryMs = 3600 * 1000UL;
// survives deep sleep: the RTC keeps the system time, so a synced clock stays valid after waking up
RTC_DATA_ATTR bool s_rtcSynced = false;
RTC_DATA_ATTR uint32_t s_lastSync = 0;  // Unix time of the last NTP sync

void startAp() {
    if (g_ap) return;
    WiFi.mode(WIFI_AP_STA);  // STA part is needed for scanning and connecting
    WiFi.softAP(g_apSsid);   // open network: only used for the initial setup
    delay(100);
    snprintf(g_apIp, sizeof g_apIp, "%s", WiFi.softAPIP().toString().c_str());
    if (!g_dns) g_dns = new DNSServer();
    g_dns->setErrorReplyCode(DNSReplyCode::NoError);
    g_dns->start(53, "*", WiFi.softAPIP());  // captive portal: every name resolves to us
    g_ap = true;
    LOGW(TAG, "setup access point '%s' started, open http://%s/", g_apSsid, g_apIp);
}

void stopAp() {
    if (!g_ap) return;
    if (g_dns) g_dns->stop();
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_STA);
    g_ap = false;
    LOGI(TAG, "setup access point stopped");
}

void onTimeSync(struct timeval*) {
    g_proven = true;
    if (!g_timeValid) LOGI(TAG, "NTP time synchronised");
    g_timeValid = true;
    s_rtcSynced = true;
    s_lastSync = static_cast<uint32_t>(time(nullptr));
}

// Wi-Fi-off mode: a clock refresh is due (never synced, or older than kResyncS).
bool timeSyncWanted() {
    uint32_t t = static_cast<uint32_t>(time(nullptr));
    bool due = !g_timeValid || !s_lastSync || t - s_lastSync > kResyncS;
    if (!due) {
        g_timeTryMs = 0;
        return false;
    }
    if (!g_timeTryMs) g_timeTryMs = sysinfo::stampNow();
    uint32_t since = millis() - g_timeTryMs;
    if (since < kTimeTryMs) return true;
    if (since > kTimeRetryMs) g_timeTryMs = sysinfo::stampNow();  // next attempt
    return since > kTimeRetryMs;
}

// Should the station be on right now?
bool wanted() {
    const Config& c = config::get();
    if (!c.wifiOff || !config::hasWifi() || !config::hasAdminPassword() || g_ap) return true;
    return g_need != 0 || power::wifiGrace() || timeSyncWanted();
}

void radioOff() {
    if (g_radioOff) return;
    if (g_mdns) {
        MDNS.end();
        g_mdns = false;
    }
    g_radioOff = true;  // before disconnect(): the event handler then does not warn
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    g_connecting = false;
    snprintf(g_ip, sizeof g_ip, "0.0.0.0");
    LOGI(TAG, "Wi-Fi off (power saving)");
}

void startMdns() {
    if (g_mdns) return;
    const char* host = config::get().hostname;
    if (MDNS.begin(host)) {
        MDNS.addService("http", "tcp", 80);
        g_mdns = true;
        LOGI(TAG, "mDNS: http://%s.local/", host);
    } else {
        LOGW(TAG, "mDNS start failed");
    }
}

void onEvent(WiFiEvent_t event, WiFiEventInfo_t info) {
    switch (event) {
        case ARDUINO_EVENT_WIFI_STA_GOT_IP: {
            const Config& c = config::get();
            // own DNS servers with DHCP: replace the ones the router sent
            if (!g_staticUsed && c.dns1) WiFi.setDNS(IPAddress(c.dns1), IPAddress(c.dns2));
            g_connectedAt = sysinfo::stampNow();
            g_proven = false;
            snprintf(g_ip, sizeof g_ip, "%s", WiFi.localIP().toString().c_str());
            LOGI(TAG, "connected to '%s', IP %s, RSSI %d dBm", config::get().wifiSsid, g_ip, WiFi.RSSI());
            g_backoffMs = 5000;
            g_connecting = false;
            break;
        }
        case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
            if (g_radioOff)
                LOGD(TAG, "Wi-Fi disconnected (switched off)");
            else
                LOGW(TAG, "Wi-Fi disconnected (reason %u)", info.wifi_sta_disconnected.reason);
            g_connecting = false;
            break;
        default:
            break;
    }
}

void connectSta() {
    const Config& c = config::get();
    if (!c.wifiSsid[0]) return;
    if (!(WiFi.getMode() & WIFI_STA)) WiFi.mode(WIFI_AP_STA);
    // fixed address or DHCP (all zero = DHCP)
    g_staticUsed = c.ipStatic && c.ipAddr && c.ipMask && c.ipGateway && !g_staticFallback;
    if (g_staticUsed)
        WiFi.config(IPAddress(c.ipAddr), IPAddress(c.ipGateway), IPAddress(c.ipMask), IPAddress(c.dns1),
                    IPAddress(c.dns2));
    else
        WiFi.config(IPAddress(), IPAddress(), IPAddress());
    LOGI(TAG, "connecting to '%s'%s", c.wifiSsid, g_staticUsed ? " (fixed IP)" : "");
    g_connecting = true;
    WiFi.begin(c.wifiSsid, c.wifiPass);
    g_lastAttempt = millis();
}

}  // namespace

void applyTimezone() {
    setenv("TZ", config::get().tzPosix, 1);
    tzset();
}

void applyTimeServers() {
    const Config& c = config::get();
    // SNTP keeps the pointers: the config strings live as long as the program
    const char* s[3];
    size_t n = 0;
    for (const auto& srv : c.ntp)
        if (srv[0]) s[n++] = srv;
    if (!n) s[n++] = "pool.ntp.org";
    configTzTime(c.tzPosix, s[0], n > 1 ? s[1] : nullptr, n > 2 ? s[2] : nullptr);
}

void noteWebAccess() {
    g_proven = true;
}

bool staticFallback() {
    return g_staticFallback;
}

void begin() {
    // Read the soft-AP MAC from eFuse: WiFi.macAddress() is not valid before the driver is started.
    uint8_t mac[6] = {};
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    snprintf(g_apSsid, sizeof g_apSsid, "ScaleBridge32-%02X%02X", mac[4], mac[5]);
    WiFi.persistent(false);  // credentials live in our own NVS namespace
    WiFi.onEvent(onEvent);
    WiFi.setHostname(config::get().hostname);
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(true);  // modem sleep is required for Wi-Fi/BLE coexistence
    // Reconnects are driven by loop() with backoff only: the driver's own auto-reconnect would race
    // with them ("sta is connecting, cannot set config").
    WiFi.setAutoReconnect(false);

    if (s_rtcSynced && time(nullptr) > static_cast<time_t>(bs44x::kClockValidAfter)) {
        g_timeValid = true;  // woke up from deep sleep: the RTC kept the time
        LOGD(TAG, "clock kept during deep sleep");
    }
    sntp_set_time_sync_notification_cb(onTimeSync);
    applyTimeServers();

    if (config::hasWifi()) {
        connectSta();
        g_staLostSince = millis();
    } else {
        startAp();
    }
}

void loop() {
    if (g_ap && g_dns) g_dns->processNextRequest();
    if (g_scanRequested) {
        g_scanRequested = false;
        WiFi.scanDelete();
        WiFi.scanNetworks(true, false);
    }
    if (!config::hasWifi()) {
        startAp();
        return;
    }
    if (!wanted()) {
        radioOff();
        return;
    }
    if (g_radioOff) {
        g_radioOff = false;
        WiFi.mode(WIFI_STA);
        WiFi.setSleep(true);
        LOGI(TAG, "Wi-Fi on");
        g_backoffMs = 5000;
        g_staLostSince = millis();
        connectSta();
        return;
    }
    if (WiFi.status() == WL_CONNECTED) {
        g_staLostSince = 0;
        startMdns();
        if (g_staticUsed && !g_proven && g_connectedAt && millis() - g_connectedAt > kStaticCheckMs) {
            LOGW(TAG, "fixed IP: no NTP and no web access for %lu s, falling back to DHCP until restart",
                 kStaticCheckMs / 1000);
            g_staticFallback = true;
            g_connectedAt = 0;
            reconnect();
            return;
        }
        if (g_ap) {
            if (!g_apStopAt) g_apStopAt = millis() + kApLingerMs;
            if (static_cast<int32_t>(millis() - g_apStopAt) >= 0) {
                stopAp();
                g_apStopAt = 0;
            }
        }
        return;
    }
    g_apStopAt = 0;
    if (!g_staLostSince) g_staLostSince = millis();
    if (!g_ap && millis() - g_staLostSince > kApFallbackMs) {
        LOGW(TAG, "no Wi-Fi connection for %lu s, starting setup access point", kApFallbackMs / 1000);
        startAp();
    }
    // retry with backoff once the previous attempt has finished (or hangs for more than 30 s)
    const uint32_t since = millis() - g_lastAttempt;
    if (since > g_backoffMs && (!g_connecting || since > 30000)) {
        WiFi.disconnect();
        connectSta();
        g_backoffMs = g_backoffMs < 300000 ? g_backoffMs * 2 : 300000;
    }
}

void reconnect() {
    if (!config::get().ipStatic) g_staticFallback = false;
    WiFi.disconnect();
    WiFi.setHostname(config::get().hostname);
    if (g_mdns) {
        MDNS.end();
        g_mdns = false;
    }
    g_backoffMs = 5000;
    g_staLostSince = millis();
    connectSta();
}

void startScan() {
    g_scanRequested = true;
}

void require(User u, bool on) {
    if (on)
        g_need.fetch_or(u);
    else
        g_need.fetch_and(~static_cast<uint32_t>(u));
}

bool radioOn() {
    return !g_radioOff;
}

void shutdown() {
    if (g_ap) stopAp();
    radioOff();
}

uint32_t lastTimeSync() {
    return s_lastSync;
}

bool scanRunning() {
    return g_scanRequested || WiFi.scanComplete() == WIFI_SCAN_RUNNING;
}

size_t scanResults(ScanResult* out, size_t cap) {
    int n = WiFi.scanComplete();
    if (n <= 0) return 0;
    size_t k = 0;
    for (int i = 0; i < n && k < cap; ++i) {
        String s = WiFi.SSID(i);
        if (!s.length()) continue;
        bool dup = false;
        for (size_t j = 0; j < k; ++j)
            if (s == out[j].ssid) dup = true;
        if (dup) continue;
        strncpy(out[k].ssid, s.c_str(), sizeof out[k].ssid - 1);
        out[k].ssid[sizeof out[k].ssid - 1] = 0;
        out[k].rssi = static_cast<int8_t>(WiFi.RSSI(i));
        out[k].secure = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
        ++k;
    }
    return k;
}

const char* apSsid() {
    return g_apSsid;
}
const char* apIp() {
    return g_apIp;
}
const char* ssid() {
    return config::get().wifiSsid;
}

bool staConnected() {
    return WiFi.status() == WL_CONNECTED;
}
bool apActive() {
    return g_ap;
}
int rssi() {
    return staConnected() ? WiFi.RSSI() : 0;
}
const char* ip() {
    return g_ip;
}

bool timeValid() {
    return g_timeValid && time(nullptr) > static_cast<time_t>(bs44x::kClockValidAfter);
}
uint32_t now() {
    return timeValid() ? static_cast<uint32_t>(time(nullptr)) : 0;
}

}  // namespace sb32::net
