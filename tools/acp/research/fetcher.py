"""节流抓取：超时、重试、体积上限与域级限速。"""

from __future__ import annotations

import time
import urllib.error
import urllib.request
from dataclasses import dataclass, field
from typing import Callable
from urllib.parse import urlsplit

from acp.core.config import DEFAULTS
from acp.core.errors import NetHttpError, NetTimeoutError
from acp.core.types import WarningInfo

USER_AGENT = "esp32-imu-acp/1.0 (+offline capability pack)"
RETRYABLE_STATUS = {429, 500, 502, 503, 504}
NO_RETRY_STATUS = {404, 410}


@dataclass(frozen=True, slots=True)
class FetchOutcome:
    url: str
    status: int
    body: bytes
    ctype: str
    attempts: int
    elapsed_ms: int
    restricted_reason: str | None = None
    error_code: str | None = None
    warnings: tuple[WarningInfo, ...] = field(default=())


class RateLimiter:
    """每域令牌桶（间隔 1/rate 秒），记录实际间隔。"""

    def __init__(
        self,
        rate: float = 1.0,
        clock: Callable[[], float] = time.monotonic,
        sleep: Callable[[float], None] = time.sleep,
    ) -> None:
        self.rate = max(0.2, min(2.0, rate))
        self._clock = clock
        self._sleep = sleep
        self._last: dict[str, float] = {}
        self.intervals_ms: list[int] = []

    def wait(self, url: str) -> int:
        domain = urlsplit(url).netloc
        interval = 1.0 / self.rate
        now = self._clock()
        last = self._last.get(domain)
        waited_ms = 0
        if last is not None:
            delta = now - last
            if delta < interval:
                wait_s = interval - delta
                self._sleep(wait_s)
                waited_ms = int(wait_s * 1000)
                now = self._clock()
        self._last[domain] = now
        if last is not None:
            self.intervals_ms.append(int((now - last) * 1000))
        return waited_ms


def fetch(
    url: str,
    *,
    timeout_s: float | None = None,
    max_bytes: int | None = None,
    retry_delays: tuple[float, float] = (1.0, 2.0),
    sleep: Callable[[float], None] = time.sleep,
) -> FetchOutcome:
    timeout_s = timeout_s or float(DEFAULTS["fetch_timeout_s"])  # type: ignore[arg-type]
    max_bytes = max_bytes or int(DEFAULTS["fetch_max_bytes"])  # type: ignore[arg-type]
    warnings: list[WarningInfo] = []
    start = time.perf_counter()
    attempts = 0
    last_error: Exception | None = None

    for attempt in range(3):
        attempts += 1
        try:
            status, body, ctype = _get(url, timeout_s, max_bytes)
        except urllib.error.HTTPError as exc:
            status = exc.code
            if status in NO_RETRY_STATUS:
                return FetchOutcome(
                    url=url,
                    status=status,
                    body=b"",
                    ctype="",
                    attempts=attempts,
                    elapsed_ms=_ms(start),
                    restricted_reason="error",
                    error_code="ERR_NET_HTTP",
                    warnings=(WarningInfo(code="ERR_NET_HTTP", message=f"HTTP {status}，不重试"),),
                )
            if status in (401, 403):
                return FetchOutcome(
                    url=url,
                    status=status,
                    body=b"",
                    ctype="",
                    attempts=attempts,
                    elapsed_ms=_ms(start),
                    restricted_reason="auth",
                    error_code="ERR_NET_HTTP",
                    warnings=(WarningInfo(code="ERR_NET_HTTP", message=f"HTTP {status}，鉴权受限"),),
                )
            last_error = exc
            if status in RETRYABLE_STATUS and attempt < 2:
                retry_after = exc.headers.get("Retry-After") if exc.headers else None
                delay = retry_delays[attempt]
                if retry_after:
                    try:
                        delay = min(float(retry_after), 5.0)
                    except ValueError:
                        pass
                sleep(delay)
                continue
            return FetchOutcome(
                url=url,
                status=status,
                body=b"",
                ctype="",
                attempts=attempts,
                elapsed_ms=_ms(start),
                restricted_reason="error",
                error_code="ERR_NET_HTTP",
                warnings=(WarningInfo(code="ERR_NET_HTTP", message=f"HTTP {status}，重试耗尽"),),
            )
        except TimeoutError as exc:
            last_error = exc
            if attempt < 2:
                sleep(retry_delays[attempt])
                continue
            return FetchOutcome(
                url=url,
                status=0,
                body=b"",
                ctype="",
                attempts=attempts,
                elapsed_ms=_ms(start),
                restricted_reason="error",
                error_code="ERR_NET_TIMEOUT",
                warnings=(WarningInfo(code="ERR_NET_TIMEOUT", message=f"抓取超时：{url}"),),
            )
        except Exception as exc:  # noqa: BLE001 - 网络异常统一归类
            last_error = exc
            if attempt < 2:
                sleep(retry_delays[attempt])
                continue
            return FetchOutcome(
                url=url,
                status=0,
                body=b"",
                ctype="",
                attempts=attempts,
                elapsed_ms=_ms(start),
                restricted_reason="error",
                error_code="ERR_NET_HTTP",
                warnings=(WarningInfo(code="ERR_NET_HTTP", message=f"抓取失败：{exc}"),),
            )

        if len(body) > max_bytes:
            warnings.append(WarningInfo(code="ERR_NET_HTTP", message="响应体超过 10MB，已中止读取"))
            return FetchOutcome(
                url=url,
                status=status,
                body=b"",
                ctype=ctype,
                attempts=attempts,
                elapsed_ms=_ms(start),
                restricted_reason="error",
                error_code="ERR_NET_HTTP",
                warnings=tuple(warnings),
            )
        return FetchOutcome(
            url=url,
            status=status,
            body=body,
            ctype=ctype,
            attempts=attempts,
            elapsed_ms=_ms(start),
            warnings=tuple(warnings),
        )

    raise NetTimeoutError("抓取重试耗尽", str(last_error))


def _get(url: str, timeout_s: float, max_bytes: int) -> tuple[int, bytes, str]:
    request = urllib.request.Request(url, headers={"User-Agent": USER_AGENT, "Accept": "text/html,*/*"})
    try:
        with urllib.request.urlopen(request, timeout=timeout_s) as resp:
            ctype = resp.headers.get("Content-Type", "")
            body = resp.read(max_bytes + 1)
            return resp.status, body, ctype
    except urllib.error.HTTPError:
        raise
    except urllib.error.URLError as exc:
        if isinstance(exc.reason, TimeoutError):
            raise TimeoutError(str(exc.reason)) from exc
        raise NetHttpError(f"URL 不可达：{url}", str(exc)) from exc


def _ms(start: float) -> int:
    return int((time.perf_counter() - start) * 1000)


class Fetcher:
    def __init__(self, rate_limit: float = 1.0, timeout_s: float | None = None) -> None:
        self.limiter = RateLimiter(rate_limit)
        self.timeout_s = timeout_s

    def get(self, url: str) -> FetchOutcome:
        self.limiter.wait(url)
        return fetch(url, timeout_s=self.timeout_s)

    def get_text(self, url: str) -> str:
        outcome = fetch(url, timeout_s=self.timeout_s)
        if outcome.error_code or outcome.status >= 400:
            raise NetHttpError(f"robots 获取失败：HTTP {outcome.status}", outcome.url)
        return outcome.body.decode("utf-8", errors="replace")