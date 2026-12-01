#include "imu_manager.h"

#include <math.h>
#include <string.h>

#include "app_config.h"
#include "bno055_driver.h"
#include "config_store.h"
#include "fault_manager.h"
#include "led_manager.h"
#include "log_hub.h"

namespace {

portMUX_TYPE g_calMux = portMUX_INITIALIZER_UNLOCKED;
ImuState g_state = ImuState::Offline;
bool g_enabled = true;

bool g_hardResetDone = false;
uint8_t g_chipId = 0;
uint8_t g_mode = 0;
uint8_t g_calib[4] = {0, 0, 0, 0};
CalState g_calState = CalState::Uncalibrated;
uint32_t g_calHoldStart = 0;
uint32_t g_magHoldStart = 0;
uint32_t g_lastCalRead = 0;
uint8_t g_badModeCount = 0;
uint32_t g_lastProbeMs = 0;
uint32_t g_failCount = 0;
uint32_t g_retryCount = 0;
uint32_t g_recoverCount = 0;


volatile bool g_maintPending = false;
ImuMaintenance g_maintCmd = ImuMaintenance::None;
bool* g_maintResult = nullptr;
uint32_t g_maintDeadline = 0;
portMUX_TYPE g_maintMux = portMUX_INITIALIZER_UNLOCKED;

int16_t rd16(const uint8_t* p) {
    return (int16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

bool checkRange(const AttitudeFrame& f) {
    if (f.heading_deg < 0.0f || f.heading_deg >= 360.0f) return false;
    if (f.roll_deg < -180.0f || f.roll_deg > 180.0f) return false;
    if (f.pitch_deg < -180.0f || f.pitch_deg > 180.0f) return false;
    if (f.temperature_c < -40.0f || f.temperature_c > 125.0f) return false;

    float qnorm = sqrtf(f.quat_w * f.quat_w + f.quat_x * f.quat_x +
                        f.quat_y * f.quat_y + f.quat_z * f.quat_z);
    if (qnorm < 0.90f || qnorm > 1.10f) return false;
    return true;
}

bool parseSample(const uint8_t raw[34], AttitudeFrame& out) {
    AttitudeFrame f;
    memset(&f, 0, sizeof(f));

    f.gyro[0] = rd16(raw + 0) / 16.0f;
    f.gyro[1] = rd16(raw + 2) / 16.0f;
    f.gyro[2] = rd16(raw + 4) / 16.0f;

    f.heading_deg = rd16(raw + 6) / 16.0f;
    f.roll_deg = rd16(raw + 8) / 16.0f;
    f.pitch_deg = rd16(raw + 10) / 16.0f;

    f.quat_w = rd16(raw + 12) / 16384.0f;
    f.quat_x = rd16(raw + 14) / 16384.0f;
    f.quat_y = rd16(raw + 16) / 16384.0f;
    f.quat_z = rd16(raw + 18) / 16384.0f;

    f.lin_acc[0] = rd16(raw + 20) / 100.0f;
    f.lin_acc[1] = rd16(raw + 22) / 100.0f;
    f.lin_acc[2] = rd16(raw + 24) / 100.0f;

    f.gravity[0] = rd16(raw + 26) / 100.0f;
    f.gravity[1] = rd16(raw + 28) / 100.0f;
    f.gravity[2] = rd16(raw + 30) / 100.0f;

    f.temperature_c = (float)raw[32];

    uint8_t packed = raw[33];
    f.calib[0] = (packed >> 6) & 0x03;  // sys
    f.calib[1] = (packed >> 4) & 0x03;  // gyro
    f.calib[2] = (packed >> 2) & 0x03;  // acc
    f.calib[3] = packed & 0x03;         // mag

    // 归一化四元数（声明式）
    float qnorm = sqrtf(f.quat_w * f.quat_w + f.quat_x * f.quat_x +
                        f.quat_y * f.quat_y + f.quat_z * f.quat_z);
    if (qnorm > 0.98f && qnorm < 1.02f && qnorm > 0.0001f) {
        f.quat_w /= qnorm;
        f.quat_x /= qnorm;
        f.quat_y /= qnorm;
        f.quat_z /= qnorm;
    }

    if (!checkRange(f)) return false;
    out = f;
    return true;
}

bool configureChip() {
    if (!g_imuDriver.beginBus()) {
        g_state = ImuState::Offline;
        return false;
    }
    uint8_t id = 0;
    ImuBusResult r = g_imuDriver.readChipId(id);
    g_chipId = id;
    if (r != ImuBusResult::Ok) {
        g_state = ImuState::Offline;
        faultRaise(FaultCode::ImuOffline, FaultLevel::Degraded, "chip id");
        return false;
    }

    if (g_imuDriver.setMode(BNO055_OPR_CONFIG) != ImuBusResult::Ok) {
        g_state = ImuState::Offline;
        return false;
    }
    delay(20);
    g_imuDriver.setPowerMode(BNO055_PWR_NORMAL);
    g_imuDriver.setUnitConfig(0x00);

    const CalibrationBlob* cal = configCalibration();
    if (cal != nullptr) {
        LOG_I("IMU", "restoring calibration offsets");
        g_imuDriver.writeCalibration(cal->offsets);
        delay(20);
    }

    if (g_imuDriver.setMode(BNO055_OPR_NDOF) != ImuBusResult::Ok) {
        g_state = ImuState::Degraded;
        return false;
    }
    delay(100);

    uint8_t mode = 0;
    for (uint8_t i = 0; i < 3; ++i) {
        if (g_imuDriver.readMode(mode) == ImuBusResult::Ok && mode == BNO055_OPR_NDOF) {
            g_mode = mode;
            g_state = ImuState::Ok;
            g_badModeCount = 0;
            return true;
        }
        delay(20);
    }

    // NDOF 回读失败：回退 IMU 模式
    g_imuDriver.setMode(BNO055_OPR_IMU);
    delay(50);
    g_imuDriver.readMode(g_mode);
    g_state = ImuState::Degraded;
    faultRaise(FaultCode::ImuMode, FaultLevel::Degraded, "ndof readback");
    return true;
}

bool tryBeginOnce() {
    g_hardResetDone = g_imuDriver.hardwareReset();
    if (!configureChip()) return false;
    return true;
}
}  // namespace

void imuBegin(const DeviceConfig& cfg) {
    (void)cfg;
    g_state = ImuState::Initializing;
    ledSetCalibrationState(CalState::Uncalibrated);

    bool ok = false;
    for (uint8_t attempt = 0; attempt < IMU_RETRY_MAX; ++attempt) {
        g_retryCount++;
        if (tryBeginOnce()) {
            ok = true;
            break;
        }
        LOG_W("IMU", "init attempt %u failed", (unsigned)attempt + 1);
        delay(IMU_RETRY_DELAY_MS);
    }

    if (!ok) {
        g_state = ImuState::Offline;
        g_lastProbeMs = millis();
        faultRaise(FaultCode::ImuOffline, FaultLevel::Degraded, "init failed");
        LOG_E("IMU", "BNO055 init failed, will retry every %d ms", IMU_RECOVER_PERIOD_MS);
        return;
    }

    g_failCount = 0;

    LOG_I("IMU", "BNO055 ready chip=0x%02X mode=0x%02X hard_reset=%s",
          g_chipId, g_mode, g_hardResetDone ? "yes" : "no");
}

bool imuReadSample(AttitudeFrame& out) {
    if (!g_enabled) return false;
    if (g_state == ImuState::Offline) {
        if ((millis() - g_lastProbeMs) >= IMU_RECOVER_PERIOD_MS) {
            g_lastProbeMs = millis();
            g_retryCount++;
            if (tryBeginOnce()) {
                g_failCount = 0;
            }
        }
        return false;
    }

    uint8_t raw[34];
    ImuBusResult r = g_imuDriver.burstRead(0x14, raw, sizeof(raw));
    if (r != ImuBusResult::Ok) {
        g_failCount++;
        if (g_failCount >= 3) {
            imuReinitialize();
        }
        return false;
    }

    AttitudeFrame f;
    if (!parseSample(raw, f)) {
        g_failCount++;
        faultRaise(FaultCode::AcqRange, FaultLevel::Warning, "range");
        if (g_failCount >= 5) {
            imuReinitialize();
        }
        return false;
    }

    g_failCount = 0;
    memcpy(g_calib, f.calib, sizeof(g_calib));
    out = f;
    return true;
}

bool imuReinitialize() {
    LOG_W("IMU", "hot recovery: bus reset + full reinit");
    g_recoverCount++;
    g_state = ImuState::Initializing;
    g_imuDriver.recoverBus();
    delay(10);

    for (uint8_t attempt = 0; attempt < IMU_RETRY_MAX; ++attempt) {
        if (tryBeginOnce()) {
            g_failCount = 0;
            LOG_I("IMU", "hot recovery success");
            faultClear(FaultCode::ImuOffline);
            faultClear(FaultCode::ImuBus);
            return true;
        }
        delay(IMU_RETRY_DELAY_MS);
    }
    g_state = ImuState::Offline;
    g_lastProbeMs = millis();
    faultRaise(FaultCode::ImuOffline, FaultLevel::Degraded, "hot recovery failed");
    return false;
}

ImuState imuState() {
    return g_state;
}

ImuStats imuStats() {
    ImuStats s;
    memset(&s, 0, sizeof(s));
    s.state = g_state;
    s.fail = g_failCount;
    s.retry = g_retryCount;
    s.recover = g_recoverCount;
    s.chip_id = g_chipId;
    s.mode = g_mode;
    s.hard_reset = g_hardResetDone;
    return s;
}

void imuSetEnabled(bool enabled) {
    g_enabled = enabled;
}

bool imuIsEnabled() {
    return g_enabled;
}

void imuUpdateCalibration() {
    uint32_t now = millis();
    if ((now - g_lastCalRead) < 100) return;
    g_lastCalRead = now;
    if (g_state == ImuState::Offline) return;

    uint8_t packed = 0;
    if (g_imuDriver.readCalibStatus(packed) != ImuBusResult::Ok) return;

    uint8_t sys = (packed >> 6) & 0x03;
    uint8_t gyro = (packed >> 4) & 0x03;
    uint8_t acc = (packed >> 2) & 0x03;
    uint8_t mag = packed & 0x03;

    portENTER_CRITICAL(&g_calMux);
    g_calib[0] = sys;
    g_calib[1] = gyro;
    g_calib[2] = acc;
    g_calib[3] = mag;

    uint8_t prevMag = g_calib[3];
    (void)prevMag;

    if (mag <= 1 && g_calState == CalState::Calibrated) {
        if (g_magHoldStart == 0) g_magHoldStart = now;
        if ((now - g_magHoldStart) >= 1000UL) {
            g_calState = CalState::MagInterference;
        }
    } else if (mag >= 2) {
        g_magHoldStart = 0;
    }

    if (sys == 3) {
        if (g_calHoldStart == 0) g_calHoldStart = now;
        if ((now - g_calHoldStart) >= 2000UL) {
            if (g_calState != CalState::Calibrated) {
                LOG_I("IMU", "calibration complete sys=%u gyro=%u acc=%u mag=%u",
                      sys, gyro, acc, mag);
            }
            g_calState = CalState::Calibrated;
        }
    } else {
        g_calHoldStart = 0;
        if (g_calState == CalState::Calibrated) {
            g_calState = CalState::Calibrating;
        } else if (sys == 0 && gyro == 0 && acc == 0 && mag == 0) {
            g_calState = CalState::Uncalibrated;
        } else {
            g_calState = CalState::Calibrating;
        }
    }
    portEXIT_CRITICAL(&g_calMux);

    ledSetCalibrationState(g_calState);
}

CalState imuCalState() {
    return g_calState;
}

void imuGetCalib(uint8_t out[4]) {
    portENTER_CRITICAL(&g_calMux);
    memcpy(out, g_calib, 4);
    portEXIT_CRITICAL(&g_calMux);
}

bool imuIsCalibrated() {
    return g_calState == CalState::Calibrated;
}

const char* imuCalibrationHint() {
    uint8_t c[4];
    imuGetCalib(c);
    if (c[2] < 3 || c[1] < 3) return "请保持静止";
    if (c[3] < 3) return "请缓慢做 8 字运动";
    if (c[0] < 3) return "继续做 8 字运动直到系统校准完成";
    return "校准完成";
}

bool imuSaveCalibration() {
    if (g_state == ImuState::Offline) return false;

    uint8_t c[4];
    imuGetCalib(c);
    if (c[0] < 3) {
        LOG_W("IMU", "calibration incomplete sys=%u", c[0]);
        return false;
    }

    if (g_imuDriver.setMode(BNO055_OPR_CONFIG) != ImuBusResult::Ok) return false;
    delay(20);

    CalibrationBlob blob;
    memset(&blob, 0, sizeof(blob));
    ImuBusResult r = g_imuDriver.readCalibration(blob.offsets);
    if (r != ImuBusResult::Ok) {
        g_imuDriver.setMode(BNO055_OPR_NDOF);
        return false;
    }
    blob.saved_at = imuUptimeMs();
    memcpy(blob.levels, c, 4);
    bool ok = configSaveCalibration(blob);

    g_imuDriver.setMode(BNO055_OPR_NDOF);
    delay(50);
    LOG_I("IMU", "calibration saved: %s", ok ? "ok" : "failed");
    return ok;
}

bool imuRestoreCalibration() {
    configClearCalibration();
    return imuReinitialize();
}

bool imuRequestMaintenance(ImuMaintenance cmd, uint32_t timeoutMs, bool* success) {
    portENTER_CRITICAL(&g_maintMux);
    if (g_maintPending) {
        portEXIT_CRITICAL(&g_maintMux);
        return false;
    }
    g_maintCmd = cmd;
    g_maintResult = success;
    g_maintDeadline = millis() + timeoutMs;
    g_maintPending = true;
    portEXIT_CRITICAL(&g_maintMux);
    return true;
}

bool imuProcessMaintenance() {
    ImuMaintenance cmd = ImuMaintenance::None;
    bool* result = nullptr;
    uint32_t deadline = 0;

    portENTER_CRITICAL(&g_maintMux);
    if (g_maintPending) {
        cmd = g_maintCmd;
        result = g_maintResult;
        deadline = g_maintDeadline;
        g_maintPending = false;
        g_maintCmd = ImuMaintenance::None;
    }
    portEXIT_CRITICAL(&g_maintMux);

    if (cmd == ImuMaintenance::None) return false;

    bool ok = false;
    switch (cmd) {
        case ImuMaintenance::SaveCal:
            ok = imuSaveCalibration();
            break;
        case ImuMaintenance::Reinit:
            ok = imuReinitialize();
            break;
        case ImuMaintenance::RestoreCal:
            ok = imuRestoreCalibration();
            break;
        default:
            break;
    }
    if (result != nullptr) *result = ok;
    (void)deadline;
    return true;
}