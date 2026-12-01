#include "ota_manager.h"

#include <ArduinoOTA.h>
#include <Preferences.h>
#include <Update.h>
#include <WiFi.h>
#include <ctype.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "acq_task.h"
#include "battery_manager.h"
#include "config_store.h"
#include "fault_manager.h"
#include "imu_manager.h"
#include "led_manager.h"
#include "log_hub.h"
#include "storage_service.h"
#include "system_state.h"
#include "watchdog.h"
#include "wifi_manager.h"

namespace {

const char* OTA_NS = "otacfg";
const char* KEY_CFG_A = "cfg_a";
const char* KEY_CFG_B = "cfg_b";
const char* KEY_CFG_SEQ = "cfg_seq";
const char* KEY_PEND = "pend";
const char* KEY_LAST = "last";

const uint32_t OTA_CFG_MAGIC = 0x4F544143UL;   // OTAC
const uint32_t OTA_PEND_MAGIC = 0x4F545050UL;  // OTPP
const uint32_t OTA_LAST_MAGIC = 0x4F54504CUL;  // OTPL

struct OtaConfigBlob {
    uint32_t magic;
    uint16_t version;
    uint16_t size;
    uint32_t seq;
    uint32_t crc;
    OtaConfig cfg;
};

struct OtaPendingBlob {
    uint32_t magic;
    uint16_t version;
    uint8_t pending;
    uint8_t targetSlot;
    uint8_t prevSlot;
    uint8_t attempts;
    uint8_t baselineImuOffline;
    char targetVersion[16];
    char prevVersion[16];
    uint32_t startedMs;
    uint32_t crc;
};

struct OtaLastBlob {
    uint32_t magic;
    uint8_t result;
    uint16_t error;
    uint8_t channel;
    uint32_t imageSize;
    char sha8[9];
    uint32_t ts;
    uint32_t crc;
};

Preferences g_prefs;
OtaConfig g_cfg;
uint32_t g_cfgSeq = 0;
bool g_cfgLoaded = false;
char g_hostname[24] = {0};

portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;

OtaState g_state = OtaState::Idle;
OtaChannel g_channel = OtaChannel::None;
uint8_t g_progress = 0;
uint32_t g_received = 0;
uint32_t g_total = 0;
uint32_t g_startedMs = 0;
uint32_t g_lastChunkMs = 0;
uint32_t g_chunkCount = 0;
bool g_sessionActive = false;
char g_clientAddr[24] = {0};
char g_targetVersion[16] = {0};
char g_prevVersion[16] = {0};
uint8_t g_targetSlot = 0;
uint8_t g_prevSlot = 0;
uint8_t g_activeSlot = 0;
bool g_awaitingConfirm = false;
uint32_t g_confirmStartMs = 0;
uint32_t g_lastHealthCheckMs = 0;
uint8_t g_attempts = 0;
bool g_baselineImuOffline = false;
bool g_cancelRequested = false;
esp_ota_handle_t g_otaHandle = 0;
const esp_partition_t* g_targetPartition = nullptr;
const esp_partition_t* g_prevPartition = nullptr;
uint8_t g_header[24] = {0};
uint8_t g_headerLen = 0;
bool g_rebootPending = false;
uint32_t g_rebootAt = 0;
bool g_arduinoStarted = false;
bool g_arduinoSession = false;
bool g_arduinoAbort = false;
bool g_lastOnline = false;
bool g_rollbackAvailable = false;
uint32_t g_lastRollbackCheck = 0;
bool g_prevRecord = false;
OtaLastResult g_lastResult = OtaLastResult::None;
OtaError g_lastErrorCode = OtaError::None;
uint32_t g_lastImageSize = 0;
char g_lastSha8[9] = {0};
uint32_t g_lastTs = 0;

void setErr(OtaError* err, OtaError code) {
    if (err != nullptr) *err = code;
}

uint32_t blobCrc(const void* data, size_t size) {
    return imuCrc32(reinterpret_cast<const uint8_t*>(data), size);
}

bool readBlob(const char* key, void* out, size_t size) {
    if (!g_prefs.isKey(key)) return false;
    if (g_prefs.getBytesLength(key) != size) return false;
    return g_prefs.getBytes(key, out, size) == size;
}

bool writeBlob(const char* key, const void* data, size_t size) {
    return g_prefs.putBytes(key, data, size) == size;
}

void deriveDefaultPassword(char* out, size_t cap) {
    const char* id = imuDeviceId();
    const char* ap = configApPassword();
    char seed[128];
    snprintf(seed, sizeof(seed), "%s|%s|ota", id, ap != nullptr ? ap : "");
    uint32_t digest = imuCrc32(reinterpret_cast<const uint8_t*>(seed), strlen(seed));
    snprintf(out, cap, "o%c%c%c%c-%08lX", id[8], id[9], id[10], id[11],
             (unsigned long)digest);
}

OtaConfig defaultOtaConfig() {
    OtaConfig c;
    memset(&c, 0, sizeof(c));
    c.ota_enabled = 1;
    c.arduino_ota_enabled = 1;
    c.allow_downgrade = 0;
    c.require_confirm = 1;
    c.force_same_version = 0;
    c.session_timeout_s = OTA_DEFAULT_SESSION_TIMEOUT_S;
    c.idle_timeout_s = OTA_DEFAULT_IDLE_TIMEOUT_S;
    c.min_battery_mv = OTA_MIN_BATTERY_MV;
    c.abort_battery_mv = OTA_ABORT_BATTERY_MV;
    deriveDefaultPassword(c.password, sizeof(c.password));
    return c;
}

bool loadOtaConfig() {
    OtaConfigBlob a;
    OtaConfigBlob b;
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    bool okA = readBlob(KEY_CFG_A, &a, sizeof(a)) && a.magic == OTA_CFG_MAGIC;
    bool okB = readBlob(KEY_CFG_B, &b, sizeof(b)) && b.magic == OTA_CFG_MAGIC;
    if (okA) {
        OtaConfigBlob tmp = a;
        tmp.crc = 0;
        if (a.crc != blobCrc(&tmp, sizeof(tmp))) okA = false;
    }
    if (okB) {
        OtaConfigBlob tmp = b;
        tmp.crc = 0;
        if (b.crc != blobCrc(&tmp, sizeof(tmp))) okB = false;
    }

    if (okA && okB) {
        if (b.seq > a.seq) {
            g_cfg = b.cfg;
            g_cfgSeq = b.seq;
        } else {
            g_cfg = a.cfg;
            g_cfgSeq = a.seq;
        }
    } else if (okA) {
        g_cfg = a.cfg;
        g_cfgSeq = a.seq;
    } else if (okB) {
        g_cfg = b.cfg;
        g_cfgSeq = b.seq;
    } else {
        g_cfg = defaultOtaConfig();
        g_cfgSeq = 0;
    }

    if (g_cfg.password[0] == '\0') {
        deriveDefaultPassword(g_cfg.password, sizeof(g_cfg.password));
    }
    if (g_cfg.min_battery_mv < 3300 || g_cfg.min_battery_mv > 3700) {
        g_cfg.min_battery_mv = OTA_MIN_BATTERY_MV;
    }
    if (g_cfg.abort_battery_mv < 3000 || g_cfg.abort_battery_mv >= g_cfg.min_battery_mv) {
        g_cfg.abort_battery_mv = OTA_ABORT_BATTERY_MV;
    }
    g_cfgLoaded = true;
    return true;
}

bool saveOtaConfig() {
    OtaConfigBlob blob;
    memset(&blob, 0, sizeof(blob));
    blob.magic = OTA_CFG_MAGIC;
    blob.version = 1;
    blob.size = sizeof(OtaConfig);
    blob.seq = ++g_cfgSeq;
    blob.crc = 0;
    blob.cfg = g_cfg;
    blob.crc = blobCrc(&blob, sizeof(blob));

    bool toB = (g_cfgSeq & 1u) != 0;
    bool ok = writeBlob(toB ? KEY_CFG_B : KEY_CFG_A, &blob, sizeof(blob));
    if (ok) g_prefs.putUInt(KEY_CFG_SEQ, g_cfgSeq);
    return ok;
}


void writePending(bool pending, uint8_t targetSlot, uint8_t prevSlot, uint8_t attempts,
                  const char* targetVersion, const char* prevVersion,
                  bool baselineImuOffline) {
    OtaPendingBlob p;
    memset(&p, 0, sizeof(p));
    p.magic = OTA_PEND_MAGIC;
    p.version = 1;
    p.pending = pending ? 1 : 0;
    p.targetSlot = targetSlot;
    p.prevSlot = prevSlot;
    p.attempts = attempts;
    p.baselineImuOffline = baselineImuOffline ? 1 : 0;
    if (targetVersion != nullptr) {
        strncpy(p.targetVersion, targetVersion, sizeof(p.targetVersion) - 1);
    }
    if (prevVersion != nullptr) {
        strncpy(p.prevVersion, prevVersion, sizeof(p.prevVersion) - 1);
    }
    p.startedMs = millis();
    p.crc = 0;
    p.crc = blobCrc(&p, sizeof(p));
    writeBlob(KEY_PEND, &p, sizeof(p));
}

void clearPending() {
    OtaPendingBlob p;
    memset(&p, 0, sizeof(p));
    p.magic = OTA_PEND_MAGIC;
    p.pending = 0;
    p.crc = 0;
    p.crc = blobCrc(&p, sizeof(p));
    writeBlob(KEY_PEND, &p, sizeof(p));
}

bool readLast(OtaLastBlob& last) {
    memset(&last, 0, sizeof(last));
    if (!readBlob(KEY_LAST, &last, sizeof(last))) return false;
    if (last.magic != OTA_LAST_MAGIC) return false;
    OtaLastBlob tmp = last;
    tmp.crc = 0;
    return last.crc == blobCrc(&tmp, sizeof(tmp));
}

void writeLastWith(Preferences& p, OtaLastResult result, OtaError err, OtaChannel channel,
                   uint32_t imageSize, const char* sha8) {
    OtaLastBlob last;
    memset(&last, 0, sizeof(last));
    last.magic = OTA_LAST_MAGIC;
    last.result = (uint8_t)result;
    last.error = (uint16_t)err;
    last.channel = (uint8_t)channel;
    last.imageSize = imageSize;
    if (sha8 != nullptr) strncpy(last.sha8, sha8, sizeof(last.sha8) - 1);
    last.ts = millis();
    last.crc = 0;
    last.crc = blobCrc(&last, sizeof(last));
    p.putBytes(KEY_LAST, &last, sizeof(last));
}

void writeLast(OtaLastResult result, OtaError err, OtaChannel channel, uint32_t imageSize,
               const char* sha8) {
    writeLastWith(g_prefs, result, err, channel, imageSize, sha8);
    g_lastResult = result;
    g_lastErrorCode = err;
    g_lastImageSize = imageSize;
    g_lastTs = millis();
    if (sha8 != nullptr) {
        strncpy(g_lastSha8, sha8, sizeof(g_lastSha8) - 1);
    } else {
        g_lastSha8[0] = '\0';
    }
}

bool parseVersion(const char* text, uint8_t& major, uint8_t& minor, uint8_t& patch) {
    if (text == nullptr) return false;
    unsigned a = 0, b = 0, c = 0;
    int consumed = 0;
    if (sscanf(text, "%u.%u.%u%n", &a, &b, &c, &consumed) != 3) return false;
    if (text[consumed] != '\0') return false;
    if (a > 255 || b > 255 || c > 255) return false;
    major = (uint8_t)a;
    minor = (uint8_t)b;
    patch = (uint8_t)c;
    return true;
}

int compareVersion(const char* lhs, const char* rhs) {
    uint8_t a1 = 0, b1 = 0, c1 = 0, a2 = 0, b2 = 0, c2 = 0;
    if (!parseVersion(lhs, a1, b1, c1) || !parseVersion(rhs, a2, b2, c2)) return 0;
    if (a1 != a2) return a1 < a2 ? -1 : 1;
    if (b1 != b2) return b1 < b2 ? -1 : 1;
    if (c1 != c2) return c1 < c2 ? -1 : 1;
    return 0;
}

bool versionAllowed(const char* target) {
    uint8_t a = 0, b = 0, c = 0;
    if (!parseVersion(target, a, b, c)) return false;
    (void)a;
    (void)b;
    (void)c;
    int cmp = compareVersion(target, IMU_FW_VERSION);
    if (cmp < 0 && !g_cfg.allow_downgrade) return false;
    if (cmp == 0 && !g_cfg.force_same_version) return false;
    return true;
}

bool imageHeaderOk(const uint8_t* header) {
    if (header == nullptr) return false;
    if (header[0] != 0xE9) return false;
    uint16_t chip = (uint16_t)header[12] | ((uint16_t)header[13] << 8);
    return chip == 0x0009;
}

bool partitionHeaderOk(const esp_partition_t* part) {
    if (part == nullptr) return false;
    uint8_t header[24];
    memset(header, 0, sizeof(header));
    if (esp_partition_read(part, 0, header, sizeof(header)) != ESP_OK) return false;
    return imageHeaderOk(header);
}

FaultCode faultForOtaError(OtaError err) {
    switch (err) {
        case OtaError::Disabled: return FaultCode::OtaDisabled;
        case OtaError::ImageInvalid: return FaultCode::OtaImageInvalid;
        case OtaError::TooLarge: return FaultCode::OtaTooLarge;
        case OtaError::VersionRejected: return FaultCode::OtaVersionRejected;
        case OtaError::Checksum: return FaultCode::OtaChecksum;
        case OtaError::Write: return FaultCode::OtaWrite;
        case OtaError::Transfer: return FaultCode::OtaTransfer;
        case OtaError::Busy: return FaultCode::OtaBusy;
        case OtaError::Battery: return FaultCode::OtaBattery;
        case OtaError::Health: return FaultCode::OtaHealth;
        case OtaError::Auth: return FaultCode::OtaAuth;
        case OtaError::Layout: return FaultCode::OtaLayout;
        case OtaError::RollbackTarget: return FaultCode::OtaRollbackTarget;
        default: return FaultCode::None;
    }
}

void refreshRollbackAvailable() {
    const esp_partition_t* next = esp_ota_get_next_update_partition(nullptr);
    g_rollbackAvailable = partitionHeaderOk(next);
    g_lastRollbackCheck = millis();
}

void refreshActiveSlot() {
    const esp_partition_t* run = esp_ota_get_running_partition();
    if (run != nullptr && run->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0) {
        g_activeSlot = 0;
    } else {
        g_activeSlot = 1;
    }
}

void pauseServices() {
    g_prevRecord = storageRecordEnabled();
    configSetWritable(false);
    storageSetRecordEnabled(false);
    storageSetLogSinkEnabled(false);
    systemSetOtaActive(true);
    ledSetOtaState(OtaLedState::Active);
}

void restoreServices() {
    systemSetOtaActive(false);
    storageSetRecordEnabled(g_prevRecord);
    storageSetLogSinkEnabled(true);
    configSetWritable(true);
}

void updateProgress(uint8_t pct) {
    if (pct > g_progress) g_progress = pct;
}


void startArduinoOta() {
    if (g_arduinoStarted) return;
    if (!g_cfg.ota_enabled || !g_cfg.arduino_ota_enabled) return;
    if (!wifiIsOnline() || systemInSafeMode()) return;
    ArduinoOTA.setHostname(g_hostname);
    ArduinoOTA.setPort(OTA_ARDUINO_PORT);
    ArduinoOTA.setPassword(g_cfg.password);
    ArduinoOTA.begin();
    g_arduinoStarted = true;
    LOG_I("OTA", "ArduinoOTA listening on %s:%u", g_hostname, OTA_ARDUINO_PORT);
}

void stopArduinoOta() {
    if (!g_arduinoStarted) return;
    ArduinoOTA.end();
    g_arduinoStarted = false;
    LOG_I("OTA", "ArduinoOTA stopped");
}

void buildHostname() {
    const char* id = imuDeviceId();
    snprintf(g_hostname, sizeof(g_hostname), "%s%c%c%c%c", OTA_HOSTNAME_PREFIX,
             (char)tolower(id[8]), (char)tolower(id[9]), (char)tolower(id[10]),
             (char)tolower(id[11]));
}

void confirmSuccess() {
    esp_ota_mark_app_valid_cancel_rollback();
    clearPending();
    g_awaitingConfirm = false;
    g_state = OtaState::Confirmed;
    g_progress = 100;
    writeLast(OtaLastResult::Success, OtaError::None, g_channel, g_lastImageSize,
              g_lastSha8);
    ledSetOtaState(OtaLedState::Success);
    refreshRollbackAvailable();
    LOG_I("OTA", "OTA health confirmed, new firmware valid");
}

void autoRollback() {
    const esp_partition_t* prev = esp_ota_get_next_update_partition(nullptr);
    if (partitionHeaderOk(prev)) {
        if (esp_ota_set_boot_partition(prev) == ESP_OK) {
            clearPending();
            g_awaitingConfirm = false;
            g_state = OtaState::Rollback;
            writeLast(OtaLastResult::RolledBack, OtaError::Health, g_channel,
                      g_lastImageSize, g_lastSha8);
            ledSetOtaState(OtaLedState::RolledBack);
            LOG_W("OTA", "health check failed, rolling back");
            systemRequestReboot();
            return;
        }
    }
    g_awaitingConfirm = false;
    g_state = OtaState::Failed;
    faultRaise(FaultCode::OtaRollbackTarget, FaultLevel::Fatal, "rollback target invalid");
    systemSetSafeMode(true);
    writeLast(OtaLastResult::RolledBack, OtaError::RollbackTarget, g_channel,
              g_lastImageSize, g_lastSha8);
    ledSetOtaState(OtaLedState::Failed);
}

bool healthAllPassed() {
    if (configSnapshot().config_version != CFG_VERSION) return false;
    if (!g_baselineImuOffline && imuStats().chip_id != 0xA0) return false;
    if (!acqHasFrame()) return false;
    if (!storageInfo().mounted) return false;
    if (ESP.getFreeHeap() < 40960) return false;
    return true;
}
}  // namespace

