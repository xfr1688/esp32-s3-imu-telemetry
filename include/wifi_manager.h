#pragma once

#include <Arduino.h>

#include "types.h"

void wifiBegin(const DeviceConfig& cfg);
void wifiTick();
NetStatus wifiStatus();
bool wifiIsOnline();
bool wifiIsApMode();
bool wifiSubmitCredentials(const char* ssid, const char* pass);
bool wifiStartAp();
bool wifiStopAp();
void wifiRequestReconnect();
void wifiSetLowPower(bool lowPower);
const char* wifiApSsid();
const char* wifiApPassword();