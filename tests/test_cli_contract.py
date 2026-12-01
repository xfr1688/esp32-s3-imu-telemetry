import os
import subprocess
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CLI = os.path.join(ROOT, "tools", "acp.py")


def run_cli(*args):
    return subprocess.run(
        [sys.executable, CLI, *args, "--json"],
        capture_output=True,
        text=True,
        cwd=ROOT,
        encoding="utf-8",
        timeout=60,
    )


class CliContractTest(unittest.TestCase):
    def test_help(self):
        proc = subprocess.run([sys.executable, CLI, "--help"], capture_output=True, text=True, cwd=ROOT, encoding="utf-8")
        self.assertEqual(proc.returncode, 0)
        self.assertIn("research", proc.stdout)

    def test_viz_no_source(self):
        proc = run_cli("viz")
        self.assertEqual(proc.returncode, 1)
        self.assertIn("ERR_VIZ_NO_SOURCE", proc.stdout)
        self.assertEqual(len(proc.stdout.strip().splitlines()), 1)

    def test_viz_csv_without_file(self):
        proc = run_cli("viz", "--source", "csv")
        self.assertEqual(proc.returncode, 1)
        self.assertIn("file", proc.stdout)

    def test_export_no_mode(self):
        proc = run_cli("export", "--source", "demo")
        self.assertEqual(proc.returncode, 1)
        self.assertIn("ERR_EXP_NO_MODE", proc.stdout)

    def test_export_snapshot_requires_at(self):
        proc = run_cli("export", "--mode", "stl_snapshot", "--source", "demo")
        self.assertEqual(proc.returncode, 1)
        self.assertIn("--at", proc.stdout)

    def test_tube_out_of_range(self):
        proc = run_cli("export", "--mode", "stl_trajectory", "--source", "demo", "--tube-mm", "51")
        self.assertEqual(proc.returncode, 1)
        self.assertIn("tube", proc.stdout)

    def test_bad_port(self):
        proc = run_cli("viz", "--source", "demo", "--udp-port", "70000")
        self.assertEqual(proc.returncode, 1)

    def test_research_missing_targets(self):
        proc = run_cli("research", "--task-id", "task-00000001", "--intent", "测试意图")
        self.assertEqual(proc.returncode, 1)
        self.assertIn("targets", proc.stdout)

    def test_selfcheck_ok(self):
        proc = run_cli("selfcheck")
        self.assertEqual(proc.returncode, 0, proc.stdout)


if __name__ == "__main__":
    unittest.main()