void otaEarlyBootCheck() {
    Preferences p;
    p.begin(OTA_NS, false);
    OtaPendingBlob pend;
    memset(&pend, 0, sizeof(pend));
    bool hasPending = false;
    if (p.isKey(KEY_PEND) && p.getBytesLength(KEY_PEND) == sizeof(pend)) {
        if (p.getBytes(KEY_PEND, &pend, sizeof(pend)) == sizeof(pend) &&
            pend.magic == OTA_PEND_MAGIC) {
            OtaPendingBlob tmp = pend;
            tmp.crc = 0;
            hasPending = (pend.pending != 0 && pend.crc == blobCrc(&tmp, sizeof(tmp)));
        }
    }

    if (hasPending) {
        pend.attempts = (uint8_t)(pend.attempts + 1);
        pend.crc = 0;
        pend.crc = blobCrc(&pend, sizeof(pend));
        p.putBytes(KEY_PEND, &pend, sizeof(pend));

        g_attempts = pend.attempts;
        g_targetSlot = pend.targetSlot;
        g_prevSlot = pend.prevSlot;
        g_baselineImuOffline = pend.baselineImuOffline != 0;
        strncpy(g_targetVersion, pend.targetVersion, sizeof(g_targetVersion) - 1);
        strncpy(g_prevVersion, pend.prevVersion, sizeof(g_prevVersion) - 1);

        if (g_attempts > OTA_ATTEMPT_LIMIT) {
            const esp_partition_t* prev = esp_ota_get_next_update_partition(nullptr);
            if (partitionHeaderOk(prev)) {
                // 清 pending 再切回旧分区，避免重启后再次进入回滚循环
                pend.pending = 0;
                pend.crc = 0;
                pend.crc = blobCrc(&pend, sizeof(pend));
                p.putBytes(KEY_PEND, &pend, sizeof(pend));
                esp_ota_set_boot_partition(prev);
                writeLastWith(p, OtaLastResult::RolledBack, OtaError::Health,
                              OtaChannel::None, 0, nullptr);
                LOG_E("OTA", "连续 %u 次未确认，回滚并重启", g_attempts);
                p.end();
                delay(100);
                ESP.restart();
                return;
            }
            systemSetSafeMode(true);
            faultRaise(FaultCode::OtaRollbackTarget, FaultLevel::Fatal,
                       "pending rollback target invalid");
            writeLastWith(p, OtaLastResult::RolledBack, OtaError::RollbackTarget,
                          OtaChannel::None, 0, nullptr);
            LOG_E("OTA", "回滚目标无效，进入安全模式");
            p.end();
            return;
        }

        g_awaitingConfirm = true;
        g_confirmStartMs = millis();
        g_state = OtaState::PendingReboot;
        g_progress = 95;
        LOG_I("OTA", "OTA 待确认 attempt=%u target=%s", g_attempts,
              g_targetVersion[0] ? g_targetVersion : "-");
    }
    p.end();
}

