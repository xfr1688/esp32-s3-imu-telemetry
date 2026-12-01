#!/usr/bin/env python3
"""OTA 分区与镜像大小门禁（PlatformIO post 脚本，也可独立运行）。

检查：
- 分区表连续、无重叠、总和精确 16MiB
- app0/app1 等大且 subtype 为 ota_0/ota_1
- storage >= 9.5 MiB
- firmware.bin 大小 1 ~ 2,883,584 B
- 输出 SHA-256（全量 + 前 8 位）
"""
import hashlib
import os
import sys

try:
    Import("env")  # type: ignore  # PlatformIO post script
    ROOT = env.subst("$PROJECT_DIR")  # noqa: F821
    IS_PIO = True
except Exception:
    ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    IS_PIO = False

PARTITIONS = os.path.join(ROOT, "partitions_16mb.csv")
IMAGE_MAX = 2883584
FLASH_TOTAL = 0x1000000
STORAGE_MIN = 0x980000


def parse_partitions(path):
    rows = []
    with open(path, "r", encoding="utf-8") as f:
        for lineno, raw in enumerate(f, start=1):
            line = raw.strip()
            if not line or line.startswith("#"):
                continue
            parts = [p.strip() for p in line.split(",")]
            if len(parts) < 5:
                raise ValueError(f"line {lineno}: need at least 5 fields")
            name, ptype, subtype, offset, size = parts[:5]
            rows.append({
                "name": name,
                "type": ptype,
                "subtype": subtype,
                "offset": int(offset, 0),
                "size": int(size, 0),
                "line": lineno,
            })
    return rows


def validate_partitions(rows):
    errors = []
    if not rows:
        return ["empty partition table"]
    cursor = 0
    for row in rows:
        if row["offset"] < cursor:
            errors.append(f"{row['name']}: overlaps previous partition")
        if row["offset"] % 0x10000 != 0 and row["name"] != "nvs" and row["name"] != "otadata" and row["name"] != "phy_init":
            errors.append(f"{row['name']}: offset 0x{row['offset']:X} not 64KB aligned")
        cursor = row["offset"] + row["size"]

    if cursor != FLASH_TOTAL:
        errors.append(f"partition sum 0x{cursor:X} != 0x{FLASH_TOTAL:X}")

    apps = [r for r in rows if r["type"] == "app"]
    if len(apps) != 2:
        errors.append(f"expect 2 app partitions, got {len(apps)}")
    else:
        if apps[0]["size"] != apps[1]["size"]:
            errors.append("app0/app1 size mismatch")
        if apps[0]["subtype"] != "ota_0" or apps[1]["subtype"] != "ota_1":
            errors.append("app subtype must be ota_0/ota_1")

    storage = [r for r in rows if r["type"] == "data" and r["subtype"] in ("spiffs", "littlefs")]
    if len(storage) != 1:
        errors.append(f"expect 1 storage partition, got {len(storage)}")
    elif storage[0]["size"] < STORAGE_MIN:
        errors.append(f"storage 0x{storage[0]['size']:X} < 0x{STORAGE_MIN:X}")

    return errors


def validate_image(build_dir):
    image = os.path.join(build_dir, "firmware.bin")
    if not os.path.isfile(image):
        return [f"firmware.bin not found: {image}"], None
    size = os.path.getsize(image)
    errors = []
    if size <= 0:
        errors.append("firmware.bin is empty")
    if size > IMAGE_MAX:
        errors.append(f"firmware {size} B > limit {IMAGE_MAX} B")
    digest = hashlib.sha256()
    with open(image, "rb") as f:
        for block in iter(lambda: f.read(65536), b""):
            digest.update(block)
    return errors, (size, digest.hexdigest())


def report(rows, image_info):
    print("[ota_size_check] partition table:")
    for r in rows:
        print(f"  {r['name']:8s} {r['type']:5s} {r['subtype']:7s} "
              f"0x{r['offset']:08X} 0x{r['size']:08X}")
    if image_info:
        size, sha = image_info
        print(f"[ota_size_check] firmware.bin = {size} B, max = {IMAGE_MAX} B, "
              f"free = {IMAGE_MAX - size} B")
        print(f"[ota_size_check] sha256 = {sha}")
        print(f"[ota_size_check] sha8   = {sha[:8]}")


def run(build_dir):
    try:
        rows = parse_partitions(PARTITIONS)
    except Exception as exc:
        print(f"[ota_size_check] partition parse error: {exc}", file=sys.stderr)
        return 1
    errors = validate_partitions(rows)
    image_errors, image_info = validate_image(build_dir)
    errors.extend(image_errors)
    report(rows, image_info)
    if errors:
        for e in errors:
            print(f"[ota_size_check] ERROR: {e}", file=sys.stderr)

        return 1
    print("[ota_size_check] OK")
    return 0


def find_build_dir():
    candidates = [
        os.path.join(ROOT, ".pio", "build", "esp32-s3-devkitc-1"),
        os.path.join(ROOT, ".pio", "build", "esp32-s3-devkitc-1-ci"),
    ]
    for c in candidates:
        if os.path.isdir(c):
            return c
    return candidates[0]


if IS_PIO:
    def _post_check(target, source, env):
        return run(env.subst("$BUILD_DIR"))

    env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", _post_check)  # noqa: F821
elif __name__ == "__main__":
    sys.exit(run(find_build_dir()))