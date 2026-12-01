#pragma once

#include <Arduino.h>

#include "types.h"

enum class ImuMaintenance : uint8_t { None = 0, SaveCal, Reinit, RestoreCal };

void imuBegin(const DeviceConfig& cfg);
bool imuReadSample(AttitudeFrame& out);
bool imuReinitialize();
ImuState imuState();
ImuStats imuStats();
void imuSetEnabled(bool enabled);
bool imuIsEnabled();
void imuUpdateCalibration();
CalState imuCalState();
void imuGetCalib(uint8_t out[4]);
bool imuSaveCalibration();
bool imuRestoreCalibration();
bool imuRequestMaintenance(ImuMaintenance cmd, uint32_t timeoutMs, bool* success);
bool imuProcessMaintenance();
bool imuIsCalibrated();
const char* imuCalibrationHint();