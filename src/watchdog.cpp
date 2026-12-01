#include "watchdog.h"

#include <esp_task_wdt.h>

#include "app_config.h"
#include "config_store.h"
#include "log_hub.h"
#include "system_state.h"

namespace {
bool g_enabled = false;
uint32_t g_resetCount = 0;
}  // namespace

void watchdogBegin() {
    uint16_t abnormal = configAbnormalResetCount();
    ResetReason r = imuResetReason();
    bool abnormalReset = (r == ResetReason::Watchdog || r == ResetReason::Panic ||
                          r == ResetReason::Brownout);

    if (abnormalReset) {
        abnormal++;
        configSetAbnormalResetCount(abnormal);
        g_resetCount = abnormal;
    }

    if (abnormal >= 3) {
        systemSetSafeMode(true);
        LOG_E("WDT", "安全模式：连续 %u 次异常复位", abnormal);
    }

    esp_err_t err = ESP_OK;
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
    esp_task_wdt_config_t cfg;
    cfg.timeout_ms = WDT_TIMEOUT_S * 1000;
    cfg.idle_core_mask = 0;
    cfg.trigger_panic = true;
    err = esp_task_wdt_init(&cfg);
    if (err == ESP_ERR_INVALID_STATE) {
        esp_task_wdt_reconfigure(&cfg);
        err = ESP_OK;
    }
#else
    err = esp_task_wdt_init(WDT_TIMEOUT_S, true);
    if (err == ESP_ERR_INVALID_STATE) err = ESP_OK;
#endif
    err = esp_task_wdt_add(NULL);
    g_enabled = (err == ESP_OK);
    LOG_I("WDT", "task watchdog %s timeout=%ds", g_enabled ? "enabled" : "failed",
          WDT_TIMEOUT_S);
}

void watchdogFeed() {
    if (g_enabled) {
        esp_task_wdt_reset();
    }
}

void watchdogResetReasonHook() {
    // 异常复位计数在 watchdogBegin 中维护
}

bool watchdogIsEnabled() {
    return g_enabled;
}

uint32_t watchdogResetCount() {
    return g_resetCount;
}