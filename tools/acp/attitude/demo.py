"""合成演示姿态序列：无设备也可渲染与导出。"""

from __future__ import annotations

import math

from acp.attitude.quat import euler_to_quat
from acp.attitude.sequence import SequenceBuilder
from acp.core.types import AttitudeFrame, Battery, CalLevels, Euler

DEFAULT_RATE_HZ = 10.0
DEFAULT_DURATION_S = 30.0


def generate_frames(rate_hz: float = DEFAULT_RATE_HZ, duration_s: float = DEFAULT_DURATION_S) -> tuple[AttitudeFrame, ...]:
    count = max(1, int(rate_hz * duration_s))
    frames: list[AttitudeFrame] = []
    for i in range(count):
        t = i / rate_hz
        heading = (t * 20.0) % 360.0
        roll = 25.0 * math.sin(2.0 * math.pi * 0.2 * t)
        pitch = 15.0 * math.sin(2.0 * math.pi * 0.1 * t)
        euler = Euler(h=heading, r=roll, p=pitch)
        frames.append(
            AttitudeFrame(
                seq=i,
                ts_ms=int(round(t * 1000.0)),
                time_base="device_ts",
                quat=euler_to_quat(heading, roll, pitch),
                euler=euler,
                cal=CalLevels(sys=3, gyro=3, acc=3, mag=3),
                imu_state="OK",
                flags=0,
                battery=Battery(volts=3.9, percent=78),
                quat_source="device",
                device_id="demo",
            )
        )
    return tuple(frames)


def demo_sequence(rate_hz: float = DEFAULT_RATE_HZ, duration_s: float = DEFAULT_DURATION_S):
    builder = SequenceBuilder()
    for item in generate_frames(rate_hz, duration_s):
        builder.push(item)
    return builder.finish()