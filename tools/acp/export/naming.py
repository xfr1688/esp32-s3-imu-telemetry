"""产物命名、同秒序号去重、sidecar 与校验和。"""

from __future__ import annotations

import hashlib
import json
import re
from dataclasses import dataclass
from datetime import datetime, timezone
from pathlib import Path

from acp import CAPABILITY_VERSION, SCHEMA_VERSION
from acp.core.errors import FsWriteError
from acp.core.types import AttitudeSequence, ExportMode, ModelProfile

_SAFE_RE = re.compile(r"[^A-Za-z0-9_-]")
MAX_SEQ = 99


@dataclass(frozen=True, slots=True)
class ArtifactName:
    stem: str
    ext: str
    path: Path
    sidecar: Path


def sanitize(text: str, fallback: str = "device") -> str:
    cleaned = _SAFE_RE.sub("-", (text or "").strip())
    return cleaned or fallback


def name_artifact(
    device_id: str,
    source_kind: str,
    when: datetime,
    mode: ExportMode,
    out_dir: str | Path = "artifacts/exports",
    ext: str = "",
) -> ArtifactName:
    ext = ext or ("glb" if mode == "gltf_animation" else "stl")
    stamp = when.astimezone(timezone.utc).strftime("%Y%m%d_%H%M%S")
    base = f"{sanitize(device_id)}_{sanitize(source_kind)}_{stamp}_{mode}"
    directory = Path(out_dir)
    directory.mkdir(parents=True, exist_ok=True)
    for index in range(MAX_SEQ + 1):
        stem = base if index == 0 else f"{base}_{index:02d}"
        path = directory / f"{stem}.{ext}"
        sidecar = directory / f"{stem}.meta.json"
        if not path.exists() and not sidecar.exists():
            return ArtifactName(stem=stem, ext=ext, path=path, sidecar=sidecar)
    raise FsWriteError(f"同秒产物命名耗尽（>{MAX_SEQ}）", str(directory))


def checksum(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def build_sidecar(
    name: ArtifactName,
    seq: AttitudeSequence,
    profile: ModelProfile,
    mode: ExportMode,
    data: bytes,
    source_kind: str,
    extra: dict[str, object] | None = None,
) -> dict[str, object]:
    payload: dict[str, object] = {
        "schema_version": SCHEMA_VERSION,
        "capability_version": CAPABILITY_VERSION,
        "artifact": name.path.name,
        "mode": mode,
        "source": source_kind,
        "device_id": seq.device_id,
        "frame_count": seq.frame_count,
        "duration_ms": seq.duration_ms,
        "axis_convention": "+X forward / +Y left / +Z up (right-handed)",
        "unit": "mm" if mode != "gltf_animation" else "m",
        "model": profile.name,
        "model_dimensions_mm": list(profile.dimensions_mm),
        "generated_at": datetime.now(timezone.utc).isoformat(timespec="seconds"),
        "warnings": [],
        "source_hash": checksum(data),
        "size_bytes": len(data),
    }
    if extra:
        payload.update(extra)
    return payload


def sidecar_bytes(sidecar: dict[str, object]) -> bytes:
    return json.dumps(sidecar, ensure_ascii=False, indent=2, default=str).encode("utf-8")