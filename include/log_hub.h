#pragma once

#include <Arduino.h>

#include "types.h"

// CRC32 与时间辅助（全局唯一实现）
uint32_t imuCrc32(const uint8_t* data, size_t len);
uint32_t imuUptimeMs();
uint32_t imuBootBaseUs();
void imuCaptureBootBase();
const char* imuDeviceId();
const char* imuBuildTime();
uint32_t imuFeatureFlags();
ResetReason imuResetReason();
const char* resetReasonStr(ResetReason r);
const char* wakeReasonStr(WakeReason w);

DeviceConfig defaultDeviceConfig();
uint32_t ipFromBytes(uint8_t a, uint8_t b, uint8_t c, uint8_t d);
void ipToBytes(uint32_t ip, uint8_t out[4]);

// 日志
void logInit(LogLevel level);
bool logWrite(LogLevel level, const char* module, const char* fmt, ...);
void logSetLevel(LogLevel level);
LogLevel logGetLevel();
void logFlush();
uint32_t logGetDropCount();
bool logRegisterSink(bool (*sink)(const char* line, size_t len), LogLevel minLevel);

#define LOG_E(mod, fmt, ...) logWrite(LogLevel::Error, mod, fmt, ##__VA_ARGS__)
#define LOG_W(mod, fmt, ...) logWrite(LogLevel::Warn, mod, fmt, ##__VA_ARGS__)
#define LOG_I(mod, fmt, ...) logWrite(LogLevel::Info, mod, fmt, ##__VA_ARGS__)
#define LOG_D(mod, fmt, ...) logWrite(LogLevel::Debug, mod, fmt, ##__VA_ARGS__)