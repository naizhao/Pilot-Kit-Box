# Pilot Kit Avionics Board — V4.12

**Integrated ADS-B / GNSS / IMU expansion board for the Pilot Kit Box**
集成 ADS-B / GNSS / IMU 扩展板

<p align="center">
  <img src="render/top.png" alt="当前 V4.12 默认装配顶视图" width="900">
</p>

A 6-layer, 100.1 × 62.1 mm HAT that stacks onto the Waveshare
ESP32-P4-WIFI6-Touch-LCD-4.3 carrier's 2×20 header. It replaces the four
discrete modules used by the current prototype (RTL-SDR dongle, BNO085,
GT-U8 GNSS, BMP388) with a single board — **including its own 1090 MHz
receive chain, so no RTL-SDR dongle is required.**

6 层、100.1 × 62.1 mm，以 HAT 方式直插微雪 ESP32-P4-WIFI6-Touch-LCD-4.3
载板的 2×20 排母，把现有原型的四个分立模块（RTL-SDR dongle、BNO085、
GT-U8 GNSS、BMP388）整合成一块板，**自带 1090 MHz 接收链，不再需要 dongle**。

---

## 当前工作入口

**只需看本页，并打开 [kicad/expansion-board-v4.kicad_pro](kicad/expansion-board-v4.kicad_pro)。**

当前为 **V4.12**。`release/` 里的 V4.12 制造包（Gerber、源码包、贴片 BOM 和坐标文件）与它对应。V4.12 做了接地、布线和电源布局的整改，整改对整机 EMC 的改善尚未验证。

| 项目 | 当前结果 |
|---|---|
| J7 测试座 | ECT818024668，默认不贴；带可切铜桥。C53 100pF 保留隔直 |
| ZS1 | 默认铜桥导通，不贴 0Ω；切桥后可做串联匹配 |
| 接地／走线 | In2 补地、可放置区域的板边缝合、三处换层补地、SDA 狭颈恢复、AUDIO/SDATA 分离 |
| 电源 | C78→U20 直连、FB 换层、C77/R41/R42 联动、P04 与 P05 局部间距整改 |
| 地孔与丝印 | IFA 内侧一排 GND 缝合孔；D9 极性指示线缩短 |
| 检查结果 | DRC **0 违规、0 未连接**；另有 213 项原理图与 PCB 的一致性提示。ERC 0 错误、11 个警告 |

已知限制：音频主链显式线长约 13.021mm；约 110.163mm 的 J11 调试支路接在音频节点上，它对音频的影响尚未实测。

### 地孔缝合与检查

当前PCB共 **871个过孔，其中604个GND；1979段走线**。

IFA内侧有一排GND缝合孔，中心都在 **Y＝60.000mm**；共线不等于等间距，馈点及器件附近有实际避让。缝合孔为盘0.45mm、钻0.30mm的贯通GND孔；天线和馈线禁布区内没有过孔。

全部GND实体属于同一个连通网络；七路铺铜电源均保持所有供电节点连接。这些是几何检查的结果，不能代替载流、压降或EMC实测。

### 天线区地孔限制

**不能把IFA辐射体正下方打满地孔。** ANT1及两侧禁铜区覆盖六个铜层，主要顶部带为Y50.077–58.512mm；馈点附近还有形状化通道，应以PCB规则区轮廓为准，不能把这个Y范围直接当成统一补孔边界。辐射体的下方/背面必须保持其设计净空，F层50Ω馈线走廊也不能随意加孔。

