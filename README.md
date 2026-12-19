# Pilot Kit Box

<p align="center">
  <strong>便携式 AHRS 飞行辅助与航空态势感知设备，让飞行状态、周边空情与空中通话一目了然<br>Portable AHRS Flight Companion &amp; Aviation Situational Awareness Box</strong><br><br>
  <a href="https://air.club"><strong>✈️ Pilot Kit 官网 / Website (air.club)</strong></a> ·
  <a href="https://pcb.pilotkit.app">🛠️ 贴片助手 / Assembly Assistant</a> ·
  <a href="https://updater.pilotkit.app">⚡ 烧板助手 / Web Flasher</a> ·
  <a href="https://github.com/naizhao/Pilot-Kit-Box/releases">📦 固件下载 / Releases</a>
</p>

<p align="center">
  <img src="images/system-exploded.png?v=797f53a5ff1c" alt="Pilot Kit Box 整机爆炸图 / Exploded overview" width="100%">
</p>

<p align="center">
  <img src="images/pilot-kit-box-assembled.jpg" alt="Pilot Kit Box 整机实拍 / Assembled Pilot Kit Box" width="760">
</p>

<table>
  <tbody>
    <tr>
      <td width="50%"><img src="images/ui-4.3-pfd.png" alt="Pilot Kit Box PFD — G1000-style primary flight display" width="100%"></td>
      <td width="50%"><img src="images/ui-4.3-map-en.png" alt="Pilot Kit Box offline vector aviation map" width="100%"></td>
    </tr>
    <tr>
      <td width="50%"><img src="images/ui-4.3-traffic-en.png" alt="Pilot Kit Box 360-degree traffic radar" width="100%"></td>
      <td width="50%"><img src="images/ui-4.3-airband-en.png" alt="Pilot Kit Box Airband radio with recording playback" width="100%"></td>
    </tr>
    <tr>
      <td width="50%"><img src="images/ui-4.3-list-en.png" alt="Pilot Kit Box aircraft list" width="100%"></td>
      <td width="50%"><img src="images/ui-4.3-recordings-en.png" alt="Pilot Kit Box recordings page" width="100%"></td>
    </tr>
    <tr>
      <td width="50%"><img src="images/ui-4.3-diag-en.png" alt="Pilot Kit Box diagnostics page" width="100%"></td>
      <td width="50%"><img src="images/ui-4.3-menu-en.png" alt="Pilot Kit Box navigation grid" width="100%"></td>
    </tr>
  </tbody>
</table>

---

## 什么是 Pilot Kit Box？/ What is Pilot Kit Box?

**Pilot Kit Box** 是一款面向飞行员、飞行学员与航空爱好者的**便携式一体化飞行辅助设备**。它把原本需要昂贵商用盒子（如动辄上千美元的 Sentry / Stratus）加多台零散设备才能拼齐的能力，浓缩进一台 **4.3 寸触屏、开机即用、不依赖 Linux 慢启动**的随身小盒子里：

**Pilot Kit Box** is a **portable, all-in-one AHRS flight companion** built for pilots, student pilots, and aviation enthusiasts. It packs capabilities normally split across pricey closed-box receivers and separate gadgets into one instant-boot 4.3-inch touchscreen device:

- 🧭 **直观看懂自己的飞行状态 / See your flight state at a glance**  
  25 FPS 流畅渲染的 G1000 风格人工地平仪（PFD），集成姿态、航向/HSI、气压高度、地速与升降率，支持 3D 安装角一键调平与 QNH 自动/手动校准。
- 📻 **看清周边交通，也听见空中的交流 / See nearby traffic and hear the airspace**  
  板载 **1090 MHz ADS-B**、**978 MHz UAT** 与 **118–137 MHz AM 航空电台**（无需外接 RTL-SDR 电视棒），自带 360° 交通雷达、CPA 告警、本机航空机型识别与电台通话录音回放。
- 🗺️ **带到哪里，都能独立使用 / Works anywhere, completely offline**  
  内置四星座 GNSS 与离线矢量航图，支持机场跑道简报、空域叠加、飞行计划航线与等待/复飞引导，无网络也能独立运行；同时支持通过 **BLE / Wi-Fi（GDL90 + mDNS）** 无缝接入兼容 EFB。
