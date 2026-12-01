#pragma once

#include <Arduino.h>

#include "types.h"

void storageBegin();
bool storageAppendLogLine(const char* line, size_t len);
void storageAppendCsv(const AttitudeFrame& frame);
FsInfo storageInfo();
bool storageFormat(bool confirm);
void storageTick();
void storageSetRecordEnabled(bool enabled);
bool storageRecordEnabled();
void storageSetLogSinkEnabled(bool enabled);
bool storageIsLogSinkEnabled();
bool storageReadOnly();
void storageFlush();
bool storageEnsureDir(const char* path);
const char* storageCsvHeader();
uint8_t storageLogFileCount();
uint8_t storageCsvFileCount();