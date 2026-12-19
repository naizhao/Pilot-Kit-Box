# V5 从零装机、三芯片首次烧录与 SD 卡上手指南 / V5 Quick-Start Guide

本指南专为第一次接触 **Pilot Kit Box V5（V5.3 扩展板）** 的新手编写，按真实装机顺序一步不漏带你走通：**买齐全部物料 → PCB 打板与贴片助手焊接 → 3D 外壳装机 → 用烧板助手刷齐三颗芯片点亮 → 配好 SD 卡地图与数据 → 开机 5 项验收**。

---

## 第一步：买齐整机物料（PCB + 非 PCB 外围）

请直接打开我们整理好的一站式采购表：
👉 **[`hardware/expansion-board-v5/BOM_V5.3_COMPLETE.md`](../hardware/expansion-board-v5/BOM_V5.3_COMPLETE.md)**

里面把你要买的每一件东西都列清楚了，不会漏料：
- **非 PCB 外围必备**：微雪 **ESP32-P4-WIFI6-Touch-LCD-4.3** 一体屏主机、**`955465` 3.7 V 锂电池（配 `MX1.25 2P` 1.25 mm 插头，切记不是 JST-PH 2.0！插 `J9` 前必须先测正负极）**、FAT32 microSD 卡（插 Slot 0）、1–4 根 U.FL→SMA 穿板馈线、天线、V5 3D 外壳与 USB-C 数据线。
- **PCB 器件（全板 315 颗实装、107 组）**：
  - 74 组（261 颗）带立创编号，可直接交嘉立创 SMT；
  - 32 组（53 颗）无立创编号自购料 + 1 颗背面 `RT1`（`NCP18XH103F03RB` 10 kΩ NTC），每颗都标明了精确 MPN 与防踩坑要点（如 `Y1` 必须 `CL=10pF`、`SW3` 必须带 2 根定位桩、`J9` 是 `MX1.25 2P 卧贴` 等）。

---

## 第二步：打板、贴片与「贴片助手」一次贴完

1. **上传 Gerber 打板**：在板厂上传 [`expansion-board-v5-gerber-JLC-V5.3-20261112-9b2b37c9-no-notes.zip`](../hardware/expansion-board-v5/release/gerber/)，参数核对：**6 层、1.6 mm、JLC06161H-3313、盘中孔树脂塞孔 + 铜盖帽**（详见 [`hardware/expansion-board-v5/README.md`](../hardware/expansion-board-v5/README.md)）。
2. **选一套 SMT 方案（二选一）**：
   - `max`（[`BOM-V5.3-max.csv`](../hardware/expansion-board-v5/release/smt/BOM-V5.3-max.csv) + `CPL-V5.3-max.csv`）：板厂贴 261 颗，剩余 32 组（53 颗）客供或自己手焊；
   - `full`（[`BOM-V5.3-full.csv`](../hardware/expansion-board-v5/release/smt/BOM-V5.3-full.csv) + `CPL-V5.3-full.csv`）：板厂贴 232 颗常用库料，剩余 82 颗正面件自己手焊。
