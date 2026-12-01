#include "battery_manager.h"

#include <math.h>

#include "app_config.h"
#include "config_store.h"
#include "fault_manager.h"
#include "led_manager.h"
#include "log_hub.h"

namespace {
BatterySnapshot g_snap;
BatteryCalPoint g_cal[3];
bool g_calValid = false;
uint16_t g_lowThreshold = BAT_DEFAULT_LOW_MV;
uint16_t g_criticalThreshold = BAT_DEFAULT_CRITICAL_MV;
uint8_t g_lowCount = 0;
uint8_t g_recoverCount = 0;
uint8_t g_criticalCount = 0;
uint8_t g_adcFaultCount = 0;
uint32_t g_shutdownMs = 0;
bool g_shutdown = false;
uint32_t g_lastSampleMs = 0;
uint16_t g_lastValidMv = 0;
bool g_initialized = false;

uint16_t interpolatePercent(uint16_t mv) {
    if (mv >= BAT_PERCENT_MAX_MV) return 100;
    if (mv <= BAT_PERCENT_MIN_MV) return 0;
    if (mv >= BAT_PERCENT_MID_MV) {
        float t = (float)(mv - BAT_PERCENT_MID_MV) /
                  (float)(BAT_PERCENT_MAX_MV - BAT_PERCENT_MID_MV);
        return (uint16_t)(50.0f + t * 50.0f);
    }
    if (mv >= BAT_PERCENT_LOW_MV) {
        float t = (float)(mv - BAT_PERCENT_LOW_MV) /
                  (float)(BAT_PERCENT_MID_MV - BAT_PERCENT_LOW_MV);
        return (uint16_t)(10.0f + t * 40.0f);
    }
    float t = (float)(mv - BAT_PERCENT_MIN_MV) /
              (float)(BAT_PERCENT_LOW_MV - BAT_PERCENT_MIN_MV);
    return (uint16_t)(t * 10.0f);
}

uint16_t applyCalibration(uint16_t rawMv) {
    if (!g_calValid) return rawMv;
    BatteryCalPoint sorted[3];
    memcpy(sorted, g_cal, sizeof(sorted));
    for (int i = 0; i < 2; ++i) {
        for (int j = i + 1; j < 3; ++j) {
            if (sorted[j].raw_mv < sorted[i].raw_mv) {
                BatteryCalPoint t = sorted[i];
                sorted[i] = sorted[j];
                sorted[j] = t;
            }
        }
    }
    if (rawMv <= sorted[0].raw_mv) {
        int32_t d = (int32_t)rawMv - sorted[0].raw_mv;
        int32_t v = (int32_t)sorted[0].actual_mv + d / 2;
        return (uint16_t)(v < 0 ? 0 : v);
    }
    if (rawMv >= sorted[2].raw_mv) {
        int32_t d = (int32_t)rawMv - sorted[2].raw_mv;
        int32_t v = (int32_t)sorted[2].actual_mv + d / 2;
        return (uint16_t)(v < 0 ? 0 : v);
    }
    for (int i = 0; i < 2; ++i) {
        if (rawMv >= sorted[i].raw_mv && rawMv <= sorted[i + 1].raw_mv) {
            float t = (float)(rawMv - sorted[i].raw_mv) /
                      (float)(sorted[i + 1].raw_mv - sorted[i].raw_mv);
            return (uint16_t)(sorted[i].actual_mv +
                              t * (sorted[i + 1].actual_mv - sorted[i].actual_mv));
        }
    }
    return rawMv;
}

BatterySnapshot sampleOnce() {
    uint32_t sum = 0;
    uint8_t used = 0;
    uint8_t rejected = 0;
    for (uint8_t i = 0; i < BAT_ADC_SAMPLES; ++i) {
        int raw = analogRead(PIN_BAT_ADC);
        uint32_t mv = analogReadMilliVolts(PIN_BAT_ADC);
        uint32_t vbat = mv * 2;
        if (raw == 0 || raw >= BAT_ADC_MAX) {
            rejected++;
            delay(BAT_SAMPLE_GAP_MS);
            continue;
        }
        if (g_lastValidMv != 0 &&
            (int32_t)vbat - (int32_t)g_lastValidMv > 500) {
            if (rejected < 2) {
                rejected++;
                delay(BAT_SAMPLE_GAP_MS);
                continue;
            }
        }
        sum += vbat;
        used++;
        delay(BAT_SAMPLE_GAP_MS);
    }

    BatterySnapshot s;
    memset(&s, 0, sizeof(s));
    if (used == 0) {
        s = g_snap;
        s.adc_fault = true;
        return s;
    }
    uint16_t mv = (uint16_t)(sum / used);
    mv = applyCalibration(mv);
    s.mv = mv;
    s.percent = (uint8_t)interpolatePercent(mv);
    s.valid = true;
    s.adc_fault = false;
    s.usb_power = mv < 2500;
    return s;
}

void batTask(void* arg) {
    (void)arg;
    for (;;) {
        batTick();
        vTaskDelay(pdMS_TO_TICKS(BAT_PERIOD_MS));
    }
}
}  // namespace

