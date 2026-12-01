#pragma once

#include <Arduino.h>

#ifndef FAULT_MAX_ACTIVE
#define FAULT_MAX_ACTIVE 8
#endif

// ---------------------------------------------------------------------------
// 枚举（值冻结，供 JSON/BIN/CLI 复用）
// ---------------------------------------------------------------------------
enum class SystemState : uint8_t {
    SelfTest = 0,
    ImuInit,
    Provisioning,
    Connecting,
    Normal,
    LowBattery,
    Fault,
    Standby,
    Sleep,
    SafeMode
};

enum class NetState : uint8_t {
    Offline = 0,
    Connecting,
    Online,
    ApMode,
    Limited
};

enum class ImuState : uint8_t {
    Offline = 0,
    Initializing,
    Ok,
    Degraded
};

enum class MotionState : uint8_t {
    Unknown = 0,
    Static,
    Moving
};

enum class CalState : uint8_t {
    Uncalibrated = 0,
    Calibrating,
    Calibrated,
    MagInterference
};

enum class FaultLevel : uint8_t {
    Info = 0,
    Warning,
    Degraded,
    Fatal
};

enum class LogLevel : uint8_t {
    Error = 0,
    Warn,
    Info,
    Debug
};

enum class Protocol : uint8_t {
    Json = 0,
    Bin
};

enum class LinkMode : uint8_t {
    Off = 0,
    Udp,
    Tcp
};

enum class ResetReason : uint8_t {
    PowerOn = 0,
    Software,
    Watchdog,
    Brownout,
    Panic,
    External,
    DeepSleep,
    Unknown
};

enum class WakeReason : uint8_t {
    PowerOn = 0,
    Timer,
    Button,
    Software,
    Watchdog,
    Unknown
};

enum class EventCode : uint8_t {
    Boot = 1,
    LowBattery = 2,
    BatteryRecovered = 3,
    Calibrated = 4,
    ImuFault = 5,
    ImuRecovered = 6,
    NetRecovered = 7,
    ConfigChanged = 8,
    StorageError = 9,
    LinkAlarm = 10,
    LinkRecovered = 11,
    Shutdown = 12
};

enum class FrameType : uint8_t {
    Telemetry = 1,
    Event = 2,
    Heartbeat = 3,
    SubscribeReq = 4,
    SubscribeAck = 5,
    Control = 6,
    ControlAck = 7,
    Discover = 8,
    DiscoverAck = 9
};

enum class KeyAction : uint8_t {
    None = 0,
    Short,
    Double,
    Long,
    UltraLong,
    Stuck
};

enum class FaultCode : uint16_t {
    None = 0,
    SysPsram = 1,        // E-SYS-01
    SysConfig = 2,       // E-SYS-02
    SysFlash = 3,        // E-SYS-03
    SysMemory = 4,       // E-SYS-04
    ImuOffline = 5,      // E-IMU-01
    ImuMode = 6,         // E-IMU-02
    ImuBus = 7,          // E-IMU-03
    CalInvalid = 8,      // E-CAL-01
    AcqRange = 9,        // E-ACQ-01
    NetAuth = 10,        // E-NET-01
    NetDhcp = 11,        // E-NET-02
    LinkFail = 12,       // E-LINK-01
    ProtoError = 13,     // E-PROTO-01
    WebError = 14,       // E-WEB-01
    LedStale = 15,       // E-LED-01
    BatAdc = 16,         // E-BAT-01
    KeyStuck = 17,       // E-KEY-01
    StoreMount = 18,     // E-STORE-01
    StoreWrite = 19,     // E-STORE-02
    PowerSleep = 20,     // E-PWR-01
    OtaDisabled = 21,    // E-OTA-01
    OtaImageInvalid = 22,  // E-OTA-02
    OtaTooLarge = 23,    // E-OTA-03
    OtaVersionRejected = 24,  // E-OTA-04
    OtaChecksum = 25,    // E-OTA-05
    OtaWrite = 26,       // E-OTA-06
    OtaTransfer = 27,    // E-OTA-07
    OtaBusy = 28,        // E-OTA-08
    OtaBattery = 29,     // E-OTA-09
    OtaHealth = 30,      // E-OTA-10
    OtaAuth = 31,        // E-OTA-11
    OtaLayout = 32,      // E-OTA-12
    OtaRollbackTarget = 33  // E-OTA-13
};

