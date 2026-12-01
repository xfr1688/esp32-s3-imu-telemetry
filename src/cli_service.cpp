#include "cli_service.h"

#include <FS.h>
#include <LittleFS.h>
#include <Wire.h>
#include <string.h>
#include <strings.h>

#include "acq_task.h"
#include "app_config.h"
#include "battery_manager.h"
#include "bno055_driver.h"
#include "config_store.h"
#include "fault_manager.h"
#include "imu_manager.h"
#include "led_manager.h"
#include "link_manager.h"
#include "log_hub.h"
#include "ota_manager.h"
#include "power_manager.h"
#include "protocol.h"
#include "storage_service.h"
#include "system_state.h"
#include "version.h"
#include "watchdog.h"
#include "wifi_manager.h"

namespace {
struct LineBuffer {
    char buf[CLI_LINE_MAX + 2];
    uint8_t len;
    bool overflow;
};

LineBuffer g_usb;
LineBuffer g_uart;

void resetBuffer(LineBuffer& lb) {
    lb.len = 0;
    lb.overflow = false;
}

void printStatus(Print& out) {
    StatusSnapshot st;
    systemBuildStatus(st);
    char ip[16];
    snprintf(ip, sizeof(ip), "%u.%u.%u.%u", (unsigned)((st.wifi.ip >> 0) & 0xFF),
             (unsigned)((st.wifi.ip >> 8) & 0xFF), (unsigned)((st.wifi.ip >> 16) & 0xFF),
             (unsigned)((st.wifi.ip >> 24) & 0xFF));

    out.printf("fw=%s build=%s proto=%s device=%s\n", st.fw_version, st.build_time,
               st.protocol_version, st.device_id);
    out.printf("uptime_ms=%lu reset=%s wake=%s state=%s\n",
               (unsigned long)st.uptime_ms, resetReasonStr(st.reset_reason),
               wakeReasonStr(st.wake_reason), systemStateStr(st.system_state));
    out.printf("wifi state=%s ssid=%s ip=%s rssi=%d reconnects=%lu online_ms=%lu\n",
               netStateStr(st.wifi.state), st.wifi.ssid, ip, (int)st.wifi.rssi,
               (unsigned long)st.wifi.reconnects, (unsigned long)st.wifi.online_ms);
    out.printf("imu state=%s rate=%u fail=%lu retry=%lu recover=%lu chip=0x%02X mode=0x%02X\n",
               imuStateStr(st.imu.state), st.imu.rate_hz, (unsigned long)st.imu.fail,
               (unsigned long)st.imu.retry, (unsigned long)st.imu.recover, st.imu.chip_id,
               st.imu.mode);
    out.printf("cal state=%s levels=[%u,%u,%u,%u] hint=%s\n", calStateStr(st.cal_state),
               st.calib[0], st.calib[1], st.calib[2], st.calib[3], imuCalibrationHint());
    out.printf("bat mv=%u pct=%u level=%u adc_fault=%d usb=%d\n", st.battery.mv,
               st.battery.percent, st.battery.level, st.battery.adc_fault ? 1 : 0,
               st.battery.usb_power ? 1 : 0);
    out.printf("link mode=%s proto=%s rate=%u ok=%lu fail=%lu drop=%lu clients=%u\n",
               st.link.mode == LinkMode::Udp ? "udp"
                                             : (st.link.mode == LinkMode::Tcp ? "tcp" : "off"),
               protocolStr(st.link.protocol), st.link.rate_hz, (unsigned long)st.link.ok,
               (unsigned long)st.link.fail, (unsigned long)st.link.drop, st.link.clients);
    out.printf("storage mounted=%d total_kb=%lu used_kb=%lu logs=%u csv=%u readonly=%d\n",
               st.storage.mounted ? 1 : 0, (unsigned long)st.storage.total_kb,
               (unsigned long)st.storage.used_kb, st.storage.log_files, st.storage.csv_files,
               st.storage.read_only ? 1 : 0);
    out.printf("faults=%u frame_seq=%lu features=%lu\n", st.fault_count,
               (unsigned long)st.counters.frame_seq, (unsigned long)st.features);
    for (uint8_t i = 0; i < st.fault_count; ++i) {
        out.printf("  fault %s level=%s count=%u ctx=%s\n",
                   faultCodeToString(st.faults[i].code), faultLevelStr(st.faults[i].level),
                   st.faults[i].count, st.faults[i].context);
    }
}

void printDiag(Print& out) {
    ImuStats imu = imuStats();
    out.printf("hard_reset=%s chip_id=0x%02X mode=0x%02X state=%s\n",
               imu.hard_reset ? "yes" : "no", imu.chip_id, imu.mode,
               imuStateStr(imu.state));
    out.printf("units=euler:deg gyro:deg/s acc:m/s2 temp:C quat:unitless\n");
    out.printf("heap_free=%lu heap_min=%lu psram_size=%lu psram_free=%lu\n",
               (unsigned long)ESP.getFreeHeap(), (unsigned long)ESP.getMinFreeHeap(),
               (unsigned long)ESP.getPsramSize(), (unsigned long)ESP.getFreePsram());
    out.printf("sample_rate=%u overrun=%lu log_drop=%lu wdt=%s\n", acqRateHz(),
               (unsigned long)acqOverrunCount(), (unsigned long)logGetDropCount(),
               watchdogIsEnabled() ? "on" : "off");
    FaultRecord faults[FAULT_MAX_ACTIVE];
    uint8_t n = faultGetActive(faults, FAULT_MAX_ACTIVE);
    out.printf("active_faults=%u\n", n);
    for (uint8_t i = 0; i < n; ++i) {
        out.printf("  %s level=%s count=%lu ctx=%s\n", faultCodeToString(faults[i].code),
                   faultLevelStr(faults[i].level),
                   (unsigned long)faultGetCount(faults[i].code), faults[i].context);
    }
}

void cmdI2cScan(Print& out) {
    // 先给 BNO055 一次硬件复位脉冲（低有效），排除卡在复位态
    pinMode(PIN_IMU_RST, OUTPUT);
    digitalWrite(PIN_IMU_RST, LOW);
    delay(10);
    digitalWrite(PIN_IMU_RST, HIGH);
    delay(50);

    const uint32_t rates[2] = {100000, IMU_I2C_HZ};
    for (uint8_t k = 0; k < 2; ++k) {
        Wire.begin(PIN_IMU_SDA, PIN_IMU_SCL);
        Wire.setClock(rates[k]);
        uint8_t found = 0;
        out.printf("i2c scan SDA=%d SCL=%d @%luHz:\n", PIN_IMU_SDA, PIN_IMU_SCL,
                   (unsigned long)rates[k]);
        watchdogFeed();
        for (uint8_t addr = 0x08; addr < 0x78; ++addr) {
            Wire.beginTransmission(addr);
            uint8_t err = Wire.endTransmission();
            if (err == 0) {
                out.printf("  found 0x%02X%s\n", addr,
                           addr == BNO055_ADDR ? " (BNO055 expected)" : "");
                ++found;
            }
            if ((addr & 0x0F) == 0x0F) watchdogFeed();
        }
        Wire.beginTransmission(BNO055_ADDR);
        uint8_t probeErr = Wire.endTransmission();
        out.printf("  probe 0x%02X err=%u (0=ack,2=nack,5=timeout) done=%u device(s)\n",
                   BNO055_ADDR, probeErr, found);
        watchdogFeed();
    }
}

void cmdGpioRead(Print& out) {
    const uint8_t pins[4] = {PIN_IMU_SDA, PIN_IMU_SCL, PIN_IMU_INT, PIN_IMU_RST};
    const char* names[4] = {"SDA", "SCL", "INT", "RST"};
    for (uint8_t i = 0; i < 4; ++i) {
        pinMode(pins[i], INPUT);
        int floating = digitalRead(pins[i]);
        pinMode(pins[i], INPUT_PULLUP);
        int pulled = digitalRead(pins[i]);
        pinMode(pins[i], INPUT);
        out.printf("%s GPIO%d: float=%d pullup=%d\n", names[i], pins[i], floating, pulled);
    }
}

void cmdI2cReadReg(Print& out, uint8_t addr, uint8_t reg, uint8_t len) {
    if (len == 0 || len > 8) len = 2;
    Wire.begin(PIN_IMU_SDA, PIN_IMU_SCL);
    Wire.setClock(100000);
    Wire.setTimeOut(IMU_I2C_TIMEOUT_MS);
    Wire.beginTransmission(addr);
    Wire.write(reg);
    uint8_t werr = Wire.endTransmission(false);
    out.printf("  rd addr=0x%02X reg=0x%02X write_err=%u", addr, reg, werr);
    if (werr != 0) { out.printf("\n"); return; }
    size_t got = Wire.requestFrom((uint8_t)addr, (uint8_t)len);
    out.printf(" req=%u got=%u:", (unsigned)len, (unsigned)got);
    for (size_t i = 0; i < got; ++i) out.printf(" 0x%02X", (uint8_t)Wire.read());
    out.printf("\n");
}

void printLogList(Print& out) {
    out.printf("log files:\n");
    for (uint8_t i = 0; i < LOG_FILE_MAX; ++i) {
        char path[24];
        snprintf(path, sizeof(path), "/log/log%u.txt", (unsigned)i);
        if (LittleFS.exists(path)) {
            File f = LittleFS.open(path, "r");
            out.printf("  %s size=%lu\n", path, f ? (unsigned long)f.size() : 0);
            if (f) f.close();
        }
    }
}

bool exportLog(Print& out, uint8_t index) {
    char path[24];
    snprintf(path, sizeof(path), "/log/log%u.txt", (unsigned)index);
    File f = LittleFS.open(path, "r");
    if (!f) {
        out.printf("no such file: %s\n", path);
        return false;
    }
    uint32_t crc = 0;
    uint8_t buf[256];
    out.printf("BEGIN %s %lu\n", path, (unsigned long)f.size());
    while (f.available()) {
        size_t n = f.read(buf, sizeof(buf));
        if (n == 0) break;
        for (size_t i = 0; i < n; ++i) {
            out.write(buf[i]);
        }
    }
    out.printf("\nEND %08lX\n", (unsigned long)crc);
    f.close();
    return true;
}

void clearLogs(Print& out) {
    for (uint8_t i = 0; i < LOG_FILE_MAX; ++i) {
        char path[24];
        snprintf(path, sizeof(path), "/log/log%u.txt", (unsigned)i);
        if (LittleFS.exists(path)) LittleFS.remove(path);
    }
    out.printf("logs cleared\n");
}

int parseIp(const char* s, uint32_t& ip) {
    int a, b, c, d;
    if (sscanf(s, "%d.%d.%d.%d", &a, &b, &c, &d) != 4) return 0;
    if (a < 0 || a > 255 || b < 0 || b > 255 || c < 0 || c > 255 || d < 0 || d > 255) {
        return 0;
    }
    ip = ipFromBytes((uint8_t)a, (uint8_t)b, (uint8_t)c, (uint8_t)d);
    return 1;
}

void cmdWifi(Print& out, int argc, char** argv) {
    if (argc < 2) {
        out.printf("usage: wifi set <ssid> <pass> | wifi status | wifi apinfo | wifi ap on|off\n");
        return;
    }
    if (strcasecmp(argv[1], "set") == 0) {
        if (argc < 4) {
            out.printf("usage: wifi set <ssid> <pass>\n");
            return;
        }
        bool ok = configApplyWifi(argv[2], argv[3], 0);
        if (ok) {
            wifiSubmitCredentials(argv[2], argv[3]);
            out.printf("wifi credentials saved ssid=%s pass=***\n", argv[2]);
        } else {
            out.printf("wifi set failed: ssid 1~32, pass 8~63\n");
        }
        return;
    }
    if (strcasecmp(argv[1], "status") == 0) {
        NetStatus s = wifiStatus();
        out.printf("state=%s ssid=%s rssi=%d reconnects=%lu online_ms=%lu err=%s\n",
                   netStateStr(s.state), s.ssid, (int)s.rssi, (unsigned long)s.reconnects,
                   (unsigned long)s.online_ms, s.last_error);
        return;
    }
    if (strcasecmp(argv[1], "apinfo") == 0) {
        out.printf("ap_ssid=%s ap_pass=%s ap_ip=192.168.4.1\n", wifiApSsid(), wifiApPassword());
        return;
    }
    if (strcasecmp(argv[1], "ap") == 0 && argc >= 3) {
        if (strcasecmp(argv[2], "on") == 0) {
            wifiStartAp();
            out.printf("ap mode on\n");
        } else {
            wifiStopAp();
            out.printf("ap mode off\n");
        }
        return;
    }
    out.printf("unknown wifi subcommand\n");
}

void cmdCal(Print& out, int argc, char** argv) {
    if (argc < 2) {
        out.printf("usage: cal status|save|restore confirm\n");
        return;
    }
    if (strcasecmp(argv[1], "status") == 0) {
        uint8_t c[4];
        imuGetCalib(c);
        out.printf("cal state=%s levels=[%u,%u,%u,%u] hint=%s\n", calStateStr(imuCalState()),
                   c[0], c[1], c[2], c[3], imuCalibrationHint());
        return;
    }
    if (strcasecmp(argv[1], "save") == 0) {
        bool ok = false;
        imuRequestMaintenance(ImuMaintenance::SaveCal, 3000, &ok);
        out.printf("cal save requested (calibration must be complete)\n");
        return;
    }
    if (strcasecmp(argv[1], "restore") == 0) {
        if (argc < 3 || strcasecmp(argv[2], "confirm") != 0) {
            out.printf("cal restore requires: cal restore confirm\n");
            return;
        }
        configClearCalibration();
        imuRequestMaintenance(ImuMaintenance::Reinit, 3000, nullptr);
        out.printf("calibration cleared, IMU reinit requested\n");
        return;
    }
    out.printf("unknown cal subcommand\n");
}

void cmdBat(Print& out, int argc, char** argv) {
    if (argc < 2) {
        BatterySnapshot b = batSnapshot();
        out.printf("bat mv=%u pct=%u level=%u adc_fault=%d\n", b.mv, b.percent, b.level,
                   b.adc_fault ? 1 : 0);
        return;
    }
    if (strcasecmp(argv[1], "cal") == 0 && argc >= 8) {
        BatteryCalPoint pts[3];
        for (int i = 0; i < 3; ++i) {
            pts[i].actual_mv = (uint16_t)atoi(argv[2 + i * 2]);
            pts[i].raw_mv = (uint16_t)atoi(argv[3 + i * 2]);
        }
        bool ok = batCalibrate(pts);
        out.printf("bat cal %s\n", ok ? "ok" : "rejected");
        return;
    }
    if (strcasecmp(argv[1], "clear") == 0) {
        batClearCalibration();
        out.printf("battery calibration cleared\n");
        return;
    }
    out.printf("usage: bat | bat cal <mv> <raw> x3 | bat clear\n");
}

void cmdLed(Print& out, int argc, char** argv) {
    if (argc < 2) {
        out.printf("usage: led <r> <g> <b> | led auto | led mute on|off\n");
        return;
    }
    if (strcasecmp(argv[1], "auto") == 0) {
        ledSetManual(0, 0, 0, 1);
        out.printf("led auto\n");
        return;
    }
    if (strcasecmp(argv[1], "mute") == 0 && argc >= 3) {
        bool mute = strcasecmp(argv[2], "on") == 0;
        configApplyMute(mute);
        ledSetMuted(mute);
        out.printf("led mute %s\n", mute ? "on" : "off");
        return;
    }
    if (argc >= 4) {
        int r = atoi(argv[1]);
        int g = atoi(argv[2]);
        int b = atoi(argv[3]);
        if (r < 0 || r > 8191 || g < 0 || g > 8191 || b < 0 || b > 8191) {
            out.printf("led values must be 0~8191\n");
            return;
        }
        ledSetManual((uint16_t)r, (uint16_t)g, (uint16_t)b, 30000);
        out.printf("led manual r=%d g=%d b=%d (30s)\n", r, g, b);
        return;
    }
    out.printf("usage: led <r> <g> <b>\n");
}

void cmdLog(Print& out, int argc, char** argv) {
    if (argc < 2) {
        out.printf("usage: log level error|warn|info|debug | log list | log export <0-2> | log clear\n");
        return;
    }
    if (strcasecmp(argv[1], "level") == 0 && argc >= 3) {
        LogLevel level = LogLevel::Info;
        if (strcasecmp(argv[2], "error") == 0) level = LogLevel::Error;
        else if (strcasecmp(argv[2], "warn") == 0) level = LogLevel::Warn;
        else if (strcasecmp(argv[2], "debug") == 0) level = LogLevel::Debug;
        configApplyLogLevel(level);
        logSetLevel(level);
        out.printf("log level=%s\n", logLevelStr(level));
        return;
    }
    if (strcasecmp(argv[1], "list") == 0) {
        printLogList(out);
        return;
    }
    if (strcasecmp(argv[1], "export") == 0) {
        int idx = argc >= 3 ? atoi(argv[2]) : 0;
        if (idx < 0 || idx >= LOG_FILE_MAX) {
            out.printf("log index 0~%d\n", LOG_FILE_MAX - 1);
            return;
        }
        exportLog(out, (uint8_t)idx);
        return;
    }
    if (strcasecmp(argv[1], "clear") == 0) {
        clearLogs(out);
        return;
    }
    out.printf("unknown log subcommand\n");
}

void cmdFs(Print& out, int argc, char** argv) {
    if (argc < 2 || strcasecmp(argv[1], "info") == 0) {
        FsInfo i = storageInfo();
        out.printf("fs mounted=%d total_kb=%lu used_kb=%lu logs=%u csv=%u readonly=%d\n",
                   i.mounted ? 1 : 0, (unsigned long)i.total_kb, (unsigned long)i.used_kb,
                   i.log_files, i.csv_files, i.read_only ? 1 : 0);
        return;
    }
    if (strcasecmp(argv[1], "format") == 0) {
        if (argc < 3 || strcasecmp(argv[2], "confirm") != 0) {
            out.printf("fs format requires: fs format confirm\n");
            return;
        }
        bool ok = storageFormat(true);
        out.printf("fs format %s\n", ok ? "ok" : "failed");
        return;
    }
    out.printf("unknown fs subcommand\n");
}

void cmdRecord(Print& out, int argc, char** argv) {
    if (argc < 2 || strcasecmp(argv[1], "status") == 0) {
        DeviceConfig c = configSnapshot();
        out.printf("record enabled=%d rate=%u\n", c.record_enabled ? 1 : 0, c.record_rate_hz);
        return;
    }
    bool on = strcasecmp(argv[1], "on") == 0;
    if (!on && strcasecmp(argv[1], "off") != 0) {
        out.printf("usage: record on|off|status\n");
        return;
    }
    configApplyRecord(on);
    storageSetRecordEnabled(on);
    out.printf("record %s\n", on ? "on" : "off");
}

void cmdOta(Print& out, int argc, char** argv) {
    if (argc < 2 || strcasecmp(argv[1], "status") == 0) {
        OtaSnapshot s = otaSnapshot();
        OtaConfig c = otaGetConfig();
        BatterySnapshot b = batSnapshot();
        const char* state = s.awaiting_confirm ? "pending_verify" : otaStateString(s.state);
        out.printf("ota enabled=%u state=%s channel=%s progress=%u\n", s.enabled, state,
                   otaChannelString(s.channel), s.progress_pct);
        out.printf("ota active=ota_%u version=%s layout=%u\n", s.active_slot,
                   s.active_version, s.layout_version);
        out.printf("ota target=%s previous=%s rollback=%s\n",
                   s.target_version[0] ? s.target_version : "-",
                   s.previous_version[0] ? s.previous_version : "-",
                   s.rollback_available ? "yes" : "no");
        out.printf("ota last=%s error=%s elapsed_ms=%lu\n",
                   otaLastResultString(s.last_result),
                   s.last_error ? otaErrorString(s.last_error) : "-",
                   (unsigned long)s.elapsed_ms);
        uint32_t used = ESP.getSketchSize();
        uint32_t freeBytes = s.image_max_bytes > used ? s.image_max_bytes - used : 0;
        out.printf("ota image max=%lu used=%lu free=%lu\n",
                   (unsigned long)s.image_max_bytes, (unsigned long)used,
                   (unsigned long)freeBytes);
        out.printf("ota channels web=/ota arduino=%s:%u mode=%s\n", s.hostname,
                   s.arduino_port, wifiIsApMode() ? "ap" : "sta");
        out.printf("ota confirm awaiting=%u\n", s.awaiting_confirm);
        out.printf("ota battery min=%u abort=%u mv=%u usb=%u\n", c.min_battery_mv,
                   c.abort_battery_mv, b.mv, b.usb_power ? 1 : 0);
        return;
    }
    if (strcasecmp(argv[1], "info") == 0) {
        char buf[256];
        if (otaBuildInfo(buf, sizeof(buf))) out.printf("ota %s\n", buf);
        return;
    }
    if (strcasecmp(argv[1], "enable") == 0) {
        out.printf("ota %s\n", otaSetEnabled(true, true) ? "enabled" : "failed");
        return;
    }
    if (strcasecmp(argv[1], "disable") == 0) {
        out.printf("ota %s\n", otaSetEnabled(false, true) ? "disabled" : "failed");
        return;
    }
    if (strcasecmp(argv[1], "password") == 0) {
        if (argc >= 4 && strcasecmp(argv[2], "show") == 0 &&
            strcasecmp(argv[3], "confirm") == 0) {
            char pwd[64];
            if (otaRevealPassword(pwd, sizeof(pwd))) out.printf("password=%s\n", pwd);
            return;
        }
        if (argc >= 3) {
            bool ok = otaSetPassword(argv[2]);
            out.printf("password %s (%s)\n", ok ? "set" : "rejected",
                       ok ? "********" : "invalid 8~63 chars");
            return;
        }
        char masked[16];
        otaMaskedPassword(masked, sizeof(masked));
        out.printf("password=%s\n", masked);
        return;
    }
    if (strcasecmp(argv[1], "cancel") == 0) {
        out.printf("ota cancel %s\n", otaRequestCancel() ? "requested" : "no active session");
        return;
    }
    if (strcasecmp(argv[1], "rollback") == 0) {
        if (argc < 3 || strcasecmp(argv[2], "confirm") != 0) {
            out.printf("usage: ota rollback confirm\n");
            return;
        }
        out.printf("ota rollback %s\n",
                   otaManualRollback(true) ? "scheduled, rebooting..." : "target invalid");
        return;
    }
    if (strcasecmp(argv[1], "url") == 0) {
        out.printf("not supported in this version\n");
        return;
    }
    out.printf("usage: ota status|info|enable|disable|password|cancel|rollback confirm\n");
}
}  // namespace

