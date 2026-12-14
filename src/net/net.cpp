#include "net/net.h"

#include <DNSServer.h>
#include <ESPmDNS.h>
#include <WiFi.h>
#include <esp_mac.h>
#include <esp_sntp.h>
#include <time.h>

#include "config/config.h"
#include "scale/bs44x.h"
#include "system/log.h"

namespace sb32::net {
namespace {

const char* TAG = "net";
bool g_timeValid = false;
bool g_mdns = false;
uint32_t g_lastAttempt = 0;
uint32_t g_backoffMs = 5000;
volatile bool g_connecting = false;  // a WiFi.begin() attempt is in progress
char g_ip[16] = "0.0.0.0";
char g_apSsid[24] = "";
char g_apIp[16] = "192.168.4.1";
DNSServer* g_dns = nullptr;
bool g_ap = false;
uint32_t g_staLostSince = 0;                // millis when STA was last seen disconnected (0 = connected)
uint32_t g_apStopAt = 0;                    // stop the AP this long after STA came up
constexpr uint32_t kApFallbackMs = 180000;  // no STA for 3 min -> start setup AP
constexpr uint32_t kApLingerMs = 120000;    // keep AP after STA connected (setup page shows new IP)
volatile bool g_scanRequested = false;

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
    if (!g_timeValid) LOGI(TAG, "NTP time synchronised");
    g_timeValid = true;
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
        case ARDUINO_EVENT_WIFI_STA_GOT_IP:
            snprintf(g_ip, sizeof g_ip, "%s", WiFi.localIP().toString().c_str());
            LOGI(TAG, "connected to '%s', IP %s, RSSI %d dBm", config::get().wifiSsid, g_ip, WiFi.RSSI());
            g_backoffMs = 5000;
            g_connecting = false;
            break;
        case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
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
    LOGI(TAG, "connecting to '%s'", c.wifiSsid);
    g_connecting = true;
    WiFi.begin(c.wifiSsid, c.wifiPass);
    g_lastAttempt = millis();
}

}  // namespace

void applyTimezone() {
    setenv("TZ", config::get().tzPosix, 1);
    tzset();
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

    sntp_set_time_sync_notification_cb(onTimeSync);
    configTzTime(config::get().tzPosix, "pool.ntp.org", "time.cloudflare.com", "time.google.com");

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
    if (WiFi.status() == WL_CONNECTED) {
        g_staLostSince = 0;
        startMdns();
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
