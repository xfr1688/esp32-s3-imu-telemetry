#!/usr/bin/env python3
"""64 字节二进制约遥测帧解析工具（仅标准库）。

用法：
  python tools/bin_parser.py --udp 4210
  python tools/bin_parser.py --file capture.bin
"""
import argparse
import socket
import struct
import sys

MAGIC = 0x5AA5
FRAME_LEN = 64


def sum16(data):
    return sum(data) & 0xFFFF


def parse(buf):
    if len(buf) < FRAME_LEN:
        return None, "short frame"
    magic, version, ftype, plen = struct.unpack_from("<HBBH", buf, 0)
    if magic != MAGIC:
        return None, f"bad magic 0x{magic:04X}"
    if version != 1:
        return None, f"bad version {version}"
    if ftype != 1:
        return None, f"not telemetry type {ftype}"
    if plen != 56:
        return None, f"bad payload len {plen}"
    expect = sum16(buf[:6 + plen])
    got = struct.unpack_from("<H", buf, 6 + plen)[0]
    if expect != got:
        return None, f"checksum {got:04X} != {expect:04X}"

    p = 6
    seq, ts = struct.unpack_from("<II", buf, p)
    h = struct.unpack_from("<H", buf, p + 8)[0] / 100.0
    r = struct.unpack_from("<h", buf, p + 10)[0] / 100.0
    pitch = struct.unpack_from("<h", buf, p + 12)[0] / 100.0
    q = struct.unpack_from("<4h", buf, p + 14)
    quat = [v / 10000.0 for v in q]
    lin = [v / 1000.0 for v in struct.unpack_from("<3h", buf, p + 22)]
    grav = [v / 1000.0 for v in struct.unpack_from("<3h", buf, p + 28)]
    gyro = [v / 100.0 for v in struct.unpack_from("<3i", buf, p + 34)]
    temp = struct.unpack_from("<h", buf, p + 46)[0] / 100.0
    calib = struct.unpack_from("<H", buf, p + 48)[0]
    bat_mv = struct.unpack_from("<H", buf, p + 50)[0]
    bat_pct = buf[p + 52]
    imu_state = buf[p + 53]
    motion = buf[p + 54]
    flags = buf[p + 55]
    return {
        "seq": seq,
        "ts": ts,
        "h": h,
        "r": r,
        "p": pitch,
        "quat": quat,
        "lin": lin,
        "grav": grav,
        "gyro": gyro,
        "temp": temp,
        "cal": [(calib >> 12) & 3, (calib >> 8) & 3, (calib >> 4) & 3, calib & 3],
        "bat_mv": bat_mv,
        "bat_pct": bat_pct,
        "imu": imu_state,
        "motion": motion,
        "flags": flags,
    }, None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--udp", type=int)
    ap.add_argument("--file")
    args = ap.parse_args()

    if args.file:
        with open(args.file, "rb") as f:
            data = f.read()
        for off in range(0, len(data) - FRAME_LEN + 1, FRAME_LEN):
            frame, err = parse(data[off:off + FRAME_LEN])
            print(frame if frame else err)
        return

    if not args.udp:
        ap.error("need --udp PORT or --file PATH")

    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(("0.0.0.0", args.udp))
    s.sendto(b'{"type":"subscribe_req","msg_id":1,"rate":50}', ("127.0.0.1", args.udp))
    print(f"[bin_parser] UDP :{args.udp}")
    count = 0
    errors = 0
    try:
        while True:
            buf, _ = s.recvfrom(4096)
            frame, err = parse(buf)
            if err:
                errors += 1
                print("[error]", err)
                continue
            count += 1
            if count % 50 == 1:
                print(frame)
    except KeyboardInterrupt:
        print(f"[summary] frames={count} errors={errors}")
    finally:
        s.close()


if __name__ == "__main__":
    main()