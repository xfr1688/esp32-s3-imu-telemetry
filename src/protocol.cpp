#include "protocol.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_config.h"
#include "led_manager.h"
#include "log_hub.h"
#include "ota_manager.h"
#include "version.h"

namespace {
int16_t clampI16(float v, float scale) {
    float x = v * scale;
    if (x > 32767.0f) x = 32767.0f;
    if (x < -32768.0f) x = -32768.0f;
    return (int16_t)lrintf(x);
}

void putU16(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
}

void putU32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

uint16_t getU16(const uint8_t* p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

uint32_t getU32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

uint16_t sum16(const uint8_t* p, size_t len) {
    uint32_t s = 0;
    for (size_t i = 0; i < len; ++i) s += p[i];
    return (uint16_t)(s & 0xFFFF);
}

// 极简 JSON 取值：查找 "key" 后的数字或字符串
bool jsonFindNumber(const char* json, const char* key, int32_t& out) {
    char pattern[40];
    snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    const char* p = strstr(json, pattern);
    if (p == nullptr) return false;
    p = strchr(p + strlen(pattern), ':');
    if (p == nullptr) return false;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    char* end = nullptr;
    long v = strtol(p, &end, 10);
    if (end == p) return false;
    out = (int32_t)v;
    return true;
}

bool jsonFindString(const char* json, const char* key, char* out, size_t cap) {
    char pattern[40];
    snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    const char* p = strstr(json, pattern);
    if (p == nullptr) return false;
    p = strchr(p + strlen(pattern), ':');
    if (p == nullptr) return false;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    if (*p != '"') return false;
    p++;
    size_t i = 0;
    while (*p != '"' && *p != '\0' && i + 1 < cap) {
        out[i++] = *p++;
    }
    out[i] = '\0';
    return true;
}

uint8_t imuStateCode(ImuState s) {
    switch (s) {
        case ImuState::Ok: return 0;
        case ImuState::Degraded: return 1;
        case ImuState::Offline: return 2;
        default: return 3;
    }
}

const char* motionStr(uint8_t code) {
    switch (code) {
        case 1: return "static";
        case 2: return "moving";
        default: return "unknown";
    }
}
}  // namespace

size_t protoEncodeJsonTelemetry(const AttitudeFrame& f, const NetStatus& net,
                                const BatterySnapshot& bat, const LinkStats& link,
                                char* dst, size_t cap) {
    if (dst == nullptr || cap < 64) return 0;
    int n = snprintf(
        dst, cap,
        "{\"proto\":\"%s\",\"version\":\"%s\",\"type\":\"telemetry\",\"device_id\":\"%s\","
        "\"uptime_ms\":%lu,\"rssi_dbm\":%d,\"net_state\":\"%s\","
        "\"attitude\":{\"seq\":%lu,\"ts\":%lu,\"h\":%.2f,\"r\":%.2f,\"p\":%.2f,"
        "\"qw\":%.3f,\"qx\":%.3f,\"qy\":%.3f,\"qz\":%.3f,"
        "\"ax\":%.2f,\"ay\":%.2f,\"az\":%.2f,\"gx\":%.2f,\"gy\":%.2f,\"gz\":%.2f,"
        "\"gvx\":%.2f,\"gvy\":%.2f,\"gvz\":%.2f,\"temp\":%.1f,"
        "\"cal\":[%u,%u,%u,%u],\"imu\":\"%s\",\"motion\":\"%s\",\"flags\":%u},"
        "\"link\":{\"p\":\"%s\",\"hz\":%u,\"ok\":%lu,\"err\":%lu,\"drop\":%lu},"
        "\"bat\":{\"v\":%.2f,\"pct\":%u}}",
        IMU_PROTOCOL_NAME, IMU_PROTOCOL_VERSION, imuDeviceId(), (unsigned long)imuUptimeMs(),
        (int)net.rssi, netStateStr(net.state), (unsigned long)f.seq,
        (unsigned long)f.timestamp_ms, f.heading_deg, f.roll_deg, f.pitch_deg, f.quat_w,
        f.quat_x, f.quat_y, f.quat_z, f.lin_acc[0], f.lin_acc[1], f.lin_acc[2], f.gyro[0],
        f.gyro[1], f.gyro[2], f.gravity[0], f.gravity[1], f.gravity[2], f.temperature_c,
        f.calib[0], f.calib[1], f.calib[2], f.calib[3], imuStateStr(ImuState(f.imu_state)),
        motionStr(f.motion_state), f.flags, protocolStr(link.protocol), link.rate_hz,
        (unsigned long)link.ok, (unsigned long)link.fail, (unsigned long)link.drop,
        bat.mv / 1000.0f, bat.percent);

    if (n < 0) return 0;
    if ((size_t)n >= cap) return 0;

    if ((size_t)n > PROTO_JSON_MAX) {
        // 精简模式：去掉 bat 与 link 统计，降低浮点精度
        n = snprintf(
            dst, cap,
            "{\"proto\":\"%s\",\"version\":\"%s\",\"type\":\"telemetry\",\"device_id\":\"%s\","
            "\"uptime_ms\":%lu,\"rssi_dbm\":%d,\"net_state\":\"%s\","
            "\"attitude\":{\"seq\":%lu,\"ts\":%lu,\"h\":%.1f,\"r\":%.1f,\"p\":%.1f,"
            "\"qw\":%.2f,\"qx\":%.2f,\"qy\":%.2f,\"qz\":%.2f,"
            "\"ax\":%.1f,\"ay\":%.1f,\"az\":%.1f,\"gx\":%.1f,\"gy\":%.1f,\"gz\":%.1f,"
            "\"gvx\":%.1f,\"gvy\":%.1f,\"gvz\":%.1f,\"temp\":%.0f,"
            "\"cal\":[%u,%u,%u,%u],\"imu\":\"%s\",\"motion\":\"%s\",\"flags\":%u},"
            "\"link\":{\"p\":\"%s\",\"hz\":%u},\"truncated\":1}",
            IMU_PROTOCOL_NAME, IMU_PROTOCOL_VERSION, imuDeviceId(),
            (unsigned long)imuUptimeMs(), (int)net.rssi, netStateStr(net.state),
            (unsigned long)f.seq, (unsigned long)f.timestamp_ms, f.heading_deg, f.roll_deg,
            f.pitch_deg, f.quat_w, f.quat_x, f.quat_y, f.quat_z, f.lin_acc[0], f.lin_acc[1],
            f.lin_acc[2], f.gyro[0], f.gyro[1], f.gyro[2], f.gravity[0], f.gravity[1],
            f.gravity[2], f.temperature_c, f.calib[0], f.calib[1], f.calib[2], f.calib[3],
            imuStateStr(ImuState(f.imu_state)), motionStr(f.motion_state), f.flags,
            protocolStr(link.protocol), link.rate_hz);
        if (n < 0 || (size_t)n >= cap) return 0;
    }
    return (size_t)n;
}

size_t protoEncodeJsonLive(const AttitudeFrame& f, char* dst, size_t cap) {
    if (dst == nullptr || cap < 64) return 0;
    int n = snprintf(
        dst, cap,
        "{\"seq\":%lu,\"ts\":%lu,\"h\":%.2f,\"r\":%.2f,\"p\":%.2f,"
        "\"qw\":%.4f,\"qx\":%.4f,\"qy\":%.4f,\"qz\":%.4f,"
        "\"ax\":%.2f,\"ay\":%.2f,\"az\":%.2f,\"gx\":%.2f,\"gy\":%.2f,\"gz\":%.2f,"
        "\"cal\":[%u,%u,%u,%u],\"imu\":\"%s\",\"motion\":\"%s\",\"flags\":%u}",
        (unsigned long)f.seq, (unsigned long)f.timestamp_ms, f.heading_deg, f.roll_deg,
        f.pitch_deg, f.quat_w, f.quat_x, f.quat_y, f.quat_z, f.lin_acc[0], f.lin_acc[1],
        f.lin_acc[2], f.gyro[0], f.gyro[1], f.gyro[2], f.calib[0], f.calib[1], f.calib[2],
        f.calib[3], imuStateStr(ImuState(f.imu_state)), motionStr(f.motion_state), f.flags);
    if (n < 0 || (size_t)n >= cap) return 0;
    return (size_t)n;
}

size_t protoEncodeJsonOta(const OtaSnapshot& o, char* dst, size_t cap) {
    if (dst == nullptr || cap < 64) return 0;
    const char* state = o.awaiting_confirm ? "pending_verify" : otaStateString(o.state);
    const char* err = otaErrorString(o.last_error);
    int n = snprintf(
        dst, cap,
        "{\"enabled\":%u,\"state\":\"%s\",\"channel\":\"%s\",\"progress\":%u,"
        "\"active_slot\":\"ota_%u\",\"active_version\":\"%s\",\"target_version\":\"%s\","
        "\"previous_version\":\"%s\",\"rollback_available\":%u,\"awaiting_confirm\":%u,"
        "\"last_result\":\"%s\",\"last_error\":\"%s\",\"layout_version\":%u,"
        "\"image_max_bytes\":%lu,\"bytes_received\":%lu,\"total_bytes\":%lu,"
        "\"rate_bps\":%lu,\"elapsed_ms\":%lu,\"hostname\":\"%s\",\"arduino_port\":%u}",
        o.enabled, state, otaChannelString(o.channel), o.progress_pct, o.active_slot,
        o.active_version, o.target_version, o.previous_version, o.rollback_available,
        o.awaiting_confirm, otaLastResultString(o.last_result), err, o.layout_version,
        (unsigned long)o.image_max_bytes, (unsigned long)o.bytes_received,
        (unsigned long)o.total_bytes, (unsigned long)o.rate_bps,
        (unsigned long)o.elapsed_ms, o.hostname, o.arduino_port);
    if (n < 0 || (size_t)n >= cap) return 0;
    return (size_t)n;
}

size_t protoEncodeJsonStatus(const StatusSnapshot& st, char* dst, size_t cap) {
    if (dst == nullptr || cap < 64) return 0;
    LedSnapshot led = ledSnapshot();
    int n = snprintf(
        dst, cap,
        "{\"fw\":\"%s\",\"build\":\"%s\",\"proto\":\"%s\",\"device_id\":\"%s\","
        "\"uptime_ms\":%lu,\"reset\":\"%s\",\"wake\":\"%s\",\"state\":\"%s\","
        "\"wifi\":{\"state\":\"%s\",\"ssid\":\"%s\",\"ip\":\"%u.%u.%u.%u\",\"rssi\":%d,"
        "\"reconnects\":%lu,\"online_ms\":%lu},"
        "\"imu\":{\"state\":\"%s\",\"rate\":%u,\"fail\":%lu,\"retry\":%lu,\"recover\":%lu,"
        "\"chip\":%u,\"mode\":%u},"
        "\"cal\":{\"levels\":[%u,%u,%u,%u],\"state\":\"%s\"},"
        "\"bat\":{\"mv\":%u,\"pct\":%u,\"level\":%u,\"adc_fault\":%d,\"usb\":%d},"
        "\"link\":{\"mode\":\"%s\",\"proto\":\"%s\",\"rate\":%u,\"ok\":%lu,\"fail\":%lu,"
        "\"drop\":%lu,\"clients\":%u},"
        "\"storage\":{\"mounted\":%d,\"total_kb\":%lu,\"used_kb\":%lu,\"logs\":%u,"
        "\"csv\":%u,\"readonly\":%d},"
        "\"faults\":%u,\"frame_seq\":%lu,\"features\":%lu,\"led\":{\"prio\":%u,"
        "\"r\":%u,\"g\":%u,\"b\":%u,\"mode\":%u}}",
        st.fw_version, st.build_time, st.protocol_version, st.device_id,
        (unsigned long)st.uptime_ms, resetReasonStr(st.reset_reason),
        wakeReasonStr(st.wake_reason), systemStateStr(st.system_state),
        netStateStr(st.wifi.state), st.wifi.ssid, (unsigned)((st.wifi.ip >> 0) & 0xFF),
        (unsigned)((st.wifi.ip >> 8) & 0xFF), (unsigned)((st.wifi.ip >> 16) & 0xFF),
        (unsigned)((st.wifi.ip >> 24) & 0xFF), (int)st.wifi.rssi,
        (unsigned long)st.wifi.reconnects, (unsigned long)st.wifi.online_ms,
        imuStateStr(st.imu.state), st.imu.rate_hz, (unsigned long)st.imu.fail,
        (unsigned long)st.imu.retry, (unsigned long)st.imu.recover, st.imu.chip_id,
        st.imu.mode, st.calib[0], st.calib[1], st.calib[2], st.calib[3],
        calStateStr(st.cal_state), st.battery.mv, st.battery.percent, st.battery.level,
        st.battery.adc_fault ? 1 : 0, st.battery.usb_power ? 1 : 0,
        st.link.mode == LinkMode::Udp ? "udp" : (st.link.mode == LinkMode::Tcp ? "tcp" : "off"),
        protocolStr(st.link.protocol), st.link.rate_hz, (unsigned long)st.link.ok,
        (unsigned long)st.link.fail, (unsigned long)st.link.drop, st.link.clients,
        st.storage.mounted ? 1 : 0, (unsigned long)st.storage.total_kb,
        (unsigned long)st.storage.used_kb, st.storage.log_files, st.storage.csv_files,
        st.storage.read_only ? 1 : 0, st.fault_count, (unsigned long)st.counters.frame_seq,
        (unsigned long)st.features, led.priority, led.r, led.g, led.b, led.mode);
    if (n < 0 || (size_t)n >= cap) return 0;

    if (n > 0 && dst[n - 1] == '}') {
        char otaJson[640];
        size_t olen = protoEncodeJsonOta(st.ota, otaJson, sizeof(otaJson));
        if (olen > 0) {
            size_t pos = (size_t)n - 1;
            int m = snprintf(dst + pos, cap - pos, ",\"ota\":%s}", otaJson);
            if (m > 0 && (size_t)m < cap - pos) {
                n = (int)(pos + (size_t)m);
            }
        }
    }
    return (size_t)n;
}

size_t protoEncodeBinTelemetry(const AttitudeFrame& f, const BatterySnapshot& bat,
                               uint8_t* dst, size_t cap) {
    if (dst == nullptr || cap < BIN_TELEMETRY_FRAME_LEN) return 0;
    memset(dst, 0, BIN_TELEMETRY_FRAME_LEN);
    putU16(dst + 0, BIN_MAGIC);
    dst[2] = BIN_VERSION;
    dst[3] = (uint8_t)FrameType::Telemetry;
    putU16(dst + 4, BIN_TELEMETRY_PAYLOAD_LEN);

    uint8_t* p = dst + BIN_HEADER_LEN;
    putU32(p + 0, f.seq);
    putU32(p + 4, f.timestamp_ms);
    putU16(p + 8, (uint16_t)clampI16(f.heading_deg, 100.0f));
    putU16(p + 10, (uint16_t)clampI16(f.roll_deg, 100.0f));
    putU16(p + 12, (uint16_t)clampI16(f.pitch_deg, 100.0f));
    putU16(p + 14, (uint16_t)clampI16(f.quat_w, 10000.0f));
    putU16(p + 16, (uint16_t)clampI16(f.quat_x, 10000.0f));
    putU16(p + 18, (uint16_t)clampI16(f.quat_y, 10000.0f));
    putU16(p + 20, (uint16_t)clampI16(f.quat_z, 10000.0f));
    putU16(p + 22, (uint16_t)clampI16(f.lin_acc[0], 1000.0f));
    putU16(p + 24, (uint16_t)clampI16(f.lin_acc[1], 1000.0f));
    putU16(p + 26, (uint16_t)clampI16(f.lin_acc[2], 1000.0f));
    putU16(p + 28, (uint16_t)clampI16(f.gravity[0], 1000.0f));
    putU16(p + 30, (uint16_t)clampI16(f.gravity[1], 1000.0f));
    putU16(p + 32, (uint16_t)clampI16(f.gravity[2], 1000.0f));
    putU32(p + 34, (uint32_t)lrintf(f.gyro[0] * 100.0f));
    putU32(p + 38, (uint32_t)lrintf(f.gyro[1] * 100.0f));
    putU32(p + 42, (uint32_t)lrintf(f.gyro[2] * 100.0f));
    putU16(p + 46, (uint16_t)clampI16(f.temperature_c, 100.0f));
    uint16_t cal = ((uint16_t)f.calib[0] << 12) | ((uint16_t)f.calib[1] << 8) |
                   ((uint16_t)f.calib[2] << 4) | (uint16_t)f.calib[3];
    putU16(p + 48, cal);
    putU16(p + 50, bat.mv);
    p[52] = bat.percent;
    p[53] = imuStateCode(ImuState(f.imu_state));
    p[54] = f.motion_state;
    p[55] = (uint8_t)(f.flags & 0xFF);

    uint16_t sum = sum16(dst, BIN_HEADER_LEN + BIN_TELEMETRY_PAYLOAD_LEN);
    putU16(dst + BIN_HEADER_LEN + BIN_TELEMETRY_PAYLOAD_LEN, sum);
    return BIN_TELEMETRY_FRAME_LEN;
}

size_t protoEncodeEvent(EventCode ev, uint32_t msgId, uint16_t code, char* dst, size_t cap) {
    static const char* names[] = {"none", "boot", "low_battery", "battery_recovered",
                                  "calibrated", "imu_fault", "imu_recovered", "net_recovered",
                                  "config_changed", "storage_error", "link_alarm",
                                  "link_recovered", "shutdown"};
    const char* name = ((uint8_t)ev < 13) ? names[(uint8_t)ev] : "unknown";
    int n = snprintf(dst, cap,
                     "{\"proto\":\"%s\",\"version\":\"%s\",\"type\":\"event\","
                     "\"device_id\":\"%s\",\"uptime_ms\":%lu,\"event\":\"%s\","
                     "\"msg_id\":%lu,\"code\":%u}",
                     IMU_PROTOCOL_NAME, IMU_PROTOCOL_VERSION, imuDeviceId(),
                     (unsigned long)imuUptimeMs(), name, (unsigned long)msgId, code);
    if (n < 0 || (size_t)n >= cap) return 0;
    return (size_t)n;
}

size_t protoEncodeBinEvent(EventCode ev, uint32_t msgId, uint16_t code, uint8_t* dst,
                           size_t cap) {
    if (cap < 20) return 0;
    memset(dst, 0, 20);
    putU16(dst, BIN_MAGIC);
    dst[2] = BIN_VERSION;
    dst[3] = (uint8_t)FrameType::Event;
    putU16(dst + 4, 10);
    uint8_t* p = dst + 6;
    p[0] = (uint8_t)ev;
    p[1] = (uint8_t)FaultLevel::Info;
    putU32(p + 2, msgId);
    putU16(p + 6, code);
    putU16(p + 8, 0);
    putU16(dst + 16, sum16(dst, 16));
    return 18;
}

size_t protoEncodeSubscribeAck(uint32_t msgId, uint16_t rate, uint8_t code, uint8_t* dst,
                               size_t cap) {
    if (cap < 16) return 0;
    memset(dst, 0, 16);
    putU16(dst, BIN_MAGIC);
    dst[2] = BIN_VERSION;
    dst[3] = (uint8_t)FrameType::SubscribeAck;
    putU16(dst + 4, 8);
    uint8_t* p = dst + 6;
    putU32(p, msgId);
    p[4] = code;
    p[5] = 0;
    putU16(p + 6, rate);
    putU16(dst + 14, sum16(dst, 14));
    return 16;
}

size_t protoEncodeControlAck(uint8_t cmd, uint32_t msgId, uint16_t code, int32_t value,
                             uint8_t* dst, size_t cap) {
    if (cap < 19) return 0;
    memset(dst, 0, 19);
    putU16(dst, BIN_MAGIC);
    dst[2] = BIN_VERSION;
    dst[3] = (uint8_t)FrameType::ControlAck;
    putU16(dst + 4, 11);
    uint8_t* p = dst + 6;
    p[0] = cmd;
    putU32(p + 1, msgId);
    putU16(p + 5, code);
    putU32(p + 7, (uint32_t)value);
    putU16(dst + 17, sum16(dst, 17));
    return 19;
}

size_t protoEncodeHeartbeat(uint32_t uptime, uint32_t seq, uint32_t msgId, char* dst,
                            size_t cap) {
    int n = snprintf(dst, cap,
                     "{\"proto\":\"%s\",\"version\":\"%s\",\"type\":\"heartbeat\","
                     "\"device_id\":\"%s\",\"uptime_ms\":%lu,\"seq\":%lu,\"msg_id\":%lu}",
                     IMU_PROTOCOL_NAME, IMU_PROTOCOL_VERSION, imuDeviceId(),
                     (unsigned long)uptime, (unsigned long)seq, (unsigned long)msgId);
    if (n < 0 || (size_t)n >= cap) return 0;
    return (size_t)n;
}

size_t protoEncodeDiscover(uint8_t* dst, size_t cap) {
    if (cap < 16) return 0;
    memset(dst, 0, 16);
    putU16(dst, BIN_MAGIC);
    dst[2] = BIN_VERSION;
    dst[3] = (uint8_t)FrameType::Discover;
    putU16(dst + 4, 8);
    const char* id = imuDeviceId();
    for (int i = 0; i < 6; ++i) {
        unsigned v = 0;
        if (id[2 * i] != '\0' && id[2 * i + 1] != '\0') {
            sscanf(id + 2 * i, "%2x", &v);
        }
        dst[6 + i] = (uint8_t)v;
    }
    putU16(dst + 12, TCP_DEFAULT_PORT);
    putU16(dst + 14, sum16(dst, 14));
    return 16;
}

size_t protoEncodeDiscoverAck(uint16_t udpPort, uint32_t ip, uint8_t* dst, size_t cap) {
    if (cap < 20) return 0;
    memset(dst, 0, 20);
    putU16(dst, BIN_MAGIC);
    dst[2] = BIN_VERSION;
    dst[3] = (uint8_t)FrameType::DiscoverAck;
    putU16(dst + 4, 12);
    const char* id = imuDeviceId();
    for (int i = 0; i < 6; ++i) {
        unsigned v = 0;
        if (id[2 * i] != '\0' && id[2 * i + 1] != '\0') {
            sscanf(id + 2 * i, "%2x", &v);
        }
        dst[6 + i] = (uint8_t)v;
    }
    putU16(dst + 12, udpPort);
    putU32(dst + 14, ip);
    putU16(dst + 18, sum16(dst, 18));
    return 20;
}

bool protoDecode(const uint8_t* src, size_t len, ParsedFrame& out) {
    if (src == nullptr || len < 1) return false;
    memset(&out, 0, sizeof(out));

    if (src[0] == '{') {
        char json[512];
        size_t n = len < sizeof(json) - 1 ? len : sizeof(json) - 1;
        memcpy(json, src, n);
        json[n] = '\0';

        char type[24] = {0};
        jsonFindString(json, "type", type, sizeof(type));
        int32_t msg = 0;
        jsonFindNumber(json, "msg_id", msg);
        out.msg_id = (uint32_t)msg;

        if (strcmp(type, "subscribe_req") == 0 || strcmp(type, "subscribe") == 0) {
            out.type = FrameType::SubscribeReq;
            int32_t rate = 0;
            jsonFindNumber(json, "rate", rate);
            out.rate = (uint16_t)rate;
            int32_t proto = 0;
            jsonFindNumber(json, "proto", proto);
            out.protocol = (uint8_t)proto;
            return true;
        }
        if (strcmp(type, "heartbeat") == 0) {
            out.type = FrameType::Heartbeat;
            return true;
        }
        if (strcmp(type, "control") == 0) {
            out.type = FrameType::Control;
            char cmd[24] = {0};
            jsonFindString(json, "cmd", cmd, sizeof(cmd));
            if (strcmp(cmd, "set_rate") == 0) out.cmd = 0x01;
            else if (strcmp(cmd, "set_proto") == 0) out.cmd = 0x02;
            else if (strcmp(cmd, "link") == 0) out.cmd = 0x03;
            else if (strcmp(cmd, "cal_save") == 0) out.cmd = 0x04;
            else if (strcmp(cmd, "reboot") == 0) out.cmd = 0x05;
            else if (strcmp(cmd, "status") == 0) out.cmd = 0x06;
            else if (strcmp(cmd, "set_udp") == 0) out.cmd = 0x07;
            else if (strcmp(cmd, "set_tcp") == 0) out.cmd = 0x08;
            else if (strcmp(cmd, "imu_reinit") == 0) out.cmd = 0x09;
            else if (strcmp(cmd, "led_test") == 0) out.cmd = 0x0A;
            else return false;
            int32_t val = 0;
            jsonFindNumber(json, "value", val);
            out.arg0 = val;
            return true;
        }
        return false;
    }

    if (len < 8) return false;
    if (getU16(src) != BIN_MAGIC) return false;
    if (src[2] != BIN_VERSION) return false;
    uint8_t type = src[3];
    uint16_t payloadLen = getU16(src + 4);
    if (len < (size_t)payloadLen + 8) return false;
    uint16_t expect = sum16(src, 6 + payloadLen);
    uint16_t got = getU16(src + 6 + payloadLen);
    if (expect != got) return false;

    const uint8_t* p = src + 6;
    out.type = (FrameType)type;
    switch (out.type) {
        case FrameType::SubscribeReq:
            if (payloadLen < 8) return false;
            out.msg_id = getU32(p);
            out.rate = getU16(p + 4);
            out.protocol = p[6];
            return true;
        case FrameType::Control:
            if (payloadLen < 13) return false;
            out.cmd = p[0];
            out.msg_id = getU32(p + 1);
            out.arg0 = (int32_t)getU32(p + 5);
            out.arg1 = (int32_t)getU32(p + 9);
            return true;
        case FrameType::Heartbeat:
            if (payloadLen < 12) return false;
            out.msg_id = getU32(p + 8);
            return true;
        case FrameType::Discover:
            return true;
        case FrameType::DiscoverAck:
            if (payloadLen < 12) return false;
            out.rate = getU16(p + 6);
            out.arg0 = (int32_t)getU32(p + 8);
            return true;
        default:
            return false;
    }
}