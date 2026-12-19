# V5 扩展板（V5.3 制造与装配文件）

V5 是第五代集成扩展板。**KiCad 设计源不随本仓库发布**：本目录提供完整的 **V5.3** 制板、贴片、位号装配图与核对清单，供个人非商业自行打板、贴片、手焊和装机（授权遵循 `hardware/LICENSE`，`CC-BY-NC-SA-4.0`）。

> 👉 **新手完整路线**：[V5.3 完整采购清单（含全部 315 颗料 + 非 PCB 外围）](BOM_V5.3_COMPLETE.md) → [交互式贴片助手 pcb.pilotkit.app（选 V5.3）](https://pcb.pilotkit.app/) → [从零装机与三芯片首次烧录指南](../../docs/v5_quickstart-zh_CN.md)。

## 复刻须知 / Build Notes

- **版本口径**：当前公开的是 **V5.3 制造与装配包**；配套 3D 打印外壳见 [`3d-case/v5/`](../../3d-case/v5/)（整机 STEP 见 [`3d-case/pilot-kit-box-5.stp.zip`](../../3d-case/pilot-kit-box-5.stp.zip)）。
- **制板与贴片成本**：本板为 **6 层板 + 盘中孔树脂塞孔铜盖帽**，板厂报价较高；`max` 方案含 32 种（53 颗）无立创编号器件需自购或客供，下单前请先核价与核料。
- **上电测试要求**：裸板无电池状态下仅插 USB 供电可能出现瞬时供电塌陷；测试与日常使用请接入电池（`J9`）或由 `J1.1` 稳定提供 5 V 供电。
- **验证状态**：V5.3 原理图与网表已完成核对，外置 GNSS/1090 及核心数字/显示/轨迹/飞计链路已实板运行；航空电台（AIRBAND）及板载天线性能仍在持续实测优化中，后续可能随硬件迭代更新版本。
- **授权与商标**：本制造文件按 `CC-BY-NC-SA-4.0` 仅限个人与非商业用途，禁止销售成品板、空板、套件或商业代工；“Pilot Kit” 名称与 Logo 不随许可授予，详见仓库根目录 [`LICENSING.md`](../../LICENSING.md)。

## 板面预览 / Board Renders

| 正面 / Top | 背面 / Bottom |
|---|---|
| <img src="render/top.png" alt="V5.3 top render" width="420"> | <img src="render/bottom.png" alt="V5.3 bottom render" width="420"> |

## 目录内容 / Files Included

| 文件 | 内容与用途 |
|---|---|
| [`BOM_V5.3_COMPLETE.md`](BOM_V5.3_COMPLETE.md) | **一站式完整采购与备料清单**（整机外围件 + 全部 107 组/315 颗 PCB 器件精确型号与防踩坑要点） |
| [`release/gerber/expansion-board-v5-gerber-JLC-V5.3-20261112-9b2b37c9-no-notes.zip`](release/gerber/) | 制板包：13 个 RS-274-X 图层（六铜层、双面阻焊/丝印/锡膏、板框）＋ PTH/NPTH 两份 Excellon，共 15 个文件，无其他夹带 |
| [`release/smt/BOM-V5.3-full.csv`](release/smt/) + `CPL-V5.3-full.csv` | 贴片方案 **full**（232 位，纯板厂常见库料；BOM 与 CPL 须同名配对） |
| [`release/smt/BOM-V5.3-max.csv`](release/smt/) + `CPL-V5.3-max.csv` | 贴片方案 **max**（314 位，全正面，其中 32 种/53 颗无立创号料需自购/客供） |
| [`ASSEMBLY_MAP-V5.3-zh_CN.pdf`](ASSEMBLY_MAP-V5.3-zh_CN.pdf) / [`ASSEMBLY_MAP-V5.3.pdf`](ASSEMBLY_MAP-V5.3.pdf) | **V5.3 高清位号装配图（中 / 英）**：手焊剩余器件、查位号与 1 脚方向必备 |
| [`CHECKLIST-V5.3.pdf`](CHECKLIST-V5.3.pdf) / [`CHECKLIST-V5.3.xlsx`](CHECKLIST-V5.3.xlsx) | **V5.3 逐项装配核对清单（PDF / Excel）**：手贴/补焊逐颗勾选 |
| [`render/assembly-top.pdf`](render/assembly-top.pdf) / [`render/assembly-bottom.pdf`](render/assembly-bottom.pdf) | 矢量正/背面装配丝印图（可无限放大查看细小 0402 位号） |

## 制板参数（下单时核对）

- 板框 **100 × 79 mm** 直角矩形，**6 层，板厚 1.6 mm**；外层铜 1 oz、内层铜 0.5 oz。
- 叠层按嘉立创 `JLC06161H-3313`（与 V4 相同）；铜层顺序 F.Cu / In1–In4 / B.Cu，内层按文件名顺序加工。
- **盘中孔必须采用树脂塞孔＋铜盖帽**（via-in-pad 树脂塞孔、铜帽封堵）：板上含散热焊盘盘中孔，不做塞孔盖帽会出现焊盘漏锡。
- 文件内最小孔径 0.20 mm，最小普通线宽 0.13 mm；不要按旧版“全部 0.30 mm 孔 / 0.15 mm 线宽”的说明下单。
- 钻孔数据（与包内文件一致）：PTH 共 2646 个圆孔＋4 个槽；NPTH 共 4 个圆孔，不得镀铜。
  - 圆孔按刀径：0.20 mm × 3、0.30 mm × 2639、2.70 mm × 4（H1–H4 金属化安装孔，保持开口）。
  - 4 个槽均为 J4 的金属化槽，刀径 0.60 mm，全长两处 1.50 mm、两处 1.20 mm；**槽孔保持开口，不按普通过孔塞孔**。
  - NPTH：0.55 mm × 2（SW3）、0.60 mm × 2（J4）。
- 过孔全部为通孔（无盲孔/埋孔）；Gerber 只表达图形与阻焊开口，工艺选项以订单配置为准。

## 贴片与手焊说明

两套 SMT 方案**二选一**，不可累加下单：

| 方案 | 位号数 | 范围 |
|---|---:|---|
| `full` | 232 | 贴片厂可直接配齐的器件（剩余 82 颗正面件 + 背面 `RT1` 对照装配图手焊） |
| `max` | 314 | 全部正面位号；BOM 中 `编号` 列为空的 32 种（53 颗，含晶振、陶瓷天线、射频感容、连接器、电池座等）需自购或客供 |

- CPL 坐标为 PCB 绝对原点、单位 mm，`Layer` 全部为 `T`（正面单面贴装）；极性与旋转以贴片厂预览结合 [`ASSEMBLY_MAP-V5.3-zh_CN.pdf`](ASSEMBLY_MAP-V5.3-zh_CN.pdf) 逐个核对为准。
- **`RT1`（电池测温 NTC）在背面**，两套 CPL 均不含，单面贴装后手焊到 B 面：**`NCP18XH103F03RB`（10 kΩ NTC，0603）**，中心 `(70.0, 96.0)`（PCB 绝对原点）、旋转 90°；装机时须贴住电池以测温。
- **默认 DNP（8 位不贴）**：`C137`、`C138`、`C171`、`C172`、`J7`、`R30`、`R36`、`R66`。
- `BT1`（MS621FE 备份电池，选贴）、`J9`、`SW3`、`D8`/`D9` 仅在 `max` 中；选 `full` 时手工焊接。

## 整机外围件与首次烧录

除本板外，拼装完整盒子还需 Waveshare ESP32-P4 4.3 寸主机板、单节锂电池（推荐 `955465`，配 **`MX1.25 2P`** 1.25 mm 插头，插 `J9` 前务必核对正负极）、microSD 卡、U.FL→SMA 馈线及 3D 打印外壳（[`3d-case/v5/`](../../3d-case/v5/)）。

完整物料清单见 **[`BOM_V5.3_COMPLETE.md`](BOM_V5.3_COMPLETE.md)**；手焊定位可直接打开 **[贴片助手 pcb.pilotkit.app](https://pcb.pilotkit.app/)**（选择 `V5.3`）；三芯片（ESP32-P4 / RP2040 / CC1312R）空板首次烧录与 SD 卡离线地图准备步骤，见：
👉 **[`docs/v5_quickstart-zh_CN.md`](../../docs/v5_quickstart-zh_CN.md)**

## 制造包校验

| 文件 | SHA256 |
|---|---|
| `expansion-board-v5-gerber-JLC-V5.3-20261112-9b2b37c9-no-notes.zip` | `4aa7a7243cfe01b1087bb34f12560a6e501c67e6d0d1a5a72eaddf43aca8d86f` |
| `BOM-V5.3-full.csv` | `f78fdeaae113113827bcb7428620e302a961c6f37d7b9e8e7c3a5e96ad43f9cc` |
| `CPL-V5.3-full.csv` | `1a261ba348cc90560e328de39ab71ec33824d4b03e75d5c78a9971ce2aa3bf64` |
| `BOM-V5.3-max.csv` | `6115af2054c5cd57518c0a7d36f9b4d0ab0756acfdcf9823b33036e4bf091216` |
| `CPL-V5.3-max.csv` | `41c60fcd004c64b511ca067d53fb9fd3a0512f63a5874076dd409321bd347ca1` |
