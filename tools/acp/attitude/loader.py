"""数据源读取与序列构建的统一入口。"""

from __future__ import annotations

from acp.attitude.sequence import SequenceBuilder
from acp.attitude.sources import open_source, source_warnings
from acp.core.types import AttitudeSequence, SourceSpec, WarningInfo


def run_source(spec: SourceSpec) -> tuple[AttitudeSequence, tuple[WarningInfo, ...]]:
    source = open_source(spec)
    builder = SequenceBuilder()
    try:
        for frame in source.read():
            builder.push(frame)
    finally:
        source.close()
    seq = builder.finish()
    warnings = list(source_warnings(source)) + list(builder.warnings)
    return seq, tuple(warnings)