禁铜区以外、朝板内侧的GND区域可以按回流及屏蔽需求补孔，但每个孔还要检查内层供电避让与实际地铜连接。604是当前GND孔数量，**不足以判定EMC是否合格**。关于天线尺寸、地平面和装机条件改变会影响匹配的通用依据见[TI AN043 §4.3/§5.1](https://www.ti.com/lit/an/swra117d/swra117d.pdf)，该2.4GHz例子的具体尺寸不能直接用于本板1090MHz天线。

### J7 3D 与切桥装配

J7 已在PCB和库封装中绑定 `ECT818024668_Approx.wrl`。模型依据 ECT Rev.B 机械图制作，是**外观近似模型，非原厂CAD**；不能用它证明探针/机壳配合公差。J7默认DNP；KiCad 3D查看器若隐藏DNP器件，会看不到它，需启用DNP显示，同时确保SMD封装模型显示开启。

![J7焊装外观示意，非默认装配状态](render/j7-fitted.png)

图为 KiCad 渲染的焊装外观示意，只用于看清模型，不代表实际铜桥已切断。

| 铜桥 | 中心 mm | 装配操作 |
|---|---|---|
| J7 | 90.000,62.865 | 默认无座仍导通；**焊接818024668前先切断铜桥**。装座后常闭触点会重新导通，不能装完才判断桥是否已切 |
| ZS1 | 81.672,62.865 | 默认铜桥；需要串联匹配时切桥，再焊原0603焊盘上的器件 |

两处铜桥宽0.15mm，开窗0.60×0.35mm。只切表层铜，断电并清理铜屑。C53不能短接；818024666不能直接混装本封装。插探针后其中心接J7.1天线侧，J7.2接收侧隔离。

### 资料和验证边界

原理图、PCB、封装、模型都在`kicad/`，效果图为`render/`中的`top.png`、`bottom.png`和`j7-fitted.png`；该目录其余SVG为较早版本的导出。[中文装配图](ASSEMBLY_MAP-V4.12-zh_CN.pdf)、[英文装配图](ASSEMBLY_MAP-V4.12.pdf)、[核对清单PDF](CHECKLIST-V4.12.pdf)及[Excel](CHECKLIST-V4.12.xlsx)均为V4.12版本；带电源版218个位号、不带电源版181个位号，J7/ZS1均默认不贴。器件清单见 [`BOM_PURCHASE-zh_CN.md`](BOM_PURCHASE-zh_CN.md)，贴片BOM和坐标文件是 `release/smt/` 里的V4.12四套。

尚需实物验证的项目：GNSS C/N0与定位稳定性、1090包率、音频噪声、装盒匹配、J7插拔与切桥工艺，以及两板排针接地和重复拆装。微雪载板的铜柱不接地，四个安装孔未用作接地点；未取得与实物修订号对应的微雪Gerber/FPC资料。

## 硬件改版说明

> **V4.10 的实物板已上电测试；V4.11 是上一个发布设计，V4.12 是当前版本。**
> V4.11 加入 SW3 感知电路：`J1.14` / ESP32-P4 `GPIO4` 经 `R67`（1kΩ）和 `D10`（1N4148WS）读到 `CHG_QON`，SW3 仍直接接 SY6970 的 `/QON`，保留仅电池供电时的硬件开机。二极管把充电芯片 `/QON` 上约 3.56V 的内部上拉与 3.3V 的 GPIO 域隔开。
>
> V4.9 引入 `J11`，全板唯一的调试口。在此之前板上没有地方能接触 CC1312R 的 cJTAG：`SUBG_TMSC`/`SUBG_TCKC`/`SUBG_RESET` 在 `U8`（RP2040）和 `U10` 之间点对点直连，中途既不能断开，也没有地方下探针。`J11` 把这三根引出，并取代了原来的 `TP1`~`TP7` 测试点和 `SW1`/`SW2` 焊接跳线（九个都已删除）。
>
> V4.10 改了 `J11` 本身，照 V4.9 的图读板会读错：它现在是 **2x10 裸焊盘阵列，不是 2x8 排针**（20 个 φ1.0mm 圆盘，2.54mm 网格，不贴任何件，配 2x10p PCB 测试夹），而且**脚号整体后移 4 位**——V4.9 的 pin1~16 现在是 pin5~20。没有排针也就没有跳线帽：短接改用镊子或锡桥，5-6 = 复位、7-8 = BOOTSEL、19-20 = 自检回环（需先拆 `R57`）。B 面丝印印了 20 格对照表。
>
> 航空波段的四个信号在 pin1~4，沿板子下缘布线，完全避开 1090 前端（y 50.5~58 带内铜长 0.0mm）。pin1 的 26MHz 参考经 **`R66`（0Ω，默认不贴）** 引出：那根 120mm 分支直连会给 TCXO 加约 17pF，而手册负载预算只有 10pF ±10%，参考幅度不够则航空波段整条收不了。只在探测时手焊 0Ω，用完拆掉。
>
> V4.8 在 V4.7 的基础上给 GNSS 模块的 VBAT 加了常供电（`U23` LDO 取自 `BAT_P` -> `3V3_BKP` -> `D7` -> `GNSS_VBAT`，并经 `R63` 挂 `BT1` MS621FE-FL11E 可充电电池）：模块关机后保住 RTC 与星历，不再每次开机冷启动。V4.8 另有全板第一次出现的两颗指示灯：`D8` 电源（接 3V3_DIG，关机自灭）、`D9` 充电（直接由 SY6970 的开漏 `STAT` 脚驱动：充电中亮、充满灭、充电故障时 1Hz 闪）。两颗都不占 GPIO，`R64`/`R65` 限流到约 1mA。位置在 X+ 壁的 USB-C 口与电源键之间，外壳需在该壁配套开孔。
>
> V4.7 在 V4.6 的基础上加了硬件电源键（`SW3` 接 SY6970 的 `/QON`；BATFET 复位有仅电池供电的条件）和航空波段参考时钟的隔直（`C99` + `R61`）。V4.6 在 V4.5 的基础上加了 118–137MHz 航空波段接收（BK4819 + 26MHz TCXO + PCM1808 I²S 采集，对应贴片清单阶段 G）。V4.5 继承 V4.3 的电气修正和 50.0mm 的 IFA 几何，并修复 GNSS 有源天线检测：模块 `VCC_RF`(U7.14) 不再悬空，改为两路偏置 Tee PMOS 的源极电源，模块据此才能输出 `ANTENNA OK/OPEN/SHORT`。
>
> **V4.10 hardware has been powered and tested; V4.11 is the previous released design and V4.12 is the current one.**
> V4.11 adds the SW3 sensing circuit: `J1.14` / ESP32-P4 `GPIO4` reaches `CHG_QON`
> through `R67` (1 kΩ) and `D10` (1N4148WS), while SW3 remains directly connected to
> the SY6970 `/QON` input for battery-only hardware wake. The diode isolates the
> charger's ~3.56 V `/QON` pull-up from the 3.3 V GPIO domain.
>
> V4.9 introduced `J11`, the board's single debug connector. Before it there was **no way
> to reach the CC1312R's cJTAG pins** — `SUBG_TMSC`/`SUBG_TCKC`/`SUBG_RESET` ran
> point-to-point between `U8` (RP2040) and `U10`, with nowhere to break the link or land
> a probe. `J11` breaks all three out and also replaces the former `TP1`–`TP7` test pads
> and the `SW1`/`SW2` solder jumpers (all nine removed).
>
> V4.10 changes `J11` itself, in two ways that will make a V4.9-era diagram misleading:
> it is now a **2x10 bare-pad array, not a 2x8 header** (twenty φ1.0 mm pads on a
> 2.54 mm grid, nothing fitted, mating with a 2x10p PCB test clip), and **every pin
> number shifted by four** — V4.9 pins 1–16 are now pins 5–20. With no header there are
> no jumper caps either: bridge 5-6 = reset, 7-8 = BOOTSEL, 19-20 = self-test loopback
> (remove `R57` first) with tweezers or a solder blob. A 20-entry pin map is printed on
> the bottom silkscreen.
>
> The four airband nets on pins 1–4 are routed along the bottom of the board, clear of
> the 1090 MHz front end (0.0 mm of copper in the y 50.5–58 band). Pin 1 carries the
> 26 MHz reference through **`R66`, a 0 R link that is not fitted by default**: its
> 120 mm branch would otherwise add ~17 pF to a TCXO whose datasheet load budget is
> 10 pF ±10 %, and an under-driven reference means airband receives nothing. Solder the
> 0 R only while probing.
> V4.8 added a permanently-powered backup rail for the GNSS module's VBAT pin
> (`U23` LDO off `BAT_P` -> `3V3_BKP` -> `D7` -> `GNSS_VBAT`, plus the `BT1`
> MS621FE-FL11E rechargeable cell through `R63`), so the module keeps its RTC
> and ephemeris across power-off instead of cold-starting on every boot.
> V4.8 also adds the board's first two status LEDs — `D8` power (on 3V3_DIG,
> extinguishes by itself at power-off) and `D9` charge, driven directly by the
> SY6970 open-drain `STAT` pin (lit while charging, off when done, **blinking at
> 1 Hz on any charge fault**). Neither consumes a GPIO; `R64`/`R65` limit both to
> about 1 mA. They sit on the X+ wall between the USB-C receptacle and the power
> button, so the enclosure needs a matching opening on that wall.
> V4.7 added a hardware power button (`SW3` on the SY6970 `/QON` pin;
> BATFET reset requires battery-only operation) and the airband
> reference-clock DC-block (`C99` + `R61`). V4.6 added the 118–137 MHz airband
> receive chain (BK4819 + 26 MHz TCXO + PCM1808 I²S capture, stage G of the
> assembly list). V4.5 carried forward the V4.3 electrical corrections and the
> 50.0 mm IFA geometry, and fixed GNSS active-antenna detection: the module's
> `VCC_RF` (U7.14) now feeds the two bias-tee PMOS sources instead of being left
> unconnected, so `$GPTXT` can report `ANTENNA OK/OPEN/SHORT`.

