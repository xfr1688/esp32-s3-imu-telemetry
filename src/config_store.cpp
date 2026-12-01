#include "config_store.h"

#include <Preferences.h>
#include <esp_random.h>
#include <string.h>

#include "app_config.h"
#include "fault_manager.h"
#include "log_hub.h"

namespace {
const char* NS = "imucfg";
const char* KEY_A = "slot_a";
const char* KEY_B = "slot_b";
const char* KEY_SEQ = "seq";
const char* KEY_AP_PWD = "ap_pwd";
const char* KEY_CAL = "cal_blob";
const char* KEY_BAT_CAL = "bat_cal";
const char* KEY_ABN = "abn_cnt";

struct ConfigBlob {
    uint32_t magic;
    uint16_t version;
    uint16_t size;
    uint32_t seq;
    uint32_t crc;
    DeviceConfig cfg;
};

Preferences g_prefs;
DeviceConfig g_cfg;
CalibrationBlob g_cal;
bool g_calValid = false;
char g_apPwd[13] = {0};
uint32_t g_seq = 0;
uint32_t g_revision = 0;
volatile bool g_writable = true;
portMUX_TYPE g_cfgMux = portMUX_INITIALIZER_UNLOCKED;

uint32_t blobCrc(const ConfigBlob& b) {
    ConfigBlob tmp = b;
    tmp.crc = 0;
    return imuCrc32(reinterpret_cast<const uint8_t*>(&tmp), sizeof(tmp));
}

bool readSlot(const char* key, ConfigBlob& out) {
    if (!g_prefs.isKey(key)) return false;
    size_t len = g_prefs.getBytesLength(key);
    if (len != sizeof(ConfigBlob)) return false;
    if (g_prefs.getBytes(key, &out, sizeof(out)) != sizeof(out)) return false;
    if (out.magic != CFG_MAGIC) return false;
    if (out.version > CFG_VERSION) return false;
    if (out.crc != blobCrc(out)) return false;
    return true;
}

bool writeSlot(const char* key, const DeviceConfig& cfg, uint32_t seq) {
    ConfigBlob b;
    memset(&b, 0, sizeof(b));
    b.magic = CFG_MAGIC;
    b.version = CFG_VERSION;
    b.size = (uint16_t)sizeof(DeviceConfig);
    b.seq = seq;
    b.cfg = cfg;
    b.crc = blobCrc(b);
    size_t written = g_prefs.putBytes(key, &b, sizeof(b));
    return written == sizeof(b);
}

void generateApPassword() {
    static const char charset[] =
        "ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789";
    for (int i = 0; i < 12; ++i) {
        g_apPwd[i] = charset[esp_random() % (sizeof(charset) - 1)];
    }
    g_apPwd[12] = '\0';
    g_prefs.putString(KEY_AP_PWD, g_apPwd);
}

}  // namespace

void configBegin() {
    g_prefs.begin(NS, false);

    ConfigBlob a, b;
    bool okA = readSlot(KEY_A, a);
    bool okB = readSlot(KEY_B, b);
    if (okA && okB) {
        g_cfg = (a.seq >= b.seq) ? a.cfg : b.cfg;
        g_seq = (a.seq >= b.seq) ? a.seq : b.seq;
        LOG_I("CFG", "loaded slot %c seq=%lu", (a.seq >= b.seq) ? 'A' : 'B',
              (unsigned long)g_seq);
    } else if (okA) {
        g_cfg = a.cfg;
        g_seq = a.seq;
        LOG_I("CFG", "loaded slot A seq=%lu", (unsigned long)g_seq);
    } else if (okB) {
        g_cfg = b.cfg;
        g_seq = b.seq;
        LOG_I("CFG", "loaded slot B seq=%lu", (unsigned long)g_seq);
    } else {
        g_cfg = defaultDeviceConfig();
        g_seq = 0;
        LOG_W("CFG", "no valid config, using defaults");
        faultRaise(FaultCode::SysConfig, FaultLevel::Warning, "defaults");
    }

    g_seq = g_prefs.getUInt(KEY_SEQ, g_seq) > g_seq ? g_prefs.getUInt(KEY_SEQ, g_seq) : g_seq;

    if (g_prefs.isKey(KEY_CAL)) {
        size_t len = g_prefs.getBytesLength(KEY_CAL);
        if (len == sizeof(CalibrationBlob) &&
            g_prefs.getBytes(KEY_CAL, &g_cal, sizeof(g_cal)) == sizeof(g_cal)) {
            g_calValid = (g_cal.crc32 == imuCrc32(reinterpret_cast<const uint8_t*>(&g_cal),
                                                   offsetof(CalibrationBlob, crc32)));
        }
    }

    if (g_prefs.isKey(KEY_AP_PWD)) {
        String pwd = g_prefs.getString(KEY_AP_PWD, "");
        if (pwd.length() == 12) {
            strncpy(g_apPwd, pwd.c_str(), sizeof(g_apPwd) - 1);
        }
    }
    if (g_apPwd[0] == '\0') {
        generateApPassword();
        LOG_I("CFG", "generated AP password (use 'wifi apinfo')");
    }
}

