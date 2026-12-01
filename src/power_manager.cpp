#include "power_manager.h"

#include <WiFi.h>
#include <esp_sleep.h>

#include "acq_task.h"
#include "app_config.h"
#include "battery_manager.h"
#include "config_store.h"
#include "fault_manager.h"
#include "imu_manager.h"
#include "led_manager.h"
#include "link_manager.h"
#include "log_hub.h"
#include "storage_service.h"
#include "system_state.h"
#include "wifi_manager.h"

namespace {
bool g_standby = false;
bool g_sleeping = false;
uint32_t g_lastActivityMs = 0;
uint32_t g_sleepArmMs = 0;
uint32_t g_sleepSeconds = 0;
WakeReason g_wakeReason = WakeReason::PowerOn;
uint16_t g_idleMinutes = 5;
}  // namespace

static WakeReason mapWakeReason() {
    esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
    switch (cause) {
        case ESP_SLEEP_WAKEUP_TIMER: return WakeReason::Timer;
        case ESP_SLEEP_WAKEUP_EXT0:
        case ESP_SLEEP_WAKEUP_EXT1: return WakeReason::Button;
        case ESP_SLEEP_WAKEUP_UNDEFINED: {
            ResetReason r = imuResetReason();
            if (r == ResetReason::PowerOn) return WakeReason::PowerOn;
            if (r == ResetReason::Watchdog) return WakeReason::Watchdog;
            if (r == ResetReason::Software) return WakeReason::Software;
            return WakeReason::PowerOn;
        }
        default: return WakeReason::Unknown;
    }
}

void powerBegin(const DeviceConfig& cfg) {
    g_idleMinutes = cfg.sleep_timeout_min;
    g_wakeReason = mapWakeReason();
    g_lastActivityMs = millis();
    g_sleeping = false;
    g_standby = false;
}

void powerNoteActivity() {
    g_lastActivityMs = millis();
}

bool powerIdleTimeoutReached() {
    if (g_idleMinutes == 0) return false;
    uint32_t timeout = (uint32_t)g_idleMinutes * 60000UL;
    return (millis() - g_lastActivityMs) >= timeout;
}

bool powerEnterStandby() {
    if (systemOtaActive()) {
        LOG_W("PWR", "升级进行中，禁止待机");
        return false;
    }
    if (g_standby) return true;
    if (!IMU_ENABLE_POWER) return false;
    LOG_I("PWR", "entering standby");
    linkStop();
    wifiSetLowPower(true);
    imuSetEnabled(true);
    ledSetSystemState(SystemState::Standby, false);
    g_standby = true;
    systemSetState(SystemState::Standby);
    return true;
}

bool powerExitStandby() {
    if (!g_standby) return false;
    LOG_I("PWR", "exiting standby");
    wifiSetLowPower(false);
    wifiRequestReconnect();
    g_standby = false;
    g_lastActivityMs = millis();
    systemSetState(SystemState::Connecting);
    return true;
}

bool powerDeepSleep(uint32_t seconds) {
    if (systemOtaActive()) {
        LOG_W("PWR", "升级进行中，禁止深睡");
        return false;
    }
    if (!IMU_ENABLE_POWER) return false;

    LOG_I("PWR", "prepare deep sleep (%lu s)", (unsigned long)seconds);
    storageFlush();
    logFlush();

    linkStop();
    wifiSetLowPower(true);
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    imuSetEnabled(false);
    ledSetSystemState(SystemState::Sleep, false);

    esp_sleep_enable_ext0_wakeup((gpio_num_t)DEEP_SLEEP_WAKE_PIN, 0);
    if (seconds > 0) {
        esp_sleep_enable_timer_wakeup((uint64_t)seconds * 1000000ULL);
    }
    systemSetState(SystemState::Sleep);
    g_sleeping = true;
    delay(50);
    esp_deep_sleep_start();
    return true;
}

bool powerIsStandby() {
    return g_standby;
}

bool powerIsSleeping() {
    return g_sleeping;
}

WakeReason powerWakeReason() {
    return g_wakeReason;
}

void powerArmSleep(uint32_t seconds) {
    g_sleepArmMs = millis();
    g_sleepSeconds = seconds;
}

uint32_t powerSleepRemaining() {
    if (g_sleepSeconds == 0) return 0;
    uint32_t elapsed = millis() - g_sleepArmMs;
    uint32_t total = g_sleepSeconds * 1000UL;
    return elapsed >= total ? 0 : total - elapsed;
}

void powerTick() {
    if (systemOtaActive()) return;
    if (g_standby) {
        // 待机期间任何按键动作由 main 消费后退出
        return;
    }
    if (powerIdleTimeoutReached()) {
        powerEnterStandby();
    }
    if (batShutdownRequested()) {
        LOG_W("PWR", "battery shutdown threshold reached");
        powerDeepSleep(0);
    }
}