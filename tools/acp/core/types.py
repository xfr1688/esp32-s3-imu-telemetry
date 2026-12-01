"""跨模块契约类型：冻结数据类 + 扩展点 Protocol。"""

from __future__ import annotations

from dataclasses import dataclass
from datetime import datetime
from typing import Iterable, Literal, Protocol, runtime_checkable

Vec3 = tuple[float, float, float]
TimeBase = Literal["device_ts", "receive_ts"]
QuatSource = Literal["device", "euler_fallback"]
ImuState = Literal["OK", "CALIBRATING", "DEGRADED", "UNKNOWN"]
BreakReason = Literal["none", "time_gap", "time_base_change"]
Confidence = Literal["high", "medium", "low"]
RestrictedReason = Literal["robots", "auth", "error", "render_needed", "captcha"]
RenderMode = Literal["auto", "static", "browser"]
ExportMode = Literal["stl_snapshot", "stl_trajectory", "gltf_animation"]
StlFormat = Literal["binary", "ascii"]
Capability = Literal["web_research", "attitude_3d"]
Status = Literal["ok", "partial", "failed"]
TargetKind = Literal["url", "keyword"]


@dataclass(frozen=True, slots=True)
class Quat:
    w: float
    x: float
    y: float
    z: float

    def as_tuple(self) -> tuple[float, float, float, float]:
        return (self.w, self.x, self.y, self.z)


@dataclass(frozen=True, slots=True)
class Euler:
    h: float
    r: float
    p: float


@dataclass(frozen=True, slots=True)
class CalLevels:
    sys: int
    gyro: int
    acc: int
    mag: int

    def as_tuple(self) -> tuple[int, int, int, int]:
        return (self.sys, self.gyro, self.acc, self.mag)


@dataclass(frozen=True, slots=True)
class Battery:
    volts: float
    percent: int | None = None


@dataclass(frozen=True, slots=True)
class AttitudeFrame:
    seq: int
    ts_ms: int
    time_base: TimeBase
    quat: Quat
    euler: Euler
    cal: CalLevels
    imu_state: ImuState
    flags: int
    battery: Battery | None
    quat_source: QuatSource
    device_id: str = "unknown"


@dataclass(frozen=True, slots=True)
class InvalidSample:
    index: int
    reason: str
    detail: str


@dataclass(frozen=True, slots=True)
class Segment:
    start_index: int
    end_index: int
    break_reason: BreakReason


@dataclass(frozen=True, slots=True)
class AttitudeSequence:
    device_id: str
    time_base: TimeBase
    duration_ms: int
    gap_count: int
    invalid_samples: tuple[InvalidSample, ...]
    segments: tuple[Segment, ...]
    frames: tuple[AttitudeFrame, ...]

    @property
    def frame_count(self) -> int:
        return len(self.frames)

    @property
    def sample_rate_hz(self) -> float:
        if self.duration_ms <= 0 or self.frame_count < 2:
            return 0.0
        return (self.frame_count - 1) * 1000.0 / self.duration_ms


@dataclass(frozen=True, slots=True)
class Triangle:
    a: Vec3
    b: Vec3
    c: Vec3


@dataclass(frozen=True, slots=True)
class ModelProfile:
    name: str
    units: Literal["mm"]
    dimensions_mm: Vec3
    origin: Vec3
    triangles: tuple[Triangle, ...]


@dataclass(frozen=True, slots=True)
class ExportArtifact:
    mode: ExportMode
    unit: Literal["mm", "m"]
    frame_count: int
    size_bytes: int
    checksum: str
    path: str = ""


@dataclass(frozen=True, slots=True)
class Target:
    kind: TargetKind
    value: str


@dataclass(frozen=True, slots=True)
class ResearchTask:
    task_id: str
    intent: str
    targets: tuple[Target, ...]
    max_sources: int
    min_sources: int
    time_range: tuple[str, str] | None
    language: str | None
    render_mode: RenderMode
    rate_limit: float
    out_dir: str


@dataclass(frozen=True, slots=True)
class SourceRef:
    source_id: str
    url: str
    title: str
    fetched_at: datetime
    published_at: datetime | None
    confidence: Confidence
    restricted_reason: RestrictedReason | None
    domain: str
    excerpt_count: int
    merged_from: tuple[str, ...] = ()


@dataclass(frozen=True, slots=True)
class Excerpt:
    source_id: str
    paragraph_index: int
    text: str


@dataclass(frozen=True, slots=True)
class KeyFinding:
    text: str
    citations: tuple[str, ...]


@dataclass(frozen=True, slots=True)
class Conflict:
    parameter: str
    values: tuple[str, ...]
    citations: tuple[str, ...]


@dataclass(frozen=True, slots=True)
class Unverified:
    text: str
    reason: str


@dataclass(frozen=True, slots=True)
class SourceStats:
    valid: int
    restricted: int
    merged: int
    below_minimum: bool


@dataclass(frozen=True, slots=True)
class BriefDocument:
    generated_at: datetime
    key_findings: tuple[KeyFinding, ...]
    unverified: tuple[Unverified, ...]
    conflicts: tuple[Conflict, ...]
    limitations: tuple[str, ...]
    markdown: str = ""
    sources_json: str = ""
    warnings: tuple[str, ...] = ()


@dataclass(frozen=True, slots=True)
class ExtractedDoc:
    url: str
    title: str
    text: str
    paragraphs: tuple[str, ...]
    published_at: datetime | None
    published_tz: str | None
    domain: str
    encoding: str
    status_code: int
    restricted_reason: RestrictedReason | None = None


@dataclass(frozen=True, slots=True)
class SourceSpec:
    kind: Literal["udp", "tcp", "http", "csv", "jsonl", "demo"]
    udp_port: int = 4210
    tcp_host: str = "127.0.0.1"
    tcp_port: int = 4211
    http_url: str = ""
    file: str = ""
    limit_frames: int = 0
    duration_s: float = 0.0
    timeout_s: float = 5.0
    from_ts: int | None = None
    to_ts: int | None = None


@dataclass(frozen=True, slots=True)
class ArtifactRef:
    path: str
    kind: str
    size_bytes: int
    checksum: str


@dataclass(frozen=True, slots=True)
class WarningInfo:
    code: str
    message: str
    location: str = ""


@dataclass(frozen=True, slots=True)
class ErrorInfo:
    code: str
    message: str
    detail: str = ""


@dataclass(frozen=True, slots=True)
class StepMetric:
    name: str
    elapsed_ms: int


@dataclass(frozen=True, slots=True)
class Metrics:
    elapsed_ms: int = 0
    frame_count: int = 0
    source_count: int = 0
    steps: tuple[StepMetric, ...] = ()
    details: tuple[tuple[str, str], ...] = ()


@runtime_checkable
class FrameSource(Protocol):
    def open(self) -> None: ...

    def read(self) -> Iterable[AttitudeFrame]: ...

    def close(self) -> None: ...


@runtime_checkable
class Extractor(Protocol):
    def extract(self, body: bytes, url: str, ctype: str = "") -> ExtractedDoc: ...


@runtime_checkable
class Renderer(Protocol):
    available: bool

    def render(self, url: str, timeout_s: float) -> bytes: ...


@runtime_checkable
class Exporter(Protocol):
    def export(self, seq: AttitudeSequence, profile: ModelProfile, opts: object) -> ExportArtifact: ...