"""CLI 入口：research / viz / export / selfcheck 四子命令。"""

from __future__ import annotations

import argparse
import sys
import time
import traceback
from datetime import datetime, timezone
from pathlib import Path

from acp.core.config import DEFAULTS
from acp.core.errors import AcpError, InvalidParamError
from acp.core.result import TaskResult, error
from acp.core.types import ErrorInfo, Metrics
from acp.export.pipeline import MODES, run_export
from acp.research.pipeline import run_research
from acp.research.task import RENDER_MODES
from acp.selfcheck import run_selfcheck
from acp.viz.pipeline import run_viz


class AcpArgumentParser(argparse.ArgumentParser):
    def error(self, message: str):  # type: ignore[override]
        raise InvalidParamError(f"参数非法：{message}", "cli")


def _port(value: str) -> int:
    try:
        port = int(value)
    except ValueError as exc:
        raise argparse.ArgumentTypeError("端口需为整数") from exc
    if not 1 <= port <= 65535:
        raise argparse.ArgumentTypeError("端口需在 1~65535")
    return port


def build_parser() -> AcpArgumentParser:
    parser = AcpArgumentParser(prog="acp.py", description="智能体外设能力包：联网检索 + 姿态 3D 建模")
    sub = parser.add_subparsers(dest="command", required=True)

    research = sub.add_parser("research", help="执行一次检索任务")
    research.add_argument("--task-id")
    research.add_argument("--intent")
    research.add_argument("--url", action="append")
    research.add_argument("--keyword", action="append")
    research.add_argument("--max-sources", type=int)
    research.add_argument("--min-sources", type=int)
    research.add_argument("--from", dest="from_date")
    research.add_argument("--to", dest="to_date")
    research.add_argument("--language", choices=("zh", "en"))
    research.add_argument("--render", choices=tuple(sorted(RENDER_MODES)), dest="render_mode")
    research.add_argument("--rate", type=float)
    research.add_argument("--out-dir", default="artifacts/research")
    research.add_argument("--timeout", type=float)
    research.add_argument("--json", action="store_true")

    viz = sub.add_parser("viz", help="生成单文件 3D 页面")
    viz.add_argument("--source", choices=("udp", "tcp", "http", "csv", "jsonl", "demo"))
    viz.add_argument("--udp-port", type=_port, default=4210)
    viz.add_argument("--tcp-host", default="127.0.0.1")
    viz.add_argument("--tcp-port", type=_port, default=4211)
    viz.add_argument("--http-url", default="")
    viz.add_argument("--file", default="")
    viz.add_argument("--model", default="cube")
    viz.add_argument("--model-scale", type=float, default=1.0)
    viz.add_argument("--out", default="artifacts/viz/attitude.html")
    viz.add_argument("--frames", type=int, default=0)
    viz.add_argument("--duration", type=float, default=3.0)
    viz.add_argument("--speed", type=float, default=1.0)
    viz.add_argument("--loop", action="store_true")
    viz.add_argument("--from", dest="from_ts", type=int)
    viz.add_argument("--to", dest="to_ts", type=int)
    viz.add_argument("--json", action="store_true")

    export = sub.add_parser("export", help="导出 STL / GLB")
    export.add_argument("--mode", choices=MODES)
    export.add_argument("--source", choices=("udp", "tcp", "http", "csv", "jsonl", "demo"))
    export.add_argument("--udp-port", type=_port, default=4210)
    export.add_argument("--tcp-host", default="127.0.0.1")
    export.add_argument("--tcp-port", type=_port, default=4211)
    export.add_argument("--http-url", default="")
    export.add_argument("--file", default="")
    export.add_argument("--model", default="cube")
    export.add_argument("--model-scale", type=float, default=1.0)
    export.add_argument("--at")
    export.add_argument("--tube-mm", type=float, default=float(DEFAULTS["tube_diameter_mm"]))
    export.add_argument("--max-fps", type=int, default=100)
    export.add_argument("--out-dir", default="artifacts/exports")
    export.add_argument("--frames", type=int, default=0)
    export.add_argument("--duration", type=float, default=3.0)
    export.add_argument("--from", dest="from_ts", type=int)
    export.add_argument("--to", dest="to_ts", type=int)
    export.add_argument("--json", action="store_true")

    selfcheck = sub.add_parser("selfcheck", help="校验 AGENTS.md 与版本一致性")
    selfcheck.add_argument("--agents", default="AGENTS.md")
    selfcheck.add_argument("--json", action="store_true")

    return parser


