"""集中配置表与可选依赖探测。"""

from __future__ import annotations

import importlib.util

DEFAULTS: dict[str, object] = {
    "http_timeout_s": 5.0,
    "fetch_timeout_s": 10.0,
    "fetch_max_bytes": 10 * 1024 * 1024,
    "retry_delays_s": (1.0, 2.0),
    "per_domain_rate": 1.0,
    "per_domain_concurrency": 2,
    "global_concurrency": 4,
    "max_sources": 5,
    "max_sources_hard": 20,
    "min_sources": 3,
    "render_page_timeout_s": 15.0,
    "task_budget_s": 120.0,
    "reconnect_backoff_s": (1, 2, 4, 8, 16, 30),
    "stl_max_bytes": 50 * 1024 * 1024,
    "glb_max_bytes": 100 * 1024 * 1024,
    "tube_diameter_mm": 2.0,
    "tube_min_mm": 0.1,
    "tube_max_mm": 50.0,
    "stl_unit": "mm",
    "gltf_unit": "m",
    "frame_min_interval_ms": 20,
    "glb_max_keyframes_per_s": 100,
    "glb_min_duration_s": 0.1,
    "viz_perf_warn_fps": 20,
    "viz_degrade_timeout_s": 3.0,
    "reconnect_invalid_frames": 20,
    "stale_threshold_ms": 1000,
    "uremotely_loop_max": 10.0,
    "playback_min_speed": 0.1,
}

LIMITS: dict[str, tuple[float, float]] = {
    "http_timeout_s": (1.0, 60.0),
    "fetch_timeout_s": (3.0, 60.0),
    "per_domain_rate": (0.2, 2.0),
    "max_sources": (1, 20),
    "tube_diameter_mm": (0.1, 50.0),
    "render_page_timeout_s": (5.0, 30.0),
    "task_budget_s": (30.0, 600.0),
    "playback_speed": (0.1, 10.0),
}

OPTIONAL_DEPS: tuple[tuple[str, str], ...] = (
    ("requests", "http_pool"),
    ("lxml", "lxml_extract"),
    ("numpy", "numpy_accel"),
    ("trimesh", "trimesh_crosscheck"),
    ("jsonschema", "schema_check"),
    ("playwright", "browser_render"),
    ("bs4", "bs4_extract"),
)

EXIT_OK = 0
EXIT_PARAM = 1
EXIT_SOURCE = 2
EXIT_PARTIAL = 3
EXIT_INTERNAL = 4


def has_module(name: str) -> bool:
    return importlib.util.find_spec(name) is not None


def detect_optional_deps() -> tuple[str, ...]:
    """返回缺失的可选依赖名称（供 degraded 列表与基线记录使用）。"""
    missing: list[str] = []
    for name, _feature in OPTIONAL_DEPS:
        try:
            if not has_module(name):
                missing.append(name)
        except (ImportError, ValueError):
            missing.append(name)
    return tuple(missing)


def degraded_features() -> tuple[str, ...]:
    return tuple(feature for name, feature in OPTIONAL_DEPS if name in detect_optional_deps())