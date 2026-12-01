#pragma once

#include <Arduino.h>

void cliBegin();
void cliPoll();
bool cliExecute(const char* line, Print& out);
void cliPrintHelp(Print& out);