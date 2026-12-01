# ESP32-S3R8 九轴 IMU 姿态遥测节点

基于 **ESP32-S3R8 + BNO055** 的九轴姿态遥测固件，功能覆盖：

- BNO055 寄存器级自研驱动（硬复位 10ms + 650ms，CHIP_ID 校验，NDOF 模式，热恢复）
- 100Hz 采集 + 单槽邮箱 + 1~100Hz 可配置上报
- WiFi STA 自动重连（1/2/4/8/16/30s 退避）+ 无凭据自动进入 AP 配网（DNS 劫持）
- UDP / TCP 双通道回传，JSON 与 64 字节二进制帧
- 内置 Web 页面：实时曲线、四元数 3D 姿态、状态面板、控制区（无 CDN 依赖）
- RGB 共阳极灯语（绿/蓝硬限幅 50%）、电池 ADC 三点校准与三级低电策略
- BOOT 按键短按/双击/长按/超长按
- USB CDC + UART0 双串口 CLI（status/diag/配置/校准/日志/深睡等）
- LittleFS 环形日志（3×512KB）与 CSV 记录（6×1MB）
- 局域网 OTA：Web 上传 `.bin` + ArduinoOTA 3232，双 app 分区、60s 健康确认与失败回滚
- 看门狗、故障码、安全模式、待机与深睡

## 1. 构建环境

- PlatformIO（推荐）或 Arduino IDE 2.x
- Arduino-ESP32 Core 2.x / 3.x（代码通过条件编译兼容 LEDC 新旧 API）
- 开发板：`esp32-s3-devkitc-1`
- 关键构建选项：
  - Flash：16MB，QIO 80MHz
  - PSRAM：OPI（`board_build.arduino.memory_type = qio_opi`）
  - USB CDC On Boot：Enabled
  - 分区表：`partitions_16mb.csv`（app0/app1 各 3MB + LittleFS 9.875MB，布局版本 2）

## 2. 构建与烧录

```bash
# 编译（零警告）
pio run -e esp32-s3-devkitc-1

# 烧录固件（首次从旧单 app 布局迁移时先执行 pio run -t erase）
pio run -e esp32-s3-devkitc-1 -t upload

# 生成前端 gzip 并烧录文件系统（首次与前端变更后）
python tools/gzip_assets.py
pio run -e esp32-s3-devkitc-1 -t uploadfs

# 串口监控
pio device monitor -b 115200
```

首次空片烧录：按住 BOOT → 按一下 EN → 松开 BOOT → 上传。

## 3. 首次上电流程

1. 串口输出启动横幅与 `STAGE self_test/imu_init/net_init`。
2. 无 WiFi 凭据时自动进入配网：热点 `ESP32-IMU-XXXX`，密码用 `wifi apinfo` 查询（或串口首次启动日志）。
3. 手机连接热点后访问 `192.168.4.1`（或自动弹出）提交 SSID/密码。
4. 联网后串口输出 `READY ip=... port=4210 proto=json mode=sta`。
5. 浏览器访问该 IP 打开可视化页面。

## 4. 默认参数

| 项 | 默认值 |
|----|--------|
| 上报频率 | 50Hz |
| 协议 | JSON |
| UDP | 关闭（`udp <ip> <port>` 开启） |
| TCP | 关闭（`tcp <port>` 开启） |
| 记录 | 关闭，10Hz |
| 低电阈值 | 3.50V / 临界 3.30V / 关机 3.20V |
| 自动待机 | 5 分钟无活动 |

## 5. 串口命令

输入 `help` 查看全部命令。常用：

```
status / diag
rate 50
proto json|bin
udp 192.168.1.100 4210
tcp 4211
link on|off
wifi set <ssid> <pass>
wifi status / wifi apinfo / wifi ap on|off
cal status / cal save / cal restore confirm
bat / bat cal <mv> <raw> x3 / bat clear
log level info / log list / log export 0 / log clear
fs info / fs format confirm
record on|off|status
ota status / ota info / ota enable / ota disable
ota password / ota password <new> / ota password show confirm
ota cancel / ota rollback confirm
sleep 60 / sleep off
reboot confirm
factory reset confirm
```