void batBegin(const DeviceConfig& cfg) {
    analogReadResolution(12);
    analogSetAttenuation(ADC_11db);
    pinMode(PIN_BAT_ADC, INPUT);

    g_lowThreshold = cfg.battery_low_mv;
    g_criticalThreshold = cfg.battery_critical_mv;
    g_calValid = configLoadBatteryCal(g_cal);

    memset(&g_snap, 0, sizeof(g_snap));
    g_snap = sampleOnce();
    g_lastValidMv = g_snap.mv;
    g_initialized = true;
    g_lastSampleMs = millis();

    LOG_I("BAT", "battery=%u mV (%u%%) adc_fault=%d",
          g_snap.mv, g_snap.percent, g_snap.adc_fault ? 1 : 0);

    xTaskCreatePinnedToCore(batTask, "batTask", 3072, nullptr, 2, nullptr, 1);
}

void batTick() {
    if (!g_initialized) return;
    uint32_t now = millis();
    if ((now - g_lastSampleMs) < BAT_PERIOD_MS) return;
    g_lastSampleMs = now;

    BatterySnapshot s = sampleOnce();
    if (s.adc_fault) {
        if (g_adcFaultCount < 255) g_adcFaultCount++;
        if (g_adcFaultCount >= 3) {
            faultRaise(FaultCode::BatAdc, FaultLevel::Warning, "adc 0/4095");
            ledSetLinkAlarm(true);
        }
        s.mv = g_snap.mv;
        s.percent = g_snap.percent;
        g_snap = s;
        return;
    }
    g_adcFaultCount = 0;

    if (g_lastValidMv != 0 && abs((int32_t)s.mv - (int32_t)g_lastValidMv) > 800) {
        s.mv = g_lastValidMv;
        s.percent = (uint8_t)interpolatePercent(s.mv);
    } else {
        g_lastValidMv = s.mv;
    }

    bool low = s.mv < g_lowThreshold && !s.usb_power;
    if (low) {
        if (g_lowCount < 255) g_lowCount++;
        g_recoverCount = 0;
    } else if (s.mv >= (uint32_t)g_lowThreshold + 100) {
        if (g_recoverCount < 255) g_recoverCount++;
        g_lowCount = 0;
    }

    bool wasLow = g_snap.level >= 1;
    if (g_lowCount >= 3) {
        s.level = 1;
        if (!wasLow) {
            LOG_W("BAT", "low battery warning: %u mV", s.mv);

        }
    } else if (wasLow && g_recoverCount >= 6) {
        s.level = 0;
        LOG_I("BAT", "battery recovered: %u mV", s.mv);
    } else {
        s.level = g_snap.level;
    }

    if (s.mv < BAT_CRITICAL_MV && !s.usb_power) {
        if (g_criticalCount < 255) g_criticalCount++;
    } else if (s.mv >= 3400) {
        g_criticalCount = 0;
        g_shutdownMs = 0;
    }
    if (g_criticalCount >= 3) {
        s.level = 2;
    }
    if (s.mv < BAT_SHUTDOWN_MV && !s.usb_power) {
        if (g_shutdownMs == 0) g_shutdownMs = now;
        if ((now - g_shutdownMs) >= 60000UL) {
            g_shutdown = true;
        }
    } else {
        g_shutdownMs = 0;
    }

    g_snap = s;
    ledSetLowBattery(s.level >= 1);
}

BatterySnapshot batSnapshot() {
    return g_snap;
}

bool batCalibrate(const BatteryCalPoint pts[3]) {
    if (pts == nullptr) return false;
    for (int i = 0; i < 3; ++i) {
        if (pts[i].actual_mv < 2500 || pts[i].actual_mv > 4500) return false;
        if (pts[i].raw_mv < 2500 || pts[i].raw_mv > 4500) return false;
    }
    for (int i = 0; i < 2; ++i) {
        if (pts[i].raw_mv >= pts[i + 1].raw_mv) return false;
    }
    memcpy(g_cal, pts, sizeof(g_cal));
    g_calValid = true;
    return configSaveBatteryCal(pts);
}

bool batClearCalibration() {
    g_calValid = false;
    return configClearBatteryCal();
}

bool batIsLow() {
    return g_snap.level >= 1;
}

bool batIsCritical() {
    return g_snap.level >= 2 || (g_snap.mv != 0 && g_snap.mv < BAT_CRITICAL_MV);
}

bool batShutdownRequested() {
    return g_shutdown;
}

uint16_t batLastMv() {
    return g_snap.mv;
}