// ---------------------------------------------------------------------------
// 数据结构（POD，热路径零堆分配）
// ---------------------------------------------------------------------------
struct AttitudeFrame {
    uint32_t seq;
    uint32_t timestamp_ms;
    float heading_deg;
    float roll_deg;
    float pitch_deg;
    float quat_w;
    float quat_x;
    float quat_y;
    float quat_z;
    float lin_acc[3];
    float gravity[3];
    float gyro[3];
    float temperature_c;
    uint8_t calib[4];  // sys, gyro, acc, mag
    uint8_t imu_state;
    uint8_t motion_state;
    uint16_t flags;
};

struct WifiCredential {
    char ssid[33];
    char pass[64];
    bool valid;
};

struct IpConfig {
    uint32_t ip;
    uint32_t gateway;
    uint32_t mask;
};

struct DeviceConfig {
    uint16_t config_version;
    WifiCredential wifi[2];
    uint8_t wifi_slot_count;
    uint16_t report_rate_hz;
    Protocol protocol;
    uint32_t udp_ip;
    uint16_t udp_port;
    uint16_t tcp_port;
    bool link_enabled;
    bool led_muted;
    bool startup_effect;
    LogLevel log_level;
    bool record_enabled;
    uint16_t record_rate_hz;
    uint16_t battery_low_mv;
    uint16_t battery_critical_mv;
    uint16_t sleep_timeout_min;
    IpConfig static_ip;
};

struct CalibrationBlob {
    uint8_t offsets[22];
    uint32_t saved_at;
    uint8_t levels[4];
    uint32_t crc32;
};

struct BatterySnapshot {
    uint16_t mv;
    uint8_t percent;
    uint8_t level;  // 0=正常,1=低电,2=临界,3=关机
    bool adc_fault;
    bool usb_power;
    bool valid;
};

struct NetStatus {
    NetState state;
    char ssid[33];
    uint32_t ip;
    uint32_t gateway;
    int16_t rssi;
    uint32_t reconnects;
    uint32_t online_ms;
    char last_error[40];
};

struct LinkStats {
    LinkMode mode;
    Protocol protocol;
    uint16_t rate_hz;
    uint32_t target_ip;
    uint16_t target_port;
    uint32_t ok;
    uint32_t fail;
    uint32_t drop;
    uint32_t parse_err;
    uint8_t clients;
    char last_close_reason[24];
};

struct ImuStats {
    ImuState state;
    uint16_t rate_hz;
    uint32_t fail;
    uint32_t retry;
    uint32_t recover;
    uint8_t chip_id;
    uint8_t mode;
    bool hard_reset;
};

struct FsInfo {
    uint32_t total_kb;
    uint32_t used_kb;
    uint8_t log_files;
    uint8_t csv_files;
    bool read_only;
    bool mounted;
};

struct FaultRecord {
    FaultCode code;
    FaultLevel level;
    uint16_t count;
    uint32_t first_seen_ms;
    uint32_t last_seen_ms;
    char context[64];
};

struct RunCounters {
    uint32_t frame_seq;
    uint32_t tx_ok;
    uint32_t tx_fail;
    uint32_t tx_drop;
    uint32_t reconnect;
    uint32_t imu_retry;
    uint32_t imu_recover;
    uint32_t wdt_reset;
    uint32_t abnormal_reset;
    uint32_t key_count;
    uint32_t sample_overrun;
    uint32_t parse_error;
};

struct OtaSnapshot {
    uint8_t enabled;
    uint8_t state;
    uint8_t channel;
    uint8_t progress_pct;
    uint8_t active_slot;
    uint8_t rollback_available;
    uint8_t awaiting_confirm;
    uint8_t last_result;
    uint16_t last_error;
    uint16_t layout_version;
    uint32_t bytes_received;
    uint32_t total_bytes;
    uint32_t rate_bps;
    uint32_t image_max_bytes;
    uint32_t started_at_ms;
    uint32_t elapsed_ms;
    char active_version[16];
    char target_version[16];
    char previous_version[16];
    char hostname[24];
    uint16_t arduino_port;
};

