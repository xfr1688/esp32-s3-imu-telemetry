#pragma once

#include <Arduino.h>

#include "types.h"

void webBegin();
void webLoop();
void webBroadcastConfig();
void webBroadcastEvent(EventCode ev);
const char* webToken();
bool webIsStarted();
void webNoteClient();