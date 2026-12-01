#!/usr/bin/env python3
"""预压缩 data/www 静态资源，供 LittleFS 服务端按 Accept-Encoding 返回 .gz。

可独立运行：python tools/gzip_assets.py
也可作为 PlatformIO extra_scripts 的 pre 脚本执行。
"""
import gzip
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WWW = os.path.join(ROOT, "data", "www")
EXTENSIONS = (".html", ".css", ".js", ".json", ".svg")
MAX_TOTAL = 256 * 1024


def build():
    if not os.path.isdir(WWW):
        print("[gzip_assets] data/www not found, skip")
        return 0
    total_raw = 0
    total_gz = 0
    count = 0
    for name in sorted(os.listdir(WWW)):
        path = os.path.join(WWW, name)
        if not os.path.isfile(path) or not name.endswith(EXTENSIONS):
            continue
        with open(path, "rb") as f:
            raw = f.read()
        gz_path = path + ".gz"
        with open(gz_path, "wb") as f:
            f.write(gzip.compress(raw, compresslevel=9, mtime=0))
        total_raw += len(raw)
        total_gz += os.path.getsize(gz_path)
        count += 1
        print(f"[gzip_assets] {name}: {len(raw)} -> {os.path.getsize(gz_path)} bytes")
    print(f"[gzip_assets] {count} files, raw={total_raw}, gzip={total_gz}")
    if total_raw > MAX_TOTAL:
        print("[gzip_assets] ERROR: assets exceed 256KB limit", file=sys.stderr)
        return 1
    return 0


try:
    Import("env")  # type: ignore  # PlatformIO pre script
    build()
except Exception:
    if __name__ == "__main__":
        sys.exit(build())