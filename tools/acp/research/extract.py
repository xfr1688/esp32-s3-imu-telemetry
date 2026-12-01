"""正文抽取、区块过滤、发布时间归一与编码回退。"""

from __future__ import annotations

import json
import re
from datetime import datetime, timezone
from html.parser import HTMLParser

from acp.core.errors import NetParseError
from acp.core.types import ExtractedDoc

SKIP_TAGS = {"nav", "footer", "aside", "script", "style", "iframe", "noscript", "form", "svg"}
BLOCK_TAGS = {"p", "li", "h1", "h2", "h3", "h4", "div", "section", "article", "main", "td"}
NEGATIVE_PATTERNS = ("ad", "ads", "advert", "comment", "share", "sidebar", "related", "promo", "sponsor")
CAPTCHA_PATTERNS = ("captcha", "verify", "验证码", "人机验证", "robot check")
PUBLISH_PATTERNS = (
    re.compile(r'<meta[^>]+property=["\']article:published_time["\'][^>]+content=["\']([^"\']+)', re.I),
    re.compile(r'<meta[^>]+name=["\'](?:pubdate|publishdate|date)["\'][^>]+content=["\']([^"\']+)', re.I),
    re.compile(r'"datePublished"\s*:\s*"([^"]+)"'),
)
ENCODINGS = ("utf-8", "gb18030", "big5", "latin-1")


class _Block(HTMLParser):
    def __init__(self) -> None:
        super().__init__(convert_charrefs=True)
        self.title = ""
        self.metas: dict[str, str] = {}
        self.time_tags: list[str] = []
        self.blocks: list[tuple[str, str, int]] = []
        self._skip_depth = 0
        self._stack: list[tuple[str, bool, bool]] = []
        self._current: list[str] = []
        self._link_depth = 0
        self._link_chars = 0
        self._total_chars = 0
        self._in_title = False
        self._in_jsonld: str | None = None

    def handle_starttag(self, tag: str, attrs: list[tuple[str, str | None]]) -> None:
        tag = tag.lower()
        attr = {k.lower(): (v or "") for k, v in attrs}
        if tag == "meta":
            key = (attr.get("property") or attr.get("name") or "").lower()
            if key:
                self.metas[key] = attr.get("content", "")
            return
        if tag == "time" and attr.get("datetime"):
            self.time_tags.append(attr["datetime"])
        if tag == "title":
            self._in_title = True
        marker = (attr.get("class", "") + " " + attr.get("id", "")).lower()
        negative = any(p in marker for p in NEGATIVE_PATTERNS)
        if tag in SKIP_TAGS or negative:
            self._skip_depth += 1
            self._stack.append((tag, True, negative))
            return
        self._stack.append((tag, False, negative))
        if tag == "a":
            self._link_depth += 1
        if tag == "script" and "ld+json" in attr.get("type", "").lower():
            self._in_jsonld = ""
            return
        if tag in BLOCK_TAGS and self._current:
            self._flush()
            self._current = []

    def handle_endtag(self, tag: str) -> None:
        tag = tag.lower()
        if tag == "title":
            self._in_title = False
        if tag == "a" and self._link_depth > 0:
            self._link_depth -= 1
        if self._stack:
            open_tag, skipped, negative = self._stack.pop()
            if skipped:
                self._skip_depth = max(0, self._skip_depth - 1)
            if tag == "script" and self._in_jsonld is not None:
                self.metas["jsonld"] = self._in_jsonld
                self._in_jsonld = None
            if tag in BLOCK_TAGS or negative:
                self._flush()
        del open_tag

    def handle_data(self, data: str) -> None:
        if self._in_jsonld is not None:
            self._in_jsonld += data
            return
        if self._in_title:
            self.title += data
            return
        if self._skip_depth:
            return
        text = data.strip()
        if not text:
            if self._current:
                self._current.append(" ")
            return
        self._current.append(text)
        self._total_chars += len(text)
        if self._link_depth:
            self._link_chars += len(text)

    def _flush(self) -> None:
        text = " ".join("".join(self._current).split())
        if text:
            self.blocks.append((text, "", self._link_chars))
        self._current = []
        self._link_chars = 0
        self._total_chars = 0


