#pragma once

#include <Arduino.h>

#include "app_config.h"
#include "types.h"
#include "version.h"

enum class OtaState : uint8_t {
    Idle = 0,
    Ready,
    Receiving,
    Verifying,
    PendingReboot,
    Confirmed,
    Rollback,
    Failed
};

enum class OtaChannel : uint8_t { None = 0, Web, Arduino, Cli };

enum class OtaError : uint16_t {
    None = 0,
    Disabled = 1,
    ImageInvalid = 2,
    TooLarge = 3,
    VersionRejected = 4,
    Checksum = 5,
    Write = 6,
    Transfer = 7,
    Busy = 8,
    Battery = 9,
    Health = 10,
    Auth = 11,
    Layout = 12,
    RollbackTarget = 13
};

enum class OtaLastResult : uint8_t { None = 0, Success, Failed, Cancelled, RolledBack };

struct OtaImageMeta {
    char version[16];
    uint16_t layout;
    uint32_t size;
    char sha256[65];
    bool hasVersion;
    bool hasLayout;
    bool hasSha256;
};

struct OtaConfig {
    uint8_t ota_enabled;
    uint8_t arduino_ota_enabled;
    uint8_t allow_downgrade;
    uint8_t require_confirm;
    uint8_t force_same_version;
    uint16_t session_timeout_s;
    uint8_t idle_timeout_s;
    uint16_t min_battery_mv;
    uint16_t abort_battery_mv;
    char password[64];
};

void otaBegin(const DeviceConfig& cfg);
void otaEarlyBootCheck();
void otaTick();
void otaOnNetStateChanged();
bool otaCompiled();

bool otaBeginSession(OtaChannel ch, const char* clientAddr, const OtaImageMeta& meta,
                     OtaError* err);
bool otaWriteChunk(const uint8_t* data, size_t len, OtaError* err);
bool otaFinishSession(OtaError* err);
void otaAbort(OtaError err);
bool otaIsActive();
OtaChannel otaActiveChannel();
bool otaRequestCancel();

OtaSnapshot otaSnapshot();
bool otaIsEnabled();
bool otaRollbackAvailable();
bool otaSetEnabled(bool on, bool persist);
bool otaSetPassword(const char* pwd);
bool otaMaskedPassword(char* out, size_t cap);
bool otaRevealPassword(char* out, size_t cap);
bool otaManualRollback(bool confirm);
bool otaBuildInfo(char* out, size_t cap);
const char* otaStateString(uint8_t state);
const char* otaChannelString(uint8_t channel);
const char* otaErrorString(uint16_t err);
const char* otaLastResultString(uint8_t result);
const char* otaHostname();
uint16_t otaArduinoPort();
uint32_t otaImageMaxBytes();
OtaConfig otaGetConfig();

// ArduinoOTA 观察模式回调（仅 ota_manager.cpp 内部使用）
void otaArduinoOnStart();
void otaArduinoOnProgress(unsigned int current, unsigned int total);
void otaArduinoOnEnd();
void otaArduinoOnError(int code);