DeviceConfig configSnapshot() {
    portENTER_CRITICAL(&g_cfgMux);
    DeviceConfig c = g_cfg;
    portEXIT_CRITICAL(&g_cfgMux);
    return c;
}

uint32_t configRevision() {
    return g_revision;
}

void configSetWritable(bool writable) {
    g_writable = writable;
}

bool configIsWritable() {
    return g_writable;
}

bool configSave() {
    if (!g_writable) {
        faultRaise(FaultCode::StoreWrite, FaultLevel::Warning, "config locked by OTA");
        return false;
    }
    DeviceConfig snapshot;
    portENTER_CRITICAL(&g_cfgMux);
    snapshot = g_cfg;
    portEXIT_CRITICAL(&g_cfgMux);

    uint32_t nextSeq = g_seq + 1;
    bool toB = (nextSeq & 1u) != 0;
    const char* primary = toB ? KEY_B : KEY_A;
    const char* secondary = toB ? KEY_A : KEY_B;

    bool ok = writeSlot(primary, snapshot, nextSeq);
    if (!ok) {
        ok = writeSlot(secondary, snapshot, nextSeq);
    }
    if (ok) {
        g_seq = nextSeq;
        g_prefs.putUInt(KEY_SEQ, g_seq);
        g_revision++;
        return true;
    }
    faultRaise(FaultCode::StoreWrite, FaultLevel::Warning, "config save failed");
    return false;
}

bool configApplyRate(uint16_t hz) {
    if (!g_writable) return false;
    if (hz < 1 || hz > 100) return false;
    portENTER_CRITICAL(&g_cfgMux);
    g_cfg.report_rate_hz = hz;
    portEXIT_CRITICAL(&g_cfgMux);
    g_revision++;
    return configSave();
}

bool configApplyProtocol(Protocol p) {
    if (!g_writable) return false;
    portENTER_CRITICAL(&g_cfgMux);
    g_cfg.protocol = p;
    portEXIT_CRITICAL(&g_cfgMux);
    g_revision++;
    return configSave();
}

bool configApplyUdp(uint32_t ip, uint16_t port) {
    if (!g_writable) return false;

    portENTER_CRITICAL(&g_cfgMux);
    g_cfg.udp_ip = ip;
    g_cfg.udp_port = port;
    if (ip != 0 && port != 0) {
        g_cfg.tcp_port = 0;
    }
    portEXIT_CRITICAL(&g_cfgMux);
    g_revision++;
    return configSave();
}

bool configApplyTcp(uint16_t port) {
    if (!g_writable) return false;
    portENTER_CRITICAL(&g_cfgMux);
    g_cfg.tcp_port = port;
    if (port != 0) {
        g_cfg.udp_ip = 0;
        g_cfg.udp_port = 0;
    }
    portEXIT_CRITICAL(&g_cfgMux);
    g_revision++;
    return configSave();
}

bool configApplyLink(bool on) {
    if (!g_writable) return false;
    portENTER_CRITICAL(&g_cfgMux);
    g_cfg.link_enabled = on;
    portEXIT_CRITICAL(&g_cfgMux);
    g_revision++;
    return configSave();
}

bool configApplyRecord(bool on) {
    if (!g_writable) return false;
    portENTER_CRITICAL(&g_cfgMux);
    g_cfg.record_enabled = on;
    portEXIT_CRITICAL(&g_cfgMux);
    g_revision++;
    return configSave();
}

bool configApplyLogLevel(LogLevel level) {
    if (!g_writable) return false;
    portENTER_CRITICAL(&g_cfgMux);
    g_cfg.log_level = level;
    portEXIT_CRITICAL(&g_cfgMux);
    g_revision++;
    return configSave();
}

bool configApplyMute(bool muted) {
    if (!g_writable) return false;
    portENTER_CRITICAL(&g_cfgMux);
    g_cfg.led_muted = muted;
    portEXIT_CRITICAL(&g_cfgMux);
    g_revision++;
    return configSave();
}

