"""摘要与引用产物：五段固定结构、引用锚点、可信度与冲突。"""

from __future__ import annotations

import json
import re
from dataclasses import dataclass
from datetime import datetime, timezone

from acp import CAPABILITY_VERSION, SCHEMA_VERSION
from acp.core.errors import CitationError
from acp.core.types import (
    Conflict,
    Confidence,
    ExtractedDoc,
    KeyFinding,
    ResearchTask,
    SourceRef,
    SourceStats,
    Unverified,
    WarningInfo,
)
from acp.research.dedupe import authority

SECTION_TITLES = (
    "结论要点",
    "逐条引用",
    "来源清单",
    "抓取时间与未覆盖问题",
    "技术限制说明",
)
NUMERIC_PATTERN = re.compile(r"([A-Za-z\u4e00-\u9fa5][A-Za-z0-9\u4e00-\u9fa5 _-]{1,14})\s*[:：=]\s*(-?\d+(?:\.\d+)?)\s*([A-Za-z%°]{0,6})")
SENTENCE_SPLIT = re.compile(r"(?<=[。！？.!?])\s+|\n+")


@dataclass(frozen=True, slots=True)
class BriefResult:
    markdown: str
    sources_json: str
    refs: tuple[SourceRef, ...]
    stats: SourceStats
    key_findings: tuple[KeyFinding, ...]
    unverified: tuple[Unverified, ...]
    conflicts: tuple[Conflict, ...]
    warnings: tuple[WarningInfo, ...]
    limitation_lines: tuple[str, ...]


def _confidence(doc: ExtractedDoc, now: datetime) -> Confidence:
    has_time = doc.published_at is not None
    recent = bool(has_time and (now - doc.published_at).days <= 180)
    authoritative = authority(doc.domain) >= 2
    long_text = len(doc.text) >= 800
    score = sum((has_time, recent, authoritative, long_text))
    if has_time and recent and authoritative and long_text:
        return "high"
    if not has_time and (authority(doc.domain) == 1 or doc.published_at is None):
        return "low"
    if len(doc.text) < 200 or score <= 1:
        return "low"
    if score >= 2:
        return "medium"
    return "low"


def build_brief(
    task: ResearchTask,
    docs: list[ExtractedDoc],
    merged: dict[str, tuple[str, ...]] | None = None,
    restricted: list[tuple[str, str]] | None = None,
    extra_warnings: list[WarningInfo] | None = None,
    now: datetime | None = None,
) -> BriefResult:
    now = now or datetime.now(timezone.utc).replace(tzinfo=None)
    merged = merged or {}
    restricted = restricted or []
    warnings: list[WarningInfo] = list(extra_warnings or [])

    refs: list[SourceRef] = []
    id_by_url: dict[str, str] = {}
    for idx, doc in enumerate(docs, start=1):
        source_id = f"S{idx}"
        id_by_url[doc.url] = source_id
        refs.append(
            SourceRef(
                source_id=source_id,
                url=doc.url,
                title=doc.title,
                fetched_at=now,
                published_at=doc.published_at,
                confidence=_confidence(doc, now),
                restricted_reason=doc.restricted_reason,
                domain=doc.domain,
                excerpt_count=len(doc.paragraphs),
                merged_from=merged.get(doc.url, ()),
            )
        )

    findings: list[KeyFinding] = []
    unverified: list[Unverified] = []
    for doc in docs:
        source_id = id_by_url[doc.url]
        for paragraph in doc.paragraphs:
            for sentence in SENTENCE_SPLIT.split(paragraph):
                sentence = sentence.strip()
                if len(sentence) < 12:
                    continue
                if not any(ch.isdigit() for ch in sentence):
                    continue
                findings.append(KeyFinding(text=sentence[:300], citations=(source_id,)))
                break
            if len(findings) >= 5:
                break
        if len(findings) >= 5:
            break

    if not findings and docs:
        unverified.append(Unverified(text="现有来源未覆盖可引用的结论要点", reason="无可绑定段落的结论句"))

    conflicts = _conflicts(docs, id_by_url)
    valid = len(docs)
    below_minimum = valid < task.min_sources
    stats = SourceStats(
        valid=valid,
        restricted=len(restricted),
        merged=sum(len(v) for v in merged.values()),
        below_minimum=below_minimum,
    )

    confidences = {ref.confidence for ref in refs}
    if refs and confidences == {"low"}:
        warnings.append(WarningInfo(code="WARN_SRC_LOW_CONFIDENCE", message="全部来源可信度为低"))

    markdown = _render_markdown(task, refs, findings, unverified, conflicts, stats, restricted, now)
    sources_payload = {
        "schema_version": SCHEMA_VERSION,
        "capability_version": CAPABILITY_VERSION,
        "task_id": task.task_id,
        "generated_at": now.isoformat(timespec="seconds") + "Z",
        "sources": [
            {
                "source_id": ref.source_id,
                "url": ref.url,
                "title": ref.title,
                "domain": ref.domain,
                "fetched_at": ref.fetched_at.isoformat(timespec="seconds") + "Z",
                "published_at": ref.published_at.isoformat(timespec="seconds") + "Z" if ref.published_at else None,
                "confidence": ref.confidence,
                "restricted_reason": ref.restricted_reason,
                "excerpt_count": ref.excerpt_count,
                "merged_from": list(ref.merged_from),
            }
            for ref in refs
        ],
        "restricted": [{"url": url, "reason": reason} for url, reason in restricted],
        "stats": {
            "valid": stats.valid,
            "restricted": stats.restricted,
            "merged": stats.merged,
            "below_minimum": stats.below_minimum,
        },
    }
    return BriefResult(
        markdown=markdown,
        sources_json=json.dumps(sources_payload, ensure_ascii=False, indent=2),
        refs=tuple(refs),
        stats=stats,
        key_findings=tuple(findings),
        unverified=tuple(unverified),
        conflicts=conflicts,
        warnings=tuple(warnings),
        limitation_lines=_limitations(),
    )


