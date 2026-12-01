"""URL 安全守卫与 robots.txt 许可检查。"""

from __future__ import annotations

import ipaddress
from dataclasses import dataclass, field
from typing import Callable
from urllib.parse import parse_qsl, urlencode, urlsplit, urlunsplit

from acp.core.errors import UrlRejectedError
from acp.core.types import WarningInfo

TRACKING_PREFIXES = ("utm_", "gclid", "fbclid", "spm")
ALLOWED_SCHEMES = {"http", "https"}
MAX_REDIRECTS = 3


def check_url(url: str, allow_private: bool = False) -> str:
    """校验协议/主机，去除追踪参数，返回规范化 URL。"""
    if not isinstance(url, str) or not url.strip():
        raise UrlRejectedError("URL 为空", "empty")
    parts = urlsplit(url.strip())
    if parts.scheme.lower() not in ALLOWED_SCHEMES:
        raise UrlRejectedError(f"仅允许 http/https，收到 {parts.scheme}", "scheme")
    host = (parts.hostname or "").strip("[]").lower()
    if not host:
        raise UrlRejectedError("URL 缺少主机名", "host")
    if host == "localhost" or host.endswith(".localhost"):
        raise UrlRejectedError("拒绝访问本机地址", "private")
    try:
        address = ipaddress.ip_address(host)
    except ValueError:
        address = None
    if address is not None and not allow_private:
        if address.is_private or address.is_loopback or address.is_link_local or address.is_reserved:
            raise UrlRejectedError(f"拒绝访问内网/保留地址 {host}", "private")

    pairs = [
        (k, v)
        for k, v in parse_qsl(parts.query, keep_blank_values=True)
        if not any(k.lower().startswith(p) or k.lower() == p for p in TRACKING_PREFIXES)
    ]
    return urlunsplit((parts.scheme.lower(), parts.netloc, parts.path, urlencode(pairs), ""))


def same_origin(url: str) -> str:
    parts = urlsplit(url)
    return f"{parts.scheme}://{parts.netloc}"


@dataclass(frozen=True, slots=True)
class RobotsPolicy:
    rules: tuple[tuple[str, bool], ...] = ()
    crawl_delay: float | None = None
    unknown: bool = False

    def allow(self, path: str) -> bool:
        path = path or "/"
        best_len = -1
        best_allow = True
        for prefix, allowed in self.rules:
            if prefix and path.startswith(prefix):
                if len(prefix) > best_len:
                    best_len = len(prefix)
                    best_allow = allowed
                elif len(prefix) == best_len:
                    best_allow = best_allow or allowed
        return best_allow


@dataclass(frozen=True, slots=True)
class RobotsDecision:
    allowed: bool
    restricted_reason: str | None
    policy: RobotsPolicy
    warnings: tuple[WarningInfo, ...] = field(default=())


def parse_robots(text: str, ua: str) -> RobotsPolicy:
    groups: dict[str, list[tuple[str, bool]]] = {}
    delays: dict[str, float] = {}
    current: list[str] = []
    for raw in text.splitlines():
        line = raw.split("#", 1)[0].strip()
        if not line or ":" not in line:
            continue
        key, _, value = line.partition(":")
        key = key.strip().lower()
        value = value.strip()
        if key == "user-agent":
            current = [value.lower()]
            groups.setdefault(value.lower(), [])
        elif key in ("allow", "disallow") and current:
            for agent in current:
                groups.setdefault(agent, []).append((value, key == "allow"))
        elif key == "crawl-delay" and current:
            try:
                delays[current[0]] = float(value)
            except ValueError:
                pass

    own = ua.lower().split("/")[0]
    rules: list[tuple[str, bool]] = []
    if own in groups:
        rules.extend(groups[own])
    rules.extend(groups.get("*", []))
    delay = min([d for d in (delays.get(own), delays.get("*")) if d is not None], default=None)
    return RobotsPolicy(rules=tuple(rules), crawl_delay=delay)


def load_robots(origin: str, ua: str, fetch_text: Callable[[str], str]) -> RobotsDecision:
    """获取 /robots.txt；5xx/超时 → 仅抓入口页并告警。"""
    url = origin.rstrip("/") + "/robots.txt"
    try:
        text = fetch_text(url)
    except Exception as exc:  # noqa: BLE001 - 网络异常统一降级
        return RobotsDecision(
            allowed=True,
            restricted_reason=None,
            policy=RobotsPolicy(unknown=True),
            warnings=(WarningInfo(code="WARN_ROBOTS_UNKNOWN", message=f"robots.txt 不可获取：{exc}"),),
        )
    return RobotsDecision(allowed=True, restricted_reason=None, policy=parse_robots(text, ua))


def robots_check(policy: RobotsPolicy, url: str) -> bool:
    return policy.allow(urlsplit(url).path or "/")