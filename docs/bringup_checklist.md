# 上电冒烟检查表（T-30）

> 板号：__________　固件：1.1.0　构建时间：__________　测试日期：__________

## A. 编译前配置核对

| # | 核对项 | 正确值 | 结果 |
|---|-------|--------|------|
| 1 | 开发板 | esp32-s3-devkitc-1 | ☐ |
| 2 | Arduino Core | 2.x / 3.x | ☐ |
| 3 | PSRAM | qio_opi → 启动显示 8MB | ☐ |
| 4 | Flash | 16MB | ☐ |
| 5 | 分区表 | app0/app1 各3MB + storage 9.875MB | ☐ |
| 6 | USB CDC On Boot | 1 | ☐ |
| 7 | USB Mode | 1 | ☐ |
| 8 | Flash Mode | QIO 80MHz | ☐ |
| 9 | 天线 | 外接天线已连接 | ☐ |
| 10 | 供电 | 电池 ≥3.4V 或 USB | ☐ |
| 11 | 引脚禁区 | 未引用 GPIO33~38/19/20 | ☐ |
| 12 | 依赖 | 无第三方库 | ☐ |

## B. 烧录顺序

1. `pio run -e esp32-s3-devkitc-1`（零警告）
2. 首次迁移：`pio run -e esp32-s3-devkitc-1 -t erase`
3. `pio run -e esp32-s3-devkitc-1 -t upload`
4. `python tools/gzip_assets.py && pio run -e esp32-s3-devkitc-1 -t uploadfs`
5. 复位并打开 115200 串口

## C. 上电逐项检查

| 步骤 | 操作 | 串口预期 | 灯语预期 | Web/IP 预期 | 结果 |
|------|------|---------|---------|------------|------|
| 1 | 上电 | `==== ESP32-S3 IMU NODE ====`、`fw=1.1.0`、`flash=16MB psram=8MB` | 全灭→红→绿→蓝→白 | — | ☐ |
| 2 | 阶段日志 | `STAGE self_test`→`STAGE imu_init`→`STAGE net_init` | — | — | ☐ |
| 3 | 首帧 | ≤5s 输出 first frame；`diag` 显示 `hard_reset=yes chip=0xA0 mode=0x0C` | 黄慢闪→暗绿 | — | ☐ |
| 4 | READY | 仅一行 `READY ip=... port=4210 proto=json` | 未联网蓝慢闪 | — | ☐ |
| 5 | 浏览器 | — | — | 3s 首屏，曲线/3D 有数据 | ☐ |
| 6 | `status`/`diag` | 字段完整、单位明确 | — | 面板一致 | ☐ |
| 7 | 旋转 90° | 欧拉角连续 | — | 3D 同向 | ☐ |
| 8 | 短按 BOOT | `KEY action=short result=ok` | 短亮反馈 | 上报切换 | ☐ |
| 9 | 双击 BOOT | `KEY action=double` | 短亮反馈 | 协议切换 | ☐ |
| 10 | 长按 3s 松手 | `长按已识别` + cal save | 黄呼吸 | 校准等级 | ☐ |
| 11 | 长按 8s | 清除凭据并重启 | 快闪 3 次 | 热点出现 | ☐ |
| 12 | 手机配网 | `保存成功，正在连接` | 蓝快闪→暗绿 | 30s 内联网 | ☐ |
| 13 | PC 收 UDP | `udp <ip> 4210` 后收到帧 | 不变 | `imu_listener.py` | ☐ |
| 14 | PC 收 TCP | `tcp 4211` 后 1s 内数据 | 不变 | 第三客户端被拒 | ☐ |
| 15 | 切 BIN | 64B 帧 magic `A5 5A` | 不变 | 页面协议 bin | ☐ |
| 16 | 低电模拟 | 3.45V 15s 内 WARN | 橙慢闪 | 电压更新 | ☐ |
| 17 | 断 AP 10s | 30s 内恢复 | 蓝慢闪→暗绿 | 页面重连 | ☐ |
| 18 | 拔 SDA 3s | ≤5s 恢复，seq 连续 | 红呼吸→暗绿 | IMU 恢复 | ☐ |
| 19 | 连续 30min | 无重启、堆稳定、CSV 可解析 | 稳定 | 曲线稳定 | ☐ |

## D. OTA 检查（双 app 迁移后）

| 步骤 | 操作 | 预期 | 结果 |
|------|------|------|------|
| 1 | 首次迁移 | `erase` → `upload` → `uploadfs`，重启后 `fw=1.1.0`、`layout=2` | ☐ |
| 2 | `ota status` | `active=ota_0`、`rollback=no`、`max=2883584` | ☐ |
| 3 | 打开 `/ota` | 页面显示固件/分区/上限，静态资源正常 | ☐ |
| 4 | Web 上传新 `firmware.bin` | 进度到 100%，设备重启，`state=pending_verify` | ☐ |
| 5 | 等待 60s | `state=valid`，`ota status` 显示 `last=success`，`rollback=yes` | ☐ |
| 6 | `ota rollback confirm` | 切回上一版本重启，WiFi/校准保留 | ☐ |
| 7 | ArduinoOTA | `espota` 上传成功，60s 内确认 | ☐ |

## E. 判定

19 步 + OTA 7 步全部通过 → 记为“硬件一次跑通”。任一项失败按现象回对应模块修复，并重跑完整 C/D 表。