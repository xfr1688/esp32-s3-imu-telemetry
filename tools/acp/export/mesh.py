"""模型轮廓装配：内置 cube/devboard、外部 STL/glTF 载入。"""

from __future__ import annotations

import base64
import json
import struct
from pathlib import Path

from acp.core.errors import ModelInvalidError, ModelUnsupportedError
from acp.core.types import ModelProfile, Triangle, Vec3
from acp.export.profiles import cube_profile, devboard_profile

BUILTIN = {"cube": cube_profile, "devboard": devboard_profile}


def _bounds(verts: list[Vec3]) -> tuple[Vec3, Vec3]:
    xs = [v[0] for v in verts]
    ys = [v[1] for v in verts]
    zs = [v[2] for v in verts]
    return (min(xs), min(ys), min(zs)), (max(xs), max(ys), max(zs))


def _normalize_origin(triangles: list[Triangle]) -> tuple[ModelProfile, tuple[Triangle, ...]]:
    verts = [v for t in triangles for v in (t.a, t.b, t.c)]
    lo, hi = _bounds(verts)
    center = ((lo[0] + hi[0]) / 2.0, (lo[1] + hi[1]) / 2.0, (lo[2] + hi[2]) / 2.0)
    dims = (hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2])
    shifted = [
        Triangle(
            (t.a[0] - center[0], t.a[1] - center[1], t.a[2] - center[2]),
            (t.b[0] - center[0], t.b[1] - center[1], t.b[2] - center[2]),
            (t.c[0] - center[0], t.c[1] - center[1], t.c[2] - center[2]),
        )
        for t in triangles
    ]
    return dims, shifted


def load_profile(name_or_path: str, scale: float = 1.0) -> ModelProfile:
    """内置名或外部文件 → 毫米制、原点居中轮廓；失败必须抛出，不在内部兜底。"""
    if scale <= 0:
        raise ModelInvalidError("scale 必须为正数", str(scale))
    if name_or_path in BUILTIN:
        return BUILTIN[name_or_path](scale=scale)

    path = Path(name_or_path)
    if not path.exists():
        raise ModelUnsupportedError(f"未知轮廓：{name_or_path}", name_or_path)
    data = path.read_bytes()
    suffix = path.suffix.lower()
    if suffix == ".stl":
        triangles = parse_stl(data)
    elif suffix in (".glb", ".gltf"):
        triangles = parse_gltf(data, suffix)
    else:
        raise ModelUnsupportedError(f"不支持的外部模型格式：{suffix}", name_or_path)

    if not triangles:
        raise ModelInvalidError("模型不含三角面", name_or_path)
    scaled: list[Triangle] = [
        Triangle(
            (t.a[0] * scale, t.a[1] * scale, t.a[2] * scale),
            (t.b[0] * scale, t.b[1] * scale, t.b[2] * scale),
            (t.c[0] * scale, t.c[1] * scale, t.c[2] * scale),
        )
        for t in triangles
    ]
    dims, shifted = _normalize_origin(scaled)
    return ModelProfile(
        name=path.stem,
        units="mm",
        dimensions_mm=dims,
        origin=(0.0, 0.0, 0.0),
        triangles=tuple(shifted),
    )


def parse_stl(data: bytes) -> list[Triangle]:
    if len(data) >= 84:
        count = struct.unpack_from("<I", data, 80)[0]
        if 84 + count * 50 == len(data) and count > 0:
            return _parse_binary_stl(data, count)
    text = data.decode("ascii", errors="replace")
    if "vertex" in text:
        return _parse_ascii_stl(text)
    raise ModelInvalidError("无法解析 STL（既非合法二进制也非 ASCII）", "stl")


def _parse_binary_stl(data: bytes, count: int) -> list[Triangle]:
    triangles: list[Triangle] = []
    for i in range(count):
        off = 84 + i * 50
        vals = struct.unpack_from("<12fH", data, off)
        tris = (
            (vals[3], vals[4], vals[5]),
            (vals[6], vals[7], vals[8]),
            (vals[9], vals[10], vals[11]),
        )
        triangles.append(Triangle(tris[0], tris[1], tris[2]))  # type: ignore[arg-type]
    return triangles


