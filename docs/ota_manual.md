# OTA 升级与烧录手册

> 适用固件：1.1.0+（分区布局版本 2）
> 硬件：ESP32-S3R8 + 16MB Flash + 8MB OPI PSRAM + BNO055
> 烧录口：板载原生 USB（USB-Serial-JTAG，GPIO19/20），必须使用数据线

## 1. 首次迁移（单 app → 双 app，必须 USB）

> OTA 不能自己完成分区表迁移。首次启用 OTA 必须整片擦除并重新烧录。

### 1.1 迁移前备份

1. 旧固件正常启动后，浏览器打开设备页面，下载需要的 `/log` 与 `/csv`。
2. 串口执行 `wifi apinfo` 记录 AP 密码，`cal status` 记录校准等级。
3. 记录 WiFi SSID/密码（迁移后 NVS 保留，但整片擦除会清空，见下）。

### 1.2 进入下载模式

板上的两个按键：

- **BOOT**（可能标 `IO0`）
- **EN**（可能标 `RST` / `RESET`）

操作：

1. USB 数据线接板子的原生 USB 口。
2. **按住 BOOT 不松**。
3. 点按一次 **EN**，松开 EN。
4. 保持 BOOT 约 1 秒后松开。
5. 设备管理器出现新的 USB 串口/COM 口。

### 1.3 烧录

```powershell
cd <仓库根目录>

# 整片擦除（会清空 NVS 配置、校准、LittleFS 记录）
pio run -e esp32-s3-devkitc-1 -t erase

# 烧录 bootloader + 分区表 + app0
pio run -e esp32-s3-devkitc-1 -t upload

# 烧录网页资源到新的 storage 分区
python tools\gzip_assets.py
pio run -e esp32-s3-devkitc-1 -t uploadfs
```

烧录完成后按一下 **EN** 复位。

### 1.4 迁移后

- 串口 115200 查看启动横幅与 `READY`。
- 首次启动 LittleFS 会重建，旧日志/CSV 不可恢复（迁移前已备份）。
- 重新配网（无凭据自动进入 AP `ESP32-IMU-XXXX`，密码用 `wifi apinfo` 查看）。
- 重新校准 IMU 并执行 `cal save`。校准数据在 NVS，整片擦除后丢失。

## 2. 日常 USB 烧录

设备已有正常固件时：

```powershell
pio run -e esp32-s3-devkitc-1
pio run -e esp32-s3-devkitc-1 -t upload
pio device monitor -b 115200
```

`upload` 失败时再使用 BOOT+EN 手动序列。

## 3. Web OTA（推荐生产升级）

1. 浏览器打开 `http://<设备IP>/ota`。
2. 选择 `firmware.bin`。
3. 输入目标版本 `MAJOR.MINOR.PATCH`（例如 `1.2.0`，默认从文件名解析）。
4. 确认布局版本为 `2`。
5. 勾选确认，点击“开始升级”。
6. 页面显示上传进度；上传完成后设备执行校验、切换分区并重启。
7. 重启后 60 秒内完成健康确认，状态变为 `valid`；失败自动回滚。

要求：

- 电池供电时电压 ≥3.45V；USB 供电豁免。
- 镜像 ≤2.75MB（当前约 0.95MB）。
- 默认拒绝降级与同版本重复升级。
- 升级过程中不要断电、不要关闭页面。

## 4. ArduinoOTA（局域网开发）

1. 串口执行 `ota status` 查看主机名（`esp32-imu-xxxx`）与端口 3232。
2. 串口执行 `ota password show confirm` 查看密码。
3. 使用 PlatformIO 的 espota 或 Arduino IDE 网络端口上传。
4. 该通道无法携带版本/布局元信息，生产升级请优先使用 Web OTA。

## 5. 回滚

### 5.1 自动回滚

- 新固件重启后 60 秒内未通过健康判据（配置/IMU/首帧/堆内存/存储）→ 自动切回上一版本并重启。
- 连续 3 次未确认（`attempts > 3`）→ 自动回滚。
- 回滚目标无效 → 进入安全模式，仅串口/USB 可用，需 USB 重烧。

### 5.2 手动回滚

串口：

```text
ota rollback confirm
```

Web：`/ota` 页面点击“回滚并重启”，二次确认。

回滚只切换 otadata，不修改 WiFi 凭据、校准、配置与日志。

## 6. 变砖恢复

如果设备无法启动：

1. 断开 USB，等待 3 秒。
2. 按住 BOOT，插入 USB。
3. 点按 EN，松开 EN，1 秒后松开 BOOT。
4. 执行：

```powershell
pio run -e esp32-s3-devkitc-1 -t erase
pio run -e esp32-s3-devkitc-1 -t upload
pio run -e esp32-s3-devkitc-1 -t uploadfs
```

恢复后重新配网与校准。

## 7. OTA 故障码

| 码 | 含义 | 处理 |
|----|------|------|
| E-OTA-01 | OTA 关闭/未联网/安全模式 | 联网后 `ota enable` |
| E-OTA-02 | 镜像非法（非 0xE9/芯片不符/截断） | 确认上传的是 `firmware.bin` |
| E-OTA-03 | 镜像超过 2.75MB | 检查构建产物 |
| E-OTA-04 | 版本非法/降级/同版本 | 输入更高版本号 |
| E-OTA-05 | `esp_ota_end` 校验失败 | 重新构建并上传 |
| E-OTA-06 | 写入/分区/NVS 失败 | 检查 Flash/重试 |
| E-OTA-07 | 传输超时/断连/取消 | 检查 WiFi，重试 |
| E-OTA-08 | 会话冲突 | 等待当前升级结束 |
| E-OTA-09 | 低电 | 接 USB 或充电后重试 |
| E-OTA-10 | 健康确认失败/自动回滚 | 查看串口日志，修复新固件 |
| E-OTA-11 | Token/密码错误 | 刷新页面重新获取 Token |
| E-OTA-12 | 布局版本不匹配 | 需 USB 重烧分区表 |
| E-OTA-13 | 回滚目标无效 | 进入安全模式，USB 重烧 |

## 8. 已知限制

- 内置 WebServer 单线程：上传期间 `/api/v1/ota/status` 不可达，进度由浏览器上传进度合成。
- ArduinoOTA 通道无法校验版本/布局，防降级仅 Web 通道生效。
- OTA 不更新网页资源；前端变更需 USB `uploadfs`。
- 首次启用 OTA 必须 USB 整片重烧，不能靠 OTA 自身完成。