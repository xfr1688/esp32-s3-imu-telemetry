#pragma once

#include <Arduino.h>

#include "types.h"

void linkBegin(const DeviceConfig& cfg);
void linkApplyConfig(const DeviceConfig& cfg);
void linkSetEnabled(bool enabled);
LinkStats linkStats();
bool linkIsAlarm();
bool linkSendEvent(EventCode ev, uint16_t code = 0);
uint8_t linkClientCount();
void linkStop();
void linkRequestDiscover();