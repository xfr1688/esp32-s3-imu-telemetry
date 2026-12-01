# 数据协议 v1.0

节点默认端口：UDP **4210**、TCP **4211**、HTTP **80**。

## 1. JSON 遥测帧

```json
{
  "proto": "esp32-imu",
  "version": "1.0",
  "type": "telemetry",
  "device_id": "A1B2C3D4E5F6",
  "uptime_ms": 123456,
  "rssi_dbm": -52,
  "net_state": "online",
  "attitude": {
    "seq": 1024, "ts": 98765,
    "h": 181.25, "r": -2.50, "p": 1.75,
    "qw": 0.9999, "qx": 0.0012, "qy": -0.0034, "qz": 0.0099,
    "ax": 0.02, "ay": -0.01, "az": 0.03,
    "gx": 0.12, "gy": -0.08, "gz": 0.04,
    "gvx": 0.10, "gvy": 0.20, "gvz": 9.79,
    "temp": 31.0,
    "cal": [3, 3, 3, 3],
    "imu": "ok",
    "motion": "static",
    "flags": 16
  },
  "link": { "p": "json", "hz": 50, "ok": 100, "err": 0, "drop": 0 },
  "bat": { "v": 3.96, "pct": 72 }
}
```

字段单位：欧拉角 °；角速度 °/s；线性加速度与重力 m/s²；温度 ℃；四元数无量纲。
`cal` 顺序为 `[sys, gyro, acc, mag]`，取值 0~3。
`flags` 位定义：bit0 低电、bit1 磁干扰、bit2 首帧、bit3 时间回绕、bit4 已校准、bit5 链路告警、bit6 存储只读、bit7 PSRAM 缺失。

## 2. 二进制帧

帧头 6B + 载荷 + 校验 2B，小端序：

| 偏移 | 字段 | 类型 |
|------|------|------|
| 0 | magic = 0x5AA5（字节 A5 5A） | u16 |
| 2 | version = 1 | u8 |
| 3 | frame_type | u8 |
| 4 | payload_len | u16 |
| 6 | payload | — |
| 6+len | checksum（magic 到载荷末累加和 mod 65536） | u16 |

遥测载荷 56B，总帧 64B：

| 偏移 | 字段 | 类型 | 缩放 |
|------|------|------|------|
| 0 | seq | u32 | 1 |
| 4 | timestamp_ms | u32 | 1 |
| 8 | heading | u16 | ×100 |
| 10 | roll | i16 | ×100 |
| 12 | pitch | i16 | ×100 |
| 14 | quat w/x/y/z | i16×4 | ×10000 |
| 22 | lin acc xyz | i16×3 | ×1000 |
| 28 | gravity xyz | i16×3 | ×1000 |
| 34 | gyro xyz | i32×3 | ×100 |
| 46 | temperature | i16 | ×100 |
| 48 | calib | u16 | sys<<12 / gyro<<8 / acc<<4 / mag |
| 50 | battery_mv | u16 | 1 mV |
| 52 | battery_pct | u8 | 0~100 |
| 53 | imu_state | u8 | 0=ok,1=degraded,2=offline,3=initializing |
| 54 | motion_state | u8 | 0=unknown,1=static,2=moving |
| 55 | flags | u8 | 同 JSON 低 8 位 |

## 3. 控制与订阅

JSON 控制：

```json
{ "type": "control", "msg_id": 7, "cmd": "set_rate", "value": 50 }
```

命令：`set_rate`、`set_proto`(0=json,1=bin)、`link`(0/1)、`cal_save`、`reboot`（value=确认字）、`status`、`set_udp`、`set_tcp`、`imu_reinit`、`led_test`。

二进制控制载荷 13B：`cmd(u8) msg_id(u32) arg0(i32) arg1(i32)`。
应答载荷 11B：`cmd(u8) msg_id(u32) code(u16) value(i32)`。

应答码：0 成功、1 参数非法、2 未授权、3 需要确认、4 版本不支持、5 内部失败、6 连接数已满。

订阅：UDP 发送 `{"type":"subscribe_req","msg_id":1,"rate":50}`，节点立即回 `subscribe_ack` 并把遥测发往订阅源 120 秒。TCP 客户端必须先订阅才具备控制权限。

## 4. HTTP 接口

| 方法 | 路径 | 说明 |
|------|------|------|
| GET | `/api/v1/boot` | token/device_id/fw/mode |
| GET | `/api/v1/status` | 完整状态快照 |
| GET | `/api/v1/live` | 最近一帧精简数据（100ms 轮询） |
| POST | `/api/v1/config` | 需 `X-IMU-Token` |
| POST | `/api/v1/control` | 需 `X-IMU-Token` |
| GET | `/api/v1/files?path=` | 日志/CSV 下载（白名单） |
| GET/POST | `/provision` | AP 配网页面/提交 |

控制接口缺失或错误 token 返回 401，状态不变。