void otaBegin(const DeviceConfig& cfg) {
    (void)cfg;
    if (!g_cfgLoaded) {
        g_prefs.begin(OTA_NS, false);
        loadOtaConfig();
    }
    refreshActiveSlot();
    buildHostname();

    OtaLastBlob last;
    if (g_prefs.isKey(KEY_LAST)) {
        if (readLast(last)) {
            g_lastResult = (OtaLastResult)last.result;
            g_lastErrorCode = (OtaError)last.error;
            g_lastImageSize = last.imageSize;
            strncpy(g_lastSha8, last.sha8, sizeof(g_lastSha8) - 1);
            g_lastTs = last.ts;
        }
    }

    ArduinoOTA.setHostname(g_hostname);
    ArduinoOTA.setPort(OTA_ARDUINO_PORT);
    ArduinoOTA.setPassword(g_cfg.password);
    ArduinoOTA.setMdnsEnabled(true);
    ArduinoOTA.onStart(otaArduinoOnStart);
    ArduinoOTA.onProgress(otaArduinoOnProgress);
    ArduinoOTA.onEnd(otaArduinoOnEnd);
    ArduinoOTA.onError([](ota_error_t e) { otaArduinoOnError((int)e); });

    refreshRollbackAvailable();
    g_lastOnline = wifiIsOnline();
    if (g_awaitingConfirm) {
        g_state = OtaState::PendingReboot;
        g_progress = 95;
    } else {
        g_state = OtaState::Idle;
        g_channel = OtaChannel::None;
    }
    LOG_I("OTA", "layout=%u max=%lu active=ota_%u rollback=%s",
          (unsigned)IMU_PARTITION_LAYOUT_VERSION, (unsigned long)otaImageMaxBytes(),
          (unsigned)g_activeSlot, g_rollbackAvailable ? "yes" : "no");
}