- 📼 **让每次飞行都有值得回看的记录 / Keep every flight worth reliving**  
  本机 microSD 卡自动记录完整飞行轨迹、姿态与传感器遥测、周边交通和航空电台录音，支持机上复盘回放，也可一键同步进 **[Pilot Kit](https://air.club)** 整理飞行日志与分享。

---

## 认识 Pilot Kit 生态 / Meet Pilot Kit ([air.club](https://air.club))

**Pilot Kit Box** 是 **[Pilot Kit](https://air.club)** 飞行生态的随身硬件伙伴：

- **[Pilot Kit App（air.club）](https://air.club)** 致力于打造新一代直观、轻盈的飞行辅助与飞行记录体验——涵盖航前计划、航图浏览、自动飞行日志、3D 航迹回放、训练复盘与航空社区分享。
- **软硬无缝协同**：Pilot Kit Box 开机即可通过蓝牙或局域网（mDNS 自动发现）与 Pilot Kit App 联动——在手机/平板上编好的**飞行计划（`PKFPL1`）一键推送到盒子大屏导航**、双向同步 QNH 与水平校准、把飞行轨迹和电台录音带回 Pilot Kit 形成完整的个人飞行档案。
- **绝不锁死生态**：Pilot Kit Box 同样支持**完全离线独立运行**，并通过标准 **GDL90（Wi-Fi / BLE）** 向其他兼容 EFB 输出姿态、定位与交通数据；固件按 `AGPL-3.0-only` 开源，你可以完全理解、维护和二次开发。

**Pilot Kit Box** is the portable hardware companion to **[Pilot Kit](https://air.club)** — an aviation app & ecosystem for flight planning, charts, logbooks, 3D track replay, and sharing. Pair the Box with Pilot Kit over BLE or Wi-Fi (automatic mDNS discovery) to push flight plans right to the Box screen, sync QNH/IMU calibration, and archive flights with audio; or use the Box 100% standalone or with any GDL90-compatible EFB.

---

## 真实使用场景 / Use Cases

- **✈️ 座舱中的轻量化辅助信息屏 / Extra situational awareness in the cockpit**  
  在 4.3 寸屏上直观查看姿态、航向、高度、航线与周边 ADS-B 交通，同时无线向 iPad / 手机 EFB 提供 GDL90 交通与姿态源。
- **🎓 飞行训练后的立体复盘 / Post-flight training debrief**  
  落地后把轨迹、姿态变化、周边空情与电台通话录音一起回看，直观复盘起落航线、等待程序和陆空通话。
- **🔭 机坪与地面拍机/航空观察 / Ground & apron plane spotting (no internet needed)**  
  不需要联网看航班网站：打开盒子直接用本地 1090 雷达看头顶每一架飞机的呼号、航司、注册号和机型，同时收听塔台/ATIS 并录音。
- **🛠️ 极客与航空电子爱好者的可玩平台 / Open, hackable avionics platform**  
  告别笨重的树莓派 + Linux + RTL-SDR 拼装方案，基于单颗 ESP32-P4 + RP2040 + CC1312R 的全嵌入式 RTOS 架构，开机即亮、续航持久、固件全开源。

> ## ⚠️ 安全与适航免责声明 / Safety & Certification Disclaimer
>
> 本设备及其固件仅为**辅助信息与学习工具**，未取得 FAA、EASA、CAAC 或任何机构的适航/TSO 认证，**严禁作为主用或备用飞行仪表、导航源或防撞系统使用**。所显示的位置、高度、姿态、交通、航图与频率信息可能延迟、错误或中断；一切飞行决策必须以认证机载设备、官方航图与空管指令为准，使用者自行承担全部风险。

---

## 想自己拥有一台？新手 5 步做出 Pilot Kit Box V5

不管你有没有做过复杂的 6 层板，只要按下面 5 步顺序走，仓库资料 + 两个免费网页工具（**[贴片助手](https://pcb.pilotkit.app/)** + **[烧板助手](https://updater.pilotkit.app/)**）会带你从买料一路走到开机点亮：

| 步骤 | 要做什么 | 直接入口 |
|---|---|---|
| **第 1 步 · 打板与买料** | 下载 V5.3 纯 Gerber（6 层 + 树脂塞孔铜盖帽）与 SMT 文件，对照**一站式采购清单**买齐全部 315 颗 PCB 料 + 屏幕/电池/馈线/SD 卡 | [V5.3 完整采购清单（含非 PCB 配件）](hardware/expansion-board-v5/BOM_V5.3_COMPLETE.md)<br>[V5.3 制造包与制板参数](hardware/expansion-board-v5/README.md) |
| **第 2 步 · 补焊与核对** | 打开 **贴片助手**（选 `V5.3`，315 颗位号逐颗高亮、显示 1 脚方向与进度），配合高清 PDF 位号图一次补焊完剩余器件与背面 `RT1` | [贴片助手 pcb.pilotkit.app](https://pcb.pilotkit.app/)<br>[V5.3 位号装配图 PDF](hardware/expansion-board-v5/ASSEMBLY_MAP-V5.3-zh_CN.pdf) · [核对清单](hardware/expansion-board-v5/CHECKLIST-V5.3.pdf) |
| **第 3 步 · 打印外壳与装机** | 3D 打印 V5 外壳（推荐 **方案 A 无托盘** + PETG），固定电池贴紧 `RT1`、装好 SMA 馈线与屏幕排针合板 | [V5 3D 外壳（3MF / STL / SCAD / STEP）](3d-case/v5/README.md) |
| **第 4 步 · 浏览器一键烧录点亮** | 接上电池或 5 V 电源，用 Chrome/Edge 打开 **烧板助手**（免装任何编译器），依次刷入 ESP32-P4 → RP2040 → CC1312R 点亮屏幕 | [烧板助手 updater.pilotkit.app](https://updater.pilotkit.app/)<br>[GitHub Releases 固件下载](https://github.com/naizhao/Pilot-Kit-Box/releases)<br>[V5 从零装机与三芯片首次烧录指南](docs/v5_quickstart-zh_CN.md) |
| **第 5 步 · 准备 SD 卡起飞** | 用仓库工具从免费 OSM 生成离线矢量地图 `.mbtiles` 与明文机型库 `pk_actdb.bin`，拷进 microSD 卡 Slot 0，完成开机 5 项验收 | [V5 新手上手指南 · SD 卡章节](docs/v5_quickstart-zh_CN.md#第五步准备-microsd-卡让离线矢量地图与航空数据亮起来)<br>[datafiles/README-zh_CN.md](datafiles/README-zh_CN.md) |

---

## 五代硬件演进 / Five Hardware Generations

本仓库在统一主线上完整收录了 **V1–V5 五代硬件资料**（早期旧仓 `Pilot-Kit-Box-ESP32-P4` 已只读归档）：

![Pilot Kit Box 前四代扩展板](images/four-generations.png)

<p align="center">
  <img src="images/expansion-v5-top.png" alt="Pilot Kit Box 第五代扩展板" width="720"><br>
  <strong>V5 第五代六层集成扩展板（当前主推）</strong>
</p>

| 代际 | 目录入口 | EDA | 定位与公开内容 |
|---|---|---|---|
| **V5（主推）** | [`hardware/expansion-board-v5/`](hardware/expansion-board-v5/) | KiCad | **V5.3 完整制造与装配包**（纯 Gerber、full/max BOM+CPL、一站式采购清单、高清位号图 PDF、核对表、配套 3D 外壳 [`3d-case/v5/`](3d-case/v5/)）；KiCad 设计源不公开 |
| **V4（维护）** | [`hardware/expansion-board-v4/`](hardware/expansion-board-v4/) | KiCad | 封板基线 V4.12（含完整 KiCad 原理图/PCB 设计源、Gerber、BOM、装配图与 [`3d-case/v4/`](3d-case/v4/)） |
| **V3（归档）** | [`hardware/expansion-board-v3/`](hardware/expansion-board-v3/) | KiCad | 首代脱离外置 RTL-SDR 的集成扩展板（完整 KiCad 源与制造包） |
| **V2（归档）** | [`hardware/expansion-board-v2/`](hardware/expansion-board-v2/) | 嘉立创 EDA | 微雪 4.3 寸屏配套 RTL-SDR 镂空扩展板（纯净 Gerber、原理图、PCB 与渲染图） |
| **V1（归档）** | [`hardware/expansion-board-v1/`](hardware/expansion-board-v1/) | 嘉立创 EDA | 2.4 寸屏模块化载板原型（EasyEDA Pro 工程、原理图、PCB 与 3D 壳） |

---

## 固件下载与从源码构建 / Firmware & Building from Source

不想搭建编译环境？直接前往 **[烧板助手 updater.pilotkit.app](https://updater.pilotkit.app/)** 或 **[GitHub Releases](https://github.com/naizhao/Pilot-Kit-Box/releases)** 下载官方 CI 编译的各代成品固件：

- **`v5.x.y`** → V5 扩展板（ESP32-P4 初始化包 + 双槽 SD OTA raw app + RP2040 V5 UF2/bin + CC1312R 978 bin）
- **`v4.x.y`** → V4 扩展板（ESP32-P4 factory/网页包 + RP2040 V4 UF2 + CC1312R bin）
- **`v0.9.z`** → V3 扩展板（V3 维护固件包）

> ⚠️ **严禁跨代混刷**：不同代际引脚与 IMU 贴片角度不同。自己编译固件时**请始终使用 `./firmware/build.sh`（不要直接裸调 `idf.py`）**：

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

详细编译环境、不拆机救砖（`./firmware/build.sh rescue-v5`）与排错见 [`docs/BUILD-zh_CN.md`](docs/BUILD-zh_CN.md)（English: [`docs/BUILD.md`](docs/BUILD.md)）。

---

## 文档导航 / Documentation

| 主题 | 中文 | English |
|---|---|---|
| **V5 从零装机、贴片、烧板与 SD 卡指南** | [`docs/v5_quickstart-zh_CN.md`](docs/v5_quickstart-zh_CN.md) | — |
| **V5.3 一站式完整采购清单（315 颗料 + 外围）** | [`hardware/expansion-board-v5/BOM_V5.3_COMPLETE.md`](hardware/expansion-board-v5/BOM_V5.3_COMPLETE.md) | — |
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