def _parse_ascii_stl(text: str) -> list[Triangle]:
    triangles: list[Triangle] = []
    verts: list[Vec3] = []
    for line in text.splitlines():
        parts = line.strip().split()
        if len(parts) == 4 and parts[0] == "vertex":
            try:
                verts.append((float(parts[1]), float(parts[2]), float(parts[3])))
            except ValueError as exc:
                raise ModelInvalidError("ASCII STL 顶点非法", line) from exc
            if len(verts) == 3:
                triangles.append(Triangle(verts[0], verts[1], verts[2]))
                verts = []
    return triangles


def parse_gltf(data: bytes, suffix: str) -> list[Triangle]:
    if suffix == ".glb":
        doc, binary = _split_glb(data)
    else:
        try:
            doc = json.loads(data.decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError) as exc:
            raise ModelInvalidError("glTF JSON 解析失败", str(exc)) from exc
        binary = _decode_data_uri(doc)
    return _gltf_triangles(doc, binary)


def _split_glb(data: bytes) -> tuple[dict, bytes]:
    if len(data) < 20:
        raise ModelInvalidError("GLB 过短", str(len(data)))
    magic, version, length = struct.unpack_from("<4sII", data, 0)
    if magic != b"glTF" or version != 2:
        raise ModelInvalidError("GLB 头非法", f"{magic!r}/{version}")
    if length > len(data):
        raise ModelInvalidError("GLB 声明长度超过实际长度", str(length))
    offset = 12
    doc: dict | None = None
    binary = b""
    while offset + 8 <= min(length, len(data)):
        chunk_len, chunk_type = struct.unpack_from("<I4s", data, offset)
        chunk = data[offset + 8 : offset + 8 + chunk_len]
        if chunk_type == b"JSON":
            doc = json.loads(chunk.decode("utf-8"))
        elif chunk_type == b"BIN\x00":
            binary = chunk
        offset += 8 + chunk_len + ((4 - chunk_len % 4) % 4)
    if doc is None:
        raise ModelInvalidError("GLB 缺少 JSON chunk", "glb")
    return doc, binary


def _decode_data_uri(doc: dict) -> bytes:
    for buf in doc.get("buffers", []):
        uri = buf.get("uri", "")
        if uri.startswith("data:"):
            header, _, payload = uri.partition(",")
            if ";base64" in header:
                return base64.b64decode(payload)
    return b""


def _gltf_triangles(doc: dict, binary: bytes) -> list[Triangle]:
    accessors = doc.get("accessors", [])
    views = doc.get("bufferViews", [])
    triangles: list[Triangle] = []
    if not binary and doc.get("buffers"):
        raise ModelUnsupportedError("glTF 使用外部 buffer，当前仅支持 GLB 或内嵌 data URI", "gltf")

    for mesh in doc.get("meshes", []):
        for prim in mesh.get("primitives", []):
            attrs = prim.get("attributes", {})
            if "POSITION" not in attrs:
                continue
            positions = _read_accessor(accessors, views, binary, attrs["POSITION"])
            if prim.get("mode", 4) != 4:
                continue
            index_acc = prim.get("indices")
            if index_acc is None:
                raise ModelUnsupportedError("glTF 图元缺少索引，无法确定三角形", "gltf")
            indices = [int(v[0]) for v in _read_accessor(accessors, views, binary, index_acc)]
            for i in range(0, len(indices) - 2, 3):
                a, b, c = positions[indices[i]], positions[indices[i + 1]], positions[indices[i + 2]]
                triangles.append(Triangle((a[0], a[1], a[2]), (b[0], b[1], b[2]), (c[0], c[1], c[2])))
    return triangles


_COMPONENT = {5120: ("b", 1), 5121: ("B", 1), 5122: ("h", 2), 5123: ("H", 2), 5125: ("I", 4), 5126: ("f", 4)}
_NCOMP = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}


def _read_accessor(accessors: list, views: list, binary: bytes, index: int) -> list[tuple[float, ...]]:
    try:
        acc = accessors[index]
        view = views[acc["bufferView"]]
    except (IndexError, KeyError, TypeError) as exc:
        raise ModelInvalidError("glTF accessor 非法", str(index)) from exc
    fmt, size = _COMPONENT[acc["componentType"]]
    n = _NCOMP[acc["type"]]
    stride = view.get("byteStride") or size * n
    base = view.get("byteOffset", 0) + acc.get("byteOffset", 0)
    count = acc["count"]
    if base + stride * count > len(binary):
        raise ModelInvalidError("glTF 二进制越界", str(index))
    out = []
    for i in range(count):
        vals = struct.unpack_from("<" + fmt * n, binary, base + i * stride)
        out.append(tuple(float(v) for v in vals))
    return out