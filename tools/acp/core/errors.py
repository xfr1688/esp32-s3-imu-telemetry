"""错误码、告警码与退出码映射（4 > 2 > 1 > 3 优先级）。"""

from __future__ import annotations

from typing import Iterable

ERR_RESEARCH_PARAM = "ERR_RESEARCH_PARAM"
ERR_URL_REJECTED = "ERR_URL_REJECTED"
ERR_NET_TIMEOUT = "ERR_NET_TIMEOUT"
ERR_NET_HTTP = "ERR_NET_HTTP"
ERR_NET_PARSE = "ERR_NET_PARSE"
ERR_SRC_ALL_FAILED = "ERR_SRC_ALL_FAILED"
ERR_SUM_CITATION = "ERR_SUM_CITATION"
ERR_FS_WRITE = "ERR_FS_WRITE"
ERR_FS_NOSPACE = "ERR_FS_NOSPACE"
ERR_AGT_MISSING = "ERR_AGT_MISSING"
ERR_AGT_VERSION_MISMATCH = "ERR_AGT_VERSION_MISMATCH"
ERR_AGT_EXAMPLE_STALE = "ERR_AGT_EXAMPLE_STALE"
ERR_AGT_SECRET = "ERR_AGT_SECRET"
ERR_VIZ_NO_SOURCE = "ERR_VIZ_NO_SOURCE"
ERR_VIZ_BUILD = "ERR_VIZ_BUILD"
ERR_SRC_CONNECT = "ERR_SRC_CONNECT"
ERR_SRC_UNREACHABLE = "ERR_SRC_UNREACHABLE"
ERR_SRC_NO_FRAME = "ERR_SRC_NO_FRAME"
ERR_SRC_DATA = "ERR_SRC_DATA"
ERR_SRC_TOO_LARGE = "ERR_SRC_TOO_LARGE"
ERR_EXP_NO_MODE = "ERR_EXP_NO_MODE"
ERR_EXP_FORMAT = "ERR_EXP_FORMAT"
ERR_EXP_GEOM_INVALID = "ERR_EXP_GEOM_INVALID"
ERR_EXP_DECIMATED_OVERFLOW = "ERR_EXP_DECIMATED_OVERFLOW"
ERR_PROTO_VERSION = "ERR_PROTO_VERSION"
ERR_INTERNAL = "ERR_INTERNAL"

WARN_SRC_TRUNCATED = "WARN_SRC_TRUNCATED"
WARN_ROBOTS_UNKNOWN = "WARN_ROBOTS_UNKNOWN"
WARN_RENDER_UNAVAILABLE = "WARN_RENDER_UNAVAILABLE"
WARN_SRC_LOW_CONFIDENCE = "WARN_SRC_LOW_CONFIDENCE"
WARN_QUAT_NORM = "WARN_QUAT_NORM"
WARN_MODEL_FALLBACK = "WARN_MODEL_FALLBACK"
WARN_FRAME_INVALID = "WARN_FRAME_INVALID"
WARN_VIZ_PERF = "WARN_VIZ_PERF"
WARN_PROTO_VERSION = "WARN_PROTO_VERSION"
WARN_EXP_DECIMATED = "WARN_EXP_DECIMATED"
WARN_EXP_TIME_GAP = "WARN_EXP_STATIC_ONLY"
WARN_EXP_STATIC_ONLY = "WARN_EXP_STATIC_ONLY"
WARN_GEOM_DEGENERATE = "WARN_GEOM_DEGENERATE"
WARN_SRC_TS_WRAP = "WARN_SRC_TS_WRAP"
WARN_EXP_DECIMATED_OVERFLOW = "WARN_EXP_DECIMATED_OVERFLOW"

ERROR_EXIT_CODES: dict[str, int] = {
    ERR_RESEARCH_PARAM: 1,
    ERR_URL_REJECTED: 1,
    ERR_NET_TIMEOUT: 3,
    ERR_NET_HTTP: 3,
    ERR_NET_PARSE: 3,
    ERR_SRC_ALL_FAILED: 2,
    ERR_SUM_CITATION: 3,
    ERR_FS_WRITE: 4,
    ERR_FS_NOSPACE: 4,
    ERR_AGT_MISSING: 3,
    ERR_AGT_VERSION_MISMATCH: 3,
    ERR_AGT_EXAMPLE_STALE: 3,
    ERR_AGT_SECRET: 3,
    ERR_VIZ_NO_SOURCE: 1,
    ERR_VIZ_BUILD: 4,
    ERR_SRC_CONNECT: 2,
    ERR_SRC_UNREACHABLE: 2,
    ERR_SRC_NO_FRAME: 2,
    ERR_SRC_DATA: 3,
    ERR_SRC_TOO_LARGE: 1,
    ERR_EXP_NO_MODE: 1,
    ERR_EXP_FORMAT: 1,
    ERR_EXP_GEOM_INVALID: 2,
    ERR_EXP_DECIMATED_OVERFLOW: 3,
    ERR_PROTO_VERSION: 3,
    ERR_INTERNAL: 4,
}

_SEVERITY_ORDER = {4: 0, 2: 1, 1: 2, 3: 3}


def exit_code_for(code: str) -> int:
    if code in ERROR_EXIT_CODES:
        return ERROR_EXIT_CODES[code]
    return 3 if code.startswith("WARN_") else 4


def aggregate_exit_code(codes: Iterable[str]) -> int:
    """按 4 > 2 > 1 > 3 取最严重者；无错误无告警为 0。"""
    codes = [c for c in codes if c]
    if not codes:
        return 0
    exits = {exit_code_for(c) for c in codes}
    return min(exits, key=lambda e: _SEVERITY_ORDER.get(e, 99))


class AcpError(Exception):
    code = ERR_INTERNAL
    exit_code = 4

    def __init__(self, message: str, detail: str = "", code: str | None = None) -> None:
        super().__init__(message)
        self.message = message
        self.detail = detail
        if code:
            self.code = code
        self.exit_code = exit_code_for(self.code)


class InvalidParamError(AcpError):
    code = ERR_RESEARCH_PARAM
    exit_code = 1


class UrlRejectedError(InvalidParamError):
    code = ERR_URL_REJECTED


class SourceUnavailableError(AcpError):
    code = ERR_SRC_ALL_FAILED
    exit_code = 2


class FrameInvalidError(AcpError):
    code = ERR_SRC_DATA
    exit_code = 3


class QuatDegenerateError(FrameInvalidError):
    pass


class SourceDataError(AcpError):
    code = ERR_SRC_DATA
    exit_code = 3


class NetTimeoutError(AcpError):
    code = ERR_NET_TIMEOUT
    exit_code = 3


class NetHttpError(AcpError):
    code = ERR_NET_HTTP
    exit_code = 3


class NetParseError(AcpError):
    code = ERR_NET_PARSE
    exit_code = 3


class GeomInvalidError(SourceUnavailableError):
    code = ERR_EXP_GEOM_INVALID


class ModelUnsupportedError(InvalidParamError):
    code = ERR_EXP_FORMAT


class ModelInvalidError(SourceUnavailableError):
    code = ERR_EXP_GEOM_INVALID


class FsWriteError(AcpError):
    code = ERR_FS_WRITE
    exit_code = 4


class FsNoSpaceError(AcpError):
    code = ERR_FS_NOSPACE
    exit_code = 4


class VizBuildError(AcpError):
    code = ERR_VIZ_BUILD
    exit_code = 4


class CitationError(AcpError):
    code = ERR_SUM_CITATION
    exit_code = 3


class AgentsDocError(AcpError):
    code = ERR_AGT_MISSING
    exit_code = 3