struct StatusSnapshot {
    char fw_version[16];
    char build_time[24];
    char protocol_version[8];
    ResetReason reset_reason;
    WakeReason wake_reason;
    uint32_t uptime_ms;
    SystemState system_state;
    NetStatus wifi;
    ImuStats imu;
    uint8_t calib[4];
    CalState cal_state;
    BatterySnapshot battery;
    LinkStats link;
    FsInfo storage;
    FaultRecord faults[FAULT_MAX_ACTIVE];
    uint8_t fault_count;
    RunCounters counters;
    uint32_t features;
    char device_id[13];
    OtaSnapshot ota;
};

struct ParsedFrame {
    FrameType type;
    uint32_t msg_id;
    uint8_t cmd;
    int32_t arg0;
    int32_t arg1;
    uint16_t code;
    uint16_t rate;
    uint8_t protocol;
};

struct BatteryCalPoint {
    uint16_t actual_mv;
    uint16_t raw_mv;
};

struct LedSnapshot {
    uint8_t priority;
    uint16_t r;
    uint16_t g;
    uint16_t b;
    uint8_t mode;  // 0=常亮 1=闪烁 2=呼吸 3=灭
};

// ---------------------------------------------------------------------------
// 辅助函数
// ---------------------------------------------------------------------------
inline const char* systemStateStr(SystemState s) {
    switch (s) {
        case SystemState::SelfTest: return "self_test";
        case SystemState::ImuInit: return "imu_init";
        case SystemState::Provisioning: return "provisioning";
        case SystemState::Connecting: return "connecting";
        case SystemState::Normal: return "normal";
        case SystemState::LowBattery: return "low_battery";
        case SystemState::Fault: return "fault";
        case SystemState::Standby: return "standby";
        case SystemState::Sleep: return "sleep";
        case SystemState::SafeMode: return "safe_mode";
    }
    return "unknown";
}

inline const char* netStateStr(NetState s) {
    switch (s) {
        case NetState::Offline: return "offline";
        case NetState::Connecting: return "connecting";
        case NetState::Online: return "online";
        case NetState::ApMode: return "ap_mode";
        case NetState::Limited: return "limited";
    }
    return "offline";
}

inline const char* imuStateStr(ImuState s) {
    switch (s) {
        case ImuState::Offline: return "offline";
        case ImuState::Initializing: return "initializing";
        case ImuState::Ok: return "ok";
        case ImuState::Degraded: return "degraded";
    }
    return "offline";
}

inline const char* motionStateStr(MotionState s) {
    switch (s) {
        case MotionState::Unknown: return "unknown";
        case MotionState::Static: return "static";
        case MotionState::Moving: return "moving";
    }
    return "unknown";
}

inline const char* calStateStr(CalState s) {
    switch (s) {
        case CalState::Uncalibrated: return "uncalibrated";
        case CalState::Calibrating: return "calibrating";
        case CalState::Calibrated: return "calibrated";
        case CalState::MagInterference: return "mag_interference";
    }
    return "uncalibrated";
}

inline const char* logLevelStr(LogLevel l) {
    switch (l) {
        case LogLevel::Error: return "ERROR";
        case LogLevel::Warn: return "WARN";
        case LogLevel::Info: return "INFO";
        case LogLevel::Debug: return "DEBUG";
    }
    return "INFO";
}

inline const char* protocolStr(Protocol p) {
    return p == Protocol::Json ? "json" : "bin";
}

inline const char* faultLevelStr(FaultLevel l) {
    switch (l) {
        case FaultLevel::Info: return "info";
        case FaultLevel::Warning: return "warn";
        case FaultLevel::Degraded: return "degraded";
        case FaultLevel::Fatal: return "fatal";
    }
    return "info";
}