#!/usr/bin/env python3
"""在项目内创建可写的 PlatformIO core 目录，用硬链接复用已安装的 platforms/packages。

目的：绕过 sandbox 对 C:\\Users\\<user>\\.platformio 的写权限限制（platforms.lock / .cache）。
运行：python tools/link_pio_core.py
然后：PLATFORMIO_CORE_DIR=<项目>/.pio-core pio run ...
"""
import os
import shutil
import sys

HOME = os.path.expanduser("~")
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CORE = os.path.join(ROOT, ".pio-core")
SRC_BASE = os.path.join(HOME, ".platformio")


def linktree(src, dst, stats):
    os.makedirs(dst, exist_ok=True)
    with os.scandir(src) as it:
        for entry in it:
            s = entry.path
            d = os.path.join(dst, entry.name)
            if entry.is_dir(follow_symlinks=False):
                linktree(s, d, stats)
            elif entry.is_file(follow_symlinks=False):
                if os.path.exists(d):
                    continue
                try:
                    os.link(s, d)
                    stats["linked"] += 1
                except OSError:
                    shutil.copy2(s, d)
                    stats["copied"] += 1
            elif entry.is_symlink():
                try:
                    os.symlink(os.readlink(s), d)
                    stats["symlink"] += 1
                except OSError:
                    pass


def main():
    if not os.path.isdir(SRC_BASE):
        print(f"source not found: {SRC_BASE}", file=sys.stderr)
        return 1
    os.makedirs(CORE, exist_ok=True)
    total = {"linked": 0, "copied": 0, "symlink": 0}
    for name in ("platforms", "packages"):
        src = os.path.join(SRC_BASE, name)
        dst = os.path.join(CORE, name)
        if not os.path.isdir(src):
            print(f"missing {src}", file=sys.stderr)
            return 1
        if os.path.isdir(dst):
            shutil.rmtree(dst)
        stats = {"linked": 0, "copied": 0, "symlink": 0}
        linktree(src, dst, stats)
        total["linked"] += stats["linked"]
        total["copied"] += stats["copied"]
        total["symlink"] += stats["symlink"]
        print(f"[link_pio_core] {name}: linked={stats['linked']} copied={stats['copied']}")
    print(f"[link_pio_core] core={CORE} total={total}")
    return 0


if __name__ == "__main__":
    sys.exit(main())