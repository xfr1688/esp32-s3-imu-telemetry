#pragma once

#include <Arduino.h>

#include "types.h"

void acqStart();
void acqStop();
bool acqCopyLatest(AttitudeFrame& out);
uint16_t acqRateHz();
uint32_t acqFrameCount();
bool acqHasFrame();
void acqSetPsramMissing(bool missing);
void acqSetStorageReadonly(bool ro);
void acqSetLinkAlarm(bool alarm);
uint32_t acqOverrunCount();