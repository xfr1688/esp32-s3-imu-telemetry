"""六类数据源：udp/tcp/http/csv/jsonl/demo（只读接入）。"""

from __future__ import annotations

import csv
import json
import math
import os
import socket
import urllib.request
from pathlib import Path
from typing import Iterable, Iterator, MutableSequence

from acp.attitude import demo, frame as frmod
from acp.core.errors import FrameInvalidError, SourceDataError, SourceUnavailableError
from acp.core.types import AttitudeFrame, Battery, CalLevels, Euler, FrameSource, SourceSpec, WarningInfo

SUBSCRIBE = b'{"type":"subscribe_req","msg_id":1,"rate":50}'
CSV_ALIASES = {
    "ts": ("ts", "timestamp_ms", "timestamp"),
    "seq": ("seq",),
    "h": ("h", "heading"),
    "r": ("r", "roll"),
    "p": ("p", "pitch"),
    "qw": ("qw",),
    "qx": ("qx",),
    "qy": ("qy",),
    "qz": ("qz",),
    "cal_sys": ("cal_sys", "calib_sys", "cal"),
    "vbat": ("vbat", "voltage", "bat_v"),
}
MAX_CSV_BYTES = 1024 * 1024 * 1024


class _BaseSource:
    def __init__(self, spec: SourceSpec) -> None:
        self.spec = spec
        self.warnings: MutableSequence[WarningInfo] = []

    def open(self) -> None:  # pragma: no cover - 子类实现
        raise NotImplementedError

    def read(self) -> Iterable[AttitudeFrame]:  # pragma: no cover
        raise NotImplementedError

    def close(self) -> None:  # pragma: no cover
        pass

    def _limits(self) -> tuple[int, float]:
        limit = self.spec.limit_frames
        duration = self.spec.duration_s if self.spec.duration_s > 0 else (0.0 if limit else 5.0)
        return limit, duration


class DemoSource(_BaseSource):
    def open(self) -> None:
        return None

    def read(self) -> Iterator[AttitudeFrame]:
        frames = demo.generate_frames()
        limit, _ = self._limits()
        count = 0
        for item in frames:
            if limit and count >= limit:
                break
            count += 1
            yield item


class CsvSource(_BaseSource):
    def open(self) -> None:
        path = Path(self.spec.file)
        if not path.exists():
            raise SourceUnavailableError(f"CSV 文件不存在：{path}", str(path))
        size = path.stat().st_size
        if size > MAX_CSV_BYTES and self.spec.from_ts is None and self.spec.to_ts is None:
            raise SourceDataError("CSV 超过 1GB 且未指定 --from/--to", str(path))

    def read(self) -> Iterator[AttitudeFrame]:
        path = Path(self.spec.file)
        with path.open("r", encoding="utf-8", errors="replace", newline="") as fh:
            reader = csv.DictReader(fh)
            if reader.fieldnames is None:
                raise SourceDataError("CSV 无表头", str(path))
            mapping = _resolve_columns(reader.fieldnames)
            last_ts: int | None = None
            for line_no, raw in enumerate(reader, start=2):
                record = {k: (raw.get(v) or "").strip() for k, v in mapping.items()}
                try:
                    item = _row_to_frame(record)
                except (KeyError, ValueError, FrameInvalidError) as exc:
                    self.warnings.append(
                        WarningInfo(code="WARN_FRAME_INVALID", message=f"跳过坏行：{exc}", location=f"line={line_no}")
                    )
                    continue
                if last_ts is not None and item.ts_ms <= last_ts:
                    self.warnings.append(
                        WarningInfo(code="WARN_FRAME_INVALID", message="跳过非单调 ts 行", location=f"line={line_no}")
                    )
                    continue
                if self.spec.from_ts is not None and item.ts_ms < self.spec.from_ts:
                    continue
                if self.spec.to_ts is not None and item.ts_ms > self.spec.to_ts:
                    continue
                last_ts = item.ts_ms
                if item.battery is None:
                    self.warnings.append(
                        WarningInfo(code="WARN_FRAME_INVALID", message="vbat 为 0 或缺失，电压视为未知", location=f"line={line_no}")
                    )
                yield item


