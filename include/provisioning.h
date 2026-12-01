#pragma once

#include <Arduino.h>

const char* provisioningPageHtml();
bool provisioningValidate(const char* ssid, const char* pass, char* err, size_t errLen);
bool provisioningSubmit(const char* ssid, const char* pass);