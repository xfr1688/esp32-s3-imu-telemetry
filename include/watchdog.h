#pragma once

#include <Arduino.h>

void watchdogBegin();
void watchdogFeed();
void watchdogResetReasonHook();
bool watchdogIsEnabled();
uint32_t watchdogResetCount();