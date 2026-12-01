#include <Arduino.h>
#include <esp32-hal-psram.h>

#include "acq_task.h"
#include "app_config.h"
#include "battery_manager.h"
#include "cli_service.h"
#include "config_store.h"
#include "fault_manager.h"
#include "imu_manager.h"
#include "key_manager.h"
#include "led_manager.h"
#include "link_manager.h"
#include "log_hub.h"
#include "ota_manager.h"
#include "power_manager.h"
#include "storage_service.h"
#include "system_state.h"
#include "version.h"
#include "watchdog.h"
#include "web_service.h"
#include "wifi_manager.h"

namespace {
bool g_readyPrinted = false;
uint32_t g_lastLoop = 0;


void printBanner() {
    LOG_I("SYS", "==== %s ====", IMU_DEVICE_NAME);
    LOG_I("SYS", "fw=%s proto=%s build=%s", IMU_FW_VERSION, IMU_PROTOCOL_VERSION,
          imuBuildTime());
}

void stageLog(const char* name, const char* phase) {
    LOG_I("STAGE", "STAGE %s %s", name, phase);
}

void printReady() {
    if (g_readyPrinted) return;
    NetStatus net = wifiStatus();
    char ip[16];
    snprintf(ip, sizeof(ip), "%u.%u.%u.%u", (unsigned)((net.ip >> 0) & 0xFF),
             (unsigned)((net.ip >> 8) & 0xFF), (unsigned)((net.ip >> 16) & 0xFF),
             (unsigned)((net.ip >> 24) & 0xFF));
    DeviceConfig cfg = configSnapshot();
    uint16_t port = cfg.udp_ip != 0 ? cfg.udp_port : cfg.tcp_port;
    LOG_I("SYS", "READY ip=%s port=%u proto=%s mode=%s", ip,
          cfg.udp_ip != 0 ? cfg.udp_port : (cfg.tcp_port ? cfg.tcp_port : UDP_DEFAULT_PORT),
          protocolStr(cfg.protocol), wifiIsApMode() ? "ap" : "sta");
    (void)port;
    g_readyPrinted = true;
    systemSetReady(true);
    systemSetState(wifiIsApMode() ? SystemState::Provisioning : SystemState::Normal);
}

void hardwareSelfTest() {
    stageLog("self_test", "begin");
    systemBegin();

    uint32_t flashSize = ESP.getFlashChipSize();
    uint32_t psramSize = ESP.getPsramSize();
    LOG_I("SYS", "flash=%luMB psram=%luMB reset=%s", (unsigned long)(flashSize / 1048576),
          (unsigned long)(psramSize / 1048576), resetReasonStr(imuResetReason()));

    if (flashSize < 16UL * 1024 * 1024) {
        faultRaise(FaultCode::SysFlash, FaultLevel::Degraded, "flash < 16MB");
    }

    if (psramSize < 7UL * 1024 * 1024) {
        systemSetPsramMissing(true);
        faultRaise(FaultCode::SysPsram, FaultLevel::Degraded, "psram missing");
    } else {
        // 4KB 读写校验
        uint8_t* p = (uint8_t*)ps_malloc(4096);
        if (p != nullptr) {
            for (int i = 0; i < 4096; ++i) p[i] = (uint8_t)(i & 0xFF);
            bool ok = true;
            for (int i = 0; i < 4096; ++i) {
                if (p[i] != (uint8_t)(i & 0xFF)) {
                    ok = false;
                    break;
                }
            }
            free(p);
            if (!ok) {
                systemSetPsramMissing(true);
                faultRaise(FaultCode::SysPsram, FaultLevel::Degraded, "psram rw fail");
            }
        } else {
            systemSetPsramMissing(true);
            faultRaise(FaultCode::SysPsram, FaultLevel::Degraded, "psram alloc fail");
        }
    }

    stageLog("self_test", "done");
}

void handleKeyActions() {
    if (systemOtaActive()) {
        LOG_W("KEY", "升级进行中，按键操作已忽略");
        KeyAction ignored;
        uint32_t ignoredMs = 0;
        while (keyTakeAction(ignored, ignoredMs)) {
        }
        return;
    }
    KeyAction action;
    uint32_t duration = 0;
    while (keyTakeAction(action, duration)) {
        const char* name = "none";
        bool result = true;
        switch (action) {
            case KeyAction::Short: {
                name = "short";
                DeviceConfig cfg = configSnapshot();
                configApplyLink(!cfg.link_enabled);
                break;
            }
            case KeyAction::Double: {
                name = "double";
                DeviceConfig cfg = configSnapshot();
                configApplyProtocol(cfg.protocol == Protocol::Json ? Protocol::Bin
                                                                   : Protocol::Json);
                break;
            }
            case KeyAction::Long: {
                name = "long";
                bool ok = false;
                bool queued = imuRequestMaintenance(ImuMaintenance::SaveCal, 3000, &ok);
                result = queued;
                break;
            }
            case KeyAction::UltraLong: {
                name = "ultra";
                configClearWifi();
                delay(600);
                ESP.restart();
                break;
            }
            case KeyAction::Stuck:
                name = "stuck";
                result = false;
                break;
            default:
                continue;
        }
        LOG_I("KEY", "KEY action=%s duration=%lu result=%s", name,
              (unsigned long)duration, result ? "ok" : "rejected");
        if (powerIsStandby()) {
            powerExitStandby();
        }
        powerNoteActivity();
    }
}
}  // namespace