| | Status / 状态 |
|---|---|
| Schematic / 原理图 | ✅ Complete / 完成 |
| Layout & routing / 布局布线 | ✅ Complete — DRC 0 violations, 0 unconnected / 完成，DRC 0 违规、未连通 0 |
| **Debug access / 可测性** | ⚠️ `J11` 2x10 bare-pad array (since V4.10), 20 signals incl. airband; never used on hardware / `J11` 2x10 裸焊盘阵列（V4.10 起），20 路含航空波段，未实板验证 |
| **Airband RX / 航空波段接收** | ⚠️ New in V4.6, never fabricated or bench-tested / V4.6 新增，未打样未台架验证 |
| **Power button / 电源键** | ✅ Battery-only wake and GPIO short/long press validated on V4.10 hardware; in the design since V4.11 / 仅电池唤醒与 GPIO 短长按已在 V4.10 实物上验证，V4.11 起纳入设计 |
| **On-board IFA antenna / 板载 IFA 天线** | ✅ 50.0 mm geometry, fixed with the V4.0 board / 50.0mm 几何，V4.0 定型 |

**About the IFA antenna** — the on-board 1090 MHz IFA has a **50.0 mm copper
outer envelope** (48.5 mm radiating-arm centerline span), with the matching
network straight-through (`ZS1`=0R, `ZP1`/`ZP2`=DNP). Its match depends on the
laminate and on the enclosure: a different laminate or a new enclosure batch
shifts the resonance, so the match has to be checked again in those cases.

