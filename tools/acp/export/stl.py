"""STL 写出（binary/ascii）、快照变换与轨迹管状几何。"""

from __future__ import annotations

import math
import struct

from acp.attitude.quat import quat_to_matrix, rotate_vector
from acp.core.types import AttitudeFrame, AttitudeSequence, ModelProfile, Triangle, Vec3
from acp.export.validate import validate_mesh

RING_SEGMENTS = 8


def transform_mesh(profile: ModelProfile, frame: AttitudeFrame) -> ModelProfile:
    matrix = quat_to_matrix(frame.quat)
    triangles = tuple(
        Triangle(
            rotate_vector(matrix, t.a),
            rotate_vector(matrix, t.b),
            rotate_vector(matrix, t.c),
        )
        for t in profile.triangles
    )
    return ModelProfile(
        name=profile.name,
        units=profile.units,
        dimensions_mm=profile.dimensions_mm,
        origin=profile.origin,
        triangles=triangles,
    )


def snapshot_mesh(profile: ModelProfile, frame: AttitudeFrame) -> ModelProfile:
    return transform_mesh(profile, frame)


def _normal(t: Triangle) -> Vec3:
    u = (t.b[0] - t.a[0], t.b[1] - t.a[1], t.b[2] - t.a[2])
    v = (t.c[0] - t.a[0], t.c[1] - t.a[1], t.c[2] - t.a[2])
    n = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
    length = math.sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]) or 1.0
    return (n[0] / length, n[1] / length, n[2] / length)


def write_binary(mesh: ModelProfile) -> bytes:
    triangles = mesh.triangles
    out = bytearray(80)
    header = b"acp binary STL"
    out[0 : len(header)] = header
    out += struct.pack("<I", len(triangles))
    for t in triangles:
        n = _normal(t)
        out += struct.pack("<3f", *n)
        for v in (t.a, t.b, t.c):
            out += struct.pack("<3f", round(v[0], 2), round(v[1], 2), round(v[2], 2))
        out += struct.pack("<H", 0)
    return bytes(out)


def write_ascii(mesh: ModelProfile, name: str = "acp") -> bytes:
    lines = [f"solid {name}"]
    for t in mesh.triangles:
        n = _normal(t)
        lines.append(f"  facet normal {n[0]:.6f} {n[1]:.6f} {n[2]:.6f}")
        lines.append("    outer loop")
        for v in (t.a, t.b, t.c):
            lines.append(f"      vertex {round(v[0], 2):.2f} {round(v[1], 2):.2f} {round(v[2], 2):.2f}")
        lines.append("    endloop")
        lines.append("  endfacet")
    lines.append(f"endsolid {name}")
    return ("\n".join(lines) + "\n").encode("ascii")


def _norm(v: Vec3) -> Vec3:
    length = math.sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2])
    if length < 1e-9:
        return (1.0, 0.0, 0.0)
    return (v[0] / length, v[1] / length, v[2] / length)


def _cross(a: Vec3, b: Vec3) -> Vec3:
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def _add(a: Vec3, b: Vec3) -> Vec3:
    return (a[0] + b[0], a[1] + b[1], a[2] + b[2])


def _scale(a: Vec3, k: float) -> Vec3:
    return (a[0] * k, a[1] * k, a[2] * k)


def _perpendicular(tangent: Vec3) -> tuple[Vec3, Vec3]:
    candidate = (0.0, 0.0, 1.0)
    if abs(tangent[2]) > 0.9:
        candidate = (0.0, 1.0, 0.0)
    n = _norm(_cross(tangent, candidate))
    b = _norm(_cross(tangent, n))
    return n, b


def _tip_points(seq: AttitudeSequence, length_mm: float, step_mm: float = 0.0) -> list[Vec3]:
    """前向端点；沿 +X 施加每帧步进，避免纯姿态轨迹在空间中重叠成非流形。"""
    points: list[Vec3] = []
    for index, frame in enumerate(seq.frames):
        matrix = quat_to_matrix(frame.quat)
        tip = rotate_vector(matrix, (length_mm / 2.0, 0.0, 0.0))
        points.append((tip[0] + index * step_mm, tip[1], tip[2]))
    return points


