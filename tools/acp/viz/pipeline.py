"""viz 子命令编排：读取数据源、装配轮廓、生成单文件页面。"""

from __future__ import annotations

import time
from datetime import datetime, timezone
from pathlib import Path

from acp.attitude.loader import run_source
from acp.core.errors import ERR_VIZ_NO_SOURCE, AcpError, InvalidParamError
from acp.core.result import TaskResult
from acp.core.types import ArtifactRef, Metrics, SourceSpec, WarningInfo
from acp.export.mesh import load_profile
from acp.export.naming import checksum
from acp.viz.page_builder import build_page


def build_spec(ns) -> SourceSpec:
    kind = getattr(ns, "source", None)
    if not kind:
        raise InvalidParamError("未指定数据源", "source", code=ERR_VIZ_NO_SOURCE)
    if kind in ("csv", "jsonl") and not getattr(ns, "file", ""):
        raise InvalidParamError(f"{kind} 必须提供 --file", "file")
    if not 1 <= int(getattr(ns, "udp_port", 4210)) <= 65535:
        raise InvalidParamError("udp_port 需在 1~65535", "udp_port")
    if not 1 <= int(getattr(ns, "tcp_port", 4211)) <= 65535:
        raise InvalidParamError("tcp_port 需在 1~65535", "tcp_port")
    duration = float(getattr(ns, "duration", 3.0) or 3.0)
    limit = int(getattr(ns, "frames", 0) or 0)
    return SourceSpec(
        kind=kind,
        udp_port=int(getattr(ns, "udp_port", 4210)),
        tcp_host=str(getattr(ns, "tcp_host", "127.0.0.1")),
        tcp_port=int(getattr(ns, "tcp_port", 4211)),
        http_url=str(getattr(ns, "http_url", "") or ""),
        file=str(getattr(ns, "file", "") or ""),
        limit_frames=limit,
        duration_s=0.0 if limit else duration,
        from_ts=getattr(ns, "from_ts", None),
        to_ts=getattr(ns, "to_ts", None),
    )


def run_viz(ns) -> TaskResult:
    started = time.perf_counter()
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

    out = str(getattr(ns, "out", "") or "artifacts/viz/attitude.html")
    config = {
        "httpUrl": str(getattr(ns, "http_url", "") or ""),
        "udpPort": int(getattr(ns, "udp_port", 4210)),
        "tcpHost": str(getattr(ns, "tcp_host", "127.0.0.1")),
        "tcpPort": int(getattr(ns, "tcp_port", 4211)),
        "file": str(getattr(ns, "file", "") or ""),
        "model": profile.name,
        "modelScale": float(getattr(ns, "model_scale", 1.0) or 1.0),
        "gapCount": seq.gap_count,
        "invalidSamples": len(seq.invalid_samples),
    }
    page = build_page(seq, config, spec.kind, out=out)
    warnings.extend(page.warnings)

    target = Path(out)
    artifact = ArtifactRef(
        path=str(target),
        kind="html",
        size_bytes=target.stat().st_size,
        checksum=checksum(target.read_bytes()),
    )
    metrics = Metrics(
        elapsed_ms=int((time.perf_counter() - started) * 1000),
        frame_count=seq.frame_count,
        source_count=1,
        details=(
            ("source", spec.kind),
            ("degraded_mode", str(page.degraded_mode).lower()),
            ("gap_count", str(seq.gap_count)),
            ("invalid_samples", str(len(seq.invalid_samples))),
            ("generated_at", datetime.now(timezone.utc).isoformat(timespec="seconds")),
        ),
    )
    return TaskResult.build(
        task_id=_task_id("viz"),
        capability="attitude_3d",
        artifacts=(artifact,),
        warnings=tuple(warnings),
        metrics=metrics,
        degraded=("3d_runtime",) if page.degraded_mode else (),
    )


def _task_id(prefix: str) -> str:
    return datetime.now(timezone.utc).strftime(f"{prefix}-%Y%m%d%H%M%S")