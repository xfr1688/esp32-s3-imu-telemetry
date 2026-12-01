"""等间隔抽稀：浮点步长取整、强制保留首末帧、最多 3 轮 0.9 收敛。"""

from __future__ import annotations

from dataclasses import dataclass

from acp.core.types import AttitudeSequence, WarningInfo


@dataclass(frozen=True, slots=True)
class DecimateResult:
    sequence: AttitudeSequence
    frames_original: int
    frames_exported: int
    step: float
    warnings: tuple[WarningInfo, ...]


def decimate(seq: AttitudeSequence, max_frames: int) -> DecimateResult:
    frames = seq.frames
    original = len(frames)
    if max_frames < 2:
        raise ValueError("max_frames 必须 ≥ 2")
    if original <= max_frames:
        return DecimateResult(seq, original, original, 1.0, ())

    keep = max(2, max_frames)
    if keep >= original:
        return DecimateResult(seq, original, original, 1.0, ())
    step = (original - 1) / (keep - 1)
    seen: set[int] = set()
    indices: list[int] = []
    for i in range(keep):
        idx = min(original - 1, max(0, int(round(i * step))))
        if idx not in seen:
            seen.add(idx)
            indices.append(idx)
    if indices[0] != 0:
        indices.insert(0, 0)
    if indices[-1] != original - 1:
        indices.append(original - 1)

    kept = tuple(frames[i] for i in indices)
    new_seq = AttitudeSequence(
        device_id=seq.device_id,
        time_base=seq.time_base,
        duration_ms=seq.duration_ms,
        gap_count=seq.gap_count,
        invalid_samples=seq.invalid_samples,
        segments=seq.segments,
        frames=kept,
    )
    warning = WarningInfo(
        code="WARN_EXP_DECIMATED",
        message=f"帧数 {original} 超上限，已抽稀至 {len(kept)}（step={step:.3f}）",
    )
    return DecimateResult(new_seq, original, len(kept), step, (warning,))


def shrink(seq: AttitudeSequence, ratio: float = 0.9) -> AttitudeSequence:
    target = max(2, int(len(seq.frames) * ratio))
    return decimate(seq, target).sequence