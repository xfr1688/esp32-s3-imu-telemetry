"""原子落盘、空间预检与临时文件登记清理。"""

from __future__ import annotations

import os
import shutil
import tempfile
from pathlib import Path

from acp.core.errors import FsNoSpaceError, FsWriteError

_TEMP_REGISTRY: set[Path] = set()


def _ensure_parent(path: Path) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)


def ensure_space(path: str | Path, needed_bytes: int, factor: float = 1.2) -> None:
    """可用空间 < 需求 × factor 时抛 FsNoSpaceError（在生成几何前调用）。"""
    target = Path(path)
    probe = target
    while not probe.exists() and probe.parent != probe:
        probe = probe.parent
    try:
        usage = shutil.disk_usage(probe)
    except OSError as exc:
        raise FsNoSpaceError("无法读取磁盘剩余空间", str(exc)) from exc
    if usage.free < int(needed_bytes * factor):
        raise FsNoSpaceError(
            f"磁盘空间不足：需要 {int(needed_bytes * factor)} 字节，剩余 {usage.free} 字节",
            detail=str(target),
        )


def write_atomic(path: str | Path, data: bytes) -> None:
    """临时文件 + fsync + os.replace；失败不留下目标文件。"""
    target = Path(path)
    _ensure_parent(target)
    tmp: Path | None = None
    try:
        fd, tmp_name = tempfile.mkstemp(prefix=f".{target.name}.", suffix=".tmp", dir=str(target.parent))
        tmp = Path(tmp_name)
        _TEMP_REGISTRY.add(tmp)
        with os.fdopen(fd, "wb") as fh:
            fh.write(data)
            fh.flush()
            os.fsync(fh.fileno())
        os.replace(tmp, target)
        _TEMP_REGISTRY.discard(tmp)
    except OSError as exc:
        _cleanup(tmp)
        raise FsWriteError(f"写入失败：{target}", str(exc)) from exc
    finally:
        _cleanup(tmp)


def atomic_write_pair(
    primary: str | Path,
    primary_data: bytes,
    sidecar: str | Path,
    sidecar_data: bytes,
) -> None:
    """同组双文件事务：先写两份临时文件，再先 sidecar 后主文件替换。"""
    p_target = Path(primary)
    s_target = Path(sidecar)
    _ensure_parent(p_target)
    _ensure_parent(s_target)
    p_tmp = _stage(p_target, primary_data)
    s_tmp = _stage(s_target, sidecar_data)
    try:
        os.replace(s_tmp, s_target)
        _TEMP_REGISTRY.discard(s_tmp)
        os.replace(p_tmp, p_target)
        _TEMP_REGISTRY.discard(p_tmp)
    except OSError as exc:
        _cleanup(p_tmp)
        _cleanup(s_tmp)
        for leftover in (s_target, p_target):
            if leftover.exists() and leftover.name.startswith("."):
                _cleanup(leftover)
        raise FsWriteError(f"产物落盘失败：{p_target}", str(exc)) from exc


def _stage(target: Path, data: bytes) -> Path:
    fd, name = tempfile.mkstemp(prefix=f".{target.name}.", suffix=".tmp", dir=str(target.parent))
    tmp = Path(name)
    _TEMP_REGISTRY.add(tmp)
    with os.fdopen(fd, "wb") as fh:
        fh.write(data)
        fh.flush()
        os.fsync(fh.fileno())
    return tmp


def _cleanup(path: Path | None) -> None:
    if path is None:
        return
    try:
        if path.exists():
            path.unlink()
    except OSError:
        pass
    _TEMP_REGISTRY.discard(path)


def cleanup_all() -> int:
    """清理本次进程登记的所有临时文件。"""
    count = 0
    for path in list(_TEMP_REGISTRY):
        _cleanup(path)
        count += 1
    return count


def pending_temps() -> tuple[Path, ...]:
    return tuple(_TEMP_REGISTRY)