void otaOnNetStateChanged() {
    if (g_cfg.ota_enabled && g_cfg.arduino_ota_enabled && wifiIsOnline() &&
        !systemInSafeMode()) {
        startArduinoOta();
    } else {
        stopArduinoOta();
    }
}

void otaTick() {
    if (g_rebootPending && (int32_t)(millis() - g_rebootAt) >= 0) {
        g_rebootPending = false;
        LOG_I("OTA", "reboot to apply firmware");
        systemRequestReboot();
    }

    if (g_arduinoStarted) {
        ArduinoOTA.handle();
    }

    bool online = wifiIsOnline();
    if (online != g_lastOnline) {
        g_lastOnline = online;
        otaOnNetStateChanged();
    }

    if ((millis() - g_lastRollbackCheck) >= 5000UL && !g_sessionActive) {
        refreshRollbackAvailable();
    }

    if (g_awaitingConfirm && (millis() - g_lastHealthCheckMs) >= 1000UL) {
        g_lastHealthCheckMs = millis();
        if (healthAllPassed()) {
            confirmSuccess();
        } else if ((millis() - g_confirmStartMs) >= OTA_CONFIRM_TIMEOUT_MS) {
            autoRollback();
        }
    }

    if (g_sessionActive && g_total > 0) {
        uint32_t now = millis();
        if ((now - g_lastChunkMs) > OTA_IDLE_TIMEOUT_MS) {
            otaAbort(OtaError::Transfer);
            return;
        }
        if ((now - g_startedMs) > OTA_SESSION_TIMEOUT_MS) {
            otaAbort(OtaError::Transfer);
            return;
        }
        BatterySnapshot bat = batSnapshot();
        if (!bat.usb_power && bat.mv > 0 && bat.mv < g_cfg.abort_battery_mv) {
            otaAbort(OtaError::Battery);
            return;
        }
        if (!wifiIsOnline() && !wifiIsApMode()) {
            otaAbort(OtaError::Transfer);
            return;
        }
    }
}