def _ring(center: Vec3, tangent: Vec3, radius: float) -> list[Vec3]:
    n, b = _perpendicular(tangent)
    ring = []
    for i in range(RING_SEGMENTS):
        angle = 2.0 * math.pi * i / RING_SEGMENTS
        offset = _add(_scale(n, math.cos(angle) * radius), _scale(b, math.sin(angle) * radius))
        ring.append(_add(center, offset))
    return ring


def _connect_rings(ring0: list[Vec3], ring1: list[Vec3]) -> list[Triangle]:
    triangles: list[Triangle] = []
    for i in range(RING_SEGMENTS):
        a = ring0[i]
        b = ring0[(i + 1) % RING_SEGMENTS]
        c = ring1[(i + 1) % RING_SEGMENTS]
        d = ring1[i]
        diag_ac = math.dist(a, c)
        diag_bd = math.dist(b, d)
        if diag_ac <= diag_bd:
            triangles.append(Triangle(a, b, c))
            triangles.append(Triangle(a, c, d))
        else:
            triangles.append(Triangle(a, b, d))
            triangles.append(Triangle(b, c, d))
    return triangles


def _cap(center: Vec3, ring: list[Vec3], reverse: bool) -> list[Triangle]:
    triangles = []
    for i in range(RING_SEGMENTS):
        a = ring[i]
        b = ring[(i + 1) % RING_SEGMENTS]
        triangles.append(Triangle(center, b, a) if reverse else Triangle(center, a, b))
    return triangles


def trajectory_mesh(
    seq: AttitudeSequence,
    profile: ModelProfile,
    tube_mm: float = 2.0,
) -> tuple[ModelProfile, int]:
    """按时间分段生成独立闭合的管状轨迹；返回 (网格, 跳过段数)。"""
    if not (0.1 <= tube_mm <= 50.0):
        raise ValueError("管径必须在 0.1~50mm")
    length_mm = profile.dimensions_mm[0]
    step_mm = max(0.2, tube_mm * 0.25)
    points = _tip_points(seq, length_mm, step_mm)
    radius = tube_mm / 2.0
    triangles: list[Triangle] = []
    skipped = 0
    for segment in seq.segments:
        segment_points = points[segment.start_index : segment.end_index + 1]
        if len(segment_points) < 2:
            skipped += 1
            continue
        rings: list[list[Vec3]] = []
        for i, point in enumerate(segment_points):
            if len(segment_points) == 2:
                tangent = _norm(
                    (
                        segment_points[1][0] - segment_points[0][0],
                        segment_points[1][1] - segment_points[0][1],
                        segment_points[1][2] - segment_points[0][2],
                    )
                )
            else:
                prev_p = segment_points[max(0, i - 1)]
                next_p = segment_points[min(len(segment_points) - 1, i + 1)]
                tangent = _norm((next_p[0] - prev_p[0], next_p[1] - prev_p[1], next_p[2] - prev_p[2]))
            rings.append(_ring(point, tangent, radius))
        for i in range(len(rings) - 1):
            triangles.extend(_connect_rings(rings[i], rings[i + 1]))
        triangles.extend(_cap(segment_points[0], rings[0], reverse=True))
        triangles.extend(_cap(segment_points[-1], rings[-1], reverse=False))
    mesh = ModelProfile(
        name=f"{profile.name}-trajectory",
        units="mm",
        dimensions_mm=profile.dimensions_mm,
        origin=(0.0, 0.0, 0.0),
        triangles=tuple(triangles),
    )
    return mesh, skipped


def export_stl(mesh: ModelProfile, fmt: str = "binary") -> tuple[bytes, int]:
    report = validate_mesh(mesh, raise_on_invalid=True)
    data = write_binary(report.mesh) if fmt == "binary" else write_ascii(report.mesh)
    return data, report.face_count