板载 1090MHz 倒 F 天线：**铜箔外包络 50.0mm**（辐射臂中心线跨度 48.5mm），匹配网络直通（`ZS1`=0R、`ZP1`/`ZP2`=DNP）。天线的匹配与板材和装机条件有关：换板材或换外壳批次都会让谐振偏移，这些情况下需要重新确认匹配。

---

## Specifications / 规格

| | |
|---|---|
| **Outline / Layers** | 100.1 × 62.1 mm, 6 layers |
| **Stackup** | Designed for 0.0994 mm L1→In1 (single-ply 3313); any 0.085–0.115 mm works as-is — see below |
| **Layer usage** | F.Cu signal · In1 solid GND (RF reference) · In2 signal · In3 3V3 plane · In4 solid GND · B.Cu signal |
| **1090 MHz RX** | QPL9547 LNA → TA0970A SAW → BGA2817 → AD8313 log detector → TLV3501 comparator → RP2040 PIO decoder |
| **978 MHz UAT** | CC1312R1F3RGZR sub-GHz transceiver, differential LC match |
| **118–137 MHz airband RX** | BK4819 AM receiver (26 MHz TCXO reference) → PCM1808 24-bit I²S capture → P4's second I²S. Receive only: `PAOUT`/`VRAMP` unconnected, no PA |
| **Antennas** | On-board 1090 IFA + 4 external U.FL (1090 ext `J6` / 978 `J5` / GNSS ext `J2` / airband `J10`), PMOS-switched bias tees; plus `J8` to the internal GNSS patch and `J7` IFA test port |
| **GNSS** | ATGM336H-6N-74, switchable internal patch / external antenna; module `VCC_RF` (U7.14) feeds the bias tees for active-antenna detection |
| **Sensors** | BNO085 IMU (100 Hz fusion), BMP388 barometer, QMC5883P magnetometer |
| **Power** (optional) | CH224K USB-PD sink @9 V → SY6970 charger + fuel gauge → SY7069 5 V boost, single-cell Li-po |
| **Host interface** | 2×20 SMD header, HAT-style stacking onto the carrier |
| **Scale** | 231 electrical placements + 4 mounting holes; no MARK/fiducials; 871 vias; 1979 track segments |

