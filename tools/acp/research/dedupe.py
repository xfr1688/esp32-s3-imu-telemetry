"""正文指纹去重：5-gram shingle + Jaccard ≥0.9。"""

from __future__ import annotations

import re
from dataclasses import dataclass, field

from acp.core.types import ExtractedDoc, WarningInfo

SHINGLE = 5
THRESHOLD = 0.9
AUTHORITY_HIGH = ("gov", "edu", "ac.uk", "gov.cn", "edu.cn")
AGGREGATORS = ("zhihu.com", "weibo.com", "csdn.net", "blog.", "forum", "tieba", "medium.com", "reddit.com")


@dataclass(frozen=True, slots=True)
class DedupeOutcome:
    kept: tuple[ExtractedDoc, ...]
    merged: tuple[tuple[str, str], ...] = ()
    warnings: tuple[WarningInfo, ...] = field(default=())


def normalize(text: str) -> str:
    return re.sub(r"[\W_]+", "", text.lower(), flags=re.UNICODE)


def shingles(text: str) -> set[str]:
    clean = normalize(text)
    if len(clean) <= SHINGLE:
        return {clean} if clean else set()
    return {clean[i : i + SHINGLE] for i in range(len(clean) - SHINGLE + 1)}


def jaccard(a: set[str], b: set[str]) -> float:
    if not a or not b:
        return 0.0
    union = len(a | b)
    return len(a & b) / union if union else 0.0


def authority(domain: str) -> int:
    domain = domain.lower()
    if any(domain.endswith(s) or s in domain for s in AUTHORITY_HIGH):
        return 3
    if any(s in domain for s in AGGREGATORS):
        return 1
    return 2


def _rank(doc: ExtractedDoc) -> tuple[float, int, int]:
    published = doc.published_at.timestamp() if doc.published_at else 0.0
    return (published, authority(doc.domain), len(doc.text))


def dedupe(docs: list[ExtractedDoc], threshold: float = THRESHOLD) -> DedupeOutcome:
    ordered = sorted(docs, key=_rank, reverse=True)
    kept: list[ExtractedDoc] = []
    merged: list[tuple[str, str]] = []
    signatures: list[set[str]] = []
    for doc in ordered:
        signature = shingles(doc.text)
        duplicate_of = None
        for idx, existing in enumerate(signatures):
            if jaccard(signature, existing) >= threshold:
                duplicate_of = kept[idx].url
                break
        if duplicate_of:
            merged.append((duplicate_of, doc.url))
            continue
        kept.append(doc)
        signatures.append(signature)
    return DedupeOutcome(kept=tuple(kept), merged=tuple(merged))


def merged_sources(outcome: DedupeOutcome) -> dict[str, tuple[str, ...]]:
    mapping: dict[str, list[str]] = {}
    for kept_url, dropped_url in outcome.merged:
        mapping.setdefault(kept_url, []).append(dropped_url)
    return {k: tuple(v) for k, v in mapping.items()}