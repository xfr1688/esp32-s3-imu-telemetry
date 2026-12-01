"""单文件 3D 页面生成：内联资产、无外链、缺失时降级到 Canvas2D。"""

from __future__ import annotations

import json
from dataclasses import dataclass
from pathlib import Path

from acp.core.errors import VizBuildError
from acp.core.types import AttitudeSequence, WarningInfo

TEMPLATE = Path(__file__).with_name("templates") / "attitude.html"
ASSETS = Path(__file__).with_name("assets")


@dataclass(frozen=True, slots=True)
class PageResult:
    html: str
    degraded_mode: bool
    warnings: tuple[WarningInfo, ...] = ()


def frames_payload(seq: AttitudeSequence) -> list[dict[str, object]]:
    payload = []
    for frame in seq.frames:
        payload.append(
            {
                "seq": frame.seq,
                "ts": frame.ts_ms,
                "h": round(frame.euler.h, 3),
                "r": round(frame.euler.r, 3),
                "p": round(frame.euler.p, 3),
                "qw": round(frame.quat.w, 6),
                "qx": round(frame.quat.x, 6),
                "qy": round(frame.quat.y, 6),
                "qz": round(frame.quat.z, 6),
                "bat": round(frame.battery.volts, 2) if frame.battery else None,
                "pct": frame.battery.percent if frame.battery else None,
                "cal": list(frame.cal.as_tuple()),
                "imu": frame.imu_state,
                "quat_source": frame.quat_source,
            }
        )
    return payload


def build_page(
    seq: AttitudeSequence | None,
    config: dict[str, object],
    source_kind: str,
    *,
    out: str | Path,
) -> PageResult:
    template = TEMPLATE.read_text(encoding="utf-8")
    three_path = ASSETS / "three.min.js"
    warnings: list[WarningInfo] = []
    three_js = ""
    if three_path.exists():
        three_js = three_path.read_text(encoding="utf-8", errors="replace")
    else:
        warnings.append(WarningInfo(code="WARN_RENDER_UNAVAILABLE", message="缺少 three.min.js，页面进入 Canvas2D 降级模式"))
    degraded = not bool(three_js)

    payload = {
        "config": config,
        "source": source_kind,
        "frames": frames_payload(seq) if seq else [],
        "degraded": degraded,
        "three": bool(three_js),
        "limits": {"stale_ms": 1000, "backoff_s": [1, 2, 4, 8, 16, 30], "perf_fps": 20},
    }
    html = (
        template.replace("__ACP_PAYLOAD__", json.dumps(payload, ensure_ascii=False))
        .replace("__ACP_THREE_JS__", three_js)
        .replace("__ACP_VERSION__", "1.0.0")
    )
    target = Path(out)
    try:
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(html, encoding="utf-8")
    except OSError as exc:
        raise VizBuildError(f"页面写入失败：{target}", str(exc)) from exc
    return PageResult(html=html, degraded_mode=degraded, warnings=tuple(warnings))


def scan_external_refs(html: str) -> list[str]:
    import re

    found = re.findall(r'(?:src|href)\s*=\s*["\'](https?://[^"\']+)', html, re.I)
    return found