"""统一结果对象 TaskResult 与单行 JSON 序列化。"""

from __future__ import annotations

import json
from dataclasses import dataclass

from acp.core.errors import aggregate_exit_code, exit_code_for
from acp.core.types import (
    ArtifactRef,
    Capability,
    ErrorInfo,
    Metrics,
    Status,
    StepMetric,
    WarningInfo,
)


@dataclass(frozen=True, slots=True)
class TaskResult:
    task_id: str
    capability: Capability
    status: Status
    exit_code: int
    artifacts: tuple[ArtifactRef, ...] = ()
    warnings: tuple[WarningInfo, ...] = ()
    errors: tuple[ErrorInfo, ...] = ()
    metrics: Metrics = Metrics()
    degraded: tuple[str, ...] = ()

    @staticmethod
    def build(
        task_id: str,
        capability: Capability,
        artifacts: tuple[ArtifactRef, ...] = (),
        warnings: tuple[WarningInfo, ...] = (),
        errors: tuple[ErrorInfo, ...] = (),
        metrics: Metrics = Metrics(),
        degraded: tuple[str, ...] = (),
    ) -> "TaskResult":
        codes = [e.code for e in errors] + [w.code for w in warnings]
        code = aggregate_exit_code(codes)
        if code == 0:
            status: Status = "ok"
        elif code in (1, 2, 4):
            status = "failed"
        else:
            status = "partial"
        return TaskResult(
            task_id=task_id,
            capability=capability,
            status=status,
            exit_code=code,
            artifacts=artifacts,
            warnings=warnings,
            errors=errors,
            metrics=metrics,
            degraded=degraded,
        )

    def to_dict(self) -> dict[str, object]:
        return {
            "schema_version": "1.0",
            "task_id": self.task_id,
            "capability": self.capability,
            "status": self.status,
            "exit_code": self.exit_code,
            "artifacts": [
                {"path": a.path, "kind": a.kind, "size_bytes": a.size_bytes, "checksum": a.checksum}
                for a in self.artifacts
            ],
            "warnings": [{"code": w.code, "message": w.message, "location": w.location} for w in self.warnings],
            "errors": [{"code": e.code, "message": e.message, "detail": e.detail} for e in self.errors],
            "metrics": {
                "elapsed_ms": self.metrics.elapsed_ms,
                "frame_count": self.metrics.frame_count,
                "source_count": self.metrics.source_count,
                "steps": [{"name": s.name, "elapsed_ms": s.elapsed_ms} for s in self.metrics.steps],
                "details": {k: v for k, v in self.metrics.details},
            },
            "degraded": list(self.degraded),
        }

    def to_json_line(self) -> str:
        return json.dumps(self.to_dict(), ensure_ascii=False, separators=(",", ":"))

    def summary_text(self) -> str:
        lines = [
            f"[{self.status}] {self.capability} task={self.task_id} exit={self.exit_code}",
        ]
        if self.metrics.frame_count:
            lines.append(f"frames={self.metrics.frame_count} sources={self.metrics.source_count} elapsed={self.metrics.elapsed_ms}ms")
        for a in self.artifacts:
            lines.append(f"artifact: {a.path} ({a.size_bytes} bytes)")
        for w in self.warnings:
            lines.append(f"warn: {w.code} {w.message}")
        for e in self.errors:
            lines.append(f"error: {e.code} {e.message}")
        if self.degraded:
            lines.append("degraded: " + ", ".join(self.degraded))
        return "\n".join(lines)


def warning(code: str, message: str, location: str = "") -> WarningInfo:
    return WarningInfo(code=code, message=message, location=location)


def error(code: str, message: str, detail: str = "") -> ErrorInfo:
    return ErrorInfo(code=code, message=message, detail=detail)


def step(name: str, elapsed_ms: int) -> StepMetric:
    return StepMetric(name=name, elapsed_ms=elapsed_ms)


__all__ = ["TaskResult", "warning", "error", "step", "exit_code_for"]