bool otaCompiled() {
    return IMU_ENABLE_OTA != 0;
}

bool otaBeginSession(OtaChannel ch, const char* clientAddr, const OtaImageMeta& meta,
                     OtaError* err) {
    setErr(err, OtaError::None);
    if (!g_cfg.ota_enabled || systemInSafeMode()) {
        setErr(err, OtaError::Disabled);
        return false;
    }
    if (!wifiIsOnline() && !wifiIsApMode()) {
        setErr(err, OtaError::Disabled);
        return false;
    }
    if (g_sessionActive) {
        setErr(err, OtaError::Busy);
        return false;
    }
    if (!meta.hasLayout || meta.layout != IMU_PARTITION_LAYOUT_VERSION) {
        setErr(err, OtaError::Layout);
        return false;
    }
    if (!meta.hasVersion || !versionAllowed(meta.version)) {
        setErr(err, OtaError::VersionRejected);
        return false;
    }
    if (meta.size < 1 || meta.size > IMU_OTA_IMAGE_MAX_BYTES) {
        setErr(err, OtaError::TooLarge);
        return false;
    }
    BatterySnapshot bat = batSnapshot();
    if (!bat.usb_power && bat.mv > 0 && bat.mv < g_cfg.min_battery_mv) {
        setErr(err, OtaError::Battery);
        return false;
    }

    g_targetPartition = esp_ota_get_next_update_partition(nullptr);
    g_prevPartition = esp_ota_get_running_partition();
    if (g_targetPartition == nullptr || g_targetPartition == g_prevPartition) {
        setErr(err, OtaError::Write);
        return false;
    }

    pauseServices();
    esp_err_t e = esp_ota_begin(g_targetPartition, meta.size, &g_otaHandle);
    if (e != ESP_OK) {
        g_otaHandle = 0;
        restoreServices();
        setErr(err, OtaError::Write);
        faultRaise(FaultCode::OtaWrite, FaultLevel::Degraded, "esp_ota_begin");
        return false;
    }

    g_sessionActive = true;
    g_channel = ch;
    g_state = OtaState::Ready;
    g_progress = 0;
    g_received = 0;
    g_total = meta.size;
    g_startedMs = millis();
    g_lastChunkMs = millis();
    g_chunkCount = 0;
    g_headerLen = 0;
    g_cancelRequested = false;
    g_targetSlot =
        (g_targetPartition->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_1) ? 1 : 0;
    g_prevSlot = (g_prevPartition->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_1) ? 1 : 0;
    strncpy(g_prevVersion, IMU_FW_VERSION, sizeof(g_prevVersion) - 1);
    strncpy(g_targetVersion, meta.version, sizeof(g_targetVersion) - 1);
    if (clientAddr != nullptr) {
        strncpy(g_clientAddr, clientAddr, sizeof(g_clientAddr) - 1);
    } else {
        g_clientAddr[0] = '\0';
    }
    setErr(err, OtaError::None);
    LOG_I("OTA", "OTA START ch=%s client=%s cur=%s target=%s size=%lu",
          otaChannelString((uint8_t)ch), g_clientAddr, IMU_FW_VERSION, g_targetVersion,
          (unsigned long)meta.size);
    return true;
}

