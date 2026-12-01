# 智能体外设能力包使用规范

> 能力包版本：v1.0.0　|　适用范围：本仓库主机侧工具（不改固件、只读接入）

## 1. 能力清单

| 能力 | 命令 | 说明 |
|------|------|------|
| `web_research` | `python tools/acp.py research` | 抓取显式给出的公开页面，产出五段式摘要与来源清单 |
| `attitude_3d` | `python tools/acp.py viz` | 由姿态序列生成单文件 3D 页面（离线双击可用） |
| `attitude_3d` | `python tools/acp.py export` | 导出 STL 快照/轨迹或 GLB 动画及 sidecar |
| 规范自检 | `python tools/acp.py selfcheck` | 校验本文件与命令行契约一致 |

## 2. 何时启用 / 何时禁用

启用：
- 需要为技术选型、协议参数、校准要求等收集公开资料，且已给出具体 URL 或关键词。
- 需要把陀螺仪/IMU 姿态序列转成可视化页面、STL 模型或 GLB 动画。
- 需要在无设备环境下用 `demo` 源回归渲染与导出链路。

禁用：
- 需要登录、付费墙、验证码绕过或抓取非公开数据的场景。
- 需要站内遍历、批量爬取整站或高并发抓取的场景（本能力包不做通用爬虫）。
- 需要对 CAD 做布尔运算、参数化建模或有限元分析的场景（不做通用 CAD）。
- 需要向设备下发控制、改配置、重启或 OTA 的场景（本能力包严格只读）。

## 3. 命令示例

```bash
# 联网检索（也可只用 --url 指定页面）
python tools/acp.py research --task-id bno055-cal-001 --intent "BNO055 NDOF 校准要求" --keyword "BNO055 calibration NDOF" --max-sources 5

# 离线演示页面
python tools/acp.py viz --source demo --out artifacts/viz/demo.html

# 用 CSV 记录生成页面（两套历史表头均可读取）
python tools/acp.py viz --source csv --file records/imu_000.csv --model devboard --out artifacts/viz/last.html

# STL 轨迹导出
python tools/acp.py export --mode stl_trajectory --source demo --model cube --tube-mm 2 --out-dir artifacts/exports

# GLB 动画导出
python tools/acp.py export --mode gltf_animation --source demo --out-dir artifacts/exports

# 规范自检
python tools/acp.py selfcheck
```

所有命令加 `--json` 时，stdout 只输出一行结果 JSON，stderr 输出人读摘要。

## 4. 输入输出与产物路径

输入：
- `--source` 取值 `udp/tcp/http/csv/jsonl/demo`；`csv/jsonl` 必须给 `--file`。
- 检索任务必须给 `--task-id` 与 `--intent`，并用 `--url` 或 `--keyword` 指定目标。
- 模型轮廓可用内置 `cube`/`devboard`，或外部 `.stl`/`.glb` 文件路径。

输出：
- 检索：`artifacts/research/<task_id>/brief.md`、`sources.json`、`run.jsonl`。
- 页面：`artifacts/viz/*.html`（单文件、无外链）。
- 导出：`artifacts/exports/<device>_<source>_<时间>_<mode>.stl|.glb` 与同名 `.meta.json`。
- 所有结果对象字段：`task_id/capability/status/exit_code/artifacts/warnings/errors/metrics/degraded`。

## 5. 限制与禁止行为

- 轴系固定为 `+X 前 / +Y 左 / +Z 上`（右手）；前向高亮一律绘制 `R·[1,0,0]`。
- 四元数在边界只归一化一次；模长偏差 >1% 记 `WARN_QUAT_NORM`。
- 抓取同域 ≤1 次/秒、并发 ≤2；超时 10s；重试最多 2 次；404/410 不重试；401/403 直接标受限。
- 正文超过 10MB 中止读取；抓取前检查 robots；遇验证码立即停止该来源。
- STL 单位 mm，顶点保留 0.01mm；轨迹管径 0.1~50mm；GLB 关键帧 ≥6 位小数、根节点 Rx(-90°)。
- 导出体积超限时先等间隔抽稀（保留首末帧），禁止截断尾部。
- 禁止在运行时自动安装依赖；禁止向设备发送任何控制类请求。
- 禁止在文档、日志与产物中写入凭据、绝对用户路径与内网地址。

## 6. 失败处理与产物留痕

| 退出码 | 含义 | 处理 |
|--------|------|------|
| 0 | 成功 | — |
| 1 | 参数非法 | 按提示补齐字段后重试 |
| 2 | 数据源不可用 | 检查设备/网络/文件或换来源 |
| 3 | 部分成功（有告警） | 查看 `warnings` 与页面/摘要中的告警 |
| 4 | 内部错误 | 查看 `artifacts/logs/` 堆栈与权限 |

- 错误码格式 `ERR_<域>_<原因>`，告警码格式 `WARN_<域>_<原因>`。
- 检索摘要即使零有效来源也会写出骨架，并标注“来源不足（有效 N 条）”。
- 单来源失败不扩散；失败原因写入 `run.jsonl` 与 `sources.json` 的 `restricted` 字段。
- 导出使用双文件原子事务：主产物与 sidecar 同时存在或同时不存在。
- 页面文件缺失 3D 运行库时进入 Canvas2D 降级模式并在面板显式标注。

## 维护约定

- 新增子命令或参数必须同步本章第 3 节示例与第 1 节能力清单。
- 能力包版本变更必须同步本文件“能力包版本”字段，否则 `selfcheck` 报 `ERR_AGT_VERSION_MISMATCH`。