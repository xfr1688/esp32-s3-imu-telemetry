"""姿态序列构建：ts 回绕展开、gap 统计、时间跳变切段。"""

from __future__ import annotations

import statistics
from typing import Sequence

from acp.core.errors import SourceDataError
from acp.core.types import AttitudeFrame, AttitudeSequence, InvalidSample, Segment, WarningInfo

TS_WRAP = 1 << 32
WRAP_HALF = 1 << 31
GAP_FACTOR = 10.0


class SequenceBuilder:
    def __init__(self, max_invalid_streak: int = 20) -> None:
        self._frames: list[AttitudeFrame] = []
        self._invalid: list[InvalidSample] = []
        self._warnings: list[WarningInfo] = []
        self._offset = 0
        self._last_raw: int | None = None
        self._last_seq: int | None = None
        self._gap_count = 0
        self._ts_wraps = 0
        self._invalid_streak = 0
        self._max_invalid_streak = max_invalid_streak
        self._device_id = "unknown"
        self._time_base = "device_ts"

    @property
    def warnings(self) -> tuple[WarningInfo, ...]:
        return tuple(self._warnings)

    @property
    def gap_count(self) -> int:
        return self._gap_count

    @property
    def consecutive_invalid(self) -> int:
        return self._invalid_streak

    @property
    def reconnect_required(self) -> bool:
        return self._invalid_streak >= self._max_invalid_streak

    @property
    def ts_wraps(self) -> int:
        return self._ts_wraps

    def push_invalid(self, index: int, reason: str, detail: str = "") -> None:
        self._invalid.append(InvalidSample(index=index, reason=reason, detail=detail))
        self._invalid_streak += 1
        if self._invalid_streak == self._max_invalid_streak:
            self._warnings.append(
                WarningInfo(code="WARN_FRAME_INVALID", message=f"连续 {self._max_invalid_streak} 帧非法，需重连")
            )

    def push(self, frame: AttitudeFrame) -> None:
        self._invalid_streak = 0
        effective_ts = self._expand_ts(frame)
        if frame.time_base != self._time_base:
            self._time_base = frame.time_base
        if self._last_seq is not None and frame.seq > self._last_seq + 1:
            self._gap_count += frame.seq - self._last_seq - 1
        self._last_seq = frame.seq
        self._device_id = frame.device_id or self._device_id
        if effective_ts != frame.ts_ms:
            frame = AttitudeFrame(
                seq=frame.seq,
                ts_ms=effective_ts,
                time_base=frame.time_base,
                quat=frame.quat,
                euler=frame.euler,
                cal=frame.cal,
                imu_state=frame.imu_state,
                flags=frame.flags,
                battery=frame.battery,
                quat_source=frame.quat_source,
                device_id=frame.device_id,
            )
        self._frames.append(frame)

    def _expand_ts(self, frame: AttitudeFrame) -> int:
        raw = frame.ts_ms
        if self._last_raw is not None:
            wrapped = bool(frame.flags & 0x08) and raw < self._last_raw
            regressed = raw < self._last_raw and (self._last_raw - raw) > WRAP_HALF
            if wrapped or regressed:
                self._offset += TS_WRAP
                self._ts_wraps += 1
                self._warnings.append(
                    WarningInfo(code="WARN_SRC_TS_WRAP", message=f"检测到 ts 回绕，累计 {self._ts_wraps} 次")
                )
        self._last_raw = raw
        return raw + self._offset

    def finish(self) -> AttitudeSequence:
        if not self._frames:
            raise SourceDataError("零合法样本，无法构建姿态序列", f"invalid={len(self._invalid)}")
        frames = tuple(self._frames)
        duration = max(0, frames[-1].ts_ms - frames[0].ts_ms)
        segments = self._segments(frames)
        return AttitudeSequence(
            device_id=self._device_id,
            time_base=self._time_base,  # type: ignore[arg-type]
            duration_ms=duration,
            gap_count=self._gap_count,
            invalid_samples=tuple(self._invalid),
            segments=segments,
            frames=frames,
        )

    def _segments(self, frames: Sequence[AttitudeFrame]) -> tuple[Segment, ...]:
        if len(frames) < 2:
            return (Segment(0, len(frames) - 1, "none"),)
        deltas = [frames[i + 1].ts_ms - frames[i].ts_ms for i in range(len(frames) - 1)]
        positive = [d for d in deltas if d > 0]
        median = statistics.median(positive) if positive else 0
        threshold = median * GAP_FACTOR if median > 0 else 0
        breaks: set[int] = set()
        for i, delta in enumerate(deltas):
            if threshold and delta > threshold:
                breaks.add(i + 1)
                self._warnings.append(
                    WarningInfo(code="WARN_EXP_TIME_GAP", message=f"时间跳变 Δ={delta}ms，已切段", location=f"index={i + 1}")
                )
            if frames[i].time_base != frames[i + 1].time_base:
                breaks.add(i + 1)
                self._warnings.append(
                    WarningInfo(code="WARN_EXP_TIME_GAP", message="时间基准切换，已切段", location=f"index={i + 1}")
                )
        segments: list[Segment] = []
        start = 0
        for index in sorted(breaks):
            if index > start:
                segments.append(Segment(start, index - 1, "time_gap"))
                start = index
        segments.append(Segment(start, len(frames) - 1, "none"))
        return tuple(segments)