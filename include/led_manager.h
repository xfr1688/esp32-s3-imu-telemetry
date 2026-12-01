#pragma once

#include <Arduino.h>

#include "types.h"

enum class OtaLedState : uint8_t {
    None = 0,
    Active,
    Success,
    Failed,
    PendingConfirm,
    RolledBack
};

void ledBegin(bool muted, bool startupEffect);
void ledSetSystemState(SystemState s, bool online);
void ledSetFaultLevel(FaultLevel level);
void ledSetLowBattery(bool on);
void ledSetLinkAlarm(bool on);
void ledSetCalibrationState(CalState state);
void ledSetManual(uint16_t r, uint16_t g, uint16_t b, uint32_t holdMs);
void ledSetMuted(bool muted);
void ledSetOtaState(OtaLedState state);
void ledTick();
LedSnapshot ledSnapshot();
void ledFlashUltraConfirm();