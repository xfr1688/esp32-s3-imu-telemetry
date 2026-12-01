"""export 子命令编排：STL 快照/轨迹、GLB 动画与 sidecar 事务落盘。"""

from __future__ import annotations

import time
from datetime import datetime, timezone
from pathlib import Path

from acp.attitude.loader import run_source
from acp.core.config import DEFAULTS
from acp.core.errors import ERR_EXP_NO_MODE, AcpError, InvalidParamError
from acp.core.fs_atomic import atomic_write_pair, ensure_space
from acp.core.result import TaskResult, error
from acp.core.types import ArtifactRef, AttitudeSequence, Metrics, SourceSpec, WarningInfo
from acp.export.gltf import build_glb
from acp.export.mesh import load_profile
from acp.export.naming import build_sidecar, checksum, name_artifact, sidecar_bytes
from acp.export.stl import export_stl, snapshot_mesh, trajectory_mesh
from acp.viz.pipeline import build_spec

MODES = ("stl_snapshot", "stl_trajectory", "gltf_animation")


def run_export(ns) -> TaskResult:
    started = time.perf_counter()
    mode = getattr(ns, "mode", None)
    if not mode:
        raise InvalidParamError("未指定导出模式", "mode", code=ERR_EXP_NO_MODE)
    if mode not in MODES:
        raise InvalidParamError(f"不支持的导出模式：{mode}", "mode")
    tube = float(getattr(ns, "tube_mm", DEFAULTS["tube_diameter_mm"]) or DEFAULTS["tube_diameter_mm"])
    if not float(DEFAULTS["tube_min_mm"]) <= tube <= float(DEFAULTS["tube_max_mm"]):
        raise InvalidParamError("tube-mm 需在 0.1~50", "tube_mm")
    if mode == "stl_snapshot" and getattr(ns, "at", None) is None:
        raise InvalidParamError("stl_snapshot 必须提供 --at", "at")

    spec = build_spec(ns)
    warnings: list[WarningInfo] = []
    seq, seq_warnings = run_source(spec)
    warnings.extend(seq_warnings)

    model_name = str(getattr(ns, "model", "cube") or "cube")
    try:
        profile = load_profile(model_name, float(getattr(ns, "model_scale", 1.0) or 1.0))
    except AcpError as exc:
        from acp.export.profiles import cube_profile

        profile = cube_profile()
        warnings.append(WarningInfo(code="WARN_MODEL_FALLBACK", message=f"外部轮廓不可用，回退 cube：{exc}"))

    out_dir = str(getattr(ns, "out_dir", "artifacts/exports") or "artifacts/exports")
    extra: dict[str, object] = {}
    errors = []

    if mode == "stl_snapshot":
        frame = _select_frame(seq, str(getattr(ns, "at")))
        mesh = snapshot_mesh(profile, frame)
        data, faces = export_stl(mesh, "binary")
        extra.update({"at_seq": frame.seq, "at_ts_ms": frame.ts_ms, "faces": faces})
    elif mode == "stl_trajectory":
        mesh, skipped = trajectory_mesh(seq, profile, tube)
        data, faces = export_stl(mesh, "binary")
        extra.update({"tube_mm": tube, "faces": faces, "skipped_segments": skipped, "trajectory_step_mm": max(0.2, tube * 0.25)})
    else:
        result = build_glb(seq, profile)
        data = result.data
        warnings.extend(result.warnings)
        if result.overflow:
            errors.append(error("ERR_EXP_DECIMATED_OVERFLOW", "抽稀后仍超体积上限", f"bytes={len(data)}"))
        extra.update(
            {
                "keyframes": result.keyframes,
                "duration_s": result.duration_s,
                "frames_original": result.frames_original,
                "frames_exported": result.frames_exported,
                "axis_convention": "+X forward / +Y left / +Z up; glTF root Rx(-90)",
            }
        )

    ensure_space(out_dir, len(data))
    name = name_artifact(
        seq.device_id,
        spec.kind,
        datetime.now(timezone.utc),
        mode,  # type: ignore[arg-type]
        out_dir,
        ext="glb" if mode == "gltf_animation" else "stl",
    )
    sidecar = build_sidecar(
        name,
        seq,
        profile,
        mode,  # type: ignore[arg-type]
        data,
        spec.kind,
        extra,
    )
    sidecar["warnings"] = [w.code for w in warnings]
    atomic_write_pair(name.path, data, name.sidecar, sidecar_bytes(sidecar))

    metrics = Metrics(
        elapsed_ms=int((time.perf_counter() - started) * 1000),
        frame_count=seq.frame_count,
        source_count=1,
        details=(
            ("mode", mode),
            ("size_bytes", str(len(data))),
            ("frames_original", str(seq.frame_count)),
            ("frames_exported", str(extra.get("frames_exported", seq.frame_count))),
            ("segments", str(len(seq.segments))),
        ),
    )
    artifacts = (
        ArtifactRef(path=str(name.path), kind=mode, size_bytes=len(data), checksum=checksum(data)),
        ArtifactRef(path=str(name.sidecar), kind="sidecar", size_bytes=len(sidecar_bytes(sidecar)), checksum=checksum(sidecar_bytes(sidecar))),
    )
    return TaskResult.build(
        task_id=_task_id("export"),
        capability="attitude_3d",
        artifacts=artifacts,
        warnings=tuple(warnings),
        errors=tuple(errors),
        metrics=metrics,
    )


def _select_frame(seq: AttitudeSequence, at: str):
    raw = at.strip()
    try:
        value = int(raw)
    except ValueError as exc:
        raise InvalidParamError("--at 需为 seq 或 ts_ms 整数", "at") from exc
    for frame in seq.frames:
        if frame.seq == value:
            return frame
    for frame in seq.frames:
        if frame.ts_ms == value:
            return frame
    raise InvalidParamError(
        "指定时刻不存在于序列中",
        f"可用 seq {seq.frames[0].seq}~{seq.frames[-1].seq}",
    )


def _task_id(prefix: str) -> str:
    return datetime.now(timezone.utc).strftime(f"{prefix}-%Y%m%d%H%M%S")