"""L6 性能基准：1 万帧 STL 轨迹 ≤15s、10 万帧 GLB ≤60s、峰值内存 ≤512MB。"""

from __future__ import annotations

import os
import sys
import time
import tracemalloc

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), "tools"))

from acp.attitude.demo import demo_sequence
from acp.export.gltf import build_glb
from acp.export.profiles import cube_profile
from acp.export.stl import export_stl, trajectory_mesh

STL_LIMIT_S = 15.0
GLB_LIMIT_S = 60.0
MEM_LIMIT_MB = 512.0


def bench() -> bool:
    ok = True
    print(f"{'case':<24}{'frames':>9}{'seconds':>10}{'peak_MB':>10}{'limit':>10}{'result':>8}")
    for count in (10000,):
        duration = count / 10.0
        tracemalloc.start()
        start = time.perf_counter()
        seq = demo_sequence(rate_hz=10, duration_s=duration)
        mesh, _skipped = trajectory_mesh(seq, cube_profile(), 2.0)
        data, _faces = export_stl(mesh, "binary")
        elapsed = time.perf_counter() - start
        _current, peak = tracemalloc.get_traced_memory()
        tracemalloc.stop()
        passed = elapsed <= STL_LIMIT_S and peak / 1024 / 1024 <= MEM_LIMIT_MB
        ok = ok and passed
        print(f"{'stl_trajectory':<24}{count:>9}{elapsed:>10.2f}{peak/1024/1024:>10.1f}{STL_LIMIT_S:>10.1f}{'PASS' if passed else 'FAIL':>8}")
        del data, mesh, seq

    tracemalloc.start()
    start = time.perf_counter()
    seq = demo_sequence(rate_hz=10, duration_s=10000.0)
    result = build_glb(seq, cube_profile())
    elapsed = time.perf_counter() - start
    _current, peak = tracemalloc.get_traced_memory()
    tracemalloc.stop()
    passed = elapsed <= GLB_LIMIT_S and peak / 1024 / 1024 <= MEM_LIMIT_MB and len(result.data) > 0
    ok = ok and passed
    print(f"{'gltf_animation':<24}{100000:>9}{elapsed:>10.2f}{peak/1024/1024:>10.1f}{GLB_LIMIT_S:>10.1f}{'PASS' if passed else 'FAIL':>8}")
    return ok


if __name__ == "__main__":
    sys.exit(0 if bench() else 1)