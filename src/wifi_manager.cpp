#include "wifi_manager.h"

#include <DNSServer.h>
#include <WiFi.h>
#include <string.h>

#include "app_config.h"
#include "config_store.h"
#include "fault_manager.h"
#include "log_hub.h"
#include "system_state.h"

namespace {
NetState g_state = NetState::Offline;
DeviceConfig g_cfg;
uint8_t g_credIndex = 0;
uint32_t g_stateSince = 0;
uint32_t g_backoffMs = WIFI_BACKOFF_MIN_MS;
uint32_t g_reconnects = 0;
uint32_t g_onlineSince = 0;
uint32_t g_gatewayLossSince = 0;
bool g_apActive = false;
bool g_lowPower = false;
char g_apSsid[33] = {0};
DNSServer g_dns;
bool g_dnsStarted = false;
char g_lastError[40] = {0};

void setState(NetState s, const char* reason) {
    g_state = s;
    g_stateSince = millis();
    if (reason != nullptr) {
        strncpy(g_lastError, reason, sizeof(g_lastError) - 1);
        g_lastError[sizeof(g_lastError) - 1] = '\0';
    }
}

void buildApSsid() {
    uint8_t mac[6] = {0};
    WiFi.macAddress(mac);
    snprintf(g_apSsid, sizeof(g_apSsid), "ESP32-IMU-%02X%02X", mac[4], mac[5]);
}

bool startStaAttempt() {
    if (g_cfg.wifi_slot_count == 0) return false;

    while (g_credIndex < 2 && !g_cfg.wifi[g_credIndex].valid) {
        g_credIndex++;
    }
    if (g_credIndex >= 2) {
        g_credIndex = 0;
        return false;
    }

    const WifiCredential& c = g_cfg.wifi[g_credIndex];
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(false);
    WiFi.persistent(false);
    WiFi.setSleep(g_lowPower);

    if (g_cfg.static_ip.ip != 0) {
        uint8_t ip[4], gw[4], mask[4];
        ipToBytes(g_cfg.static_ip.ip, ip);
        ipToBytes(g_cfg.static_ip.gateway, gw);
        ipToBytes(g_cfg.static_ip.mask, mask);
        WiFi.config(IPAddress(ip[0], ip[1], ip[2], ip[3]),
                    IPAddress(gw[0], gw[1], gw[2], gw[3]),
                    IPAddress(mask[0], mask[1], mask[2], mask[3]));
    }

    LOG_I("WIFI", "connecting to '%s' (slot %u)", c.ssid, (unsigned)g_credIndex);
    WiFi.begin(c.ssid, c.pass);
    setState(NetState::Connecting, nullptr);
    return true;
}

void stopAp() {
    if (!g_apActive) return;
    if (g_dnsStarted) {
        g_dns.stop();
        g_dnsStarted = false;
    }
    WiFi.softAPdisconnect(true);
    g_apActive = false;
    WiFi.mode(WIFI_STA);
    LOG_I("WIFI", "AP mode stopped");
}

bool startApInternal() {
    if (g_lowPower) return false;
    buildApSsid();
    WiFi.mode(WIFI_AP);
    WiFi.setSleep(false);

    IPAddress apIp(192, 168, 4, 1);
    IPAddress gw(192, 168, 4, 1);
    IPAddress mask(255, 255, 255, 0);
    WiFi.softAPConfig(apIp, gw, mask);

    bool ok = WiFi.softAP(g_apSsid, configApPassword(), WIFI_AP_CHANNEL, false, WIFI_AP_MAX_STA);
    if (!ok) {
        LOG_E("WIFI", "softAP start failed");
        return false;
    }
    g_dns.start(53, "*", apIp);
    g_dnsStarted = true;
    g_apActive = true;
    setState(NetState::ApMode, nullptr);
    LOG_I("WIFI", "AP mode: ssid=%s ip=192.168.4.1", g_apSsid);
    return true;
}
}  // namespace

void wifiBegin(const DeviceConfig& cfg) {
    g_cfg = cfg;
    g_credIndex = 0;

    if (cfg.wifi_slot_count == 0) {
        startApInternal();
        return;
    }
    if (!startStaAttempt()) {
        startApInternal();
    }
}

