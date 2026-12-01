#!/usr/bin/env python3
"""CSV 记录完整性校验（仅标准库）。

用法：
  python tools/validate_csv.py <dir-or-file> [...]
返回码 0 表示全部通过，非 0 表示存在错误。
"""
import os
import sys

HEADER = ("timestamp_ms,seq,heading,roll,pitch,qw,qx,qy,qz,ax,ay,az,gx,gy,gz,"
          "calib_sys,voltage")
COLS = len(HEADER.split(","))


def check_file(path):
    errors = []
    rows = 0
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        lines = f.read().splitlines()
    if not lines:
        return 0, []
    if lines[0] != HEADER:
        errors.append(("header", lines[0]))
    last_seq = None
    for idx, line in enumerate(lines[1:], start=2):
        if not line:
            continue
        parts = line.split(",")
        if len(parts) != COLS:
            errors.append((idx, f"columns={len(parts)}"))
            continue
        try:
            vals = [float(p) for p in parts]
        except ValueError:
            errors.append((idx, line))
            continue
        seq = int(vals[1])
        if last_seq is not None and seq != last_seq + 1:
            errors.append((idx, f"seq gap {last_seq}->{seq}"))
        last_seq = seq
        rows += 1
    return rows, errors


def main(argv):
    if not argv:
        print("usage: validate_csv.py <dir-or-file> [...]")
        return 2
    total_rows = 0
    total_errors = 0
    for arg in argv:
        paths = []
        if os.path.isdir(arg):
            for name in sorted(os.listdir(arg)):
                if name.endswith(".csv"):
                    paths.append(os.path.join(arg, name))
        else:
            paths.append(arg)
        for path in paths:
            rows, errors = check_file(path)
            total_rows += rows
            total_errors += len(errors)
            status = "OK" if not errors else f"FAIL ({len(errors)})"
            print(f"[{status}] {path}: rows={rows}")
            for line, msg in errors[:10]:
                print(f"   line {line}: {msg}")
    print(f"[summary] rows={total_rows} errors={total_errors}")
    return 0 if total_errors == 0 else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))