bool configApplySleepTimeout(uint16_t minutes) {
    if (!g_writable) return false;
    if (minutes > 1440) return false;
    portENTER_CRITICAL(&g_cfgMux);
    g_cfg.sleep_timeout_min = minutes;
    portEXIT_CRITICAL(&g_cfgMux);
    g_revision++;
    return configSave();
}

bool configApplyWifi(const char* ssid, const char* pass, uint8_t slot) {
    if (!g_writable) return false;
    if (ssid == nullptr || pass == nullptr) return false;
    size_t sl = strlen(ssid);
    size_t pl = strlen(pass);
    if (sl < 1 || sl > 32 || pl < 8 || pl > 63) return false;
    if (slot > 1) slot = 0;

    portENTER_CRITICAL(&g_cfgMux);
    strncpy(g_cfg.wifi[slot].ssid, ssid, sizeof(g_cfg.wifi[slot].ssid) - 1);
    g_cfg.wifi[slot].ssid[sizeof(g_cfg.wifi[slot].ssid) - 1] = '\0';
    strncpy(g_cfg.wifi[slot].pass, pass, sizeof(g_cfg.wifi[slot].pass) - 1);
    g_cfg.wifi[slot].pass[sizeof(g_cfg.wifi[slot].pass) - 1] = '\0';
    g_cfg.wifi[slot].valid = true;
    if (slot == 0) {
        g_cfg.wifi_slot_count = (g_cfg.wifi[1].valid) ? 2 : 1;
    } else {
        g_cfg.wifi_slot_count = 2;
    }
    portEXIT_CRITICAL(&g_cfgMux);
    g_revision++;
    return configSave();
}

bool configClearWifi() {
    if (!g_writable) return false;
    portENTER_CRITICAL(&g_cfgMux);
    memset(g_cfg.wifi, 0, sizeof(g_cfg.wifi));
    g_cfg.wifi_slot_count = 0;
    portEXIT_CRITICAL(&g_cfgMux);
    g_revision++;
    return configSave();
}

bool configFactoryReset(bool confirm) {
    if (!g_writable) return false;
    if (!confirm) return false;
    g_cfg = defaultDeviceConfig();
    g_prefs.remove(KEY_A);
    g_prefs.remove(KEY_B);
    g_prefs.remove(KEY_SEQ);
    g_prefs.remove(KEY_CAL);
    g_prefs.remove(KEY_BAT_CAL);
    g_prefs.remove(KEY_ABN);
    g_calValid = false;
    g_seq = 0;
    g_revision++;
    return configSave();
}

const char* configApPassword() {
    return g_apPwd;
}

const CalibrationBlob* configCalibration() {
    return g_calValid ? &g_cal : nullptr;
}

bool configSaveCalibration(const CalibrationBlob& blob) {
    if (!g_writable) return false;
    CalibrationBlob copy = blob;
    copy.crc32 = imuCrc32(reinterpret_cast<const uint8_t*>(&copy),
                          offsetof(CalibrationBlob, crc32));
    size_t n = g_prefs.putBytes(KEY_CAL, &copy, sizeof(copy));
    if (n != sizeof(copy)) {
        faultRaise(FaultCode::StoreWrite, FaultLevel::Warning, "cal save failed");
        return false;
    }
    g_cal = copy;
    g_calValid = true;
    return true;
}

bool configClearCalibration() {
    if (!g_writable) return false;
    g_prefs.remove(KEY_CAL);
    memset(&g_cal, 0, sizeof(g_cal));
    g_calValid = false;
    return true;
}

bool configLoadBatteryCal(BatteryCalPoint pts[3]) {
    if (!g_prefs.isKey(KEY_BAT_CAL)) return false;
    size_t len = g_prefs.getBytesLength(KEY_BAT_CAL);
    if (len != sizeof(BatteryCalPoint) * 3) return false;
    return g_prefs.getBytes(KEY_BAT_CAL, pts, sizeof(BatteryCalPoint) * 3) ==
           sizeof(BatteryCalPoint) * 3;
}

bool configSaveBatteryCal(const BatteryCalPoint pts[3]) {
    if (!g_writable) return false;
    size_t n = g_prefs.putBytes(KEY_BAT_CAL, pts, sizeof(BatteryCalPoint) * 3);
    return n == sizeof(BatteryCalPoint) * 3;
}

bool configClearBatteryCal() {
    if (!g_writable) return false;
    g_prefs.remove(KEY_BAT_CAL);
    return true;
}

uint16_t configAbnormalResetCount() {
    return (uint16_t)g_prefs.getUShort(KEY_ABN, 0);
}

void configSetAbnormalResetCount(uint16_t v) {
    g_prefs.putUShort(KEY_ABN, v);
}