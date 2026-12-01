#include "app_config.h"
#include "version.h"

#include <esp_system.h>
#include <esp_mac.h>
#include <esp_timer.h>
#include <WiFi.h>

#include "types.h"

static uint64_t g_bootBaseUs = 0;
static char g_deviceId[13] = {0};

uint32_t imuCrc32(const uint8_t* data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (uint8_t b = 0; b < 8; ++b) {
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1)));
        }
    }
    return ~crc;
}

uint32_t imuUptimeMs() {
    return (uint32_t)((esp_timer_get_time() - (int64_t)g_bootBaseUs) / 1000ULL);
}

uint32_t imuBootBaseUs() {
    return (uint32_t)g_bootBaseUs;
}

void imuCaptureBootBase() {
    g_bootBaseUs = (uint64_t)esp_timer_get_time();
}

const char* imuDeviceId() {
    if (g_deviceId[0] == '\0') {
        uint8_t mac[6] = {0};
        esp_read_mac(mac, ESP_MAC_WIFI_STA);
        snprintf(g_deviceId, sizeof(g_deviceId), "%02X%02X%02X%02X%02X%02X",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    }
    return g_deviceId;
}

const char* imuBuildTime() {
    return IMU_BUILD_TIME;
}

uint32_t imuFeatureFlags() {
    uint32_t f = 0;
    if (IMU_ENABLE_WEB) f |= (1u << 0);
    if (IMU_ENABLE_STORAGE) f |= (1u << 1);
    if (IMU_ENABLE_TCP) f |= (1u << 2);
    if (IMU_ENABLE_RECORD) f |= (1u << 3);
    if (IMU_ENABLE_CLI) f |= (1u << 4);
    if (IMU_ENABLE_POWER) f |= (1u << 5);
    return f;
}

ResetReason imuResetReason() {
    esp_reset_reason_t r = esp_reset_reason();
    switch (r) {
        case ESP_RST_POWERON: return ResetReason::PowerOn;
        case ESP_RST_SW: return ResetReason::Software;
        case ESP_RST_TASK_WDT:
        case ESP_RST_INT_WDT:
        case ESP_RST_WDT: return ResetReason::Watchdog;
        case ESP_RST_BROWNOUT: return ResetReason::Brownout;
        case ESP_RST_PANIC: return ResetReason::Panic;
        case ESP_RST_EXT: return ResetReason::External;
        case ESP_RST_DEEPSLEEP: return ResetReason::DeepSleep;
        default: return ResetReason::Unknown;
    }
}

const char* resetReasonStr(ResetReason r) {
    switch (r) {
        case ResetReason::PowerOn: return "power_on";
        case ResetReason::Software: return "software";
        case ResetReason::Watchdog: return "watchdog";
        case ResetReason::Brownout: return "brownout";
        case ResetReason::Panic: return "panic";
        case ResetReason::External: return "external";
        case ResetReason::DeepSleep: return "deep_sleep";
        default: return "unknown";
    }
}

const char* wakeReasonStr(WakeReason w) {
    switch (w) {
        case WakeReason::PowerOn: return "power_on";
        case WakeReason::Timer: return "timer";
        case WakeReason::Button: return "button";
        case WakeReason::Software: return "software";
        case WakeReason::Watchdog: return "watchdog";
        default: return "unknown";
    }
}

DeviceConfig defaultDeviceConfig() {
    DeviceConfig c;
    memset(&c, 0, sizeof(c));
    c.config_version = CFG_VERSION;
    c.wifi[0].valid = false;
    c.wifi[1].valid = false;
    c.wifi_slot_count = 0;
    c.report_rate_hz = CFG_DEFAULT_RATE_HZ;
    c.protocol = Protocol::Json;
    c.udp_ip = 0;
    c.udp_port = 0;
    c.tcp_port = 0;
    c.link_enabled = true;
    c.led_muted = false;
    c.startup_effect = true;
    c.log_level = LogLevel::Info;
    c.record_enabled = false;
    c.record_rate_hz = CFG_DEFAULT_RECORD_HZ;
    c.battery_low_mv = BAT_DEFAULT_LOW_MV;
    c.battery_critical_mv = BAT_DEFAULT_CRITICAL_MV;
    c.sleep_timeout_min = 5;
    c.static_ip.ip = 0;
    c.static_ip.gateway = 0;
    c.static_ip.mask = 0;
    return c;
}

uint32_t ipFromBytes(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
    return ((uint32_t)a) | ((uint32_t)b << 8) | ((uint32_t)c << 16) | ((uint32_t)d << 24);
}

void ipToBytes(uint32_t ip, uint8_t out[4]) {
    out[0] = (uint8_t)(ip & 0xFF);
    out[1] = (uint8_t)((ip >> 8) & 0xFF);
    out[2] = (uint8_t)((ip >> 16) & 0xFF);
    out[3] = (uint8_t)((ip >> 24) & 0xFF);
}