def _known_options(parser: AcpArgumentParser) -> dict[str, set[str]]:
    options: dict[str, set[str]] = {}
    for action in parser._actions:  # noqa: SLF001
        if isinstance(action, argparse._SubParsersAction):  # noqa: SLF001
            for name, sub_parser in action.choices.items():
                options[name] = {opt for a in sub_parser._actions for opt in a.option_strings}  # noqa: SLF001
    return options


def _handle_selfcheck(ns) -> TaskResult:
    errors, _warnings = run_selfcheck(ns.agents, _known_options(build_parser()))
    mapped = tuple(error(c.code, f"{c.name} 未通过", c.detail) for c in errors)
    return TaskResult.build(
        task_id="selfcheck",
        capability="attitude_3d",
        errors=mapped,
        metrics=Metrics(details=(("agents", str(Path(ns.agents))),)),
    )


def _handle_research(ns) -> TaskResult:
    raw = {
        "task_id": ns.task_id,
        "intent": ns.intent,
        "urls": ns.url or [],
        "keywords": ns.keyword or [],
        "max_sources": ns.max_sources,
        "min_sources": ns.min_sources,
        "from": ns.from_date,
        "to": ns.to_date,
        "language": ns.language,
        "render_mode": ns.render_mode,
        "rate": ns.rate,
    }
    return run_research(raw, out_dir=ns.out_dir)


HANDLERS = {
    "research": _handle_research,
    "viz": run_viz,
    "export": run_export,
    "selfcheck": _handle_selfcheck,
}


def _capability_for(command: str) -> str:
    return "web_research" if command == "research" else "attitude_3d"


def _emit(result: TaskResult, json_mode: bool) -> None:
    if json_mode:
        sys.stdout.write(result.to_json_line() + "\n")
    sys.stderr.write(result.summary_text() + "\n")


def main(argv: list[str] | None = None) -> int:
    argv = list(sys.argv[1:] if argv is None else argv)
    command = next((a for a in argv if not a.startswith("-")), "unknown")
    json_mode = "--json" in argv
    started = time.perf_counter()
    try:
        ns = build_parser().parse_args(argv)
        handler = HANDLERS[ns.command]
        result = handler(ns)
    except AcpError as exc:
        result = TaskResult.build(
            task_id=_fallback_task_id(command),
            capability=_capability_for(command),  # type: ignore[arg-type]
            errors=(error(exc.code, exc.message, exc.detail),),
        )
    except Exception as exc:  # noqa: BLE001 - 兜底转内部错误
        stack = traceback.format_exc()
        log_path = _write_stack(stack)
        result = TaskResult.build(
            task_id=_fallback_task_id(command),
            capability=_capability_for(command),  # type: ignore[arg-type]
            errors=(error("ERR_INTERNAL", f"未预期异常：{exc}", f"stack={log_path}"),),
            metrics=Metrics(elapsed_ms=int((time.perf_counter() - started) * 1000)),
        )
    _emit(result, json_mode)
    return result.exit_code


def _fallback_task_id(command: str) -> str:
    return f"{command}-{datetime.now(timezone.utc).strftime('%Y%m%d%H%M%S')}"


def _write_stack(stack: str) -> Path:
    directory = Path("artifacts") / "logs"
    directory.mkdir(parents=True, exist_ok=True)
    path = directory / f"internal-{datetime.now(timezone.utc).strftime('%Y%m%d-%H%M%S')}.log"
    path.write_text(stack, encoding="utf-8")
    return path