class JsonlSource(_BaseSource):
    def open(self) -> None:
        if not Path(self.spec.file).exists():
            raise SourceUnavailableError(f"JSONL 文件不存在：{self.spec.file}", self.spec.file)

    def read(self) -> Iterator[AttitudeFrame]:
        with Path(self.spec.file).open("r", encoding="utf-8", errors="replace") as fh:
            for line_no, line in enumerate(fh, start=1):
                line = line.strip()
                if not line:
                    continue
                try:
                    obj = json.loads(line)
                    item = frmod.parse_json_frame(obj, self.warnings)
                except (json.JSONDecodeError, FrameInvalidError, KeyError, TypeError) as exc:
                    self.warnings.append(
                        WarningInfo(code="WARN_FRAME_INVALID", message=f"跳过坏行：{exc}", location=f"line={line_no}")
                    )
                    continue
                yield item


def _resolve_columns(fieldnames: list[str]) -> dict[str, str]:
    lowered = {name.lower().strip(): name for name in fieldnames if name}
    mapping: dict[str, str] = {}
    for canonical, aliases in CSV_ALIASES.items():
        for alias in aliases:
            if alias in lowered:
                mapping[canonical] = lowered[alias]
                break
    missing = [k for k in ("seq", "ts", "h", "r", "p") if k not in mapping]
    if missing:
        raise SourceDataError(f"CSV 表头缺少字段：{','.join(missing)}", ",".join(fieldnames))
    return mapping


def _row_to_frame(record: dict[str, str]) -> AttitudeFrame:
    seq = int(float(record["seq"]))
    ts = int(float(record["ts"]))
    h = float(record["h"])
    r = float(record["r"])
    p = float(record["p"])
    if not (-180.0 <= r <= 180.0 and -180.0 <= p <= 180.0) or not (0.0 <= h < 360.0):
        raise FrameInvalidError("欧拉角越界", "out_of_range")
    if all(k in record and record[k] for k in ("qw", "qx", "qy", "qz")):
        from acp.core.types import Quat
        from acp.attitude.quat import normalize_quat, euler_to_quat

        quat, _warned = normalize_quat(
            Quat(float(record["qw"]), float(record["qx"]), float(record["qy"]), float(record["qz"]))
        )
        source = "device"
    else:
        from acp.attitude.quat import euler_to_quat

        quat = euler_to_quat(h, r, p)
        source = "euler_fallback"
    cal_sys = int(float(record.get("cal_sys") or 0))
    vbat_raw = record.get("vbat")
    battery = None
    if vbat_raw:
        volts = float(vbat_raw)
        if 3.0 <= volts <= 4.4:
            battery = Battery(volts=volts)
    if not math.isfinite(h):
        raise FrameInvalidError("NaN 欧拉角", "nan")
    return AttitudeFrame(
        seq=seq,
        ts_ms=ts,
        time_base="device_ts",
        quat=quat,
        euler=Euler(h=h, r=r, p=p),
        cal=CalLevels(sys=cal_sys, gyro=0, acc=0, mag=0),
        imu_state="UNKNOWN",
        flags=0,
        battery=battery,
        quat_source=source,  # type: ignore[arg-type]
        device_id="csv",
    )


class UdpSource(_BaseSource):
    def __init__(self, spec: SourceSpec) -> None:
        super().__init__(spec)
        self._sock: socket.socket | None = None

    def open(self) -> None:
        try:
            sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            sock.bind(("0.0.0.0", self.spec.udp_port))
            sock.settimeout(self.spec.timeout_s)
            sock.sendto(SUBSCRIBE, ("127.0.0.1", self.spec.udp_port))
            self._sock = sock
        except OSError as exc:
            raise SourceUnavailableError(f"UDP 端口 {self.spec.udp_port} 不可用", str(exc)) from exc

    def read(self) -> Iterator[AttitudeFrame]:
        assert self._sock is not None
        limit, duration = self._limits()
        start = 0.0
        count = 0
        while True:
            import time

            try:
                buf, _addr = self._sock.recvfrom(4096)
            except socket.timeout:
                if count == 0:
                    raise SourceUnavailableError("UDP 建连后超时无数据", f"port={self.spec.udp_port}")
                return
            elapsed = time.monotonic() - start
            for part in buf.split(b"\n"):
                part = part.strip()
                if not part:
                    continue
                try:
                    item = frmod.parse_json_frame(json.loads(part.decode("utf-8")), self.warnings)
                except (json.JSONDecodeError, FrameInvalidError, UnicodeDecodeError) as exc:
                    self.warnings.append(WarningInfo(code="WARN_FRAME_INVALID", message=str(exc)))
                    continue
                count += 1
                yield item
                if limit and count >= limit:
                    return
                if duration and elapsed >= duration:
                    return

    def close(self) -> None:
        if self._sock is not None:
            self._sock.close()
            self._sock = None


