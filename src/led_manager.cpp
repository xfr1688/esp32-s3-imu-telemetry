#include "led_manager.h"

#include <math.h>

#include "app_config.h"
#include "fault_manager.h"
#include "log_hub.h"

namespace {
struct Effect {
    uint8_t priority;
    uint16_t r;
    uint16_t g;
    uint16_t b;
    uint8_t mode;  // 0=常亮 1=闪烁 2=呼吸 3=灭
    float hz;      // 闪烁频率
    uint16_t periodMs;
};

uint16_t clampChannel(uint16_t value, uint16_t limit) {
    return value > limit ? limit : value;
}

void writePwm(uint16_t r, uint16_t g, uint16_t b) {
    r = clampChannel(r, LED_DUTY_MAX);
    g = clampChannel(g, LED_GREEN_LIMIT);
    b = clampChannel(b, LED_BLUE_LIMIT);
    // 共阳极：逻辑亮度越大越亮，硬件占空比 = MAX - 亮度
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
    ledcWrite(PIN_LED_R, LED_DUTY_MAX - r);
    ledcWrite(PIN_LED_G, LED_DUTY_MAX - g);
    ledcWrite(PIN_LED_B, LED_DUTY_MAX - b);
#else
    ledcWrite(0, LED_DUTY_MAX - r);
    ledcWrite(1, LED_DUTY_MAX - g);
    ledcWrite(2, LED_DUTY_MAX - b);
#endif
}

Effect g_current;
bool g_muted = false;
bool g_startupEffect = true;
SystemState g_state = SystemState::SelfTest;
bool g_online = false;
FaultLevel g_faultLevel = FaultLevel::Info;
bool g_lowBattery = false;
bool g_linkAlarm = false;
CalState g_calState = CalState::Uncalibrated;

uint16_t g_manualR = 0, g_manualG = 0, g_manualB = 0;
uint32_t g_manualUntil = 0;
bool g_manualActive = false;

uint32_t g_startupBeginMs = 0;
bool g_startupRunning = false;


uint32_t g_ultraFlashUntil = 0;
bool g_renderDirty = true;

OtaLedState g_otaState = OtaLedState::None;
uint32_t g_otaFlashUntil = 0;
uint8_t g_otaFlashKind = 0;  // 1 success, 2 failed, 3 rolled back


portMUX_TYPE g_ledMux = portMUX_INITIALIZER_UNLOCKED;

Effect resolve() {
    Effect e;
    memset(&e, 0, sizeof(e));

    if (g_state == SystemState::SafeMode || g_faultLevel == FaultLevel::Fatal) {
        e.priority = 0;
        e.r = 8191;
        e.g = 0;
        e.b = 0;
        e.mode = 1;
        e.hz = 4.0f;
        return e;
    }
    if (g_otaFlashUntil != 0 && (int32_t)(g_otaFlashUntil - millis()) > 0) {
        e.priority = 1;
        e.mode = 1;
        e.hz = 5.0f;
        if (g_otaFlashKind == 1) {
            e.r = 0;
            e.g = 4096;
            e.b = 0;
        } else if (g_otaFlashKind == 2) {
            e.r = 8191;
            e.g = 0;
            e.b = 0;
        } else {
            e.r = 8191;
            e.g = 0;
            e.b = 4096;
        }
        return e;
    }
    if (g_otaState == OtaLedState::Active || g_otaState == OtaLedState::PendingConfirm) {
        e.priority = 1;
        e.r = 4096;
        e.g = 0;
        e.b = 4096;
        e.mode = 2;
        e.hz = 0.5f;
        e.periodMs = (g_otaState == OtaLedState::Active) ? 1000 : 2000;
        return e;
    }
    if (g_manualActive && (int32_t)(g_manualUntil - millis()) > 0) {
        e.priority = 1;
        e.r = g_manualR;
        e.g = g_manualG;
        e.b = g_manualB;
        e.mode = 0;
        return e;
    }
    if (g_faultLevel == FaultLevel::Degraded || g_faultLevel == FaultLevel::Warning) {
        // 仅 IMU 故障类使用红色呼吸；其他警告不覆盖低电/配网灯语
        if (faultIsActive(FaultCode::ImuOffline) || faultIsActive(FaultCode::ImuMode) ||
            faultIsActive(FaultCode::ImuBus)) {
            e.priority = 2;
            e.r = 4915;  // 60%
            e.g = 0;
            e.b = 0;
            e.mode = 2;
            e.hz = 0.5f;
            return e;
        }
    }
    if (g_lowBattery) {
        e.priority = 3;
        e.r = 8191;
        e.g = 2457;  // 30%
        e.b = 0;
        e.mode = 1;
        e.hz = 0.5f;
        return e;
    }
    if (g_state == SystemState::Provisioning) {
        e.priority = 4;
        e.r = 0;
        e.g = 0;
        e.b = 4096;
        e.mode = 1;
        e.hz = 5.0f;
        return e;
    }
    if (g_linkAlarm) {
        e.priority = 5;
        e.r = 8191;
        e.g = 4096;
        e.b = 0;
        e.mode = 0;
        return e;
    }
    if (g_state == SystemState::ImuInit || g_state == SystemState::SelfTest) {
        e.priority = 6;
        e.r = 4096;
        e.g = 2048;
        e.b = 0;
        e.mode = 1;
        e.hz = 1.0f;
        return e;
    }
    if (g_calState == CalState::Calibrating || g_calState == CalState::MagInterference) {
        e.priority = 7;
        e.r = 4096;
        e.g = 2048;
        e.b = 0;
        e.mode = 2;
        e.hz = 0.5f;
        return e;
    }
    if (!g_online) {
        e.priority = 8;
        e.r = 0;
        e.g = 0;
        e.b = 4096;
        e.mode = 1;
        e.hz = 1.0f;
        return e;
    }
    if (g_state == SystemState::Standby || g_state == SystemState::Sleep) {
        e.priority = 10;
        e.mode = 3;
        return e;
    }
    e.priority = 9;
    e.r = 0;
    e.g = 1024;
    e.b = 0;
    e.mode = 0;
    return e;
}

void renderAt(uint32_t now) {
    Effect e = resolve();
    bool otaFailed = (g_otaFlashKind == 2 && g_otaFlashUntil != 0 &&
                      (int32_t)(g_otaFlashUntil - now) > 0);
    if (g_muted && e.priority != 0 && e.priority != 2 && !otaFailed) {
        e.r = e.g = e.b = 0;
        e.mode = 3;
    }

    float scale = 1.0f;
    bool on = true;
    if (e.mode == 1 && e.hz > 0.01f) {
        float period = 1000.0f / e.hz;
        float phase = fmodf((float)now, period) / period;
        on = phase < 0.5f;
        if (!on) scale = 0.0f;
    } else if (e.mode == 2) {
        float period = (e.periodMs == 0) ? 2000.0f : (float)e.periodMs;
        float phase = fmodf((float)now, period) / period;
        scale = (sinf(phase * 6.28318f - 1.5708f) + 1.0f) * 0.5f;
        scale = 0.10f + scale * 0.90f;
    } else if (e.mode == 3) {
        scale = 0.0f;
    }

    if (g_ultraFlashUntil != 0 && (int32_t)(g_ultraFlashUntil - now) > 0) {
        float period = 200.0f;
        float phase = fmodf((float)now, period) / period;
        scale = phase < 0.5f ? 1.0f : 0.0f;
        e.r = 8191;
        e.g = 4096;
        e.b = 4096;
    }

    uint16_t r = (uint16_t)((float)e.r * scale);
    uint16_t g = (uint16_t)((float)e.g * scale);
    uint16_t b = (uint16_t)((float)e.b * scale);
    writePwm(r, g, b);

    portENTER_CRITICAL(&g_ledMux);
    g_current.priority = e.priority;
    g_current.r = r;
    g_current.g = g;
    g_current.b = b;
    g_current.mode = e.mode;
    g_renderDirty = false;
    portEXIT_CRITICAL(&g_ledMux);
}

void ledTask(void* arg) {
    (void)arg;
    uint32_t last = millis();
    for (;;) {
        uint32_t now = millis();
        if ((now - last) >= LED_PERIOD_MS) {
            last = now;

            if (g_startupRunning) {
                uint32_t elapsed = now - g_startupBeginMs;
                if (elapsed < 300) {
                    writePwm(8191, 0, 0);
                } else if (elapsed < 600) {
                    writePwm(0, 2048, 0);
                } else if (elapsed < 900) {
                    writePwm(0, 0, 2048);
                } else if (elapsed < 1200) {
                    writePwm(8191, 4096, 4096);
                } else {
                    g_startupRunning = false;
                    g_renderDirty = true;
                }
            } else {
                renderAt(now);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(LED_PERIOD_MS));
    }
}
}  // namespace

void ledBegin(bool muted, bool startupEffect) {
    g_muted = muted;
    g_startupEffect = startupEffect;

    // 上电先输出高电平（共阳极熄灭），再配置 PWM，避免闪白
    pinMode(PIN_LED_R, OUTPUT);
    pinMode(PIN_LED_G, OUTPUT);
    pinMode(PIN_LED_B, OUTPUT);
    digitalWrite(PIN_LED_R, HIGH);
    digitalWrite(PIN_LED_G, HIGH);
    digitalWrite(PIN_LED_B, HIGH);

#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
    ledcAttach(PIN_LED_R, LED_PWM_HZ, LED_PWM_BITS);
    ledcAttach(PIN_LED_G, LED_PWM_HZ, LED_PWM_BITS);
    ledcAttach(PIN_LED_B, LED_PWM_HZ, LED_PWM_BITS);
    ledcWrite(PIN_LED_R, LED_DUTY_MAX);
    ledcWrite(PIN_LED_G, LED_DUTY_MAX);
    ledcWrite(PIN_LED_B, LED_DUTY_MAX);
#else
    ledcSetup(0, LED_PWM_HZ, LED_PWM_BITS);
    ledcAttachPin(PIN_LED_R, 0);
    ledcSetup(1, LED_PWM_HZ, LED_PWM_BITS);
    ledcAttachPin(PIN_LED_G, 1);
    ledcSetup(2, LED_PWM_HZ, LED_PWM_BITS);
    ledcAttachPin(PIN_LED_B, 2);
    ledcWrite(0, LED_DUTY_MAX);
    ledcWrite(1, LED_DUTY_MAX);
    ledcWrite(2, LED_DUTY_MAX);
#endif

    if (g_startupEffect && !g_muted) {
        g_startupRunning = true;
        g_startupBeginMs = millis();

    }

    xTaskCreatePinnedToCore(ledTask, "ledTask", 2560, nullptr, 3, nullptr, 1);
}

void ledSetSystemState(SystemState s, bool online) {
    g_state = s;
    g_online = online;
    g_renderDirty = true;
}

void ledSetFaultLevel(FaultLevel level) {
    g_faultLevel = level;
    g_renderDirty = true;
}

void ledSetLowBattery(bool on) {
    g_lowBattery = on;
    g_renderDirty = true;
}

void ledSetLinkAlarm(bool on) {
    g_linkAlarm = on;
    g_renderDirty = true;
}

void ledSetCalibrationState(CalState state) {
    g_calState = state;
    g_renderDirty = true;
}

void ledSetManual(uint16_t r, uint16_t g, uint16_t b, uint32_t holdMs) {
    g_manualR = clampChannel(r, LED_DUTY_MAX);
    g_manualG = clampChannel(g, LED_GREEN_LIMIT);
    g_manualB = clampChannel(b, LED_BLUE_LIMIT);
    g_manualUntil = millis() + (holdMs == 0 ? 30000 : holdMs);
    g_manualActive = true;
    g_renderDirty = true;
}

void ledSetMuted(bool muted) {
    g_muted = muted;
    g_renderDirty = true;
}

void ledFlashUltraConfirm() {
    g_ultraFlashUntil = millis() + 600;
}

void ledSetOtaState(OtaLedState state) {
    if (state == OtaLedState::Success) {
        g_otaState = OtaLedState::None;
        g_otaFlashUntil = millis() + 1500;
        g_otaFlashKind = 1;
    } else if (state == OtaLedState::Failed) {
        g_otaState = OtaLedState::None;
        g_otaFlashUntil = millis() + 1500;
        g_otaFlashKind = 2;
    } else if (state == OtaLedState::RolledBack) {
        g_otaState = OtaLedState::None;
        g_otaFlashUntil = millis() + 1500;
        g_otaFlashKind = 3;
    } else {
        g_otaState = state;
        g_otaFlashUntil = 0;
        g_otaFlashKind = 0;
    }
    g_renderDirty = true;
}

void ledTick() {
    // 渲染由 ledTask 负责；此函数用于检查手动覆盖过期与强制重绘
    if (g_manualActive && (int32_t)(g_manualUntil - millis()) <= 0) {
        g_manualActive = false;
        g_renderDirty = true;
    }
    if (g_renderDirty && !g_startupRunning) {
        renderAt(millis());
    }
}

LedSnapshot ledSnapshot() {
    LedSnapshot s;
    portENTER_CRITICAL(&g_ledMux);
    s.priority = g_current.priority;
    s.r = g_current.r;
    s.g = g_current.g;
    s.b = g_current.b;
    s.mode = g_current.mode;
    portEXIT_CRITICAL(&g_ledMux);
    return s;
}