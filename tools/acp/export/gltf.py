"""glTF 2.0 GLB 动画写出（零依赖，struct + json）。"""

from __future__ import annotations

import json
import math
import struct
from dataclasses import dataclass, field

from acp.attitude.decimate import decimate
from acp.core.config import DEFAULTS
from acp.core.errors import GeomInvalidError
from acp.core.types import AttitudeSequence, ModelProfile, WarningInfo

AXIS_ROOT_ROTATION = (-0.7071067811865476, 0.0, 0.0, 0.7071067811865476)
MAX_FPS = 100


@dataclass(frozen=True, slots=True)
class GlbResult:
    data: bytes
    keyframes: int
    duration_s: float
    warnings: tuple[WarningInfo, ...] = ()
    frames_original: int = 0
    frames_exported: int = 0
    overflow: bool = False


def _pad(data: bytes, fill: bytes = b"\x00") -> bytes:
    return data + fill * ((4 - len(data) % 4) % 4)


def _primitive_arrays(profile: ModelProfile) -> tuple[list[float], list[int], list[float], list[float]]:
    positions: list[float] = []
    indices: list[int] = []
    for t in profile.triangles:
        for v in (t.a, t.b, t.c):
            indices.append(len(positions) // 3)
            positions.extend((v[0] / 1000.0, v[1] / 1000.0, v[2] / 1000.0))
    lo = [min(positions[i::3]) for i in range(3)]
    hi = [max(positions[i::3]) for i in range(3)]
    return positions, indices, lo, hi


def _time_axis(seq: AttitudeSequence) -> list[float]:
    frames = seq.frames
    if not frames:
        return []
    first = frames[0].ts_ms
    return [round((f.ts_ms - first) / 1000.0, 9) for f in frames]


def _prepare(seq: AttitudeSequence) -> tuple[AttitudeSequence, list[WarningInfo]]:
    warnings: list[WarningInfo] = []
    result = seq
    if seq.frame_count >= 2 and seq.duration_ms >= 100:
        hz = seq.sample_rate_hz
        if hz > MAX_FPS:
            target = max(2, int(math.floor(seq.duration_ms / 1000.0 * MAX_FPS)) + 1)
            result = decimate(seq, target).sequence
            warnings.append(
                WarningInfo(code="WARN_EXP_DECIMATED", message=f"采样率 {hz:.1f}Hz 超上限，已降采样至 100Hz")
            )
        elif hz < 1.0:
            warnings.append(WarningInfo(code="WARN_EXP_LOW_RATE", message=f"采样率 {hz:.2f}Hz 偏低"))
    return result, warnings


def build_glb(
    seq: AttitudeSequence,
    profile: ModelProfile,
    max_bytes: int | None = None,
) -> GlbResult:
    max_bytes = max_bytes or int(DEFAULTS["glb_max_bytes"])  # type: ignore[arg-type]
    prepared, warnings = _prepare(seq)
    original = seq.frame_count
    overflow = False
    data = b""
    for attempt in range(4):
        data, keyframes, duration = _encode(prepared, profile)
        if len(data) <= max_bytes:
            break
        if attempt == 3:
            overflow = True
            warnings.append(
                WarningInfo(code="WARN_EXP_DECIMATED_OVERFLOW", message="3 轮抽稀后仍超体积上限，已保留产物")
            )
            break
        ratio = max(2, int(prepared.frame_count * 0.9))
        prepared = decimate(prepared, ratio).sequence
        warnings.append(WarningInfo(code="WARN_EXP_DECIMATED", message=f"体积超限，抽稀至 {prepared.frame_count} 帧"))

    if prepared.duration_ms < 100:
        warnings.append(WarningInfo(code="WARN_EXP_STATIC_ONLY", message="序列时长 <0.1s，仅导出静态姿态"))

    return GlbResult(
        data=data,
        keyframes=keyframes,
        duration_s=duration,
        warnings=tuple(warnings),
        frames_original=original,
        frames_exported=prepared.frame_count,
        overflow=overflow,
    )


def _encode(seq: AttitudeSequence, profile: ModelProfile) -> tuple[bytes, int, float]:
    if not profile.triangles:
        raise GeomInvalidError("GLB 轮廓为空", profile.name)
    positions, indices, lo, hi = _primitive_arrays(profile)
    static_only = seq.duration_ms < 100 or seq.frame_count < 2
    frames = seq.frames if not static_only else seq.frames[:1]
    times = _time_axis(seq)[: len(frames)] if not static_only else []

    pos_bytes = _pad(struct.pack("<" + "f" * len(positions), *positions))
    idx_bytes = _pad(struct.pack("<" + "I" * len(indices), *indices))
    time_bytes = _pad(struct.pack("<" + "f" * len(times), *times)) if times else b""
    rot_values: list[float] = []
    for frame in frames:
        q = frame.quat
        rot_values.extend((round(q.x, 6), round(q.y, 6), round(q.z, 6), round(q.w, 6)))
    rot_bytes = _pad(struct.pack("<" + "f" * len(rot_values), *rot_values))

    views: list[dict] = []
    accessors: list[dict] = []
    chunks: list[bytes] = []
    offset = 0

    def add_view(data: bytes, target: int | None = None) -> int:
        nonlocal offset
        view: dict[str, object] = {"buffer": 0, "byteOffset": offset, "byteLength": len(data)}
        if target:
            view["target"] = target
        views.append(view)
        chunks.append(data)
        offset += len(data)
        return len(views) - 1

    def add_accessor(view: int, component: int, count: int, type_: str, extra: dict | None = None) -> int:
        accessor: dict[str, object] = {
            "bufferView": view,
            "componentType": component,
            "count": count,
            "type": type_,
        }
        if extra:
            accessor.update(extra)
        accessors.append(accessor)
        return len(accessors) - 1

    pos_view = add_view(pos_bytes, 34962)
    pos_acc = add_accessor(pos_view, 5126, len(positions) // 3, "VEC3", {"min": lo, "max": hi})
    idx_view = add_view(idx_bytes, 34963)
    idx_acc = add_accessor(idx_view, 5125, len(indices), "SCALAR")
    time_acc = None
    if times:
        time_view = add_view(time_bytes)
        time_acc = add_accessor(time_view, 5126, len(times), "SCALAR", {"min": [0.0], "max": [times[-1]]})
    rot_view = add_view(rot_bytes)
    rot_acc = add_accessor(rot_view, 5126, len(frames), "VEC4")

    static_rotation = [
        round(frames[0].quat.x, 6),
        round(frames[0].quat.y, 6),
        round(frames[0].quat.z, 6),
        round(frames[0].quat.w, 6),
    ]
    device_node: dict[str, object] = {"name": "device", "mesh": 0}
    if static_only:
        device_node["rotation"] = static_rotation
    doc: dict[str, object] = {
        "asset": {"version": "2.0", "generator": "esp32_imu acp"},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [
            {"name": "acp_root", "rotation": list(AXIS_ROOT_ROTATION), "children": [1]},
            device_node,
        ],
        "meshes": [
            {
                "name": profile.name,
                "primitives": [{"attributes": {"POSITION": pos_acc}, "indices": idx_acc, "mode": 4}],
            }
        ],
        "bufferViews": views,
        "accessors": accessors,
        "buffers": [{"byteLength": offset}],
    }
    if not static_only and time_acc is not None:
        doc["animations"] = [
            {
                "name": "device_attitude",
                "samplers": [{"input": time_acc, "output": rot_acc, "interpolation": "LINEAR"}],
                "channels": [{"sampler": 0, "target": {"node": 1, "path": "rotation"}}],
            }
        ]

    json_bytes = json.dumps(doc, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
    json_chunk = _pad(json_bytes, b" ")
    bin_chunk = _pad(b"".join(chunks))
    total = 12 + 8 + len(json_chunk) + 8 + len(bin_chunk)
    glb = (
        struct.pack("<4sII", b"glTF", 2, total)
        + struct.pack("<I4s", len(json_chunk), b"JSON")
        + json_chunk
        + struct.pack("<I4s", len(bin_chunk), b"BIN\x00")
        + bin_chunk
    )
    duration = (seq.frames[-1].ts_ms - seq.frames[0].ts_ms) / 1000.0 if seq.frame_count >= 2 else 0.0
    return glb, len(frames), round(duration, 6)