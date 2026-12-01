"""双协议帧解析：JSON 遥测帧与 64 字节二进制帧 → 统一 AttitudeFrame。"""

from __future__ import annotations

import math
import struct
from typing import Any, Mapping, MutableSequence

from acp.attitude import quat as qt
from acp.core.errors import FrameInvalidError
from acp.core.types import AttitudeFrame, Battery, CalLevels, Euler, Quat, WarningInfo

MAGIC = 0x5AA5
FRAME_LEN = 64
PAYLOAD_LEN = 56
PROTO_VERSION = 1
IMU_MAP = {0: "OK", 1: "CALIBRATING", 2: "DEGRADED", 3: "UNKNOWN"}
IMU_TEXT = {"OK", "CALIBRATING", "DEGRADED", "UNKNOWN"}

_CODES = {
    "missing": "缺少字段",
    "out_of_range": "数值越界",
    "nan": "数值非有限",
    "not_telemetry": "非遥测帧",
    "quat_degenerate": "四元数退化",
    "checksum": "校验和不符",
    "bad_magic": "magic 不符",
    "bad_version": "版本不符",
    "bad_type": "类型不符",
    "bad_len": "长度不符",
    "short": "帧长度不足",
    "proto_version": "协议版本过高",
}


def _fail(reason: str, where: str) -> FrameInvalidError:
    return FrameInvalidError(f"{_CODES.get(reason, reason)}：{where}", reason)


def _number(mapping: Mapping[str, Any], key: str, where: str) -> float:
    if key not in mapping:
        raise _fail("missing", f"{where}.{key}")
    value = mapping[key]
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        raise _fail("out_of_range", f"{where}.{key}")
    value = float(value)
    if not math.isfinite(value):
        raise _fail("nan", f"{where}.{key}")
    return value


def _int(mapping: Mapping[str, Any], key: str, where: str) -> int:
    value = _number(mapping, key, where)
    if value != int(value):
        raise _fail("out_of_range", f"{where}.{key}")
    return int(value)


def _check_ranges(h: float, r: float, p: float, cal: tuple[int, ...], flags: int) -> None:
    if not (0.0 <= h < 360.0):
        raise _fail("out_of_range", "attitude.h")
    if not (-180.0 <= r <= 180.0):
        raise _fail("out_of_range", "attitude.r")
    if not (-180.0 <= p <= 180.0):
        raise _fail("out_of_range", "attitude.p")
    for idx, level in enumerate(cal):
        if not (0 <= level <= 3):
            raise _fail("out_of_range", f"attitude.cal[{idx}]")
    if not (0 <= flags <= 255):
        raise _fail("out_of_range", "attitude.flags")


def parse_json_frame(
    obj: Mapping[str, Any],
    warnings: MutableSequence[WarningInfo] | None = None,
) -> AttitudeFrame:
    """解析 JSON 遥测帧；非法帧抛 FrameInvalidError。"""
    if obj.get("type") != "telemetry":
        raise _fail("not_telemetry", "type")
    version = obj.get("version", PROTO_VERSION)
    if isinstance(version, (int, float)) and int(version) > PROTO_VERSION and warnings is not None:
        warnings.append(WarningInfo(code="WARN_PROTO_VERSION", message=f"协议版本 {version} 高于支持范围"))

    att = obj.get("attitude")
    if not isinstance(att, Mapping):
        raise _fail("missing", "attitude")

    seq = _int(att, "seq", "attitude")
    ts = _int(att, "ts", "attitude")
    h = _number(att, "h", "attitude")
    r = _number(att, "r", "attitude")
    p = _number(att, "p", "attitude")
    flags = _int(att, "flags", "attitude")

    cal_raw = att.get("cal")
    if not isinstance(cal_raw, (list, tuple)) or len(cal_raw) != 4:
        raise _fail("missing", "attitude.cal")
    cal = tuple(int(v) for v in cal_raw)
    _check_ranges(h, r, p, cal, flags)

    imu_raw = att.get("imu", "UNKNOWN")
    if isinstance(imu_raw, (int, float)):
        imu_state = IMU_MAP.get(int(imu_raw), "UNKNOWN")
    elif isinstance(imu_raw, str) and imu_raw.upper() in IMU_TEXT:
        imu_state = imu_raw.upper()
    else:
        imu_state = "UNKNOWN"

    battery = _parse_battery(obj.get("bat"))
    euler = Euler(h=h, r=r, p=p)

    has_quat = all(k in att for k in ("qw", "qx", "qy", "qz"))
    if has_quat:
        raw_quat = Quat(
            _number(att, "qw", "attitude"),
            _number(att, "qx", "attitude"),
            _number(att, "qy", "attitude"),
            _number(att, "qz", "attitude"),
        )
        quat, warned = qt.normalize_quat(raw_quat)
        if warned and warnings is not None:
            warnings.append(
                WarningInfo(code="WARN_QUAT_NORM", message="四元数模长偏差超过 1%，已归一化", location=f"seq={seq}")
            )
        source = "device"
    else:
        quat = qt.euler_to_quat(h, r, p)
        source = "euler_fallback"

    return AttitudeFrame(
        seq=seq,
        ts_ms=ts,
        time_base="device_ts",
        quat=quat,
        euler=euler,
        cal=CalLevels(*cal),
        imu_state=imu_state,  # type: ignore[arg-type]
        flags=flags,
        battery=battery,
        quat_source=source,  # type: ignore[arg-type]
        device_id=str(obj.get("device_id", "unknown")),
    )


