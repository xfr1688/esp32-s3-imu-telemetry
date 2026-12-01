import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tools"))

from acp.core.config import DEFAULTS, detect_optional_deps
from acp.core.errors import (
    ERR_FS_NOSPACE,
    ERR_FS_WRITE,
    WARN_QUAT_NORM,
    InvalidParamError,
    FsNoSpaceError,
    aggregate_exit_code,
    exit_code_for,
)
from acp.core.fs_atomic import atomic_write_pair, ensure_space, write_atomic
from acp.core.logging import redact_url
from acp.core.result import TaskResult, error, warning
from acp.core.types import Metrics, Quat


class TypesContractTest(unittest.TestCase):
    def test_frozen_and_slots(self):
        q = Quat(1.0, 0.0, 0.0, 0.0)
        with self.assertRaises(Exception):
            q.w = 2.0  # type: ignore[misc]
        self.assertFalse(hasattr(q, "__dict__"))

    def test_defaults_and_optional_deps(self):
        self.assertGreaterEqual(len(DEFAULTS), 15)
        self.assertEqual(DEFAULTS["fetch_timeout_s"], 10.0)
        self.assertIn("playwright", detect_optional_deps())


class ErrorsExitCodesTest(unittest.TestCase):
    def test_priority(self):
        self.assertEqual(aggregate_exit_code([]), 0)
        self.assertEqual(aggregate_exit_code([WARN_QUAT_NORM]), 3)
        self.assertEqual(aggregate_exit_code([ERR_FS_NOSPACE, WARN_QUAT_NORM]), 4)
        self.assertEqual(aggregate_exit_code(["ERR_SRC_ALL_FAILED", "ERR_URL_REJECTED"]), 2)
        self.assertEqual(exit_code_for(ERR_FS_WRITE), 4)
        self.assertEqual(InvalidParamError("x").exit_code, 1)


class LoggingRedactionTest(unittest.TestCase):
    def test_redact(self):
        out = redact_url("https://a/b?token=abc&x=1")
        self.assertNotIn("abc", out)
        self.assertIn("x=1", out)
        self.assertIn("<redacted>", out)


class FsAtomicTest(unittest.TestCase):
    def test_write_and_pair(self):
        import tempfile
        from pathlib import Path

        with tempfile.TemporaryDirectory() as tmp:
            primary = Path(tmp) / "a.stl"
            sidecar = Path(tmp) / "a.meta.json"
            atomic_write_pair(primary, b"abc", sidecar, b"{}")
            self.assertEqual(primary.read_bytes(), b"abc")
            self.assertEqual(sidecar.read_bytes(), b"{}")
            self.assertEqual(list(Path(tmp).glob("*.tmp")), [])

    def test_write_atomic_failure_cleans(self):
        import tempfile
        from pathlib import Path

        with tempfile.TemporaryDirectory() as tmp:
            target = Path(tmp) / "x.bin"
            with self.assertRaises(ERR_FS_WRITE if False else Exception):
                write_atomic(target, object())  # type: ignore[arg-type]
            self.assertFalse(target.exists())

    def test_nospace(self):
        from unittest import mock

        with mock.patch("acp.core.fs_atomic.shutil.disk_usage") as usage:
            usage.return_value = mock.Mock(free=10)
            with self.assertRaises(FsNoSpaceError):
                ensure_space(".", 1024)


class ResultTest(unittest.TestCase):
    def test_json_line(self):
        import json

        result = TaskResult.build(
            task_id="task-00000001",
            capability="attitude_3d",
            warnings=(warning(WARN_QUAT_NORM, "norm"),),
            errors=(error(ERR_FS_NOSPACE, "no space"),),
            metrics=Metrics(frame_count=2),
        )
        payload = json.loads(result.to_json_line())
        self.assertEqual(payload["exit_code"], 4)
        self.assertEqual(payload["status"], "failed")
        self.assertNotIn("\n", result.to_json_line())
        self.assertEqual(
            set(payload),
            {"schema_version", "task_id", "capability", "status", "exit_code", "artifacts", "warnings", "errors", "metrics", "degraded"},
        )


if __name__ == "__main__":
    unittest.main()