void cliPrintHelp(Print& out) {
    out.printf(
        "commands:\n"
        "  help | ver | status | diag\n"
        "  imu on|off|reset | cal status|save|restore confirm\n"
        "  rate <1-100> | proto json|bin | link on|off\n"
        "  udp <ip> <port>|off | tcp <port>|off\n"
        "  wifi set <ssid> <pass> | wifi status | wifi apinfo | wifi ap on|off\n"
        "  led <r> <g> <b> | led auto | led mute on|off\n"
        "  bat | bat cal <mv> <raw> x3 | bat clear\n"
        "  log level error|warn|info|debug | log list | log export <0-2> | log clear\n"
        "  fs info | fs format confirm | record on|off|status\n"
        "  ota status|info|enable|disable|password|cancel|rollback confirm\n"
        "  sleep <sec> | sleep off | reboot confirm | factory reset confirm\n");
}

bool cliExecute(const char* line, Print& out) {
    if (line == nullptr) return false;
    char work[CLI_LINE_MAX + 1];
    strncpy(work, line, sizeof(work) - 1);
    work[sizeof(work) - 1] = '\0';

    char* argv[8];
    int argc = 0;
    char* p = work;
    while (*p != '\0' && argc < 8) {
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '\0') break;
        argv[argc++] = p;
        while (*p != '\0' && *p != ' ' && *p != '\t') p++;
        if (*p != '\0') *p++ = '\0';
    }
    if (argc == 0) return true;

    if (strcasecmp(argv[0], "help") == 0) {
        cliPrintHelp(out);
        return true;
    }
    if (strcasecmp(argv[0], "ver") == 0) {
        out.printf("fw=%s proto=%s build=%s device=%s\n", IMU_FW_VERSION, IMU_PROTOCOL_VERSION,
                   imuBuildTime(), imuDeviceId());
        return true;
    }
    if (strcasecmp(argv[0], "status") == 0) {
        printStatus(out);
        return true;
    }
    if (strcasecmp(argv[0], "diag") == 0) {
        printDiag(out);
        return true;
    }
    if (strcasecmp(argv[0], "rate") == 0) {
        if (argc < 2) {
            out.printf("usage: rate <1-100>\n");
            return true;
        }
        int v = atoi(argv[1]);
        if (v < 1 || v > 100) {
            out.printf("参数超出 1~100 范围\n");
            return true;
        }
        out.printf("rate %s\n", configApplyRate((uint16_t)v) ? "ok" : "save failed");
        return true;
    }
    if (strcasecmp(argv[0], "proto") == 0) {
        if (argc < 2) {
            out.printf("usage: proto json|bin\n");
            return true;
        }
        if (strcasecmp(argv[1], "json") == 0) {
            configApplyProtocol(Protocol::Json);
            out.printf("proto json\n");
        } else if (strcasecmp(argv[1], "bin") == 0) {
            configApplyProtocol(Protocol::Bin);
            out.printf("proto bin\n");
        } else {
            out.printf("usage: proto json|bin\n");
        }
        return true;
    }
    if (strcasecmp(argv[0], "udp") == 0) {
        if (argc < 2) {
            out.printf("usage: udp <ip> <port>|off\n");
            return true;
        }
        if (strcasecmp(argv[1], "off") == 0) {
            configApplyUdp(0, 0);
            out.printf("udp off\n");
            return true;
        }
        if (argc < 3) {
            out.printf("usage: udp <ip> <port>|off\n");
            return true;
        }
        uint32_t ip = 0;
        int port = atoi(argv[2]);
        if (!parseIp(argv[1], ip) || port < 1 || port > 65535) {
            out.printf("非法 IP 或端口\n");
            return true;
        }
        out.printf("udp %s\n", configApplyUdp(ip, (uint16_t)port) ? "ok" : "save failed");
        return true;
    }
    if (strcasecmp(argv[0], "tcp") == 0) {
        if (argc < 2) {
            out.printf("usage: tcp <port>|off\n");
            return true;
        }
        if (strcasecmp(argv[1], "off") == 0) {
            configApplyTcp(0);
            out.printf("tcp off\n");
            return true;
        }
        int port = atoi(argv[1]);
        if (port < 1 || port > 65535) {
            out.printf("端口必须为 1~65535\n");
            return true;
        }
        out.printf("tcp %s\n", configApplyTcp((uint16_t)port) ? "ok" : "save failed");
        return true;
    }
    if (strcasecmp(argv[0], "link") == 0) {
        if (argc < 2) {
            out.printf("usage: link on|off\n");
            return true;
        }
        bool on = strcasecmp(argv[1], "on") == 0;
        configApplyLink(on);
        out.printf("link %s\n", on ? "on" : "off");
        return true;
    }
    if (strcasecmp(argv[0], "wifi") == 0) {
        cmdWifi(out, argc, argv);
        return true;
    }
    if (strcasecmp(argv[0], "led") == 0) {
        cmdLed(out, argc, argv);
        return true;
    }
    if (strcasecmp(argv[0], "bat") == 0) {
        cmdBat(out, argc, argv);
        return true;
    }
    if (strcasecmp(argv[0], "cal") == 0) {
        cmdCal(out, argc, argv);
        return true;
    }
    if (strcasecmp(argv[0], "imu") == 0) {
        if (argc < 2) {
            out.printf("usage: imu on|off|reset\n");
            return true;
        }
        if (strcasecmp(argv[1], "on") == 0) {
            imuSetEnabled(true);
            out.printf("imu on\n");
        } else if (strcasecmp(argv[1], "off") == 0) {
            imuSetEnabled(false);
            out.printf("imu off\n");
        } else if (strcasecmp(argv[1], "reset") == 0) {
            imuRequestMaintenance(ImuMaintenance::Reinit, 3000, nullptr);
            out.printf("imu reset requested\n");
        } else {
            out.printf("usage: imu on|off|reset\n");
        }
        return true;
    }
    if (strcasecmp(argv[0], "i2c") == 0) {
        cmdI2cScan(out);
        return true;
    }
    if (strcasecmp(argv[0], "gpio") == 0) {
        cmdGpioRead(out);
        return true;
    }
    if (strcasecmp(argv[0], "rd") == 0) {
        if (argc < 3) {
            out.printf("usage: rd <7bit addr> <reg> [len=2]\n");
            return true;
        }
        uint8_t addr = (uint8_t)strtol(argv[1], nullptr, 0);
        uint8_t reg = (uint8_t)strtol(argv[2], nullptr, 0);
        uint8_t len = argc > 3 ? (uint8_t)atoi(argv[3]) : 2;
        cmdI2cReadReg(out, addr, reg, len);
        return true;
    }
    if (strcasecmp(argv[0], "log") == 0) {
        cmdLog(out, argc, argv);
        return true;
    }
    if (strcasecmp(argv[0], "fs") == 0) {
        cmdFs(out, argc, argv);
        return true;
    }
    if (strcasecmp(argv[0], "record") == 0) {
        cmdRecord(out, argc, argv);
        return true;
    }
    if (strcasecmp(argv[0], "sleep") == 0) {
        if (argc < 2) {
            out.printf("usage: sleep <sec>|off\n");
            return true;
        }
        if (strcasecmp(argv[1], "off") == 0) {
            powerArmSleep(0);
            out.printf("sleep off\n");
            return true;
        }
        int sec = atoi(argv[1]);
        if (sec < 0) sec = 0;
        powerArmSleep((uint32_t)sec);
        out.printf("sleep armed %d s\n", sec);
        return true;
    }
    if (strcasecmp(argv[0], "reboot") == 0) {
        if (argc < 2 || strcasecmp(argv[1], "confirm") != 0) {
            out.printf("reboot requires: reboot confirm\n");
            return true;
        }
        out.printf("rebooting...\n");
        systemRequestReboot();
        return true;
    }
    if (strcasecmp(argv[0], "factory") == 0) {
        if (argc < 3 || strcasecmp(argv[1], "reset") != 0 ||
            strcasecmp(argv[2], "confirm") != 0) {
            out.printf("factory reset requires: factory reset confirm\n");
            return true;
        }
        configFactoryReset(true);
        systemRequestFactoryReset();
        out.printf("factory reset done, rebooting...\n");
        return true;
    }
    if (strcasecmp(argv[0], "ota") == 0) {
        cmdOta(out, argc, argv);
        return true;
    }

    out.printf("未知命令，输入 help 查看\n");
    return true;
}

namespace {
void feedBuffer(LineBuffer& lb, char c, Print& out) {
    if (c == '\r' || c == '\n') {
        if (lb.len > 0) {
            lb.buf[lb.len] = '\0';
            cliExecute(lb.buf, out);
        }
        resetBuffer(lb);
        return;
    }
    if (c == '\b' || (uint8_t)c == 0x7F) {
        if (lb.len > 0) lb.len--;
        return;
    }
    if (lb.len >= CLI_LINE_MAX) {
        if (!lb.overflow) {
            out.printf("命令过长，已丢弃\n");
            lb.overflow = true;
            resetBuffer(lb);
        }
        return;
    }
    lb.buf[lb.len++] = c;
}

void pollPort(Stream& in, LineBuffer& lb, Print& out) {
    while (in.available() > 0) {
        int c = in.read();
        if (c < 0) break;
        feedBuffer(lb, (char)c, out);
    }
}
}  // namespace

void cliBegin() {
    resetBuffer(g_usb);
    resetBuffer(g_uart);
}

void cliPoll() {
    if (!IMU_ENABLE_CLI) return;
    pollPort(Serial, g_usb, Serial);
    pollPort(Serial0, g_uart, Serial0);
}