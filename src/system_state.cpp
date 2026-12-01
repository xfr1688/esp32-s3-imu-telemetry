#include "system_state.h"

#include <string.h>

#include "acq_task.h"
#include "app_config.h"
#include "battery_manager.h"
#include "config_store.h"
#include "fault_manager.h"
#include "imu_manager.h"
#include "led_manager.h"
#include "link_manager.h"
#include "log_hub.h"
#include "ota_manager.h"
#include "storage_service.h"
#include "version.h"
#include "wifi_manager.h"

namespace {
SystemState g_state = SystemState::SelfTest;
bool g_ready = false;
bool g_psramMissing = false;
bool g_safeMode = false;
bool g_firstFrame = false;
volatile bool g_otaActive = false;

bool g_rebootRequested = false;
bool g_factoryRequested = false;
uint32_t g_bootCount = 0;
uint32_t g_stateSince = millis();
}  // namespace

void systemBegin() {
    g_state = SystemState::SelfTest;
    g_stateSince = millis();
    g_bootCount = configAbnormalResetCount();
    g_ready = false;
    g_firstFrame = false;
}

void systemSetState(SystemState state) {
    if (g_state == state) return;
    LOG_I("SYS", "state %s -> %s", systemStateStr(g_state), systemStateStr(state));
    g_state = state;
    g_stateSince = millis();
    ledSetSystemState(state, wifiIsOnline());
}

SystemState systemState() {
    return g_state;
}

bool systemReady() {
    return g_ready;
}

void systemSetReady(bool ready) {
    g_ready = ready;
}

void systemRequestReboot() {
    g_rebootRequested = true;
}

void systemRequestFactoryReset() {
    g_factoryRequested = true;
}

bool systemTakeRebootRequest() {
    bool v = g_rebootRequested;
    g_rebootRequested = false;
    return v;
}

bool systemTakeFactoryResetRequest() {
    bool v = g_factoryRequested;
    g_factoryRequested = false;
    return v;
}

void systemSetPsramMissing(bool missing) {
    g_psramMissing = missing;
    acqSetPsramMissing(missing);
}

bool systemPsramMissing() {
    return g_psramMissing;
}

void systemSetSafeMode(bool safe) {
    g_safeMode = safe;
}

bool systemInSafeMode() {
    return g_safeMode;
}

uint32_t systemBootCount() {
    return g_bootCount;
}

void systemMarkFirstFrame() {
    g_firstFrame = true;
}

bool systemFirstFrameSeen() {
    return g_firstFrame;
}

void systemSetOtaActive(bool active) {
    g_otaActive = active;
}

bool systemOtaActive() {
    return g_otaActive;
}

void systemSetLowBattery(bool low) {

    ledSetLowBattery(low);
}

void systemTick() {
    uint32_t now = millis();
    if ((now - g_stateSince) > 10000UL && g_bootCount > 0 && g_ready) {
        // 稳定运行后清空异常复位计数
        configSetAbnormalResetCount(0);
        g_bootCount = 0;
    }
}

void systemBuildStatus(StatusSnapshot& st) {
    memset(&st, 0, sizeof(st));
    strncpy(st.fw_version, IMU_FW_VERSION, sizeof(st.fw_version) - 1);
    strncpy(st.build_time, imuBuildTime(), sizeof(st.build_time) - 1);
    strncpy(st.protocol_version, IMU_PROTOCOL_VERSION, sizeof(st.protocol_version) - 1);
    strncpy(st.device_id, imuDeviceId(), sizeof(st.device_id) - 1);
    st.reset_reason = imuResetReason();
    st.wake_reason = WakeReason::PowerOn;
    st.uptime_ms = imuUptimeMs();
    st.system_state = g_state;
    st.wifi = wifiStatus();
    st.imu = imuStats();
    st.imu.rate_hz = acqRateHz();
    imuGetCalib(st.calib);
    st.cal_state = imuCalState();
    st.battery = batSnapshot();
    st.link = linkStats();
    st.link.rate_hz = configSnapshot().report_rate_hz;
    st.storage = storageInfo();
    st.fault_count = faultGetActive(st.faults, FAULT_MAX_ACTIVE);
    st.features = imuFeatureFlags();

    st.counters.frame_seq = acqFrameCount();
    st.counters.tx_ok = st.link.ok;
    st.counters.tx_fail = st.link.fail;
    st.counters.tx_drop = st.link.drop;
    st.counters.reconnect = st.wifi.reconnects;
    st.counters.imu_retry = st.imu.retry;
    st.counters.imu_recover = st.imu.recover;
    st.counters.sample_overrun = acqOverrunCount();
    st.counters.parse_error = st.link.parse_err;
    st.counters.wdt_reset = 0;
    st.counters.abnormal_reset = g_bootCount;
    st.ota = otaSnapshot();
}