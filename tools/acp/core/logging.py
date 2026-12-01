"""双路日志：JSONL 事件 + stderr 人读；URL 查询串脱敏。"""

from __future__ import annotations

import json
import re
import sys
import time
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, TextIO
from urllib.parse import parse_qsl, urlencode, urlsplit, urlunsplit

from acp import SCHEMA_VERSION
from acp.core.fs_atomic import write_atomic

SENSITIVE_KEYS = ("token", "key", "sign", "auth", "password", "session")
_SENSITIVE_RE = re.compile(r"(?i)(token|key|sign|auth|password|session)")


def redact_url(url: str) -> str:
    """查询串中敏感键的值替换为 <redacted>，其余参数原样保留。"""
    try:
        parts = urlsplit(url)
    except ValueError:
        return url
    if not parts.query:
        return url
    pairs = parse_qsl(parts.query, keep_blank_values=True)
    redacted = []
    for k, v in pairs:
        if _SENSITIVE_RE.fullmatch(k) or any(s == k.lower() for s in SENSITIVE_KEYS):
            redacted.append((k, "<redacted>"))
        else:
            redacted.append((k, v))
    return urlunsplit((parts.scheme, parts.netloc, parts.path, urlencode(redacted, safe="<>"), parts.fragment))


def redact_text(text: str) -> str:
    def _sub(m: re.Match[str]) -> str:
        return f"{m.group(1)}=<redacted>"

    return re.sub(r"(?i)(token|password|secret|key|sign|auth|session)=([^\s&,;]+)", _sub, text)


class EventLogger:
    """任务级 JSONL 日志；同时向 stderr 输出人读行。"""

    def __init__(self, task_id: str, path: str | Path | None = None, echo: bool = True) -> None:
        self.task_id = task_id
        self.path = Path(path) if path else None
        self.echo = echo
        self._stderr: TextIO = sys.stderr
        self._start = time.perf_counter()
        if self.path is not None:
            self.path.parent.mkdir(parents=True, exist_ok=True)

    def event(self, stage: str, result: str = "ok", **fields: Any) -> None:
        record = {
            "ts": datetime.now(timezone.utc).isoformat(timespec="milliseconds"),
            "task_id": self.task_id,
            "stage": stage,
            "elapsed_ms": int((time.perf_counter() - self._start) * 1000),
            "result": result,
            "schema_version": SCHEMA_VERSION,
        }
        for key, value in fields.items():
            record[key] = redact_text(str(value)) if isinstance(value, str) else value
        line = json.dumps(record, ensure_ascii=False, separators=(",", ":"))
        if self.path is not None:
            with self.path.open("a", encoding="utf-8") as fh:
                fh.write(line + "\n")
        if self.echo:
            self._stderr.write(f"[{stage}] {result} {fields.get('message', '')}\n".rstrip() + "\n")

    def write_raw(self, text: str) -> None:
        if self.path is None:
            return
        write_atomic(self.path, (text.rstrip("\n") + "\n").encode("utf-8"))


def read_events(path: str | Path) -> list[dict[str, Any]]:
    p = Path(path)
    if not p.exists():
        return []
    records = []
    for line in p.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line:
            continue
        records.append(json.loads(line))
    return records