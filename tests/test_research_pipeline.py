import json
import os
import sys
import tempfile
import threading
import unittest
from http.server import ThreadingHTTPServer
from unittest import mock

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tools"))

from acp.research.pipeline import run_research
from tests.test_fetcher import _Handler, free_port


class ResearchPipelineTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        _Handler.counts = {}
        cls.server = ThreadingHTTPServer(("127.0.0.1", free_port()), _Handler)
        cls.thread = threading.Thread(target=cls.server.serve_forever, daemon=True)
        cls.thread.start()
        cls.base = f"http://127.0.0.1:{cls.server.server_address[1]}"

    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown()
        cls.server.server_close()

    def test_pipeline_writes_brief(self):
        with tempfile.TemporaryDirectory() as tmp, mock.patch(
            "acp.research.pipeline.guard.check_url", side_effect=lambda url, allow_private=False: url
        ):
            result = run_research(
                {
                    "task_id": "task-00000001",
                    "intent": "本地 mock 检索链路验证",
                    "urls": [self.base + "/ok"],
                    "min_sources": 1,
                },
                out_dir=tmp,
            )
            self.assertIn(result.exit_code, (0, 3), result.summary_text())
            task_dir = os.path.join(tmp, "task-00000001")
            brief = os.path.join(task_dir, "brief.md")
            sources = os.path.join(task_dir, "sources.json")
            self.assertTrue(os.path.exists(brief))
            self.assertTrue(os.path.exists(sources))
            text = open(brief, encoding="utf-8").read()
            for title in ("结论要点", "逐条引用", "来源清单", "抓取时间与未覆盖问题", "技术限制说明"):
                self.assertIn(title, text)
            payload = json.loads(open(sources, encoding="utf-8").read())
            self.assertEqual(payload["stats"]["valid"], 1)
            self.assertEqual(payload["sources"][0]["source_id"], "S1")

    def test_all_failed_writes_skeleton(self):
        with tempfile.TemporaryDirectory() as tmp, mock.patch(
            "acp.research.pipeline.guard.check_url", side_effect=lambda url, allow_private=False: url
        ):
            result = run_research(
                {
                    "task_id": "task-00000002",
                    "intent": "全部来源失败",
                    "urls": [self.base + "/404"],
                    "min_sources": 1,
                },
                out_dir=tmp,
            )
            self.assertEqual(result.exit_code, 2)
            brief = os.path.join(tmp, "task-00000002", "brief.md")
            self.assertTrue(os.path.exists(brief))
            self.assertIn("来源不足", open(brief, encoding="utf-8").read())


if __name__ == "__main__":
    unittest.main()