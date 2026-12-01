"""检索任务受理与校验。"""

from __future__ import annotations

import re
from datetime import date
from typing import Any, Mapping

from acp.core.config import DEFAULTS
from acp.core.errors import InvalidParamError
from acp.core.types import ResearchTask, Target, WarningInfo

TASK_ID_RE = re.compile(r"^[A-Za-z0-9-]{8,64}$")
RENDER_MODES = {"auto", "static", "browser"}


def validate_task(
    raw: Mapping[str, Any],
    out_dir: str = "artifacts/research",
) -> tuple[ResearchTask, tuple[WarningInfo, ...]]:
    warnings: list[WarningInfo] = []
    task_id = str(raw.get("task_id") or "").strip()
    if not task_id:
        raise InvalidParamError("缺少 task_id", "task_id")
    if not TASK_ID_RE.match(task_id):
        raise InvalidParamError("task_id 需匹配 ^[A-Za-z0-9-]{8,64}$", "task_id")

    intent = str(raw.get("intent") or "").strip()
    if not 3 <= len(intent) <= 500:
        raise InvalidParamError("intent 长度需在 3~500 字符", "intent")

    urls = [str(u).strip() for u in (raw.get("urls") or []) if str(u).strip()]
    keywords = [str(k).strip() for k in (raw.get("keywords") or []) if str(k).strip()]
    targets = tuple([Target("url", u) for u in urls] + [Target("keyword", k) for k in keywords])
    if not targets:
        raise InvalidParamError("至少需要一个 --url 或 --keyword", "targets")

    hard = int(DEFAULTS["max_sources_hard"])  # type: ignore[arg-type]
    if len(targets) > hard:
        targets = targets[:hard]
        warnings.append(WarningInfo(code="WARN_SRC_TRUNCATED", message=f"来源超过 {hard} 个，已截断"))

    max_sources = _int_range(raw.get("max_sources"), DEFAULTS["max_sources"], 1, hard, "max_sources")
    min_sources = _int_range(raw.get("min_sources"), DEFAULTS["min_sources"], 1, hard, "min_sources")
    rate = _float_range(raw.get("rate"), DEFAULTS["per_domain_rate"], 0.2, 2.0, "rate")

    render_mode = str(raw.get("render_mode") or "auto").lower()
    if render_mode not in RENDER_MODES:
        raise InvalidParamError("render_mode 仅支持 auto/static/browser", "render_mode")

    time_range = None
    start, end = raw.get("from"), raw.get("to")
    if start or end:
        if not (start and end):
            raise InvalidParamError("--from 与 --to 必须同时给出", "time_range")
        try:
            d1, d2 = date.fromisoformat(str(start)), date.fromisoformat(str(end))
        except ValueError as exc:
            raise InvalidParamError("日期需为 YYYY-MM-DD", "time_range") from exc
        if d1 > d2:
            raise InvalidParamError("--from 不能晚于 --to", "time_range")
        time_range = (str(start), str(end))

    language = raw.get("language")
    if language is not None and str(language) not in ("zh", "en"):
        raise InvalidParamError("language 仅支持 zh/en", "language")

    task = ResearchTask(
        task_id=task_id,
        intent=intent,
        targets=targets,
        max_sources=max_sources,
        min_sources=min_sources,
        time_range=time_range,
        language=str(language) if language else None,
        render_mode=render_mode,  # type: ignore[arg-type]
        rate_limit=rate,
        out_dir=out_dir,
    )
    return task, tuple(warnings)


def _int_range(value: Any, default: Any, lo: int, hi: int, field: str) -> int:
    if value is None:
        return int(default)
    try:
        parsed = int(value)
    except (TypeError, ValueError) as exc:
        raise InvalidParamError(f"{field} 需为整数", field) from exc
    if not lo <= parsed <= hi:
        raise InvalidParamError(f"{field} 需在 {lo}~{hi}", field)
    return parsed


def _float_range(value: Any, default: Any, lo: float, hi: float, field: str) -> float:
    if value is None:
        return float(default)
    try:
        parsed = float(value)
    except (TypeError, ValueError) as exc:
        raise InvalidParamError(f"{field} 需为数值", field) from exc
    if not lo <= parsed <= hi:
        raise InvalidParamError(f"{field} 需在 {lo}~{hi}", field)
    return parsed