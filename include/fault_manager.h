#pragma once

#include <Arduino.h>

#include "types.h"

void faultInit();
void faultRaise(FaultCode code, FaultLevel level, const char* ctx = nullptr);
void faultClear(FaultCode code);
bool faultIsActive(FaultCode code);
uint8_t faultGetActive(FaultRecord* out, uint8_t maxCount);
void faultTick();
uint32_t faultGetCount(FaultCode code);
const char* faultCodeToString(FaultCode code);
FaultLevel faultCodeDefaultLevel(FaultCode code);