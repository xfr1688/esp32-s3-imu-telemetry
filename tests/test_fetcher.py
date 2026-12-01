import os
import socket
import sys
import threading
import time
import unittest
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tools"))

from acp.research.fetcher import RateLimiter, fetch
from acp.research.guard import load_robots, robots_check


class _Handler(BaseHTTPRequestHandler):
    counts: dict[str, int] = {}

    def do_GET(self):  # noqa: N802
        self.counts[self.path] = self.counts.get(self.path, 0) + 1
        if self.path == "/404":
            self.send_response(404)
            self.end_headers()
        elif self.path == "/403":
            self.send_response(403)
            self.end_headers()
        elif self.path == "/500":
            self.send_response(500)
            self.end_headers()
        elif self.path == "/big":
            body = b"x" * 4096
            self.send_response(200)
            self.send_header("Content-Type", "text/plain")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        elif self.path == "/slow":
            time.sleep(0.5)
            try:
                self.send_response(200)
                self.end_headers()
                self.wfile.write(b"late")
            except (ConnectionAbortedError, ConnectionResetError, BrokenPipeError):
                pass
        elif self.path == "/robots.txt":
            body = b"User-agent: *\nDisallow: /private\n"
            self.send_response(200)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        else:
            body = (
                "<html><title>ok</title><body><p>正文内容 "
                + "技术参数 12 的说明文字，用于验证正文抽取与摘要链路。" * 12
                + "</p></body></html>"
            ).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

    def log_message(self, *args):
        return


def free_port() -> int:
    sock = socket.socket()
    sock.bind(("127.0.0.1", 0))
    port = sock.getsockname()[1]
    sock.close()
    return port


class FetcherMockTest(unittest.TestCase):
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

    def test_ok(self):
        out = fetch(self.base + "/ok", retry_delays=(0, 0))
        self.assertEqual(out.status, 200)
        self.assertIn("技术参数", out.body.decode("utf-8"))
        self.assertEqual(out.attempts, 1)

    def test_404_no_retry(self):
        _Handler.counts.pop("/404", None)
        out = fetch(self.base + "/404", retry_delays=(0, 0))
        self.assertEqual(out.attempts, 1)
        self.assertEqual(_Handler.counts.get("/404"), 1)
        self.assertEqual(out.restricted_reason, "error")

    def test_403_auth(self):
        out = fetch(self.base + "/403", retry_delays=(0, 0))
        self.assertEqual(out.attempts, 1)
        self.assertEqual(out.restricted_reason, "auth")

    def test_500_retries(self):
        _Handler.counts.pop("/500", None)
        out = fetch(self.base + "/500", retry_delays=(0, 0))
        self.assertEqual(out.attempts, 3)
        self.assertEqual(_Handler.counts.get("/500"), 3)

    def test_size_limit(self):
        out = fetch(self.base + "/big", retry_delays=(0, 0), max_bytes=1024)
        self.assertEqual(out.restricted_reason, "error")
        self.assertEqual(out.body, b"")

    def test_timeout(self):
        out = fetch(self.base + "/slow", retry_delays=(0, 0), timeout_s=0.05)
        self.assertEqual(out.error_code, "ERR_NET_TIMEOUT")

    def test_robots(self):
        decision = load_robots(self.base, "acp", lambda url: fetch(url).body.decode("utf-8"))
        self.assertFalse(robots_check(decision.policy, self.base + "/private/x"))
        self.assertTrue(robots_check(decision.policy, self.base + "/open"))


class RateLimiterTest(unittest.TestCase):
    def test_interval(self):
        clock = [0.0]
        sleeps = []

        def fake_sleep(seconds):
            sleeps.append(seconds)
            clock[0] += seconds

        limiter = RateLimiter(1.0, clock=lambda: clock[0], sleep=fake_sleep)
        limiter.wait("http://example.com/a")
        limiter.wait("http://example.com/b")
        limiter.wait("http://example.com/c")
        self.assertEqual(len(sleeps), 2)
        self.assertTrue(all(s >= 0.99 for s in sleeps))
        self.assertTrue(all(ms >= 950 for ms in limiter.intervals_ms))


if __name__ == "__main__":
    unittest.main()