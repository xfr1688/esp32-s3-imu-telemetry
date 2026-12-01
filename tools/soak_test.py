#!/usr/bin/env python3
"""长时间接收稳定性测试（仅标准库）。

用法：
  python tools/soak_test.py --udp 4210 --duration 3600 --report 60
"""
import argparse
import json
import socket
import time


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--udp", type=int, required=True)
    ap.add_argument("--duration", type=int, default=600, help="seconds")
    ap.add_argument("--report", type=int, default=60, help="report interval seconds")
    args = ap.parse_args()

    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(("0.0.0.0", args.udp))
    s.settimeout(1.0)

    start = time.time()
    last_report = start
    window = 0
    total = 0
    gaps = 0
    errors = 0
    restarts = 0
    last_seq = None
    last_uptime = None

    print(f"[soak] udp :{args.udp} duration={args.duration}s")
    try:
        while time.time() - start < args.duration:
            try:
                raw, _ = s.recvfrom(4096)
            except socket.timeout:
                continue
            try:
                frame = json.loads(raw.decode("utf-8"))
            except Exception:
                errors += 1
                continue
            if frame.get("type") != "telemetry":
                continue
            att = frame.get("attitude", {})
            seq = att.get("seq")
            uptime = frame.get("uptime_ms")
            if last_seq is not None and isinstance(seq, int) and seq > last_seq + 1:
                gaps += seq - last_seq - 1
            if last_seq is not None and isinstance(seq, int) and seq < last_seq:
                restarts += 1
            if last_uptime is not None and isinstance(uptime, int) and uptime < last_uptime:
                restarts += 1
            last_seq = seq
            last_uptime = uptime
            total += 1
            window += 1

            now = time.time()
            if now - last_report >= args.report:
                print(
                    f"[report] t={int(now - start)}s frames={total} "
                    f"rate={window / (now - last_report):.1f}Hz gaps={gaps} "
                    f"restarts={restarts} errors={errors} seq={seq}"
                )
                window = 0
                last_report = now
    except KeyboardInterrupt:
        pass
    finally:
        s.close()
    elapsed = max(1.0, time.time() - start)
    print(
        f"[summary] elapsed={elapsed:.0f}s frames={total} avg={total / elapsed:.1f}Hz "
        f"gaps={gaps} restarts={restarts} errors={errors}"
    )


if __name__ == "__main__":
    main()