def decode_body(body: bytes, ctype: str) -> tuple[str, str]:
    charset = ""
    match = re.search(r"charset=([\w-]+)", ctype or "", re.I)
    if match:
        charset = match.group(1)
    else:
        head = body[:2048].decode("latin-1", errors="ignore")
        meta = re.search(r'charset=["\']?([\w-]+)', head, re.I)
        if meta:
            charset = meta.group(1)
    candidates = [charset] if charset else []
    candidates.extend([e for e in ENCODINGS if e.lower() != (charset or "").lower()])
    for encoding in candidates:
        try:
            text = body.decode(encoding)
            if text.strip():
                return text, encoding
        except (UnicodeDecodeError, LookupError):
            continue
    raise NetParseError("正文编码无法解析", f"ctype={ctype}")


def _published(html: str, parser: _Block) -> tuple[datetime | None, str | None]:
    candidates = list(parser.time_tags)
    for key in ("article:published_time", "pubdate", "publishdate", "date"):
        if key in parser.metas and parser.metas[key]:
            candidates.append(parser.metas[key])
    for pattern in PUBLISH_PATTERNS[:1]:
        candidates.extend(m.group(1) for m in pattern.finditer(html))
    if "jsonld" in parser.metas:
        try:
            data = json.loads(parser.metas["jsonld"])
            items = data if isinstance(data, list) else [data]
            for item in items:
                if isinstance(item, dict) and item.get("datePublished"):
                    candidates.append(str(item["datePublished"]))
        except (json.JSONDecodeError, TypeError):
            pass
    for raw in candidates:
        parsed = _parse_datetime(raw)
        if parsed is not None:
            return parsed
    return None, None


def _parse_datetime(raw: str) -> tuple[datetime, str] | None:
    text = raw.strip()
    if not text:
        return None
    text = text.replace("Z", "+00:00")
    try:
        dt = datetime.fromisoformat(text)
    except ValueError:
        for fmt in ("%Y-%m-%d %H:%M:%S", "%Y/%m/%d", "%Y-%m-%d"):
            try:
                dt = datetime.strptime(text, fmt)
                break
            except ValueError:
                continue
        else:
            return None
    tz_label = None
    if dt.tzinfo is not None:
        offset = dt.utcoffset()
        if offset is not None:
            total = int(offset.total_seconds())
            sign = "+" if total >= 0 else "-"
            total = abs(total)
            tz_label = f"{sign}{total // 3600:02d}:{(total % 3600) // 60:02d}"
        dt = dt.astimezone(timezone.utc).replace(tzinfo=None)
    return dt, tz_label or "UTC"


def extract(body: bytes, url: str, ctype: str = "") -> ExtractedDoc:
    text_html, encoding = decode_body(body, ctype)
    parser = _Block()
    try:
        parser.feed(text_html)
    except Exception as exc:  # noqa: BLE001
        raise NetParseError("HTML 解析失败", str(exc)) from exc
    parser.close()

    paragraphs: list[str] = []
    for text, _tag, link_chars in parser.blocks:
        density = link_chars / max(1, len(text))
        if density > 0.5:
            continue
        if len(text) < 2:
            continue
        paragraphs.append(text)

    title = " ".join(parser.title.split()) or (paragraphs[0][:80] if paragraphs else url)
    published, tz = _published(text_html, parser)
    haystack = (url + " " + title + " " + " ".join(paragraphs)).lower()
    restricted = "captcha" if any(p in haystack for p in CAPTCHA_PATTERNS) else None

    from urllib.parse import urlsplit

    return ExtractedDoc(
        url=url,
        title=title,
        text="\n".join(paragraphs),
        paragraphs=tuple(paragraphs),
        published_at=published,
        published_tz=tz,
        domain=urlsplit(url).netloc.lower(),
        encoding=encoding,
        status_code=200,
        restricted_reason=restricted,  # type: ignore[arg-type]
    )


class StdlibExtractor:
    def extract(self, body: bytes, url: str, ctype: str = "") -> ExtractedDoc:
        return extract(body, url, ctype)