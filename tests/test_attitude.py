import os
import struct
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tools"))

from acp.attitude.decimate import decimate
from acp.attitude.frame import MAGIC, parse_binary_frame, parse_json_frame
from acp.attitude.quat import euler_to_quat, normalize_quat, quat_to_matrix
from acp.attitude.sequence import SequenceBuilder
from acp.core.errors import FrameInvalidError, QuatDegenerateError
from acp.core.types import Quat, WarningInfo


def json_frame(seq=1, ts=1000, h=10.0, r=5.0, p=3.0, quat=(1.0, 0.0, 0.0, 0.0), flags=0):
    att = {"seq": seq, "ts": ts, "h": h, "r": r, "p": p, "flags": flags, "cal": [3, 3, 3, 3], "imu": "OK"}
    if quat is not None:
        att.update({"qw": quat[0], "qx": quat[1], "qy": quat[2], "qz": quat[3]})
    return {"type": "telemetry", "version": 1, "device_id": "dev", "attitude": att}


def binary_frame(seq=1, ts=1000):
    payload = struct.pack("<II", seq, ts)
    payload += struct.pack("<H", 1000)
    payload += struct.pack("<h", 500) + struct.pack("<h", 300)
    payload += struct.pack("<4h", 10000, 0, 0, 0)
    payload += struct.pack("<3h", 0, 0, 0) + struct.pack("<3h", 0, 0, 1000)
    payload += struct.pack("<3i", 0, 0, 0)
    payload += struct.pack("<h", 2500)
    payload += struct.pack("<H", 0x0FFF)
    payload += struct.pack("<H", 3900)
    payload += bytes([78, 0, 0, 0])
    header = struct.pack("<HBBH", MAGIC, 1, 1, 56)
    checksum = sum(header + payload) & 0xFFFF
    return header + payload + struct.pack("<H", checksum)


class FrameParsingTest(unittest.TestCase):
    def test_json_ok(self):
        warnings = []
        frame = parse_json_frame(json_frame(), warnings)
        self.assertEqual(frame.quat_source, "device")
        self.assertEqual(frame.imu_state, "OK")
        self.assertAlmostEqual(frame.quat.w, 1.0)

    def test_json_missing_field(self):
        bad = json_frame()
        del bad["attitude"]["h"]
        with self.assertRaises(FrameInvalidError):
            parse_json_frame(bad)

    def test_json_out_of_range(self):
        with self.assertRaises(FrameInvalidError):
            parse_json_frame(json_frame(h=400.0))

    def test_json_euler_fallback(self):
        frame = parse_json_frame(json_frame(quat=None))
        self.assertEqual(frame.quat_source, "euler_fallback")

    def test_binary_ok_and_checksum(self):
        frame = parse_binary_frame(binary_frame())
        self.assertAlmostEqual(frame.euler.h, 10.0)
        self.assertAlmostEqual(frame.battery.volts, 3.9)
        broken = bytearray(binary_frame())
        broken[-1] ^= 0xFF
        with self.assertRaises(FrameInvalidError) as ctx:
            parse_binary_frame(bytes(broken))
        self.assertIn("校验和", ctx.exception.message)


class QuatTest(unittest.TestCase):
    def test_norm_warning(self):
        warnings = []
        frame = parse_json_frame(json_frame(quat=(1.05, 0.0, 0.0, 0.0)), warnings)
        self.assertAlmostEqual(sum(v * v for v in frame.quat.as_tuple()), 1.0, places=9)
        self.assertTrue(any(w.code == "WARN_QUAT_NORM" for w in warnings))

    def test_degenerate(self):
        with self.assertRaises(QuatDegenerateError):
            normalize_quat(Quat(0.0, 0.0, 0.0, 0.0))

    def test_matrix_identity(self):
        matrix = quat_to_matrix(Quat(1.0, 0.0, 0.0, 0.0))
        self.assertEqual(matrix[0], (1.0, 0.0, 0.0))
        self.assertEqual(matrix[2][2], 1.0)

    def test_euler_heading_yaw(self):
        q = euler_to_quat(90.0, 0.0, 0.0)
        self.assertAlmostEqual(abs(q.z), 0.70710678, places=6)


class SequenceTest(unittest.TestCase):
    def test_gap_and_segments(self):
        builder = SequenceBuilder()
        for i, ts in enumerate([0, 100, 200, 5000, 5100]):
            builder.push(parse_json_frame(json_frame(seq=i, ts=ts)))
        seq = builder.finish()
        self.assertEqual(seq.frame_count, 5)
        self.assertGreaterEqual(len(seq.segments), 2)

    def test_ts_wrap(self):
        builder = SequenceBuilder()
        builder.push(parse_json_frame(json_frame(seq=1, ts=0xFFFFFF00)))
        builder.push(parse_json_frame(json_frame(seq=2, ts=0x00000100, flags=0x08)))
        seq = builder.finish()
        self.assertGreater(seq.frames[1].ts_ms, seq.frames[0].ts_ms)
        self.assertTrue(any(w.code == "WARN_SRC_TS_WRAP" for w in builder.warnings))

    def test_decimate_keeps_endpoints(self):
        from acp.attitude.demo import demo_sequence

        seq = demo_sequence(rate_hz=100, duration_s=50)
        result = decimate(seq, 1000)
        self.assertLessEqual(result.frames_exported, 1000)
        self.assertEqual(result.sequence.frames[0], seq.frames[0])
        self.assertEqual(result.sequence.frames[-1], seq.frames[-1])


if __name__ == "__main__":
    unittest.main()