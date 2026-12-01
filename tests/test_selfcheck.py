import os
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tools"))

from acp.core.errors import ERR_AGT_EXAMPLE_STALE, ERR_AGT_MISSING, ERR_AGT_SECRET, ERR_AGT_VERSION_MISMATCH
from acp.cli import _known_options, build_parser
from acp.selfcheck import run_selfcheck

ROOT = Path(__file__).resolve().parent.parent
KNOWN = _known_options(build_parser())


def codes(items):
    return {item.code for item in items}


class SelfcheckTest(unittest.TestCase):
    def _write(self, text: str) -> Path:
        handle = tempfile.NamedTemporaryFile("w", suffix=".md", delete=False, encoding="utf-8")
        handle.write(text)
        handle.close()
        self.addCleanup(lambda: os.path.exists(handle.name) and os.unlink(handle.name))
        return Path(handle.name)

    def test_real_doc_passes(self):
        errors, _ = run_selfcheck(ROOT / "AGENTS.md", KNOWN)
        self.assertEqual(errors, ())

    def test_missing(self):
        errors, _ = run_selfcheck(ROOT / "not-exists.md", KNOWN)
        self.assertIn(ERR_AGT_MISSING, codes(errors))

    def test_version_mismatch(self):
        text = (ROOT / "AGENTS.md").read_text(encoding="utf-8").replace("v1.0.0", "v9.9.9")
        errors, _ = run_selfcheck(self._write(text), KNOWN)
        self.assertIn(ERR_AGT_VERSION_MISMATCH, codes(errors))

    def test_secret(self):
        text = (ROOT / "AGENTS.md").read_text(encoding="utf-8") + "\npassword: hunter2\n"
        errors, _ = run_selfcheck(self._write(text), KNOWN)
        self.assertIn(ERR_AGT_SECRET, codes(errors))
        secret = [e for e in errors if e.code == ERR_AGT_SECRET][0]
        self.assertIn("line=", secret.detail)

    def test_stale_example(self):
        text = (ROOT / "AGENTS.md").read_text(encoding="utf-8").replace("--max-sources 5", "--bogus-option 5")
        errors, _ = run_selfcheck(self._write(text), KNOWN)
        self.assertIn(ERR_AGT_EXAMPLE_STALE, codes(errors))

    def test_too_many_lines(self):
        text = (ROOT / "AGENTS.md").read_text(encoding="utf-8") + "\n" * 300
        errors, _ = run_selfcheck(self._write(text), KNOWN)
        self.assertTrue(any(e.name == "line_count" for e in errors))


if __name__ == "__main__":
    unittest.main()