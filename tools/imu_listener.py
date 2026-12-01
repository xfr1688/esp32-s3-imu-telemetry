#!/usr/bin/env python3
"""UDP/TCP JSON 遥测接收与校验工具（仅标准库）。

用法：
  python tools/imu_listener.py --udp 4210
  python tools/imu_listener.py --tcp 192.168.1.23 4211
  python tools/imu_listener.py --udp 4210 --csv out.csv
"""
import argparse
import json
import socket
import sys
import time


def validate(frame):
    required = ["proto", "version", "type", "device_id", "uptime_ms", "attitude"]
    for k in required:
        if k not in frame:
            return f"missing {k}"
    att = frame["attitude"]
    for k in ["seq", "ts", "h", "r", "p", "qw", "qx", "qy", "qz", "cal", "imu", "flags"]:
        if k not in att:
            return f"missing attitude.{k}"
    if not (0 <= att["h"] < 360):
        return "heading out of range"
    if not (-180 <= att["r"] <= 180 and -180 <= att["p"] <= 180):
        return "roll/pitch out of range"
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--udp", type=int)
    ap.add_argument("--tcp", nargs=2, metavar=("HOST", "PORT"))
    ap.add_argument("--csv")
    args = ap.parse_args()

    if not args.udp and not args.tcp:
        ap.error("need --udp PORT or --tcp HOST PORT")

    csv_f = None
    if args.csv:
        csv_f = open(args.csv, "w", encoding="utf-8")
        csv_f.write("seq,ts,h,r,p,qw,qx,qy,qz,cal_sys,vbat\n")

    if args.udp:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        s.bind(("0.0.0.0", args.udp))
        s.settimeout(1.0)
        print(f"[listener] UDP :{args.udp}")
        recv = lambda: s.recvfrom(4096)[0]
    else:
        host, port = args.tcp[0], int(args.tcp[1])
        s = socket.create_connection((host, port), timeout=5)
        s.sendall(b'{"type":"subscribe_req","msg_id":1,"rate":50}')
        s.settimeout(1.0)
        print(f"[listener] TCP {host}:{port}")
        recv = lambda: s.recv(4096)

    count = 0
    errors = 0
    last_seq = None
    gaps = 0
    window_start = time.time()
    window_count = 0

    try:
        while True:
            for line in []:
                pass
            try:
                raw = recv()
            except socket.timeout:
                continue
            if not raw:
                print("[listener] peer closed")
                break
            for part in raw.split(b"\n"):
                part = part.strip()
                if not part or not part.startswith(b"{"):
                    continue
                try:
                    frame = json.loads(part.decode("utf-8"))
                except Exception as exc:
                    errors += 1
                    print("[parse-error]", exc)
                    continue
                if frame.get("type") != "telemetry":
                    print("[frame]", frame.get("type"), frame)
                    continue
                err = validate(frame)
                if err:
                    errors += 1
                    print("[invalid]", err)
                    continue
                att = frame["attitude"]
                seq = att["seq"]
                if last_seq is not None and seq > last_seq + 1:
                    gaps += seq - last_seq - 1
                last_seq = seq
                count += 1
                window_count += 1
                if csv_f:
                    csv_f.write(
                        f"{seq},{att['ts']},{att['h']:.2f},{att['r']:.2f},{att['p']:.2f},"
                        f"{att['qw']:.4f},{att['qx']:.4f},{att['qy']:.4f},{att['qz']:.4f},"
                        f"{att['cal'][0]},0\n"
                    )
                now = time.time()
                if now - window_start >= 1.0:
                    print(
                        f"[1s] frames={window_count} seq={seq} h={att['h']:.1f} "
                        f"r={att['r']:.1f} p={att['p']:.1f} gaps={gaps} errors={errors}"
                    )
                    window_start = now
                    window_count = 0
    except KeyboardInterrupt:
        print("[listener] stopped")
    finally:
        if csv_f:
            csv_f.close()
        s.close()
        print(f"[summary] frames={count} gaps={gaps} errors={errors}")


if __name__ == "__main__":
    main()