"""检索任务编排：守卫 → robots → 抓取 → 抽取 → 去重 → 摘要 → 原子落盘。"""

from __future__ import annotations

from datetime import datetime, timezone
from pathlib import Path

from acp import CAPABILITY_VERSION
from acp.core.errors import AcpError, SourceUnavailableError, UrlRejectedError
from acp.core.fs_atomic import write_atomic
from acp.core.logging import EventLogger
from acp.core.result import TaskResult, error, warning
from acp.core.types import ArtifactRef, ErrorInfo, Metrics, ResearchTask, WarningInfo
from acp.research import brief as brief_mod
from acp.research import dedupe as dedupe_mod
from acp.research import extract as extract_mod
from acp.research import guard, render
from acp.research.fetcher import Fetcher
from acp.research.task import validate_task


def run_research(raw_task: dict, out_dir: str = "artifacts/research") -> TaskResult:
    started = datetime.now(timezone.utc)
    task, task_warnings = validate_task(raw_task, out_dir=out_dir)
    task_dir = Path(out_dir) / task.task_id
    task_dir.mkdir(parents=True, exist_ok=True)
    logger = EventLogger(task.task_id, task_dir / "run.jsonl", echo=False)
    logger.event("validate", message=f"targets={len(task.targets)}")

    fetcher = Fetcher(rate_limit=task.rate_limit)
    renderer = render.default_renderer()
    warnings: list[WarningInfo] = list(task_warnings)
    errors: list[ErrorInfo] = []
    docs: list[extract_mod.ExtractedDoc] = []
    restricted: list[tuple[str, str]] = []
    seen: set[str] = set()
    urls = _target_urls(task)

    for url in urls[: task.max_sources]:
        if url in seen:
            continue
        seen.add(url)
        try:
            normalized = guard.check_url(url)
        except UrlRejectedError as exc:
            warnings.append(WarningInfo(code=exc.code, message=str(exc), location=url))
            restricted.append((url, "url_rejected"))
            continue
        origin = guard.same_origin(normalized)
        robots = guard.load_robots(origin, fetcher_ua(), fetcher.get_text)
        warnings.extend(robots.warnings)
        if not guard.robots_check(robots.policy, normalized):
            warnings.append(WarningInfo(code="WARN_ROBOTS_UNKNOWN", message="robots 禁止该路径", location=normalized))
            restricted.append((normalized, "robots"))
            logger.event("fetch", "skipped", message="robots", url=normalized)
            continue

        outcome = fetcher.get(normalized)
        logger.event("fetch", "ok" if not outcome.error_code else "error", message=f"HTTP {outcome.status}", interval_ms=_last_interval(fetcher))
        warnings.extend(outcome.warnings)
        if outcome.error_code or not outcome.body:
            restricted.append((normalized, outcome.restricted_reason or "error"))
            continue

        try:
            doc = extract_mod.extract(outcome.body, normalized, outcome.ctype)
        except AcpError as exc:
            warnings.append(WarningInfo(code=exc.code, message=str(exc), location=normalized))
            restricted.append((normalized, "parse"))
            continue

        if doc.restricted_reason == "captcha":
            warnings.append(WarningInfo(code="WARN_RENDER_UNAVAILABLE", message="检测到验证码，停止该来源", location=normalized))
            restricted.append((normalized, "captcha"))
            logger.event("extract", "restricted", message="captcha", url=normalized)
            continue

        if len(doc.text) < 200 and task.render_mode in ("auto", "browser") and renderer.available:
            try:
                rendered = renderer.render(normalized, 15.0)
                doc = extract_mod.extract(rendered, normalized, "text/html; charset=utf-8")
            except (render.RenderUnavailable, AcpError) as exc:
                warnings.append(
                    WarningInfo(code="WARN_RENDER_UNAVAILABLE", message=f"渲染失败：{exc}", location=normalized)
                )
        if len(doc.text) < 200 and task.render_mode != "static" and not renderer.available:
            warnings.append(
                WarningInfo(code="WARN_RENDER_UNAVAILABLE", message="正文过短且渲染不可用", location=normalized)
            )
            restricted.append((normalized, "render_needed"))
            continue

        docs.append(doc)
        logger.event("extract", "ok", message=f"chars={len(doc.text)}", url=normalized)

    outcome = dedupe_mod.dedupe(docs)
    merged = dedupe_mod.merged_sources(outcome)
    brief = brief_mod.build_brief(
        task,
        list(outcome.kept),
        merged=merged,
        restricted=restricted,
        extra_warnings=warnings,
        now=started.replace(tzinfo=None),
    )

    brief_path = task_dir / "brief.md"
    sources_path = task_dir / "sources.json"
    overwrote = brief_path.exists()
    write_atomic(brief_path, brief.markdown.encode("utf-8"))
    write_atomic(sources_path, brief.sources_json.encode("utf-8"))

    if not outcome.kept:
        errors.append(error("ERR_SRC_ALL_FAILED", "全部来源受限或失败", f"restricted={len(restricted)}"))

    warnings.extend(brief.warnings)
    degraded = ("browser_render",) if not renderer.available else ()
    run_log = task_dir / "run.jsonl"
    artifacts = (
        _artifact(brief_path, "brief"),
        _artifact(sources_path, "sources"),
        _artifact(run_log, "log"),
    )
    metrics = Metrics(
        elapsed_ms=int((datetime.now(timezone.utc) - started).total_seconds() * 1000),
        source_count=len(outcome.kept),
        steps=(),
        details=(
            ("overwrote_previous", str(overwrote).lower()),
            ("capability_version", CAPABILITY_VERSION),
            ("valid_sources", str(len(outcome.kept))),
            ("restricted_sources", str(len(restricted))),
        ),
    )
    logger.event("write", "ok", message=f"valid={len(outcome.kept)} merged={len(merged)}")
    return TaskResult.build(
        task_id=task.task_id,
        capability="web_research",
        artifacts=artifacts,
        warnings=tuple(warnings),
        errors=tuple(errors),
        metrics=metrics,
        degraded=degraded,
    )


def _target_urls(task: ResearchTask) -> list[str]:
    urls = [t.value for t in task.targets if t.kind == "url"]
    keywords = [t.value for t in task.targets if t.kind == "keyword"]
    for keyword in keywords:
        from urllib.parse import quote_plus

        urls.append(f"https://duckduckgo.com/html/?q={quote_plus(keyword)}")
    return urls


def fetcher_ua() -> str:
    from acp.research.fetcher import USER_AGENT

    return USER_AGENT


def _last_interval(fetcher: Fetcher) -> int:
    intervals = fetcher.limiter.intervals_ms
    return intervals[-1] if intervals else 0


def _artifact(path: Path, kind: str) -> ArtifactRef:
    from acp.export.naming import checksum

    if path.exists():
        data = path.read_bytes()
        return ArtifactRef(path=str(path), kind=kind, size_bytes=len(data), checksum=checksum(data))
    return ArtifactRef(path=str(path), kind=kind, size_bytes=0, checksum="")