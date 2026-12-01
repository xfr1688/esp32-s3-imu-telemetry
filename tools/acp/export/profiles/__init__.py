"""内置模型轮廓：cube 与 devboard（原点居中、+X 前、+Z 上、构造即水密）。"""

from __future__ import annotations

from acp.core.types import ModelProfile, Triangle, Vec3

CUBE_SIZE_MM = 40.0
DEVBOARD_DIM_MM: Vec3 = (60.0, 35.0, 12.0)

# 立方体 8 顶点，按外法向逆时针排列的 12 个三角面
_CUBE_VERTS: tuple[Vec3, ...] = (
    (-1, -1, -1),
    (1, -1, -1),
    (1, 1, -1),
    (-1, 1, -1),
    (-1, -1, 1),
    (1, -1, 1),
    (1, 1, 1),
    (-1, 1, 1),
)
_CUBE_FACES = (
    (0, 2, 1), (0, 3, 2),
    (4, 5, 6), (4, 6, 7),
    (0, 1, 5), (0, 5, 4),
    (1, 2, 6), (1, 6, 5),
    (2, 3, 7), (2, 7, 6),
    (3, 0, 4), (3, 4, 7),
)


def _scaled(verts: tuple[Vec3, ...], half: Vec3) -> tuple[Vec3, ...]:
    return tuple((v[0] * half[0], v[1] * half[1], v[2] * half[2]) for v in verts)


def _box(center: Vec3, size: Vec3) -> tuple[Triangle, ...]:
    half = (size[0] / 2.0, size[1] / 2.0, size[2] / 2.0)
    verts = _scaled(_CUBE_VERTS, half)
    verts = tuple((v[0] + center[0], v[1] + center[1], v[2] + center[2]) for v in verts)
    return tuple(Triangle(verts[a], verts[b], verts[c]) for a, b, c in _CUBE_FACES)


def cube_profile(size_mm: float = CUBE_SIZE_MM, scale: float = 1.0) -> ModelProfile:
    side = size_mm * scale
    half = (side / 2.0, side / 2.0, side / 2.0)
    verts = _scaled(_CUBE_VERTS, half)
    triangles = tuple(Triangle(verts[a], verts[b], verts[c]) for a, b, c in _CUBE_FACES)
    return ModelProfile(
        name="cube",
        units="mm",
        dimensions_mm=(side, side, side),
        origin=(0.0, 0.0, 0.0),
        triangles=triangles,
    )


def devboard_profile(scale: float = 1.0) -> ModelProfile:
    """主板 + 器件凸台的独立闭合凸体组合（不做布尔并集）。"""
    w, d, h = (DEVBOARD_DIM_MM[0] * scale, DEVBOARD_DIM_MM[1] * scale, DEVBOARD_DIM_MM[2] * scale)
    triangles: list[Triangle] = []
    triangles.extend(_box((0.0, 0.0, 0.0), (w, d, h * 0.35)))
    triangles.extend(_box((w * 0.18, 0.0, h * 0.55), (w * 0.28, d * 0.3, h * 0.45)))
    triangles.extend(_box((-w * 0.25, d * 0.2, h * 0.5), (w * 0.2, d * 0.2, h * 0.3)))
    triangles.extend(_box((-w * 0.05, -d * 0.25, h * 0.55), (w * 0.16, d * 0.12, h * 0.4)))
    return ModelProfile(
        name="devboard",
        units="mm",
        dimensions_mm=(w, d, h * 1.0),
        origin=(0.0, 0.0, 0.0),
        triangles=tuple(triangles),
    )