Two assembly variants — with and without the on-board power section.
See [`VARIANTS.md`](VARIANTS.md).
两个装配变体（带/不带板载电源），选贴规则见该文档。

<p align="center">
  <img src="render/bottom.png" alt="当前 V4.12 默认装配底视图" width="900">
</p>

---

## Documentation / 文档

Every board document ships in two languages: the English original
(`*.md`) and the Simplified-Chinese working notes (`*-zh_CN.md`) it was
authored in. Tables, part numbers, and net names are identical in both.

| Document | Contents | Lang |
|---|---|---|
| [`PINMAP.md`](PINMAP.md) | Authoritative pin and net map — the single source of truth for the schematic | EN / 中文 |
| [`VARIANTS.md`](VARIANTS.md) | Powered vs. unpowered assembly variants (inverted logic — read before ordering) | EN / 中文 |
| [`ASSEMBLY.md`](ASSEMBLY.md) | Hand-assembly placement list, generated from the board | EN / 中文 |
| [`ASSEMBLY_MAP-V4.12.pdf`](ASSEMBLY_MAP-V4.12.pdf) / [`ASSEMBLY_MAP-V4.12-zh_CN.pdf`](ASSEMBLY_MAP-V4.12-zh_CN.pdf) | Color-coded full-board assembly maps (placement semantics, three pages each) | PDF |
| [`SELECTIVE_PLACEMENT.md`](SELECTIVE_PLACEMENT.md) | Selective-placement groups and **mutex rules** — which parts must never be populated together | EN / 中文 |
| [`CHECKLIST.md`](CHECKLIST.md) | Per-reference BOM checklist for hand placement (also [.xlsx](CHECKLIST-V4.12.xlsx) / [.pdf](CHECKLIST-V4.12.pdf)) | EN / 中文 |
| [`BOM_PURCHASE-zh_CN.md`](BOM_PURCHASE-zh_CN.md) | Parts list with values, packages, recommended parts and selection constraints (V4.12) | 中文 |
| [`BASEBOARD_REF.md`](BASEBOARD_REF.md) | Mechanical reference for the Waveshare carrier | EN / 中文 |

---

## Manufacturing package / 制造包

