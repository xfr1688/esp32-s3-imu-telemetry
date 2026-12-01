#include "fault_manager.h"

#include <string.h>

#include "app_config.h"
#include "log_hub.h"

static FaultRecord g_active[FAULT_MAX_ACTIVE];
static uint8_t g_activeCount = 0;
static uint32_t g_counts[40] = {0};
static uint32_t g_lastLogMs[40] = {0};
static uint16_t g_windowCount[40] = {0};
static uint32_t g_summaryLastMs = 0;
static portMUX_TYPE g_faultMux = portMUX_INITIALIZER_UNLOCKED;

const char* faultCodeToString(FaultCode code) {
    switch (code) {
        case FaultCode::SysPsram: return "E-SYS-01";
        case FaultCode::SysConfig: return "E-SYS-02";
        case FaultCode::SysFlash: return "E-SYS-03";
        case FaultCode::SysMemory: return "E-SYS-04";
        case FaultCode::ImuOffline: return "E-IMU-01";
        case FaultCode::ImuMode: return "E-IMU-02";
        case FaultCode::ImuBus: return "E-IMU-03";
        case FaultCode::CalInvalid: return "E-CAL-01";
        case FaultCode::AcqRange: return "E-ACQ-01";
        case FaultCode::NetAuth: return "E-NET-01";
        case FaultCode::NetDhcp: return "E-NET-02";
        case FaultCode::LinkFail: return "E-LINK-01";
        case FaultCode::ProtoError: return "E-PROTO-01";
        case FaultCode::WebError: return "E-WEB-01";
        case FaultCode::LedStale: return "E-LED-01";
        case FaultCode::BatAdc: return "E-BAT-01";
        case FaultCode::KeyStuck: return "E-KEY-01";
        case FaultCode::StoreMount: return "E-STORE-01";
        case FaultCode::StoreWrite: return "E-STORE-02";
        case FaultCode::PowerSleep: return "E-PWR-01";
        case FaultCode::OtaDisabled: return "E-OTA-01";
        case FaultCode::OtaImageInvalid: return "E-OTA-02";
        case FaultCode::OtaTooLarge: return "E-OTA-03";
        case FaultCode::OtaVersionRejected: return "E-OTA-04";
        case FaultCode::OtaChecksum: return "E-OTA-05";
        case FaultCode::OtaWrite: return "E-OTA-06";
        case FaultCode::OtaTransfer: return "E-OTA-07";
        case FaultCode::OtaBusy: return "E-OTA-08";
        case FaultCode::OtaBattery: return "E-OTA-09";
        case FaultCode::OtaHealth: return "E-OTA-10";
        case FaultCode::OtaAuth: return "E-OTA-11";
        case FaultCode::OtaLayout: return "E-OTA-12";
        case FaultCode::OtaRollbackTarget: return "E-OTA-13";
        default: return "E-NONE";
    }
}

FaultLevel faultCodeDefaultLevel(FaultCode code) {
    switch (code) {
        case FaultCode::SysPsram:
        case FaultCode::SysMemory:
        case FaultCode::ImuOffline:
        case FaultCode::ImuMode:
        case FaultCode::StoreMount:
            return FaultLevel::Degraded;
        case FaultCode::SysFlash:
        case FaultCode::SysConfig:
        case FaultCode::ImuBus:
        case FaultCode::PowerSleep:
        case FaultCode::OtaRollbackTarget:
            return FaultLevel::Fatal;
        case FaultCode::OtaWrite:
        case FaultCode::OtaBattery:
        case FaultCode::OtaHealth:
            return FaultLevel::Degraded;
        default:
            return FaultLevel::Warning;
    }
}

void faultInit() {
    portENTER_CRITICAL(&g_faultMux);
    memset(g_active, 0, sizeof(g_active));
    memset(g_counts, 0, sizeof(g_counts));
    memset(g_lastLogMs, 0, sizeof(g_lastLogMs));
    memset(g_windowCount, 0, sizeof(g_windowCount));
    g_activeCount = 0;
    g_summaryLastMs = millis();
    portEXIT_CRITICAL(&g_faultMux);
}

