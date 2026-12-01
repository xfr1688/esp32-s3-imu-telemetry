#pragma once

#include <Arduino.h>

#include "types.h"

void batBegin(const DeviceConfig& cfg);
void batTick();
BatterySnapshot batSnapshot();
bool batCalibrate(const BatteryCalPoint pts[3]);
bool batClearCalibration();
bool batIsLow();
bool batIsCritical();
bool batShutdownRequested();
uint16_t batLastMv();