# Pilot Kit Box

<p align="center">
  <strong>开源固件 · 便携式 AHRS 飞行辅助与航空态势感知设备 | Portable AHRS Flight Companion & Aviation Situational Awareness Box</strong><br>
  官方网站 / Website: <a href="https://air.club">air.club</a> ·
  贴片助手 / Assembly Assistant: <a href="https://pcb.pilotkit.app">pcb.pilotkit.app</a> ·
  烧板助手 / Web Flasher: <a href="https://updater.pilotkit.app">updater.pilotkit.app</a>
</p>

<p align="center">
  <img src="images/system-exploded.png?v=797f53a5ff1c" alt="Pilot Kit Box 整机爆炸图 / Exploded overview" width="100%">
</p>

<table>
  <tbody>
    <tr>
      <td width="50%"><img src="images/ui-4.3-pfd.png" alt="PFD primary flight display" width="100%"></td>
      <td width="50%"><img src="images/ui-4.3-map-en.png" alt="Offline vector aviation map" width="100%"></td>
    </tr>
    <tr>
      <td width="50%"><img src="images/ui-4.3-traffic-en.png" alt="360-degree traffic radar" width="100%"></td>
      <td width="50%"><img src="images/ui-4.3-airband-en.png" alt="Airband radio with recording playback" width="100%"></td>
    </tr>
    <tr>
      <td width="50%"><img src="images/ui-4.3-list-en.png" alt="Aircraft list" width="100%"></td>
      <td width="50%"><img src="images/ui-4.3-recordings-en.png" alt="Recordings page" width="100%"></td>
    </tr>
    <tr>
      <td width="50%"><img src="images/ui-4.3-diag-en.png" alt="Diagnostics page" width="100%"></td>
      <td width="50%"><img src="images/ui-4.3-menu-en.png" alt="Navigation menu" width="100%"></td>
    </tr>
  </tbody>
</table>

