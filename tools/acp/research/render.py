"""可选无头渲染：Playwright 存在时启用，否则 NullRenderer 明确标记不可用。"""

from __future__ import annotations

from acp.core.config import has_module
from acp.core.errors import NetParseError


class RenderUnavailable(Exception):
    pass


class NullRenderer:
    available = False

    def render(self, url: str, timeout_s: float) -> bytes:
        raise RenderUnavailable("未安装 playwright，无法渲染动态页面")


class PlaywrightRenderer:
    def __init__(self) -> None:
        self.available = has_module("playwright")

    def render(self, url: str, timeout_s: float) -> bytes:
        if not self.available:
            raise RenderUnavailable("未安装 playwright")
        try:
            from playwright.sync_api import sync_playwright
        except ImportError as exc:
            raise RenderUnavailable(str(exc)) from exc
        try:
            with sync_playwright() as pw:
                browser = pw.chromium.launch(headless=True)
                page = browser.new_page()
                page.goto(url, timeout=int(timeout_s * 1000), wait_until="domcontentloaded")
                html = page.content()
                browser.close()
                return html.encode("utf-8")
        except RenderUnavailable:
            raise
        except Exception as exc:  # noqa: BLE001 - 渲染失败按不可用处理
            raise NetParseError(f"渲染失败：{exc}", url) from exc


def default_renderer() -> NullRenderer | PlaywrightRenderer:
    return PlaywrightRenderer() if has_module("playwright") else NullRenderer()