bool otaWriteChunk(const uint8_t* data, size_t len, OtaError* err) {
    setErr(err, OtaError::None);
    if (!g_sessionActive || (g_state != OtaState::Ready && g_state != OtaState::Receiving)) {
        setErr(err, OtaError::Busy);
        return false;
    }
    if (g_cancelRequested) {
        otaAbort(OtaError::Transfer);
        setErr(err, OtaError::Transfer);
        return false;
    }
    if (data == nullptr || len == 0) return true;
    if (g_total == 0) {
        setErr(err, OtaError::Transfer);
        return false;
    }
    if ((uint32_t)len > g_total || g_received > g_total - (uint32_t)len) {
        otaAbort(OtaError::TooLarge);
        setErr(err, OtaError::TooLarge);
        return false;
    }

    if (g_headerLen < sizeof(g_header)) {
        size_t take = sizeof(g_header) - g_headerLen;
        if (take > len) take = len;
        memcpy(g_header + g_headerLen, data, take);
        g_headerLen += (uint8_t)take;
        if (g_headerLen >= sizeof(g_header) && !imageHeaderOk(g_header)) {
            otaAbort(OtaError::ImageInvalid);
            setErr(err, OtaError::ImageInvalid);
            return false;
        }
    }

    size_t offset = 0;
    while (offset < len) {
        size_t chunk = len - offset;
        if (chunk > OTA_MAX_CHUNK) chunk = OTA_MAX_CHUNK;
        esp_err_t e = esp_ota_write(g_otaHandle, data + offset, chunk);
        if (e != ESP_OK) {
            otaAbort(OtaError::Write);
            setErr(err, OtaError::Write);
            return false;
        }
        offset += chunk;
        g_received += (uint32_t)chunk;
        g_chunkCount++;
        g_lastChunkMs = millis();
        watchdogFeed();
    }

    g_state = OtaState::Receiving;
    if (g_total > 0) {
        updateProgress((uint8_t)(5 + (g_received * 65) / g_total));
    }
    if ((g_chunkCount % 8) == 0) {
        BatterySnapshot bat = batSnapshot();
        if (!bat.usb_power && bat.mv > 0 && bat.mv < g_cfg.abort_battery_mv) {
            otaAbort(OtaError::Battery);
            setErr(err, OtaError::Battery);
            return false;
        }
        if (!wifiIsOnline() && !wifiIsApMode()) {
            otaAbort(OtaError::Transfer);
            setErr(err, OtaError::Transfer);
            return false;
        }
    }
    return true;
}

bool otaFinishSession(OtaError* err) {
    setErr(err, OtaError::None);
    if (!g_sessionActive) {
        setErr(err, OtaError::Busy);
        return false;
    }
    if (g_received != g_total) {
        otaAbort(OtaError::Transfer);
        setErr(err, OtaError::Transfer);
        return false;
    }

    g_state = OtaState::Verifying;
    updateProgress(75);
    esp_err_t e = esp_ota_end(g_otaHandle);
    g_otaHandle = 0;
    if (e != ESP_OK) {
        otaAbort(OtaError::Checksum);
        setErr(err, OtaError::Checksum);
        return false;
    }
    if (!partitionHeaderOk(g_targetPartition)) {
        otaAbort(OtaError::ImageInvalid);
        setErr(err, OtaError::ImageInvalid);
        return false;
    }
    e = esp_ota_set_boot_partition(g_targetPartition);
    if (e != ESP_OK) {
        otaAbort(OtaError::Write);
        setErr(err, OtaError::Write);
        return false;
    }

    writePending(true, g_targetSlot, g_prevSlot, 0, g_targetVersion, g_prevVersion,
                 imuStats().chip_id != 0xA0);
    g_state = OtaState::PendingReboot;
    updateProgress(95);
    g_sessionActive = false;
    g_cancelRequested = false;
    const OtaChannel finishedChannel = g_channel;
    g_channel = OtaChannel::None;
    restoreServices();
    ledSetOtaState(OtaLedState::Success);
    g_rebootPending = true;
    g_rebootAt = millis() + 2000;
    LOG_I("OTA", "OTA END ch=%s result=pending elapsed=%lu ms",
          otaChannelString((uint8_t)finishedChannel),
          (unsigned long)(millis() - g_startedMs));
    setErr(err, OtaError::None);
    return true;
}

void otaAbort(OtaError err) {
    if (g_otaHandle != 0) {
        esp_ota_abort(g_otaHandle);
        g_otaHandle = 0;
    }
    if (g_arduinoSession) {
        Update.abort();
    }
    if (!g_sessionActive && g_state == OtaState::Idle) return;

    const OtaChannel finishedChannel = g_channel;
    const bool wasCancelled = g_cancelRequested;
    g_sessionActive = false;
    g_cancelRequested = false;
    g_arduinoSession = false;
    g_channel = OtaChannel::None;
    g_state = OtaState::Failed;
    g_progress = 0;
    g_rebootPending = false;
    restoreServices();
    ledSetOtaState(OtaLedState::Failed);
    writeLast(wasCancelled ? OtaLastResult::Cancelled : OtaLastResult::Failed, err,
              finishedChannel, g_received, nullptr);
    FaultCode code = faultForOtaError(err);
    if (code != FaultCode::None) {
        faultRaise(code, faultCodeDefaultLevel(code), "ota abort");
    }
    LOG_W("OTA", "OTA END ch=%s result=%s code=%s", otaChannelString((uint8_t)finishedChannel),
          wasCancelled ? "cancelled" : "failed", otaErrorString((uint16_t)err));
}

