import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tools"))

from acp.core.errors import InvalidParamError, UrlRejectedError
from acp.research import brief as brief_mod
from acp.research.dedupe import dedupe, merged_sources
from acp.research.extract import extract
from acp.research.guard import check_url, parse_robots, robots_check
from acp.research.task import validate_task
from acp.core.types import ExtractedDoc


def html_doc(body: str) -> bytes:
    return body.encode("utf-8")


class GuardTest(unittest.TestCase):
    def test_private_rejected(self):
        for url in (
            "http://127.0.0.1/a",
            "http://10.0.0.1/a",
            "http://192.168.1.2/a",
            "http://172.16.0.1/a",
            "http://169.254.1.1/a",
            "http://[::1]/a",
            "ftp://example.com/a",
            "file:///etc/passwd",
            "http://localhost/a",
        ):
            with self.assertRaises(UrlRejectedError, msg=url):
                check_url(url)

    def test_tracking_removed(self):
        clean = check_url("https://example.com/a?utm_source=x&q=1")
        self.assertNotIn("utm_", clean)
        self.assertIn("q=1", clean)


class RobotsTest(unittest.TestCase):
    def test_longest_prefix(self):
        policy = parse_robots("User-agent: *\nDisallow: /private\nAllow: /private/ok\n", "acp")
        self.assertFalse(robots_check(policy, "https://x/private/a"))
        self.assertTrue(robots_check(policy, "https://x/private/ok/a"))
        self.assertTrue(robots_check(policy, "https://x/public"))


class TaskTest(unittest.TestCase):
    def test_missing_targets(self):
        with self.assertRaises(InvalidParamError) as ctx:
            validate_task({"task_id": "task-00000001", "intent": "abc"})
        self.assertIn("targets", ctx.exception.detail)

    def test_truncate(self):
        raw = {
            "task_id": "task-00000001",
            "intent": "abc",
            "urls": [f"https://e.com/{i}" for i in range(25)],
        }
        task, warnings = validate_task(raw)
        self.assertEqual(len(task.targets), 20)
        self.assertTrue(any(w.code == "WARN_SRC_TRUNCATED" for w in warnings))

    def test_bad_rate(self):
        with self.assertRaises(InvalidParamError):
            validate_task({"task_id": "task-00000001", "intent": "abc", "urls": ["https://e.com"], "rate": 3})


class ExtractTest(unittest.TestCase):
    def test_strip_nav_and_ads(self):
        html = """<html><head><title>标题A</title></head><body>
        <nav>导航 首页 产品</nav>
        <article><p>这是一段足够长的正文内容，包含技术参数 12。它应当被保留下来。</p>
        <p class="comment">评论区广告不要</p></article>
        <footer>版权页脚</footer></body></html>"""
        doc = extract(html_doc(html), "https://example.com/a")
        self.assertIn("技术参数", doc.text)
        self.assertNotIn("导航", doc.text)
        self.assertNotIn("广告", doc.text)
        self.assertNotIn("页脚", doc.text)

    def test_captcha(self):
        html = "<html><title>人机验证</title><body><p>captcha verify 请完成验证码</p></body></html>"
        doc = extract(html_doc(html), "https://example.com/x")
        self.assertEqual(doc.restricted_reason, "captcha")

    def test_gb18030(self):
        body = "<html><title>编码</title><body><p>中文编码测试内容足够长。</p></body></html>".encode("gb18030")
        doc = extract(body, "https://example.com/g", "text/html; charset=gb18030")
        self.assertIn("中文编码", doc.text)

    def test_published_utc(self):
        html = ('<html><head><meta property="article:published_time" content="2026-11-14T10:00:00+08:00">'
                "</head><body><p>正文内容一段。</p></body></html>")
        doc = extract(html_doc(html), "https://example.com/t")
        self.assertIsNotNone(doc.published_at)
        self.assertEqual(doc.published_tz, "+08:00")
        self.assertEqual(doc.published_at.hour, 2)


class DedupeTest(unittest.TestCase):
    def _doc(self, url, text, published=None):
        return ExtractedDoc(
            url=url, title=url, text=text, paragraphs=(text,), published_at=published,
            published_tz=None, domain=url.split("/")[2], encoding="utf-8", status_code=200,
        )

    def test_duplicate(self):
        text = "相同的正文内容" * 40
        docs = [self._doc("https://a.com/1", text), self._doc("https://b.com/2", text)]
        outcome = dedupe(docs)
        self.assertEqual(len(outcome.kept), 1)
        self.assertEqual(len(outcome.merged), 1)
        self.assertEqual(len(merged_sources(outcome)), 1)


class BriefTest(unittest.TestCase):
    def test_sections_and_shortage(self):
        task, _ = validate_task(
            {"task_id": "task-00000001", "intent": "测试意图", "urls": ["https://a.com/1"], "min_sources": 3}
        )
        docs = [
            ExtractedDoc(
                url="https://a.com/1", title="A", text="参数 12 是结论 " * 20,
                paragraphs=("参数 12 是结论，需要引用。",), published_at=None, published_tz=None,
                domain="a.com", encoding="utf-8", status_code=200,
            )
        ]
        result = brief_mod.build_brief(task, docs, restricted=[("https://b.com", "auth")])
        for title in brief_mod.SECTION_TITLES:
            self.assertIn(title, result.markdown)
        self.assertIn("来源不足（有效 1 条）", result.markdown)
        self.assertIn("[S1]", result.markdown)
        self.assertEqual(len(result.refs), 1)

    def test_citation_validation(self):
        from acp.core.types import KeyFinding, SourceRef
        from datetime import datetime

        ref = SourceRef("S1", "u", "t", datetime(2026, 1, 1), None, "low", None, "d", 1)
        with self.assertRaises(Exception):
            brief_mod.validate_citations((KeyFinding("x", ("S9",)),), (ref,))


if __name__ == "__main__":
    unittest.main()