def _parse_battery(raw: Any) -> Battery | None:
    if not isinstance(raw, Mapping) or "v" not in raw:
        return None
    try:
        volts = float(raw["v"])
    except (TypeError, ValueError):
        return None
    if not math.isfinite(volts) or not (3.0 <= volts <= 4.4):
        return None
    percent = raw.get("pct", raw.get("percent"))
    pct = int(percent) if isinstance(percent, (int, float)) and 0 <= percent <= 100 else None
    return Battery(volts=volts, percent=pct)


def sum16(data: bytes) -> int:
    return sum(data) & 0xFFFF


def parse_binary_frame(buf: bytes, warnings: MutableSequence[WarningInfo] | None = None) -> AttitudeFrame:
    """解析 64 字节二进制帧（逻辑与 tools/bin_parser.py 等价）。"""
    if len(buf) < FRAME_LEN:
        raise _fail("short", f"len={len(buf)}")
    magic, version, ftype, plen = struct.unpack_from("<HBBH", buf, 0)
    if magic != MAGIC:
        raise _fail("bad_magic", f"0x{magic:04X}")
    if version != 1:
        raise _fail("bad_version", str(version))
    if ftype != 1:
        raise _fail("bad_type", str(ftype))
    if plen != PAYLOAD_LEN:
        raise _fail("bad_len", str(plen))
    expect = sum16(buf[: 6 + plen])
    got = struct.unpack_from("<H", buf, 6 + plen)[0]
    if expect != got:
        raise _fail("checksum", f"{got:04X}!={expect:04X}")

    p = 6
    seq, ts = struct.unpack_from("<II", buf, p)
    h = struct.unpack_from("<H", buf, p + 8)[0] / 100.0
    r = struct.unpack_from("<h", buf, p + 10)[0] / 100.0
    pitch = struct.unpack_from("<h", buf, p + 12)[0] / 100.0
    q = [v / 10000.0 for v in struct.unpack_from("<4h", buf, p + 14)]
    calib = struct.unpack_from("<H", buf, p + 48)[0]
    bat_mv = struct.unpack_from("<H", buf, p + 50)[0]
    bat_pct = buf[p + 52]
    imu_state = buf[p + 53]
    flags = buf[p + 55]

    cal = ((calib >> 12) & 3, (calib >> 8) & 3, (calib >> 4) & 3, calib & 3)
    if not (0.0 <= h < 360.0):
        raise _fail("out_of_range", "h")
    if not (-180.0 <= r <= 180.0 and -180.0 <= pitch <= 180.0):
        raise _fail("out_of_range", "r/p")

    raw_quat = Quat(*q)
    quat, warned = qt.normalize_quat(raw_quat)
    if warned and warnings is not None:
        warnings.append(
            WarningInfo(code="WARN_QUAT_NORM", message="四元数模长偏差超过 1%，已归一化", location=f"seq={seq}")
        )

    battery = None
    if bat_mv > 0:
        volts = bat_mv / 1000.0
        if 3.0 <= volts <= 4.4:
            battery = Battery(volts=volts, percent=bat_pct if bat_pct <= 100 else None)

    return AttitudeFrame(
        seq=seq,
        ts_ms=ts,
        time_base="device_ts",
        quat=quat,
        euler=Euler(h=h, r=r, p=pitch),
        cal=CalLevels(*cal),
        imu_state=IMU_MAP.get(imu_state, "UNKNOWN"),  # type: ignore[arg-type]
        flags=flags,
        battery=battery,
        quat_source="device",
        device_id="binary",
    )


def split_binary_stream(data: bytes) -> list[bytes]:
    return [data[off : off + FRAME_LEN] for off in range(0, len(data) - FRAME_LEN + 1, FRAME_LEN)]