Pre-built packages live in [`release/`](release/). **V4.12 is the current release** and matches the `kicad/` source in this directory; every earlier package is kept as history and should not be ordered for a new build.

> `release/` 内的 **V4.12** 制造包与当前设计对应；更早的包只作历史记录保留，不要用来下新单。
>
> ⚠️ `J11` 不进任何 CPL，位于 B 面；**V4.10 起它是裸焊盘，什么都不用焊**。
> 不进任何 CPL、需在 B 面手焊的件是 `BT1`/`J9`/`RT1`；`J11` 是裸焊盘，不贴件。
> `D8`/`D9` 只在 `max` 的 BOM/CPL 里有；在 `full` 方案里作为自备 LED 后焊。
> 只能用 Vf 2.0~2.2V 的红/黄/橙/普绿——
> 蓝、翠绿、白是 3.0~3.1V，在 3.3V 轨上点不亮。

The board carries no MARK/fiducials and no keepouts for them. Four SMT BOM/CPL sets are provided: `full`, `max`, `minimal` and `passives`, under [`release/smt/`](release/smt/).

| File | Use |
|---|---|
| `expansion-board-v4-gerber-JLC-V4.12-20261017.zip` | **Current V4.12 export** — RS-274-X, 15 files; 6 copper layers and split PTH/NPTH drill files |
| `expansion-board-v4-kicad-V4.12-20261017.zip` | Source matching the current V4.12 PCB |
| `expansion-board-v4-gerber-JLC-V4.11-20260930.zip` | ⚠️ Superseded by V4.12 — lacks the V4.12 grounding, routing and power-layout rework. Do not order |
| `expansion-board-v4-kicad-V4.11-20260930.zip` | ⚠️ Matching superseded V4.11 source archive |
| `expansion-board-v4-gerber-JLC-V4.10-20260922.zip` | ⚠️ Superseded by V4.11 — lacks the `R67`/`D10` SW3 GPIO sensing path. Do not order for the new power-button interaction |
| `expansion-board-v4-kicad-V4.10-20260922.zip` | ⚠️ Matching superseded V4.10 source archive |
| `expansion-board-v4-gerber-JLC-V4.9-20260915.zip` | ⚠️ Superseded by V4.10 — `J11` is a 2x8 header there, so a 2x10 test clip will not seat and every pin number is shifted by four. Do not order |
| `expansion-board-v4-kicad-V4.9-20260915.zip` | ⚠️ Matching superseded V4.9 source archive |
| `expansion-board-v4-gerber-JLC-V4.8-20260914.zip` | ⚠️ Superseded by V4.9 — no `J11`, so the CC1312R cJTAG pins have no landing point on the board. Not included in `release/`; do not order |
| `expansion-board-v4-kicad-V4.8-20260914.zip` | ⚠️ Matching superseded V4.8 source archive |
| `expansion-board-v4-gerber-JLC-V4.7-20260913.zip` | ⚠️ Superseded by V4.8 — no GNSS VBAT backup, the module cold-starts on every power-up. Do not order |
| `expansion-board-v4-kicad-V4.7-20260913.zip` | ⚠️ Matching superseded V4.7 source archive |
| `expansion-board-v4-gerber-JLC-V4.6-20260911.zip` | ⚠️ Superseded by V4.7 — no power button (the box cannot be switched off or hard-reset) and the TCXO output is DC-coupled straight into BK4819 `XI`. Do not order |
| `expansion-board-v4-kicad-V4.6-20260911.zip` | ⚠️ Matching superseded V4.6 source archive |
| `expansion-board-v4-gerber-JLC-V4.5-20260911.zip` | ⚠️ Superseded — same board without the airband chain. Do not order |
| `expansion-board-v4-kicad-V4.5-20260911.zip` | ⚠️ Matching superseded V4.5 source archive |
| `expansion-board-v4-gerber-JLC-V4.4-20260904.zip` | ⚠️ Superseded by V4.5 — V4.4 did not wire U7.14 (VCC_RF), so the module always reported `ANTENNA OPEN`. Do not order |
| `expansion-board-v4-kicad-V4.4-20260904.zip` | ⚠️ Matching superseded V4.4 source archive — do not use |
| `expansion-board-v4-gerber-JLC-V4.3-20260902.zip` | ⚠️ Superseded by V4.4 before fabrication — old 53.5mm IFA outer envelope, do not order |
| `expansion-board-v4-kicad-V4.3-20260902.zip` | ⚠️ Matching superseded V4.3 source archive — do not use |
| `expansion-board-v4-gerber-JLC-V4.2-20260830.zip` | ⚠️ Superseded by V4.3 — do not order |
| `expansion-board-v4-kicad-V4.2-20260830.zip` | ⚠️ Matching V4.2 source archive |
| `expansion-board-v4-gerber-JLC-V4.1-20260830.zip` | ⚠️ Superseded before the QPL9547 bias and power corrections — do not order |
| `expansion-board-v4-kicad-V4.1-20260830.zip` | ⚠️ Matching superseded V4.1 source archive — do not use |
| `expansion-board-v4-gerber-JLC-20260830.zip` | ⚠️ Superseded: electrically includes the ECO but carries the stale V4.0 silkscreen — do not order |
| `expansion-board-v4-kicad-20260830.zip` | ⚠️ Matching stale-V4.0 source archive — do not use as the release source |
| `expansion-board-v4-gerber-JLC-20260828.zip` | ⚠️ Superseded baseline — do not use for a new order. The GNSS antenna/bias topology itself was later verified correct and was not rewired |
| `expansion-board-v4-gerber-20260828.zip` | ⚠️ Older export in Gerber **X2** format — do not use |

