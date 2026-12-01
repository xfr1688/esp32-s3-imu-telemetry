"""几何质量校验：闭合性、非流形边、退化面、法向一致性。"""

from __future__ import annotations

import math
from dataclasses import dataclass, replace

from acp.core.errors import GeomInvalidError
from acp.core.types import ModelProfile, Triangle, Vec3, WarningInfo

DEGENERATE_AREA = 1e-9


@dataclass(frozen=True, slots=True)
class MeshReport:
    closed: bool
    non_manifold_edges: int
    degenerate_faces: int
    signed_volume: float
    face_count: int
    edge_count: int
    flipped: bool
    mesh: ModelProfile
    warnings: tuple[WarningInfo, ...] = ()


def _key(point: Vec3) -> tuple[float, float, float]:
    return (round(point[0], 6), round(point[1], 6), round(point[2], 6))


def _sub(a: Vec3, b: Vec3) -> Vec3:
    return (a[0] - b[0], a[1] - b[1], a[2] - b[2])


def _cross(a: Vec3, b: Vec3) -> Vec3:
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def _dot(a: Vec3, b: Vec3) -> float:
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def triangle_area(t: Triangle) -> float:
    c = _cross(_sub(t.b, t.a), _sub(t.c, t.a))
    return 0.5 * math.sqrt(c[0] * c[0] + c[1] * c[1] + c[2] * c[2])


def signed_volume(triangles: tuple[Triangle, ...]) -> float:
    total = 0.0
    for t in triangles:
        total += _dot(t.a, _cross(t.b, t.c)) / 6.0
    return total


def validate_mesh(mesh: ModelProfile, raise_on_invalid: bool = True) -> MeshReport:
    warnings: list[WarningInfo] = []
    kept: list[Triangle] = []
    degenerate = 0
    for t in mesh.triangles:
        if triangle_area(t) < DEGENERATE_AREA:
            degenerate += 1
            continue
        kept.append(t)
    if degenerate:
        warnings.append(WarningInfo(code="WARN_GEOM_DEGENERATE", message=f"已剔除 {degenerate} 个退化面"))

    edges: dict[tuple[tuple[float, float, float], tuple[float, float, float]], int] = {}
    for t in kept:
        pts = (_key(t.a), _key(t.b), _key(t.c))
        for i in range(3):
            a, b = pts[i], pts[(i + 1) % 3]
            edge = (a, b) if a <= b else (b, a)
            edges[edge] = edges.get(edge, 0) + 1

    non_manifold = sum(1 for count in edges.values() if count > 2)
    open_edges = sum(1 for count in edges.values() if count != 2)
    closed = open_edges == 0 and bool(kept)
    volume = signed_volume(tuple(kept))
    flipped = False
    if volume < 0:
        kept = [Triangle(t.a, t.c, t.b) for t in kept]
        volume = -volume
        flipped = True

    cleaned = replace(mesh, triangles=tuple(kept))
    report = MeshReport(
        closed=closed,
        non_manifold_edges=non_manifold,
        degenerate_faces=degenerate,
        signed_volume=volume,
        face_count=len(kept),
        edge_count=len(edges),
        flipped=flipped,
        mesh=cleaned,
        warnings=tuple(warnings),
    )
    if raise_on_invalid and (not closed or non_manifold > 0):
        sample = [e for e, c in edges.items() if c != 2][:5]
        raise GeomInvalidError(
            f"网格无效：闭合={closed} 非流形边={non_manifold} 开放/异常边={open_edges}",
            detail=f"faces={len(kept)} edges={len(edges)} sample={sample[:3]}",
        )
    return report


def is_closed(mesh: ModelProfile) -> bool:
    return validate_mesh(mesh, raise_on_invalid=False).closed