bool otaIsActive() {
    return g_sessionActive;
}

OtaChannel otaActiveChannel() {
    return g_channel;
}

bool otaRequestCancel() {
    if (!g_sessionActive) return false;
    g_cancelRequested = true;
    return true;
}

OtaSnapshot otaSnapshot() {
    OtaSnapshot s;
    memset(&s, 0, sizeof(s));
    portENTER_CRITICAL(&g_mux);
    s.enabled = g_cfg.ota_enabled;
    s.state = (uint8_t)g_state;
    s.channel = (uint8_t)g_channel;
    s.progress_pct = g_progress;
    s.active_slot = g_activeSlot;
    s.rollback_available = g_rollbackAvailable ? 1 : 0;
    s.awaiting_confirm = g_awaitingConfirm ? 1 : 0;
    s.last_result = (uint8_t)g_lastResult;
    s.last_error = (uint16_t)g_lastErrorCode;
    s.layout_version = IMU_PARTITION_LAYOUT_VERSION;
    s.bytes_received = g_received;
    s.total_bytes = g_total;
    s.image_max_bytes = IMU_OTA_IMAGE_MAX_BYTES;
    s.started_at_ms = g_startedMs;
    if (g_startedMs != 0) {
        s.elapsed_ms = millis() - g_startedMs;
        if (s.elapsed_ms > 0) {
            s.rate_bps = (uint32_t)(((uint64_t)g_received * 1000ULL) / s.elapsed_ms);
        }
    }
    s.arduino_port = OTA_ARDUINO_PORT;
    strncpy(s.active_version, IMU_FW_VERSION, sizeof(s.active_version) - 1);
    strncpy(s.target_version, g_targetVersion, sizeof(s.target_version) - 1);
    strncpy(s.previous_version, g_prevVersion, sizeof(s.previous_version) - 1);
    strncpy(s.hostname, g_hostname, sizeof(s.hostname) - 1);
    portEXIT_CRITICAL(&g_mux);
    return s;
}

bool otaIsEnabled() {
    return g_cfg.ota_enabled != 0;
}

bool otaRollbackAvailable() {
    return g_rollbackAvailable;
}

bool otaSetEnabled(bool on, bool persist) {
    if (g_sessionActive) return false;
    g_cfg.ota_enabled = on ? 1 : 0;
    if (persist) saveOtaConfig();
    if (!on) {
        stopArduinoOta();
    } else {
        otaOnNetStateChanged();
    }
    LOG_I("OTA", "ota %s", on ? "enabled" : "disabled");
    return true;
}

bool otaSetPassword(const char* pwd) {
    if (pwd == nullptr) return false;
    size_t len = strlen(pwd);
    if (len < 8 || len > 63) return false;
    if (g_sessionActive) return false;
    strncpy(g_cfg.password, pwd, sizeof(g_cfg.password) - 1);
    g_cfg.password[sizeof(g_cfg.password) - 1] = '\0';
    saveOtaConfig();
    if (g_arduinoStarted) {
        stopArduinoOta();
        startArduinoOta();
    }
    return true;
}

bool otaMaskedPassword(char* out, size_t cap) {
    if (out == nullptr || cap < 9) return false;
    strncpy(out, "********", cap - 1);
    out[cap - 1] = '\0';
    return true;
}

bool otaRevealPassword(char* out, size_t cap) {
    if (out == nullptr || cap == 0) return false;
    strncpy(out, g_cfg.password, cap - 1);
    out[cap - 1] = '\0';
    return true;
}

bool otaManualRollback(bool confirm) {
    if (!confirm) return false;
    if (g_sessionActive) return false;
    const esp_partition_t* prev = esp_ota_get_next_update_partition(nullptr);
    if (!partitionHeaderOk(prev)) {
        faultRaise(FaultCode::OtaRollbackTarget, FaultLevel::Fatal, "no valid previous image");
        return false;
    }
    if (esp_ota_set_boot_partition(prev) != ESP_OK) return false;
    clearPending();
    g_awaitingConfirm = false;
    g_state = OtaState::Rollback;
    writeLast(OtaLastResult::RolledBack, OtaError::None, g_channel, g_lastImageSize,
              g_lastSha8);
    ledSetOtaState(OtaLedState::RolledBack);
    LOG_I("OTA", "manual rollback scheduled");
    systemRequestReboot();
    return true;
}

bool otaBuildInfo(char* out, size_t cap) {
    if (out == nullptr || cap == 0) return false;
    uint32_t imageMax = IMU_OTA_IMAGE_MAX_BYTES;
    uint32_t used = ESP.getSketchSize();
    uint32_t freeBytes = used < imageMax ? imageMax - used : 0;
    snprintf(out, cap,
             "layout=%u app0=%luKB app1=%luKB storage=%luKB max=%lu used=%lu free=%lu "
             "active=ota_%u",
             (unsigned)IMU_PARTITION_LAYOUT_VERSION,
             (unsigned long)(0x300000UL / 1024UL),
             (unsigned long)(0x300000UL / 1024UL),
             (unsigned long)(0x9E0000UL / 1024UL), (unsigned long)imageMax,
             (unsigned long)used, (unsigned long)freeBytes, (unsigned)g_activeSlot);
    return true;
}

const char* otaStateString(uint8_t state) {
    switch ((OtaState)state) {
        case OtaState::Idle: return "idle";
        case OtaState::Ready: return "preparing";
        case OtaState::Receiving: return "receiving";
        case OtaState::Verifying: return "verifying";
        case OtaState::PendingReboot: return "pending_reboot";
        case OtaState::Confirmed: return "valid";
        case OtaState::Rollback: return "rolled_back";
        case OtaState::Failed: return "failed";
    }
    return "unknown";
}