static int findActive(FaultCode code) {
    for (uint8_t i = 0; i < g_activeCount; ++i) {
        if (g_active[i].code == code) return (int)i;
    }
    return -1;
}

void faultRaise(FaultCode code, FaultLevel level, const char* ctx) {
    if (code == FaultCode::None) return;
    uint32_t now = millis();
    uint8_t idx = (uint8_t)code;
    bool shouldLog = false;

    portENTER_CRITICAL(&g_faultMux);
    if (idx < 40) {
        g_counts[idx]++;
        g_windowCount[idx]++;
        if (g_lastLogMs[idx] == 0 || (now - g_lastLogMs[idx]) >= 60000UL) {
            g_lastLogMs[idx] = now;
            shouldLog = true;
        } else if (g_windowCount[idx] <= 20) {
            shouldLog = true;
        }
    }
    int pos = findActive(code);
    if (pos < 0 && g_activeCount < FAULT_MAX_ACTIVE) {
        pos = (int)g_activeCount++;
        memset(&g_active[pos], 0, sizeof(FaultRecord));
        g_active[pos].code = code;
        g_active[pos].first_seen_ms = now;
    }
    if (pos >= 0) {
        g_active[pos].level = level;
        g_active[pos].count++;
        g_active[pos].last_seen_ms = now;
        if (ctx != nullptr) {
            strncpy(g_active[pos].context, ctx, sizeof(g_active[pos].context) - 1);
            g_active[pos].context[sizeof(g_active[pos].context) - 1] = '\0';
        }
    }
    portEXIT_CRITICAL(&g_faultMux);

    if (shouldLog) {
        LOG_W("FAULT", "code=%s level=%s ctx=%s count=%lu",
              faultCodeToString(code), faultLevelStr(level),
              ctx ? ctx : "-", (unsigned long)g_counts[idx]);
    }
}

void faultClear(FaultCode code) {
    portENTER_CRITICAL(&g_faultMux);
    int pos = findActive(code);
    if (pos >= 0) {
        for (uint8_t i = (uint8_t)pos; i + 1 < g_activeCount; ++i) {
            g_active[i] = g_active[i + 1];
        }
        g_activeCount--;
    }
    portEXIT_CRITICAL(&g_faultMux);
    LOG_I("FAULT", "FAULT CLEARED code=%s", faultCodeToString(code));
}

bool faultIsActive(FaultCode code) {
    bool active = false;
    portENTER_CRITICAL(&g_faultMux);
    active = findActive(code) >= 0;
    portEXIT_CRITICAL(&g_faultMux);
    return active;
}

uint8_t faultGetActive(FaultRecord* out, uint8_t maxCount) {
    if (out == nullptr || maxCount == 0) return 0;
    portENTER_CRITICAL(&g_faultMux);
    uint8_t n = g_activeCount < maxCount ? g_activeCount : maxCount;
    memcpy(out, g_active, sizeof(FaultRecord) * n);
    portEXIT_CRITICAL(&g_faultMux);
    return n;
}

uint32_t faultGetCount(FaultCode code) {
    uint8_t idx = (uint8_t)code;
    if (idx >= 40) return 0;
    return g_counts[idx];
}

void faultTick() {
    uint32_t now = millis();
    if ((now - g_summaryLastMs) < 60000UL) return;
    g_summaryLastMs = now;

    uint8_t n = 0;
    FaultRecord list[FAULT_MAX_ACTIVE];
    portENTER_CRITICAL(&g_faultMux);
    n = g_activeCount;
    memcpy(list, g_active, sizeof(FaultRecord) * n);
    memset(g_windowCount, 0, sizeof(g_windowCount));
    portEXIT_CRITICAL(&g_faultMux);

    for (uint8_t i = 0; i < n; ++i) {
        LOG_W("FAULT", "FAULT SUMMARY code=%s count=%lu level=%s",
              faultCodeToString(list[i].code),
              (unsigned long)faultGetCount(list[i].code),
              faultLevelStr(list[i].level));
    }
}