void setup() {
    imuCaptureBootBase();
    logInit(LogLevel::Info);
    printBanner();

    // OTA 回滚检查必须早于配置加载，只依赖 NVS + esp_ota
    otaEarlyBootCheck();

    configBegin();
    logSetLevel(configSnapshot().log_level);

    hardwareSelfTest();

    storageBegin();
    batBegin(configSnapshot());
    watchdogBegin();

    LOG_I("SYS", "battery=%u mV fs=%s", batSnapshot().mv,
          storageReadOnly() ? "readonly" : "ok");
    LOG_I("SYS", "cfg=ok cal=%s", configCalibration() ? "loaded" : "none");

    ledBegin(configSnapshot().led_muted, configSnapshot().startup_effect);

    stageLog("imu_init", "begin");
    systemSetState(SystemState::ImuInit);
    imuBegin(configSnapshot());
    stageLog("imu_init", imuState() == ImuState::Ok || imuState() == ImuState::Degraded
                             ? "done"
                             : "fail");

    // 即使 IMU 当前离线也启动采集任务，任务内每 5s 自动探测恢复
    acqStart();

    keyBegin();
    cliBegin();
    powerBegin(configSnapshot());
    otaBegin(configSnapshot());

    if (systemInSafeMode()) {
        LOG_W("SYS", "safe mode: network/web/record disabled");
        systemSetState(SystemState::SafeMode);
        return;
    }

    stageLog("net_init", "begin");
    wifiBegin(configSnapshot());
    linkBegin(configSnapshot());
    stageLog("net_init", "done");

    if (IMU_ENABLE_WEB) {
        webBegin();
    }
    otaOnNetStateChanged();

    systemSetState(imuState() == ImuState::Offline ? SystemState::Fault
                                                   : SystemState::Connecting);
    LOG_I("SYS", "boot complete");
}

void loop() {
    uint32_t now = millis();
    if ((now - g_lastLoop) < LOOP_PERIOD_MS) {
        delay(1);
        return;
    }
    g_lastLoop = now;

    keyPoll();
    cliPoll();
    wifiTick();
    webLoop();
    otaTick();
    powerTick();
    systemTick();
    faultTick();
    storageTick();
    ledTick();
    handleKeyActions();
    watchdogFeed();

    // 网络状态与系统状态同步
    if (!wifiIsApMode()) {
        if (wifiIsOnline() && (systemState() == SystemState::Connecting ||
                               systemState() == SystemState::Provisioning)) {
            systemSetState(SystemState::Normal);
        } else if (!wifiIsOnline() && systemState() == SystemState::Normal &&
                   systemFirstFrameSeen()) {
            systemSetState(SystemState::Connecting);
        }
    } else if (systemState() != SystemState::Provisioning &&
               systemState() != SystemState::LowBattery) {
        systemSetState(SystemState::Provisioning);
    }

    // 低电状态同步
    if (batIsLow() && systemState() == SystemState::Normal) {
        systemSetState(SystemState::LowBattery);
    } else if (!batIsLow() && systemState() == SystemState::LowBattery) {
        systemSetState(SystemState::Normal);
    }

    // 首帧与 READY
    if (!g_readyPrinted && acqHasFrame()) {
        AttitudeFrame f;
        if (acqCopyLatest(f)) {
            LOG_D("ACQ", "first frame seq=%lu ts=%lu h=%.1f r=%.1f p=%.1f",
                  (unsigned long)f.seq, (unsigned long)f.timestamp_ms, f.heading_deg,
                  f.roll_deg, f.pitch_deg);
            systemMarkFirstFrame();
        }
        printReady();
    }

    if (systemTakeRebootRequest()) {
        LOG_I("SYS", "reboot requested");
        logFlush();
        storageFlush();
        delay(100);
        ESP.restart();
    }

    if (systemTakeFactoryResetRequest()) {
        configFactoryReset(true);
        logFlush();
        delay(100);
        ESP.restart();
    }
}