def _conflicts(docs: list[ExtractedDoc], id_by_url: dict[str, str]) -> tuple[Conflict, ...]:
    values: dict[str, dict[str, set[str]]] = {}
    for doc in docs:
        for match in NUMERIC_PATTERN.finditer(doc.text):
            parameter = match.group(1).strip().lower()
            value = f"{match.group(2)}{match.group(3)}"
            values.setdefault(parameter, {}).setdefault(value, set()).add(id_by_url[doc.url])
    conflicts = []
    for parameter, mapping in values.items():
        if len(mapping) >= 2:
            citations = tuple(sorted({c for ids in mapping.values() for c in ids}))
            conflicts.append(
                Conflict(
                    parameter=parameter,
                    values=tuple(f"{v}（{'/'.join(sorted(mapping[v]))}）" for v in sorted(mapping)),
                    citations=citations,
                )
            )
    return tuple(conflicts[:10])


def _render_markdown(
    task: ResearchTask,
    refs: list[SourceRef],
    findings: list[KeyFinding],
    unverified: list[Unverified],
    conflicts: tuple[Conflict, ...],
    stats: SourceStats,
    restricted: list[tuple[str, str]],
    now: datetime,
) -> str:
    lines: list[str] = [
        f"# 检索摘要：{task.intent}",
        "",
        f"schema_version: {SCHEMA_VERSION}",
        f"capability_version: {CAPABILITY_VERSION}",
        f"task_id: {task.task_id}",
        "",
    ]
    if stats.below_minimum:
        lines.append(f"> 来源不足（有效 {stats.valid} 条）")
        lines.append("")
    if refs and all(ref.confidence == "low" for ref in refs):
        lines.append("> 注意：全部来源可信度为低，结论仅供初步参考。")
        lines.append("")

    lines.append(f"## 1. {SECTION_TITLES[0]}")
    for finding in findings:
        cites = " ".join(f"[{c}]" for c in finding.citations)
        lines.append(f"- {finding.text} {cites}")
    if not findings:
        lines.append("- 现有来源未覆盖可引用的结论要点")
    lines.append("")

    lines.append(f"## 2. {SECTION_TITLES[1]}")
    if not refs:
        lines.append("- 无有效来源")
    for ref in refs:
        lines.append(f"### [{ref.source_id}] {ref.title}")
        lines.append(f"- URL: {ref.url}")
        lines.append(f"- 发布时间: {_fmt(ref.published_at)}")
        lines.append("")
    lines.append("")

    lines.append(f"## 3. {SECTION_TITLES[2]}")
    lines.append("| 编号 | 标题 | 域名 | 发布时间 | 可信度 | 合并来源 |")
    lines.append("|------|------|------|---------|--------|---------|")
    for ref in refs:
        merged = ", ".join(ref.merged_from) or "-"
        lines.append(
            f"| {ref.source_id} | {ref.title[:40]} | {ref.domain} | {_fmt(ref.published_at)} | {ref.confidence} | {merged} |"
        )
    if not refs:
        lines.append("| - | 无 | - | - | - | - |")
    lines.append("")

    lines.append(f"## 4. {SECTION_TITLES[3]}")
    lines.append(f"- 抓取时间: {now.isoformat(timespec='seconds')}Z")
    if restricted:
        for url, reason in restricted:
            lines.append(f"- 受限来源: {url}（{reason}）")
    for item in conflicts:
        joined = "；".join(item.values)
        lines.append(f"- 冲突: {item.parameter} 存在多个取值 {joined}")
    for item in unverified:
        lines.append(f"- 待核实: {item.text}（{item.reason}）")
    lines.append("")

    lines.append(f"## 5. {SECTION_TITLES[4]}")
    for line in _limitations():
        lines.append(f"- {line}")
    return "\n".join(lines).rstrip() + "\n"


def _limitations() -> tuple[str, ...]:
    return (
        "仅抓取任务显式给出的 URL 与公开页面，不做站内遍历。",
        "同域请求默认 ≤1 次/秒且并发 ≤2；遇到 robots 禁止、鉴权或验证码即停止该来源。",
        "结论均绑定来源编号，未绑定的内容不进入结论要点。",
        "动态渲染站点在未安装 Playwright 时标记为 render_needed，不产出空摘要。",
    )


def _fmt(value: datetime | None) -> str:
    return value.isoformat(timespec="seconds") + "Z" if value else "发布时间未知"


def validate_citations(findings: tuple[KeyFinding, ...], refs: tuple[SourceRef, ...]) -> None:
    valid = {ref.source_id for ref in refs}
    for finding in findings:
        if not finding.citations:
            raise CitationError("结论缺少引用", finding.text[:40])
        for cite in finding.citations:
            if cite not in valid:
                raise CitationError("引用编号断裂", cite)