#pragma once

#include <Arduino.h>

#include "types.h"

void powerBegin(const DeviceConfig& cfg);
void powerTick();
bool powerEnterStandby();
bool powerExitStandby();
bool powerDeepSleep(uint32_t seconds);
bool powerIsStandby();
bool powerIsSleeping();
WakeReason powerWakeReason();
void powerNoteActivity();
bool powerIdleTimeoutReached();
void powerArmSleep(uint32_t seconds);
uint32_t powerSleepRemaining();