import os
import sys
import tempfile
import unittest
from argparse import Namespace
from pathlib import Path

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tools"))

from acp.export.pipeline import run_export
from acp.viz.pipeline import run_viz
from acp.viz.page_builder import scan_external_refs


class IntegrationDemoTest(unittest.TestCase):
    def test_viz_demo_offline(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "demo.html"
            result = run_viz(Namespace(source="demo", out=str(out)))
            self.assertIn(result.exit_code, (0, 3))
            self.assertTrue(out.exists())
            html = out.read_text(encoding="utf-8")
            self.assertEqual(scan_external_refs(html), [])
            self.assertNotIn("<script src=", html)
            self.assertIn("[1,0,0]", html.replace(" ", ""))
            self.assertIn("数据源", html)
            self.assertIn("降级模式", html)

    def test_export_three_modes(self):
        with tempfile.TemporaryDirectory() as tmp:
            snapshot = run_export(
                Namespace(mode="stl_snapshot", source="demo", at="5", out_dir=tmp, tube_mm=2.0)
            )
            self.assertIn(snapshot.exit_code, (0, 3))
            trajectory = run_export(
                Namespace(mode="stl_trajectory", source="demo", out_dir=tmp, tube_mm=2.0)
            )
            self.assertIn(trajectory.exit_code, (0, 3))
            glb = run_export(Namespace(mode="gltf_animation", source="demo", out_dir=tmp))
            self.assertIn(glb.exit_code, (0, 3))
            files = sorted(p.name for p in Path(tmp).iterdir())
            self.assertTrue(any(name.endswith(".stl") for name in files))
            self.assertTrue(any(name.endswith(".glb") for name in files))
            self.assertEqual(sum(1 for name in files if name.endswith(".meta.json")), 3)


if __name__ == "__main__":
    unittest.main()