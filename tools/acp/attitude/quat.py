"""四元数与欧拉角换算。轴系固定 +X 前 / +Y 左 / +Z 上（右手）。"""

from __future__ import annotations

import math

from acp.core.errors import FrameInvalidError, QuatDegenerateError
from acp.core.types import Euler, Quat, Vec3

NORM_WARN_THRESHOLD = 0.01
DEGENERATE_EPS = 1e-6


def normalize_quat(q: Quat) -> tuple[Quat, bool]:
    """归一化四元数；返回 (单位四元数, 是否需要告警)。"""
    values = (q.w, q.x, q.y, q.z)
    if any(not math.isfinite(v) for v in values):
        raise FrameInvalidError("四元数分量非有限", "nan")
    norm = math.sqrt(sum(v * v for v in values))
    if norm < DEGENERATE_EPS:
        raise QuatDegenerateError("四元数模长近似为零", "quat_degenerate")
    warned = abs(norm - 1.0) > NORM_WARN_THRESHOLD
    return Quat(q.w / norm, q.x / norm, q.y / norm, q.z / norm), warned


def euler_to_quat(h: float, r: float, p: float, order: str = "ZYX") -> Quat:
    """欧拉角（度）→ 四元数；ZYX 内在序 = 航向(h)→俯仰(p)→横滚(r)。"""
    for name, value in (("h", h), ("r", r), ("p", p)):
        if not math.isfinite(value):
            raise FrameInvalidError(f"欧拉角 {name} 非有限", name)
    hz = math.radians(h) / 2.0
    rx = math.radians(r) / 2.0
    py = math.radians(p) / 2.0
    if order.upper() != "ZYX":
        raise FrameInvalidError(f"不支持的欧拉序 {order}", order)
    qz = Quat(math.cos(hz), 0.0, 0.0, math.sin(hz))
    qy = Quat(math.cos(py), 0.0, math.sin(py), 0.0)
    qx = Quat(math.cos(rx), math.sin(rx), 0.0, 0.0)
    q = _mul(_mul(qz, qy), qx)
    return normalize_quat(q)[0]


def quat_to_matrix(q: Quat) -> tuple[Vec3, Vec3, Vec3]:
    """与 data/www/app.js 同式的旋转矩阵。"""
    w, x, y, z = q.w, q.x, q.y, q.z
    return (
        (1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y)),
        (2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x)),
        (2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y)),
    )


def rotate_vector(matrix: tuple[Vec3, Vec3, Vec3], v: Vec3) -> Vec3:
    return tuple(sum(matrix[i][j] * v[j] for j in range(3)) for i in range(3))  # type: ignore[return-value]


def quat_to_euler(q: Quat) -> Euler:
    """四元数 → 航向/横滚/俯仰（度），仅用于展示与一致性核对。"""
    w, x, y, z = q.w, q.x, q.y, q.z
    h = math.degrees(math.atan2(2 * (w * z + x * y), 1 - 2 * (y * y + z * z)))
    p = math.degrees(math.asin(max(-1.0, min(1.0, 2 * (w * y - z * x)))))
    r = math.degrees(math.atan2(2 * (w * x + y * z), 1 - 2 * (x * x + y * y)))
    return Euler(h=(h + 360.0) % 360.0, r=r, p=p)


def _mul(a: Quat, b: Quat) -> Quat:
    return Quat(
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
    )