void wifiTick() {
    if (systemInSafeMode()) return;
    uint32_t now = millis();
    if (g_apActive) {
        if (g_dnsStarted) g_dns.processNextRequest();
        // 配网空闲超时：10 分钟无提交则回 STA 重连
        if ((now - g_stateSince) > WIFI_AP_IDLE_TIMEOUT_MS) {
            LOG_I("WIFI", "AP idle timeout, retry STA");
            stopAp();
            g_credIndex = 0;
            if (!startStaAttempt()) startApInternal();
        }
        return;
    }

    switch (g_state) {
        case NetState::Connecting: {
            wl_status_t st = WiFi.status();
            if (st == WL_CONNECTED) {
                IPAddress ip = WiFi.localIP();
                if (ip != IPAddress(0, 0, 0, 0)) {
                    g_onlineSince = now;
                    g_backoffMs = WIFI_BACKOFF_MIN_MS;
                    g_gatewayLossSince = 0;
                    setState(NetState::Online, nullptr);
                    g_reconnects = 0;
                    LOG_I("WIFI", "online ssid=%s ip=%s rssi=%d",
                          WiFi.SSID().c_str(), ip.toString().c_str(), WiFi.RSSI());
                }
                break;
            }
            if (st == WL_CONNECT_FAILED || st == WL_NO_SSID_AVAIL) {
                faultRaise(FaultCode::NetAuth, FaultLevel::Warning, "auth/ssid");
                g_credIndex++;
                g_onlineSince = 0;
                if (!startStaAttempt()) {
                    LOG_W("WIFI", "all credentials failed, entering AP");
                    startApInternal();
                }
                break;
            }
            if ((now - g_stateSince) >= WIFI_CONNECT_TIMEOUT_MS) {
                faultRaise(FaultCode::NetDhcp, FaultLevel::Warning, "connect timeout");
                g_credIndex++;
                if (!startStaAttempt()) {
                    LOG_W("WIFI", "all credentials timed out, entering AP");
                    startApInternal();
                }
            }
            break;
        }
        case NetState::Online: {
            if (WiFi.status() != WL_CONNECTED) {
                LOG_W("WIFI", "disconnected, backoff %lu ms", (unsigned long)g_backoffMs);
                g_reconnects++;
                g_backoffMs = g_backoffMs * 2;
                if (g_backoffMs > WIFI_BACKOFF_MAX_MS) g_backoffMs = WIFI_BACKOFF_MAX_MS;
                g_credIndex = 0;
                setState(NetState::Offline, "disconnected");
                break;
            }
            // 网关可达性检查
            IPAddress gw = WiFi.gatewayIP();
            if (gw != IPAddress(0, 0, 0, 0)) {
                if (WiFi.status() == WL_CONNECTED) {
                    g_gatewayLossSince = 0;
                }
            }
            break;
        }
        case NetState::Offline: {
            if (!g_lowPower && (now - g_stateSince) >= g_backoffMs) {
                if (!startStaAttempt()) {
                    startApInternal();
                }
            }
            break;
        }
        case NetState::Limited: {
            if (WiFi.status() == WL_CONNECTED) {
                setState(NetState::Online, nullptr);
            } else {
                setState(NetState::Offline, "limited lost");
            }
            break;
        }
        case NetState::ApMode:
        default:
            break;
    }
}

NetStatus wifiStatus() {
    NetStatus s;
    memset(&s, 0, sizeof(s));
    s.state = g_state;
    s.reconnects = g_reconnects;
    s.rssi = 0;
    if (g_apActive) {
        strncpy(s.ssid, g_apSsid, sizeof(s.ssid) - 1);
        s.ip = ipFromBytes(192, 168, 4, 1);
        s.gateway = s.ip;
        s.online_ms = millis() - g_stateSince;
    } else {
        strncpy(s.ssid, WiFi.SSID().c_str(), sizeof(s.ssid) - 1);
        IPAddress ip = WiFi.localIP();
        uint8_t b[4] = {ip[0], ip[1], ip[2], ip[3]};
        s.ip = ipFromBytes(b[0], b[1], b[2], b[3]);
        IPAddress gw = WiFi.gatewayIP();
        s.gateway = ipFromBytes(gw[0], gw[1], gw[2], gw[3]);
        s.rssi = (int16_t)WiFi.RSSI();
        if (g_state == NetState::Online) {
            s.online_ms = millis() - g_onlineSince;
        }
    }
    strncpy(s.last_error, g_lastError, sizeof(s.last_error) - 1);
    return s;
}

bool wifiIsOnline() {
    return g_state == NetState::Online;
}

bool wifiIsApMode() {
    return g_apActive || g_state == NetState::ApMode;
}

bool wifiSubmitCredentials(const char* ssid, const char* pass) {
    if (ssid == nullptr || pass == nullptr) return false;
    if (!configApplyWifi(ssid, pass, 0)) return false;
    g_cfg = configSnapshot();
    g_credIndex = 0;
    stopAp();
    return startStaAttempt();
}

bool wifiStartAp() {
    if (g_apActive) return true;
    WiFi.disconnect(true, false);
    return startApInternal();
}

bool wifiStopAp() {
    if (!g_apActive) return false;
    stopAp();
    g_credIndex = 0;
    return startStaAttempt();
}

void wifiRequestReconnect() {
    if (g_apActive) return;
    WiFi.disconnect(false, false);
    g_credIndex = 0;
    startStaAttempt();
}

void wifiSetLowPower(bool lowPower) {
    g_lowPower = lowPower;
    if (lowPower && g_apActive) stopAp();
}

const char* wifiApSsid() {
    return g_apSsid;
}

const char* wifiApPassword() {
    return configApPassword();
}