**Pilot Kit Box** 是一台面向飞行员、飞行学员与航空爱好者的便携式飞行辅助设备：基于 **ESP32-P4 4.3 寸触屏主机** + **6 层航空扩展板**，单机集成 **AHRS 人工地平仪、气压高度、GNSS 定位、1090 MHz ADS-B、978 MHz UAT、118–137 MHz 航空电台收听与录音、离线矢量航图、飞行计划导航、飞行轨迹记录与回放**，并支持通过 **BLE / Wi-Fi（GDL90 + mDNS）** 与兼容 EFB 及 [Pilot Kit](https://air.club) 联动。

> ## ⚠️ 安全与免责声明 / Safety Disclaimer
>
> 本设备及其固件为**辅助信息工具**，未取得任何适航认证（非 FAA / EASA / CAAC 认证设备），**不得用作主用或备用导航、飞行仪表或防撞依据**。一切飞行决策必须以认证机载设备、官方航图与空管指令为准，使用者自行承担全部风险。

---

## 新手 5 步从零做出一台 Pilot Kit Box V5

不管你有没有做过复杂的 6 层板，只要按下面 5 步顺序走，仓库和配套网页工具会带你从买料一路走到开机点亮：

| 步骤 | 要做什么 | 直接入口 |
|---|---|---|
| **第 1 步 · 打板与买料** | 下载 V5.3 纯 Gerber（6 层 + 树脂塞孔铜盖帽）与 SMT 贴片 CSV，按**完整一站式采购清单**买齐 PCB 全部 315 颗料 + 屏幕/电池/馈线/SD 卡 | [V5.3 完整采购清单（含非 PCB 配件）](hardware/expansion-board-v5/BOM_V5.3_COMPLETE.md)<br>[V5.3 制造包与制板参数](hardware/expansion-board-v5/README.md) |
| **第 2 步 · 补焊与核对** | 浏览器打开 **贴片助手**（选 `V5.3`，315 颗位号逐颗高亮、显示 1 脚方向与进度），配合高清 PDF 位号图补焊剩余器件与背面 `RT1` 测温电阻 | [贴片助手 pcb.pilotkit.app](https://pcb.pilotkit.app/)<br>[V5.3 位号装配图 PDF](hardware/expansion-board-v5/ASSEMBLY_MAP-V5.3-zh_CN.pdf) · [核对清单](hardware/expansion-board-v5/CHECKLIST-V5.3.pdf) |
| **第 3 步 · 打印外壳与装机** | 用 3D 打印机打好 V5 外壳（推荐 **方案 A 无托盘** + PETG），固定电池贴紧 `RT1`、装好 SMA 馈线与屏幕排针合板 | [V5 3D 外壳（3MF / STL / SCAD / STEP）](3d-case/v5/README.md) |
| **第 4 步 · 一键烧录点亮** | 接上电池或 5 V 电源，用 Chrome/Edge 打开 **烧板助手**（或从 GitHub Releases 下载预编译固件），依次刷入 ESP32-P4 → RP2040 → CC1312R（无需装任何编译器） | [烧板助手 updater.pilotkit.app](https://updater.pilotkit.app/)<br>[GitHub Releases 固件下载](https://github.com/naizhao/Pilot-Kit-Box/releases)<br>[V5 从零装机与三芯片首次烧录指南](docs/v5_quickstart-zh_CN.md) |
| **第 5 步 · 准备 SD 卡起飞** | 用仓库自带工具从免费 OSM 生成离线矢量地图 `.mbtiles` 与明文机型库 `pk_actdb.bin`，拷进 microSD 卡 Slot 0，开机完成 5 项验收 | [V5 新手上手指南 · SD 卡章节](docs/v5_quickstart-zh_CN.md#第五步准备-microsd-卡让离线矢量地图与航空数据亮起来)<br>[datafiles/README-zh_CN.md](datafiles/README-zh_CN.md) |

---

## 五代硬件全收录 / Five Hardware Generations

本仓库在统一主线上完整收录了 **V1–V5 五代硬件资料**（历史旧仓 `Pilot-Kit-Box-ESP32-P4` 已只读归档）：

![Pilot Kit Box 前四代扩展板](images/four-generations.png)

<p align="center">
  <img src="images/expansion-v5-top.png" alt="Pilot Kit Box 第五代扩展板" width="720"><br>
  <strong>V5 第五代六层集成扩展板（当前主推）</strong>
</p>

| 代际 | 目录入口 | EDA | 定位与公开内容 |
|---|---|---|---|
| **V5（主推）** | [`hardware/expansion-board-v5/`](hardware/expansion-board-v5/) | KiCad | **V5.3 完整制造与装配包**（纯 Gerber、full/max BOM+CPL、一站式采购清单、高清位号图 PDF、核对表、配套 3D 外壳 [`3d-case/v5/`](3d-case/v5/)）；KiCad 设计源不公开 |
| **V4（维护）** | [`hardware/expansion-board-v4/`](hardware/expansion-board-v4/) | KiCad | 封板基线 V4.12（含完整 KiCad 原理图/PCB 设计源、Gerber、BOM、装配图与 [`3d-case/v4/`](3d-case/v4/)） |
| **V3（归档）** | [`hardware/expansion-board-v3/`](hardware/expansion-board-v3/) | KiCad | 首代脱离外置 RTL-SDR 的集成扩展板（固件冻结在 `v0.9.0`） |
| **V2（归档）** | [`hardware/expansion-board-v2/`](hardware/expansion-board-v2/) | 嘉立创 EDA | 微雪 4.3 寸屏配套 RTL-SDR 镂空扩展板（纯净 Gerber、原理图、PCB 与渲染图） |
| **V1（归档）** | [`hardware/expansion-board-v1/`](hardware/expansion-board-v1/) | 嘉立创 EDA | 2.4 寸屏模块化载板原型（EasyEDA Pro 工程、原理图、PCB 与 3D 壳） |

---

## 固件版本与源码构建 / Firmware & Building from Source

不想自己编译环境可以直接去 **[烧板助手](https://updater.pilotkit.app/)** 或 **[GitHub Releases](https://github.com/naizhao/Pilot-Kit-Box/releases)** 下载编译好的各代固件：

- **`v5.x.y`** → V5 扩展板（ESP32-P4 初始化包 + 双槽 SD OTA raw app + RP2040 V5 UF2/bin + CC1312R 978 bin）
- **`v4.x.y`** → V4 扩展板（ESP32-P4 网页/factory 包 + RP2040 V4 UF2 + CC1312R bin）
- **`v0.9.z`** → V3 扩展板（冻结应急维护）

> ⚠️ **严禁跨代混刷**：不同代际引脚与 IMU 旋转角不同。构建固件时**请始终使用 `./firmware/build.sh`（不要直接裸调 `idf.py`）**：

```bash
# 1. 拉取仓库
git clone --recursive https://github.com/naizhao/Pilot-Kit-Box.git
cd Pilot-Kit-Box

# 2. 构建 ESP32-P4 主固件（需要 ESP-IDF v6.0.1；默认构建 V5）
./firmware/build.sh build            # V5（默认）
./firmware/build.sh flash monitor    # 自动识别 P4 串口并拒绝误刷 RP2040

# 显式构建旧板型（V4 / V3）
./firmware/build.sh v4 build
./firmware/build.sh v3 build

# 3. 构建 RP2040 1090 接收机协处理器固件（需 arm-none-eabi-gcc + newlib）
PK_RF_FRONTEND=v5 PK_FW_BUILD_NUMBER=1 ./firmware/rp2040/build.sh   # V5
./firmware/rp2040/build.sh                                          # V4

# 4. 运行免硬件全量主机单元测试
python3 firmware/test/run_host_tests.py
```

详细编译环境配置、不拆机救砖（`./firmware/build.sh rescue-v5`）与排错见 [`docs/BUILD-zh_CN.md`](docs/BUILD-zh_CN.md)（English: [`docs/BUILD.md`](docs/BUILD.md)）。

---

## 核心功能一览 / Highlights

- **零 LVGL 高帧率航电界面（V5）**：25 FPS 异步 PPA 渲染人工地平仪（PFD）、3D 右乘安装角一键调平、气压 QNH 自动/手动校准；
- **多频段本地航空接收**：1090 MHz ADS-B（RP2040 PIO 解调 + 逐包场强）、978 MHz UAT（CC1312R）、118–137 MHz AM 航空电台收听、扫频与 WAV 录音回放；
- **360° 交通雷达 + 离线矢量航图**：支持 256 目标槽、CPA 告警、离线 `.mbtiles` 矢量底图与机场/跑道/空域叠加、飞行计划（`PKFPL1`）等待航线与一键复飞引导；
- **无线互联与飞行复盘**：BLE + Wi-Fi 热点/STA + mDNS 发现 + GDL90 广播，SD 卡持久化记录完整轨迹与传感器遥测，支持机上复盘回放与导出。

---

## 文档导航 / Documentation

| 主题 | 中文 | English |
|---|---|---|
| **V5 从零装机、三芯片烧录与 SD 卡指南** | [`docs/v5_quickstart-zh_CN.md`](docs/v5_quickstart-zh_CN.md) | — |
| **V5.3 完整采购清单（全 315 颗料 + 外围）** | [`hardware/expansion-board-v5/BOM_V5.3_COMPLETE.md`](hardware/expansion-board-v5/BOM_V5.3_COMPLETE.md) | — |
| 源码构建、烧录与救砖 | [`docs/BUILD-zh_CN.md`](docs/BUILD-zh_CN.md) | [`docs/BUILD.md`](docs/BUILD.md) |
| 固件发布、网页刷机与 OTA 升级 | [`docs/firmware_update-zh_CN.md`](docs/firmware_update-zh_CN.md) | [`docs/firmware_update.md`](docs/firmware_update.md) |
| ESP32-C6 协处理器首次烧录 | [`docs/hardware/c6_slave_firmware-zh_CN.md`](docs/hardware/c6_slave_firmware-zh_CN.md) | [`docs/hardware/c6_slave_firmware.md`](docs/hardware/c6_slave_firmware.md) |
| SD 卡离线地图与航空数据 | [`datafiles/README-zh_CN.md`](datafiles/README-zh_CN.md) | [`datafiles/README.md`](datafiles/README.md) |
| BLE / Wi-Fi / 仪表 / 扫描 / UART 协议 | [`docs/ble_protocol-zh_CN.md`](docs/ble_protocol-zh_CN.md) · [`docs/receiver-discovery.md`](docs/receiver-discovery.md) · [`docs/airband-scan-api.md`](docs/airband-scan-api.md) · [`firmware/PROTOCOL_P4_RP2040_UART.md`](firmware/PROTOCOL_P4_RP2040_UART.md) | [`docs/ble_protocol.md`](docs/ble_protocol.md) · [`docs/instrument-control-api.md`](docs/instrument-control-api.md) |
| 全部文档索引 | [`docs/README-zh_CN.md`](docs/README-zh_CN.md) | [`docs/README.md`](docs/README.md) |

---

## 授权协议 / Licensing

本仓库按内容类型分离授权（**固件开源，硬件与文档开放个人非商业复刻**，不自称开源硬件 OSHW），详见 [`LICENSING.md`](LICENSING.md) 与 [`CONTRIBUTING.md`](CONTRIBUTING.md)：

| 内容 | 许可协议 | 说明 |
|---|---|---|
| `firmware/`、`tools/`、`web/`、`sim/`、`.github/` | [`AGPL-3.0-only`](LICENSE) | 开源软件；商业分发修改版须公开对应源码；贡献者提交适用 [`CONTRIBUTING.md`](CONTRIBUTING.md) CLA |
| `hardware/`、`3d-case/`、`docs/`、`images/` | `CC-BY-NC-SA-4.0` | 允许个人非商业打板、打印与修改；**禁止商用销售成品板、空板、套件或代工** |
| SD 卡官方航空加密数据 & “Pilot Kit” 商标 | 保留所有权利 | 不随本仓库许可授予；商业授权请联系 `hongsheng@gmail.com` |