### Airband reference clock

`Y4` feeds `U21` (BK4819) `XI` through `C99` (**100 nF X7R, 0402**),
with `R61` (10 kΩ) on the XI side. C99 reuses the C37/C52 BOM item
(Samsung CL05B104KB54PNC, C307331, 50 V ±10%). The former 100 pF value
did not meet the exact Epson part's external DC-block requirement of Cc ≥ 10 nF.

Y4 is routed away from the crossing 5 V trace, and C92 sits close to U22 VREF.
Y4 receives 3.3 V, outside X1G0042110003's recommended
2.85–3.15 V operating range. This deviation is accepted for the current design
and does not extend the manufacturer's guaranteed operating range.
Startup, frequency and output amplitude remain bench checks.
U22 VREF has C100 (100 nF / 0603) in parallel with C92 (10 µF).
The XI amplitude, bias, total load and receiver lock also require bench verification.
See the [Epson part specification](https://download.epsondevice.com/td/pdf/td_tcxo_mhz/TG-5006CG_X1G0042110003_en.pdf)
and [TI PCM1808 reference-decoupling guidance](https://www.ti.com/lit/ds/symlink/pcm1808.pdf).

### ⚠️ Three things that will ruin the board if set wrong

1. **Gerbers must be RS-274-X, not X2.** JLCPCB accepts neither KiCad project
   files nor Gerber X2. KiCad exports X2 by default, so the release package is
   regenerated with `--no-x2 --no-netlist`.
2. **Via solder-mask state comes from the file, not the order form.** JLCPCB,
   HQPCB and JiePei all state the same thing: *"if the file is Gerber, we
   process strictly per the file; this option has no effect"* — Gerber cannot
   tell a via from a component hole. V4.12 ships **871 vias: 797 tented +
   74 exposed (33 of them under IC exposed pads)**, counting a via as exposed
   when its centre lies in a pad's mask opening. The 33 on exposed pads are the
   thermal via-in-pad on `U8`, `U10`, `U18` and `U21`.
   The tented/exposed split must be recomputed for every release — never
   copy the numbers from an older revision.
3. **`J4`'s four `SH` holes must NOT be resin-plugged.** They are ⌀0.60 mm
   plated *slots* (Excellon `G85`) that mechanically anchor the USB-C
   receptacle. Plug them and the connector will tear off after a few
   insertions. If you order resin-filled via-in-pad, exclude these explicitly
   in the order notes.

V4.12 drill count: **PTH: 882 round holes + 4 slots = 886; NPTH: 6**.
Board DRC reports **0 violations and 0 unconnected items**.

### Stackup: preferred, not mandatory

The 28 controlled-impedance RF nets are 0.15 mm wide, derived from an L1→In1
dielectric of **0.0994 mm (single-ply 3313 prepreg)**. You do **not** need that
exact stackup:

| Your fab's L1→In1 | Result | Action |
|---|---|---|
| **0.085 – 0.115 mm** | 45–55 Ω | Send as-is (e.g. JLCPCB `JLC06161H-3313`, JiePei `JP06161H-3313B2`) |
| ~0.125 mm (single-ply 2116) | ≈57 Ω | Still fine — 0.02 dB mismatch loss |
| ~0.19 mm (single-ply 7628) | ≈70 Ω | Buildable — 0.12 dB mismatch loss, slightly lower 1090 sensitivity |

The longest RF run is 11.7 mm ≈ λ/13 at 1090 MHz, so mismatch never builds a
standing wave — every case above costs less than the 0.51 dB that an SWR of 2.0
would.

> 🔴 **The on-board IFA antenna, however, does need retuning for your laminate.**
> The 50.0 mm copper length is tied to JLCPCB's 3313 material; a different
> laminate shifts the resonance and worsens SWR — the laminate's εr sets antenna
> resonance, and clearing all six copper layers removes the *copper*, not the
> 1.6 mm of FR-4 underneath. Judge in the enclosure. Irrelevant if you only use
> the external U.FL/SMA antenna.

Full numbers, per-vendor stackup tables and the mismatch-loss derivation:
[`PCB_STACKUP_IMPEDANCE.md`](../PCB_STACKUP_IMPEDANCE.md).

---

## What ships here / 这里交付什么

This directory carries the **results**: the KiCad project, the fabrication
package, and the assembly documents. Open `kicad/` in KiCad 10 to inspect or
modify the current design. The V4.12 package in `release/` corresponds to it.

本目录交付的是**结果**：KiCad 工程、制造文件包、装配文档。
用 KiCad 10 打开 `kicad/` 可以查看或修改当前设计；`release/` 里的 V4.12 制造包与它对应。

| Path | What it is |
|---|---|
| `kicad/` | Schematic + PCB source, openable and editable in KiCad 10 |
| `release/` | Released Gerber, drill, BOM and CPL packages — V4.12 is current, earlier ones are kept as history |
| `ASSEMBLY_MAP-V4.12.pdf` | Per-designator placement map with orientation and polarity |
| `CHECKLIST.md` | Line-by-line check sheet for hand assembly |
| `SELECTIVE_PLACEMENT.md` | Which designators must **not** simply be populated from the BOM |
| `BOM_PURCHASE-zh_CN.md` | Parts list with values, packages and selection constraints |

The V4.12 source package in `release/` and the `kicad/` project are the same
design; they differ only in the wording of a few footprint comments.

`release/` 里的 V4.12 源码包与 `kicad/` 工程是同一份设计，只有少数封装注释的文字不同。

Requires KiCad 10 to open the project (it uses KiCad 10 file formats).
打开工程需要 KiCad 10（文件格式为 KiCad 10）。


---

## License / 许可

MIT, same as the parent repository — see the
[main README](../../README.md#授权协议--licensing).
与主仓库一致（MIT）。

The KiCad project embeds footprints from the KiCad standard libraries, which
are CC-BY-SA 4.0 with an exception explicitly permitting unrestricted use of
boards produced from them — so this does not impose copyleft on your hardware.
本工程内嵌了 KiCad 官方库的封装（CC-BY-SA 4.0，但其例外条款明确允许
由此制造的板子不受限制使用，不会传染到你的硬件）。