class TcpSource(_BaseSource):
    def __init__(self, spec: SourceSpec) -> None:
        super().__init__(spec)
        self._sock: socket.socket | None = None
        self._buffer = b""

    def open(self) -> None:
        try:
            sock = socket.create_connection((self.spec.tcp_host, self.spec.tcp_port), timeout=self.spec.timeout_s)
            sock.sendall(SUBSCRIBE)
            sock.settimeout(self.spec.timeout_s)
            self._sock = sock
        except OSError as exc:
            raise SourceUnavailableError(f"TCP {self.spec.tcp_host}:{self.spec.tcp_port} 不可达", str(exc)) from exc

    def read(self) -> Iterator[AttitudeFrame]:
        import time

        assert self._sock is not None
        limit, duration = self._limits()
        start = time.monotonic()
        count = 0
        while True:
            try:
                chunk = self._sock.recv(4096)
            except socket.timeout:
                if count == 0:
                    raise SourceUnavailableError("TCP 建连后超时无数据", f"{self.spec.tcp_host}:{self.spec.tcp_port}")
                return
            if not chunk:
                return
            self._buffer += chunk
            while b"\n" in self._buffer:
                line, self._buffer = self._buffer.split(b"\n", 1)
                line = line.strip()
                if not line:
                    continue
                try:
                    item = frmod.parse_json_frame(json.loads(line.decode("utf-8")), self.warnings)
                except (json.JSONDecodeError, FrameInvalidError, UnicodeDecodeError) as exc:
                    self.warnings.append(WarningInfo(code="WARN_FRAME_INVALID", message=str(exc)))
                    continue
                count += 1
                yield item
                if limit and count >= limit:
                    return
                if duration and time.monotonic() - start >= duration:
                    return

    def close(self) -> None:
        if self._sock is not None:
            self._sock.close()
            self._sock = None


class HttpSource(_BaseSource):
    def open(self) -> None:
        if not self.spec.http_url:
            raise SourceUnavailableError("缺少 --http-url", "http")

    def read(self) -> Iterator[AttitudeFrame]:
        import time

        limit, duration = self._limits()
        start = time.monotonic()
        count = 0
        stale = 0
        last: AttitudeFrame | None = None
        while True:
            try:
                with urllib.request.urlopen(self.spec.http_url, timeout=5.0) as resp:
                    payload = json.loads(resp.read(1024 * 256).decode("utf-8"))
            except (OSError, ValueError) as exc:
                stale += 1
                if last is None and stale >= 3:
                    raise SourceUnavailableError("HTTP 轮询失败", str(exc)) from exc
                payload = None
            if payload:
                if payload.get("ready") is False:
                    stale += 1
                    if payload.get("last"):
                        last = self._coerce(payload["last"], last)
                else:
                    last = self._coerce(payload, last)
                if last is not None and (count == 0 or stale == 0):
                    count += 1
                    yield last
                    if limit and count >= limit:
                        return
                    if duration and time.monotonic() - start >= duration:
                        return
            time.sleep(0.1)

    def _coerce(self, payload: dict, last: AttitudeFrame | None) -> AttitudeFrame | None:
        body = payload if "attitude" in payload else payload.get("frame", payload)
        if not isinstance(body, dict) or "attitude" not in body:
            return last
        body = dict(body)
        body.setdefault("type", "telemetry")
        body.setdefault("version", 1)
        body.setdefault("device_id", "http")
        try:
            return frmod.parse_json_frame(body, self.warnings)
        except FrameInvalidError as exc:
            self.warnings.append(WarningInfo(code="WARN_FRAME_INVALID", message=str(exc)))
            return last

    def close(self) -> None:
        return None


SOURCE_FACTORIES = {
    "udp": UdpSource,
    "tcp": TcpSource,
    "http": HttpSource,
    "csv": CsvSource,
    "jsonl": JsonlSource,
    "demo": DemoSource,
}


def open_source(spec: SourceSpec) -> FrameSource:
    try:
        factory = SOURCE_FACTORIES[spec.kind]
    except KeyError as exc:
        raise SourceUnavailableError(f"未知数据源 {spec.kind}", spec.kind) from exc
    source = factory(spec)
    source.open()
    return source


def source_warnings(source: FrameSource) -> tuple[WarningInfo, ...]:
    return tuple(getattr(source, "warnings", ()))