const char* otaChannelString(uint8_t channel) {
    switch ((OtaChannel)channel) {
        case OtaChannel::None: return "none";
        case OtaChannel::Web: return "web";
        case OtaChannel::Arduino: return "arduino";
        case OtaChannel::Cli: return "cli";
    }
    return "none";
}

const char* otaErrorString(uint16_t err) {
    static char buf[16];
    if (err == 0) return "";
    snprintf(buf, sizeof(buf), "E-OTA-%02u", (unsigned)err);
    return buf;
}

const char* otaLastResultString(uint8_t result) {
    switch ((OtaLastResult)result) {
        case OtaLastResult::None: return "none";
        case OtaLastResult::Success: return "success";
        case OtaLastResult::Failed: return "failed";
        case OtaLastResult::Cancelled: return "cancelled";
        case OtaLastResult::RolledBack: return "rolled_back";
    }
    return "none";
}

const char* otaHostname() {
    return g_hostname;
}

uint16_t otaArduinoPort() {
    return OTA_ARDUINO_PORT;
}

uint32_t otaImageMaxBytes() {
    return IMU_OTA_IMAGE_MAX_BYTES;
}

OtaConfig otaGetConfig() {
    return g_cfg;
}

void otaArduinoOnStart() {
    g_arduinoAbort = false;
    if (!g_cfg.ota_enabled || !g_cfg.arduino_ota_enabled || !wifiIsOnline() ||
        systemInSafeMode() || g_sessionActive) {
        g_arduinoAbort = true;
        return;
    }

    g_arduinoSession = true;
    g_sessionActive = true;
    g_channel = OtaChannel::Arduino;
    g_state = OtaState::Receiving;
    g_progress = 0;
    g_received = 0;
    g_total = Update.size();
    g_startedMs = millis();
    g_lastChunkMs = millis();
    g_chunkCount = 0;
    g_headerLen = 0;
    g_cancelRequested = false;
    g_targetPartition = esp_ota_get_next_update_partition(nullptr);
    g_prevPartition = esp_ota_get_running_partition();
    g_targetSlot =
        (g_targetPartition != nullptr &&
         g_targetPartition->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_1)
            ? 1
            : 0;
    g_prevSlot = (g_prevPartition != nullptr &&
                  g_prevPartition->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_1)
                     ? 1
                     : 0;
    strncpy(g_prevVersion, IMU_FW_VERSION, sizeof(g_prevVersion) - 1);
    g_targetVersion[0] = '\0';
    strncpy(g_clientAddr, "arduino", sizeof(g_clientAddr) - 1);
    pauseServices();
    LOG_I("OTA", "OTA START ch=arduino size=%lu", (unsigned long)g_total);
}

void otaArduinoOnProgress(unsigned int current, unsigned int total) {
    if (g_arduinoAbort) {
        Update.abort();
        return;
    }
    if (total > 0) g_total = total;
    g_received = current;
    g_lastChunkMs = millis();
    if (g_total > IMU_OTA_IMAGE_MAX_BYTES) {
        g_arduinoAbort = true;
        Update.abort();
        otaAbort(OtaError::TooLarge);
        return;
    }
    BatterySnapshot bat = batSnapshot();
    if (!bat.usb_power && bat.mv > 0 && bat.mv < g_cfg.abort_battery_mv) {
        g_arduinoAbort = true;
        Update.abort();
        otaAbort(OtaError::Battery);
        return;
    }
    if (!wifiIsOnline() || g_cancelRequested) {
        g_arduinoAbort = true;
        Update.abort();
        otaAbort(OtaError::Transfer);
        return;
    }
    if (g_total > 0) {
        updateProgress((uint8_t)(5 + (g_received * 65) / g_total));
    }
    watchdogFeed();
}

void otaArduinoOnEnd() {
    if (g_arduinoAbort || Update.hasError()) {
        if (g_arduinoSession || g_channel == OtaChannel::Arduino) {
            if (g_prevPartition != nullptr) {
                esp_ota_set_boot_partition(g_prevPartition);
            }
            otaAbort(OtaError::Write);
        }
        g_arduinoAbort = false;
        return;
    }
    g_targetPartition = esp_ota_get_next_update_partition(nullptr);
    writePending(true, g_targetSlot, g_prevSlot, 0, g_targetVersion, g_prevVersion,
                 imuStats().chip_id != 0xA0);
    g_state = OtaState::PendingReboot;
    updateProgress(95);
    g_sessionActive = false;
    const OtaChannel finishedChannel = g_channel;
    g_channel = OtaChannel::None;
    restoreServices();
    ledSetOtaState(OtaLedState::Success);
    g_rebootPending = true;
    g_rebootAt = millis() + 2000;
    LOG_I("OTA", "OTA END ch=%s result=pending", otaChannelString((uint8_t)finishedChannel));
}

void otaArduinoOnError(int code) {
    OtaError err = OtaError::Transfer;
    if (code == OTA_AUTH_ERROR) {
        err = OtaError::Auth;
    } else if (code == OTA_BEGIN_ERROR) {
        err = OtaError::Write;
    } else if (code == OTA_END_ERROR) {
        err = OtaError::Checksum;
    }
    if (g_arduinoSession || g_channel == OtaChannel::Arduino) {
        if (g_prevPartition != nullptr) {
            esp_ota_set_boot_partition(g_prevPartition);
        }
        otaAbort(err);
    }
    g_arduinoAbort = false;
}