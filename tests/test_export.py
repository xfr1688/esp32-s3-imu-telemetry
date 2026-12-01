import json
import os
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tools"))

from acp.attitude.demo import demo_sequence
from acp.export.gltf import build_glb
from acp.export.mesh import load_profile, parse_stl
from acp.export.naming import checksum, name_artifact
from acp.export.profiles import cube_profile
from acp.export.stl import export_stl, snapshot_mesh, trajectory_mesh, write_ascii
from acp.export.validate import validate_mesh
from acp.core.types import AttitudeFrame, ExportMode


class MeshValidateTest(unittest.TestCase):
    def test_builtin_closed(self):
        for name in ("cube", "devboard"):
            mesh = load_profile(name)
            report = validate_mesh(mesh)
            self.assertTrue(report.closed, name)
            self.assertEqual(report.non_manifold_edges, 0)
            self.assertGreater(report.signed_volume, 0)

    def test_broken_mesh(self):
        mesh = cube_profile()
        broken = mesh.__class__(
            name="broken", units="mm", dimensions_mm=mesh.dimensions_mm, origin=mesh.origin, triangles=mesh.triangles[:-1]
        )
        with self.assertRaises(Exception):
            validate_mesh(broken)


class StlTest(unittest.TestCase):
    def test_cube_dimensions(self):
        data, faces = export_stl(cube_profile(), "binary")
        self.assertEqual(faces, 12)
        triangles = parse_stl(data)
        self.assertEqual(len(triangles), 12)
        xs = [v[0] for t in triangles for v in (t.a, t.b, t.c)]
        ys = [v[1] for t in triangles for v in (t.a, t.b, t.c)]
        zs = [v[2] for t in triangles for v in (t.a, t.b, t.c)]
        self.assertAlmostEqual(max(xs) - min(xs), 40.0, delta=0.01)
        self.assertAlmostEqual(max(ys) - min(ys), 40.0, delta=0.01)
        self.assertAlmostEqual(max(zs) - min(zs), 40.0, delta=0.01)

    def test_ascii_header(self):
        text = write_ascii(cube_profile()).decode("ascii")
        self.assertTrue(text.startswith("solid"))
        self.assertIn("facet normal", text)

    def test_trajectory_closed(self):
        seq = demo_sequence(rate_hz=10, duration_s=6)
        mesh, skipped = trajectory_mesh(seq, cube_profile(), tube_mm=2.0)
        report = validate_mesh(mesh)
        self.assertTrue(report.closed)
        self.assertEqual(skipped, 0)

    def test_tube_range(self):
        seq = demo_sequence(rate_hz=10, duration_s=2)
        with self.assertRaises(ValueError):
            trajectory_mesh(seq, cube_profile(), tube_mm=0.05)
        with self.assertRaises(ValueError):
            trajectory_mesh(seq, cube_profile(), tube_mm=51.0)


class GlbTest(unittest.TestCase):
    def _parse(self, data: bytes):
        magic, version, length = struct.unpack_from("<4sII", data, 0)
        self.assertEqual(magic, b"glTF")
        self.assertEqual(version, 2)
        self.assertEqual(length, len(data))
        json_len, json_type = struct.unpack_from("<I4s", data, 12)
        self.assertEqual(json_type, b"JSON")
        doc = json.loads(data[20 : 20 + json_len].decode("utf-8"))
        self.assertEqual(json_len % 4, 0)
        return doc

    def test_animation(self):
        seq = demo_sequence(rate_hz=10, duration_s=60)
        result = build_glb(seq, cube_profile())
        doc = self._parse(result.data)
        self.assertIn("animations", doc)
        self.assertEqual(result.keyframes, 600)
        self.assertAlmostEqual(result.duration_s, 60.0, delta=1.0)
        root = doc["nodes"][0]
        self.assertAlmostEqual(root["rotation"][0], -0.707107, places=5)
        self.assertEqual(doc["animations"][0]["samplers"][0]["interpolation"], "LINEAR")

    def test_short_static(self):
        seq = demo_sequence(rate_hz=10, duration_s=0.05)
        result = build_glb(seq, cube_profile())
        doc = self._parse(result.data)
        self.assertNotIn("animations", doc)
        self.assertTrue(any(w.code == "WARN_EXP_STATIC_ONLY" for w in result.warnings))

    def test_decimation(self):
        seq = demo_sequence(rate_hz=200, duration_s=1)
        result = build_glb(seq, cube_profile(), max_bytes=1)
        self.assertTrue(result.overflow)
        self.assertLessEqual(result.frames_exported, 200)


class NamingTest(unittest.TestCase):
    def test_unique_same_second(self):
        from datetime import datetime, timezone

        with tempfile.TemporaryDirectory() as tmp:
            when = datetime.now(timezone.utc)
            first = name_artifact("dev", "demo", when, "stl_snapshot", tmp)
            first.path.write_bytes(b"x")
            second = name_artifact("dev", "demo", when, "stl_snapshot", tmp)
            self.assertNotEqual(first.path.name, second.path.name)
            self.assertTrue(second.path.name.endswith("_01.stl"))
            self.assertEqual(checksum(b"abc"), checksum(b"abc"))


if __name__ == "__main__":
    unittest.main()