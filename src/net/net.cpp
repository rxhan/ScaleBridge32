#include "net/net.h"

#include <ESPmDNS.h>
#include <WiFi.h>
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
char g_ip[16] = "0.0.0.0";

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
            break;
        case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
            LOGW(TAG, "Wi-Fi disconnected (reason %u)", info.wifi_sta_disconnected.reason);
            break;
        default:
            break;
    }
}

void connectSta() {
    const Config& c = config::get();
    if (!c.wifiSsid[0]) return;
    LOGI(TAG, "connecting to '%s'", c.wifiSsid);
    WiFi.begin(c.wifiSsid, c.wifiPass);
    g_lastAttempt = millis();
}

}  // namespace

void applyTimezone() {
    setenv("TZ", config::get().tzPosix, 1);
    tzset();
}

void begin() {
    WiFi.persistent(false);  // credentials live in our own NVS namespace
    WiFi.onEvent(onEvent);
    WiFi.setHostname(config::get().hostname);
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(true);     // modem sleep is required for Wi-Fi/BLE coexistence
    WiFi.setAutoReconnect(true);

    sntp_set_time_sync_notification_cb(onTimeSync);
    configTzTime(config::get().tzPosix, "pool.ntp.org", "time.cloudflare.com", "time.google.com");

    connectSta();
}

void loop() {
    if (!config::hasWifi()) return;
    if (WiFi.status() == WL_CONNECTED) {
        startMdns();
        return;
    }
    // auto-reconnect handles short drops; fall back to explicit retries with backoff
    if (millis() - g_lastAttempt > g_backoffMs) {
        WiFi.disconnect();
        connectSta();
        g_backoffMs = g_backoffMs < 300000 ? g_backoffMs * 2 : 300000;
    }
}

void reconnect() {
    WiFi.disconnect();
    g_backoffMs = 5000;
    connectSta();
}

bool staConnected() { return WiFi.status() == WL_CONNECTED; }
bool apActive() { return (WiFi.getMode() & WIFI_AP) != 0; }
int rssi() { return staConnected() ? WiFi.RSSI() : 0; }
const char* ip() { return g_ip; }

bool timeValid() { return g_timeValid && time(nullptr) > static_cast<time_t>(bs44x::kClockValidAfter); }
uint32_t now() { return timeValid() ? static_cast<uint32_t>(time(nullptr)) : 0; }

}  // namespace sb32::net
