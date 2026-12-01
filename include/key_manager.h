#pragma once

#include <Arduino.h>

#include "types.h"

void keyBegin();
void keyPoll();
bool keyTakeAction(KeyAction& action, uint32_t& durationMs);
uint32_t keyCount();