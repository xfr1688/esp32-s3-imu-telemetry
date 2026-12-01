"""AGENTS.md 自检：存在性、版本一致性、敏感串、六章结构与示例参数。"""

from __future__ import annotations

import re
from dataclasses import dataclass
from pathlib import Path

from acp import CAPABILITY_VERSION
from acp.core.errors import (
    ERR_AGT_EXAMPLE_STALE,
    ERR_AGT_MISSING,
    ERR_AGT_SECRET,
    ERR_AGT_VERSION_MISMATCH,
)

REQUIRED_SECTIONS = (
    "能力清单",
    "何时启用",
    "命令示例",
    "输入输出",
    "限制与禁止",
    "失败处理",
)
SECRET_PATTERNS = (
    ("password", re.compile(r"(?i)^\s*password\s*[:=]\s*\S+", re.M)),
    ("token", re.compile(r"(?i)^\s*token\s*[:=]\s*\S+", re.M)),
    ("secret", re.compile(r"(?i)^\s*secret\s*[:=]\s*\S+", re.M)),
    ("private_key", re.compile(r"-----BEGIN [A-Z ]*PRIVATE KEY-----")),
    ("abs_path", re.compile(r"[A-Za-z]:\\\\Users\\\\|/home/[A-Za-z0-9_-]+/")),
    ("private_ip", re.compile(r"\b(?:192\.168\.|10\.\d{1,3}\.|172\.(?:1[6-9]|2\d|3[01])\.)")),
)
MAX_LINES = 200
EXAMPLE_RE = re.compile(r"python tools/acp\.py ([a-z]+)([^\n`]*)")
OPTION_RE = re.compile(r"--[a-z0-9-]+")


@dataclass(frozen=True, slots=True)
class CheckItem:
    name: str
    ok: bool
    code: str = ""
    detail: str = ""


def run_selfcheck(path: str | Path = "AGENTS.md", known_options: dict[str, set[str]] | None = None) -> tuple[tuple[CheckItem, ...], tuple[CheckItem, ...]]:
    checks: list[CheckItem] = []
    doc = Path(path)
    if not doc.exists():
        return (CheckItem("exists", False, ERR_AGT_MISSING, str(doc)),), ()
    text = doc.read_text(encoding="utf-8", errors="replace")
    lines = text.splitlines()

    checks.append(CheckItem("exists", True, detail=str(doc)))
    checks.append(CheckItem("line_count", len(lines) <= MAX_LINES, detail=f"lines={len(lines)}"))

    version_ok = _version_ok(text)
    checks.append(CheckItem("version", version_ok[0], ERR_AGT_VERSION_MISMATCH if not version_ok[0] else "", version_ok[1]))

    for name in REQUIRED_SECTIONS:
        checks.append(CheckItem(f"section:{name}", name in text, detail=""))

    for label, pattern in SECRET_PATTERNS:
        for match in pattern.finditer(text):
            line_no = text[: match.start()].count("\n") + 1
            checks.append(CheckItem(f"secret:{label}", False, ERR_AGT_SECRET, f"line={line_no}"))
            break

    known_options = known_options or {}
    for match in EXAMPLE_RE.finditer(text):
        sub = match.group(1)
        args = match.group(2)
        if sub not in known_options:
            checks.append(CheckItem("example:subcommand", False, ERR_AGT_EXAMPLE_STALE, sub))
            continue
        for option in OPTION_RE.findall(args):
            if option not in known_options[sub]:
                checks.append(CheckItem("example:option", False, ERR_AGT_EXAMPLE_STALE, option))

    errors = tuple(c for c in checks if not c.ok)
    return errors, ()


def _version_ok(text: str) -> tuple[bool, str]:
    match = re.search(r"能力包版本\s*[:：]\s*v?([0-9]+\.[0-9]+\.[0-9]+)", text)
    if not match:
        return False, "未找到 能力包版本 字段"
    found = match.group(1)
    return found == CAPABILITY_VERSION, f"doc={found} code={CAPABILITY_VERSION}"