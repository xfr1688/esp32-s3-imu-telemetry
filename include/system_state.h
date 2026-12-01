#pragma once

#include <Arduino.h>

#include "types.h"

void systemBegin();
void systemSetState(SystemState state);
SystemState systemState();
bool systemReady();
void systemRequestReboot();
void systemRequestFactoryReset();
bool systemTakeRebootRequest();
bool systemTakeFactoryResetRequest();
void systemSetPsramMissing(bool missing);
bool systemPsramMissing();
void systemSetSafeMode(bool safe);
bool systemInSafeMode();
void systemBuildStatus(StatusSnapshot& out);
uint32_t systemBootCount();
void systemMarkFirstFrame();
bool systemFirstFrameSeen();
void systemSetLowBattery(bool low);
void systemTick();
void systemSetReady(bool ready);void systemSetOtaActive(bool active);
bool systemOtaActive();