## 6. OTA 升级

前置：首次启用 OTA 必须 USB 整片擦除并烧录双 app 分区表（`pio run -t erase`），完成后才能使用 OTA。迁移会清空 NVS 配置与 LittleFS 记录，请先备份。

### 6.1 Web OTA

1. 浏览器打开 `http://<设备IP>/ota`。
2. 选择 `firmware.bin`，填写目标版本（如 `1.2.0`），布局版本保持 `2`。
3. 勾选确认并上传。设备校验、切换分区、重启，60 秒内健康确认；失败自动回滚。

### 6.2 ArduinoOTA

- 主机名：`esp32-imu-xxxx`（`ota status` 查看）
- 端口：`3232`
- 密码：`ota password show confirm` 查看
- 该通道不校验版本/布局，生产升级优先用 Web。

### 6.3 回滚

```text
ota rollback confirm
```

或 Web `/ota` 页面点击“回滚并重启”。回滚只切换 otadata，不影响 WiFi/校准/日志。

详细按键序列、变砖恢复与错误码见 `docs/ota_manual.md`。

## 8. 上行工具

```bash
python tools/imu_listener.py --udp 4210
python tools/imu_listener.py --tcp 192.168.1.23 4211 --csv out.csv
python tools/bin_parser.py --udp 4210
python tools/validate_csv.py ./csv
python tools/soak_test.py --udp 4210 --duration 3600
python tools/ota_size_check.py
```

若 PlatformIO 报 `.platformio` 无写权限（platforms.lock/.cache）：

```bash
python tools/link_pio_core.py
PLATFORMIO_CORE_DIR=.pio-core pio run -e esp32-s3-devkitc-1
```

### Python 依赖

`tools/` 基础脚本（监听、二进制解析、CSV 校验、烤机、OTA 体积检查）仅用 Python 标准库。`tools/acp` 能力包的下列库为**可选**，未安装时对应功能自动降级，不影响基础使用；清单见 `requirements-optional.txt`。

| 可选库 | 启用功能 |
|--------|----------|
| requests | HTTP 抓取连接池 |
| lxml / bs4 | HTML/XML 解析增强 |
| numpy | 姿态解算加速 |
| trimesh | 网格交叉校验 |
| jsonschema | 产物 schema 校验 |
| playwright | 动态页面无头渲染（需另装浏览器内核） |

## 9. 上电冒烟检查

详见 `docs/bringup_checklist.md`。关键预期：

- 启动灯效：红→绿→蓝→白各 300ms
- 首帧 ≤5s
- 正常联网：暗绿常亮
- 配网：蓝快闪 5Hz
- 低电：橙慢闪
- IMU 故障：红呼吸

## 10. 设计取舍说明

- 为最大化“一次跑通”概率，Web 服务使用 Arduino Core 内置 `WebServer` + 100ms 轮询 `/api/v1/live`，替代设计文档中的 ESPAsyncWebServer/WebSocket，避免第三方库与 Core 3.x 的兼容风险；接口路径与前端功能保持不变。
- BNO055 使用自研寄存器驱动，不依赖 Adafruit 库。
- 出站 JSON 手写拼装，入站 JSON 使用轻量字段解析，工程零第三方库依赖。
- OTA 采用双 app（各 3MB）+ otadata，CSV 从 8 个降到 6 个；首次启用必须 USB 整片重烧。
- 内置 WebServer 单线程：上传期间 `/api/v1/ota/status` 不可达，进度由浏览器合成；ArduinoOTA 通道无写入钩子，防降级仅 Web 通道生效。

## 11. 目录

```
include/   模块头文件
src/       模块实现与 main.cpp
data/www/  前端页面（构建时生成 .gz）
tools/     主机侧工具、OTA 门禁与资源压缩脚本
docs/      协议说明、上电检查表与 OTA 手册
```