3. **打开交互式「贴片助手」补焊剩余器件与背面 `RT1`**：
   - 浏览器访问 **[https://pcb.pilotkit.app/](https://pcb.pilotkit.app/)**，在首页选择 **`V5.3`**（315 位号、107 组，与本仓完全对齐）；
   - 贴片助手会在焊盘图上高亮当前要贴的位号、显示 1 脚极性与阻容值，进度自动保存在本地浏览器，一次贴不完明天接着贴；
   - 离线/纸质备查可使用高清位号图 [`ASSEMBLY_MAP-V5.3-zh_CN.pdf`](../hardware/expansion-board-v5/ASSEMBLY_MAP-V5.3-zh_CN.pdf) 与逐项勾对表 [`CHECKLIST-V5.3.pdf`](../hardware/expansion-board-v5/CHECKLIST-V5.3.pdf) / [`CHECKLIST-V5.3.xlsx`](../hardware/expansion-board-v5/CHECKLIST-V5.3.xlsx)；
   - **千万别漏焊背面 `RT1`**（0603 10 kΩ NTC，B 面唯一贴装件），且 **8 颗默认 DNP 位不要贴**（`C137` `C138` `C171` `C172` `J7` `R30` `R36` `R66`）。
4. **上电前必测**：未插主控板前，先用万用表通断档确认 `VCC_5V`、`3V3_DIG`、`3V3_RF` 对 `GND` 无死短路。

---

## 第三步：打印 3D 外壳与装机

1. 打开 [`3d-case/v5/README.md`](../3d-case/v5/README.md)，大多数用户直接打印 **方案 A（无托盘）** 的 0.4 mm 喷嘴 3MF 即可（推荐 PETG 材料，耐座舱暴晒）。
2. **装机顺序**：
   - 先把 4 根 U.FL→SMA 穿板母头拧紧到第 4 盘 SMA 面板上，再滑入底座导轨槽；
   - 将 `955465` 电池固定在底壳电池位，核对 `MX1.25 2P` 红黑线极性与扩展板 `J9` 丝印一致后插入，确保扩展板背面 `RT1` 紧贴电池表面；
   - 轻扣 U.FL 馈线到 `J2 / J5 / J6 / J10`（垂直轻按听到咔嗒声，勿硬撬）；
   - 垫好 4 枚打印垫片，将 V5 扩展板 2×20 排针对准微雪 4.3 寸载板 2×20 排母插牢，扣合前框、护甲与 SD 门。

---

## 第四步：刷齐 3 颗芯片点亮板子（免装编译器！）

> ⚠️ **供电提醒**：V5 刷机和开机测试**必须接上电池（`J9`）或稳定 5 V 电源**；无电池空板仅插一根 USB-C 可能因峰值电流触发供电打嗝。

全新装好的盒子里有 3 颗需要刷固件的芯片（加载板出厂自带的 ESP32-C6），按下面顺序 **10 分钟就能全部点亮**：

### 0. 检查 ESP32-C6（Wi-Fi / BLE 协处理器）
微雪 4.3 寸载板出厂通常已预刷 ESP-Hosted slave；如果后面点亮发现 Wi-Fi / 蓝牙无法启动，按 [`docs/hardware/c6_slave_firmware-zh_CN.md`](hardware/c6_slave_firmware-zh_CN.md) 刷一次即可。

### 1. 刷入 ESP32-P4 主固件（点亮屏幕！）
- **方式 A（最简单，推荐）**：用 Chrome 或 Edge 打开 **[烧板助手 updater.pilotkit.app](https://updater.pilotkit.app/)**，用 USB-C 数据线连接盒子底部的 **`J4`** 口，点击绿色 **「一键刷入 V5 主固件（ESP32-P4 初始化）」** 按钮。
  - 若连接串口失败：按住载板 BOOT 键 → 短按 RESET → 松开 BOOT 后重试。
  - 刷完自动重启，屏幕点亮进入 Pilot Kit Box V5 界面！（此时因 RP2040 仍是空片，1090/978 显示离线属正常。）
- **方式 B（离线包或源码编译）**：从 [GitHub Releases](https://github.com/naizhao/Pilot-Kit-Box/releases) 下载最新 `v5.x.y` 的 `*-initialization.zip` 用 `esptool` 刷写，或在源码目录运行 `./firmware/build.sh build && ./firmware/build.sh flash monitor`（见 [`docs/BUILD-zh_CN.md`](BUILD-zh_CN.md)）。

### 2. 刷入 RP2040（1090 MHz ADS-B 与射频管理芯片）
1. 在 **[烧板助手](https://updater.pilotkit.app/)** V5 卡片点击 **「下载 V5 RP2040 固件（adsb1090.uf2）」**（或从同版本 GitHub Release 下载 `pilot-kit-box-rp2040-v5-*.uf2`）。
2. 保持 USB-C 接在底部 `J4` 口，在盒子触摸屏进入：**设置 → 固件维护 → RP 恢复盘**。
3. 电脑会自动弹出名为 **`RPI-RP2`** 的移动 U 盘。
4. 直接把 `adsb1090.uf2` 拖进 `RPI-RP2` 盘里，拷贝完 U 盘自动消失，ESP32-P4 自动收回 USB 并与 RP2040 建立心跳！
   - *异常救砖*：万一操作中途 USB 停在 RP2040 没切回 P4，在电脑源码目录运行 `./firmware/build.sh rescue-v5`，按屏幕提示断电重开即可不拆机救回。

### 3. 刷入 CC1312R（978 MHz UAT 接收芯片）
无需专用 TI 调试器——P4 可以直接通过 RP2040 内置 ROM-BSL 从 SD 卡代刷 CC1312R：
1. 从 **[烧板助手](https://updater.pilotkit.app/)** 或 [GitHub Releases](https://github.com/naizhao/Pilot-Kit-Box/releases) 获取同版本的三个文件：`pilot-kit-box-esp32p4-v5-*-app.bin`（或直接用源码编译产物）、`adsb1090.bin` 和 `adsb978_cc13.bin`（仓库内也自带校验过的 [`firmware/cc1312r/release/adsb978_cc13.bin`](../firmware/cc1312r/release/adsb978_cc13.bin)）。
2. 生成标准 V5 SD 升级包并拷进 microSD 卡根目录（或将 `firmware/manifest.txt` 与对应 `.bin` 放入 SD 卡 `/firmware/`）：
   ```bash
   python3 tools/firmware_release/prepare_v5_sd_bundle.py \
     --p4-build-dir firmware/build_v5 \
     --rp-build-dir firmware/rp2040/build_v5 \
     --cc13-image firmware/cc1312r/release/adsb978_cc13.bin \
     --version v5.0.0 \
     --output /tmp/v5-sd-bundle
   ```
3. 将生成的 `firmware/` 文件夹拷到 FAT32 microSD 卡根目录，插进 Slot 0 开机，进入 **设置 → 固件维护** 触发子固件更新，P4 会自动把 `adsb978_cc13.bin` 写进 CC1312R 并完成握手校验！

> 💡 **日常升级提示**：机器点亮后，以后升级 V5 主程序只需把新版 `*-app.bin` 放进 SD 卡，在「设置 → 固件维护」走双槽 OTA 更新（自动保留你的设置与飞行记录，失败自动回滚），不用再网页整盘重刷。

---

## 第五步：准备 microSD 卡（让离线矢量地图与航空数据亮起来）

将 FAT32 格式 microSD 卡插在载板 **Slot 0**，按下面结构放入数据：

```text
/sdcard/
├── maps/               # V5 离线矢量底图（*.mbtiles）
├── aero/
│   ├── pk_actdb.bin    # 全球 ICAO24 机型与注册号库（明文，免费自建）
│   └── pk_aero.bin     # 机场/导航台/空域数据库（自编译可用自建密钥生成）
├── fpl/                # 飞行计划（运行时自动创建）
└── tracks/             # 轨迹与电台录音（运行时自动创建）
```

1. **免费自建离线矢量地图（`/maps/*.mbtiles`）**：使用仓库自带工具链 [`tools/mbtiles/`](../tools/mbtiles/)，从公开免费的 OpenStreetMap / OpenMapTiles 导出区域 `.mbtiles`，再运行 `python3 tools/mbtiles/prune_v5_mbtiles.py` 裁剪为盒子专用轻量矢量包，丢进 `/maps/` 重启即可看到流畅的离线航图。
2. **免费自建机型库（`/aero/pk_actdb.bin`）**：按 [`docs/database_maintenance-zh_CN.md`](database_maintenance-zh_CN.md) 运行 `firmware/scripts/gen_aircraft_db.py` 生成明文机型库（无需密钥），拷进 `/aero/` 或经 Wi-Fi HTTP API 热推送。
3. **自建航空库（`/aero/pk_aero.bin`）**：官方加密数据不在本仓分发；自编译固件时可用 `firmware/scripts/gen_aero_key.py` 配自己的 `PK_AERO_KEY` 生成自用航空数据（详见 [`datafiles/README-zh_CN.md`](../datafiles/README-zh_CN.md)）。

---

## 第六步：首次开机 5 项验收

1. **电源与温度**：进入诊断页，确认电池电压正常、电池温度（`RT1`）显示合理室温；
2. **姿态与气压**：左右滚转与俯仰，PFD 人工地平线方向准确；气压高度稳定；
3. **三芯片联调**：诊断页显示 RP2040 在线、CC1312R 状态 `LINKED`；
4. **GNSS 与 ADS-B**：带到室外开阔天空（或接外置天线并在「设置 → GNSS / ADS-B」切换），确认搜星定位与 1090 帧计数递增；
5. **手机互联**：开启热点或加入局域网（mDNS `pilotkit-<MAC>.local`）或用蓝牙连接兼容 EFB（GDL90），验证本机姿态与周边交通实时输出。
