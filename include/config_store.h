#pragma once

#include <Arduino.h>

#include "types.h"

void configBegin();
DeviceConfig configSnapshot();
bool configSave();
uint32_t configRevision();

bool configApplyRate(uint16_t hz);
bool configApplyProtocol(Protocol p);
bool configApplyUdp(uint32_t ip, uint16_t port);
bool configApplyTcp(uint16_t port);
bool configApplyLink(bool on);
bool configApplyRecord(bool on);
bool configApplyLogLevel(LogLevel level);
bool configApplyMute(bool muted);
bool configApplySleepTimeout(uint16_t minutes);
bool configApplyWifi(const char* ssid, const char* pass, uint8_t slot);
bool configClearWifi();
bool configFactoryReset(bool confirm);
void configSetWritable(bool writable);
bool configIsWritable();

const char* configApPassword();
const CalibrationBlob* configCalibration();
bool configSaveCalibration(const CalibrationBlob& blob);
bool configClearCalibration();

bool configLoadBatteryCal(BatteryCalPoint pts[3]);
bool configSaveBatteryCal(const BatteryCalPoint pts[3]);
bool configClearBatteryCal();

uint16_t configAbnormalResetCount();
void configSetAbnormalResetCount(uint16_t v);