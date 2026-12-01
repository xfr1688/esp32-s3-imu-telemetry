#include "acq_task.h"

#include <math.h>
#include <string.h>

#include "app_config.h"
#include "battery_manager.h"
#include "config_store.h"
#include "imu_manager.h"
#include "log_hub.h"
#include "storage_service.h"

namespace {
portMUX_TYPE g_mailboxMux = portMUX_INITIALIZER_UNLOCKED;
AttitudeFrame g_mailbox;
bool g_hasFrame = false;
volatile bool g_running = false;
TaskHandle_t g_acqTaskHandle = nullptr;

uint32_t g_seq = 0;
uint32_t g_tsPrev = 0;
bool g_firstFrame = true;
uint32_t g_frameCount = 0;
uint32_t g_overruns = 0;

uint16_t g_rateHz = 0;
uint32_t g_rateWindowStart = 0;
uint32_t g_rateWindowCount = 0;

bool g_psramMissing = false;
bool g_storageReadonly = false;
bool g_linkAlarm = false;

MotionState g_motion = MotionState::Unknown;
uint32_t g_staticStartMs = 0;
uint32_t g_moveStartMs = 0;

uint32_t g_recordCounter = 0;
uint32_t g_lastCsvMs = 0;

void updateMotion(const AttitudeFrame& f) {
    float accNorm = sqrtf(f.lin_acc[0] * f.lin_acc[0] + f.lin_acc[1] * f.lin_acc[1] +
                          f.lin_acc[2] * f.lin_acc[2]);
    float gyroNorm = sqrtf(f.gyro[0] * f.gyro[0] + f.gyro[1] * f.gyro[1] +
                           f.gyro[2] * f.gyro[2]);
    // 使用重力模长近似静止判定（线性加速度在静止时接近 0）
    float gNorm = sqrtf(f.gravity[0] * f.gravity[0] + f.gravity[1] * f.gravity[1] +
                        f.gravity[2] * f.gravity[2]);
    bool still = (fabsf(gNorm - 9.8f) <= 0.5f) && (gyroNorm <= 2.0f) &&
                 (accNorm <= 0.5f);
    uint32_t now = millis();

    if (still) {
        g_moveStartMs = 0;
        if (g_staticStartMs == 0) g_staticStartMs = now;
        if ((now - g_staticStartMs) >= 2000UL) {
            g_motion = MotionState::Static;
        }
    } else {
        g_staticStartMs = 0;
        if (g_moveStartMs == 0) g_moveStartMs = now;
        if ((now - g_moveStartMs) >= 200UL && g_motion != MotionState::Moving) {
            g_motion = MotionState::Moving;
        }
    }
}

void acqLoop(void* arg) {
    (void)arg;
    TickType_t lastWake = xTaskGetTickCount();
    uint32_t lastCalMs = 0;

    for (;;) {
        AttitudeFrame f;
        bool ok = imuReadSample(f);

        if (ok) {
            uint32_t ts = imuUptimeMs();
            if (ts < g_tsPrev && (g_tsPrev - ts) > 1000) {
                f.flags |= FLAG_TIME_WRAPPED;
            }
            g_tsPrev = ts;

            g_seq++;
            f.seq = g_seq;
            f.timestamp_ms = ts;
            updateMotion(f);
            f.motion_state = (uint8_t)g_motion;
            f.imu_state = (uint8_t)imuState();

            uint16_t flags = 0;
            BatterySnapshot bat = batSnapshot();
            if (bat.level >= 1) flags |= FLAG_LOW_BATTERY;
            if (imuCalState() == CalState::MagInterference) flags |= FLAG_MAG_INTERFERENCE;
            if (g_firstFrame) flags |= FLAG_RESET_FRAME;
            if (g_psramMissing) flags |= FLAG_PSRAM_MISSING;
            if (g_storageReadonly) flags |= FLAG_STORAGE_READONLY;
            if (g_linkAlarm) flags |= FLAG_LINK_ALARM;
            uint8_t cal[4];
            imuGetCalib(cal);
            if (cal[0] == 3 && cal[1] == 3 && cal[2] == 3 && cal[3] == 3) {
                flags |= FLAG_CALIBRATED;
            }
            f.flags = flags;

            portENTER_CRITICAL(&g_mailboxMux);
            g_mailbox = f;
            g_hasFrame = true;
            portEXIT_CRITICAL(&g_mailboxMux);

            g_firstFrame = false;
            g_frameCount++;
            g_rateWindowCount++;

            // CSV 记录（按 record_rate 节流）
            DeviceConfig cfg = configSnapshot();
            if (cfg.record_enabled && IMU_ENABLE_RECORD) {
                uint32_t period = 1000UL / (cfg.record_rate_hz == 0 ? 10 : cfg.record_rate_hz);
                uint32_t now = millis();
                if ((now - g_lastCsvMs) >= period) {
                    g_lastCsvMs = now;
                    storageAppendCsv(f);
                }
            }
            (void)g_recordCounter;

            // 校准状态 10Hz 更新
            uint32_t now = millis();
            if ((now - lastCalMs) >= 100) {
                lastCalMs = now;
                imuUpdateCalibration();
            }
        } else {
            // 读取失败：不推进 seq，由下一周期自然重试
        }

        // 维护命令在采样周期边界执行
        imuProcessMaintenance();

        // 1s 采样率窗口
        uint32_t now = millis();
        if ((now - g_rateWindowStart) >= 1000UL) {
            g_rateHz = (uint16_t)g_rateWindowCount;
            g_rateWindowCount = 0;
            g_rateWindowStart = now;
        }

        BaseType_t late = xTaskDelayUntil(&lastWake, pdMS_TO_TICKS(ACQ_PERIOD_MS));
        if (late == pdFALSE) {
            // vTaskDelayUntil 返回 pdFALSE 表示已错过节拍
            g_overruns++;
        }
    }
}
}  // namespace

void acqStart() {
    if (g_running) return;
    g_running = true;
    g_rateWindowStart = millis();
    g_rateWindowCount = 0;
    xTaskCreatePinnedToCore(acqLoop, "acqTask", 4096, nullptr, 6, &g_acqTaskHandle, 1);
}

void acqStop() {
    if (!g_running) return;
    g_running = false;
    if (g_acqTaskHandle != nullptr) {
        vTaskDelete(g_acqTaskHandle);
        g_acqTaskHandle = nullptr;
    }
}

bool acqCopyLatest(AttitudeFrame& out) {
    bool ok = false;
    portENTER_CRITICAL(&g_mailboxMux);
    if (g_hasFrame) {
        out = g_mailbox;
        ok = true;
    }
    portEXIT_CRITICAL(&g_mailboxMux);
    return ok;
}

uint16_t acqRateHz() {
    return g_rateHz;
}

uint32_t acqFrameCount() {
    return g_frameCount;
}

bool acqHasFrame() {
    bool ok = false;
    portENTER_CRITICAL(&g_mailboxMux);
    ok = g_hasFrame;
    portEXIT_CRITICAL(&g_mailboxMux);
    return ok;
}

void acqSetPsramMissing(bool missing) {
    g_psramMissing = missing;
}

void acqSetStorageReadonly(bool ro) {
    g_storageReadonly = ro;
}

void acqSetLinkAlarm(bool alarm) {
    g_linkAlarm = alarm;
}

uint32_t acqOverrunCount() {
    return g_overruns;
}