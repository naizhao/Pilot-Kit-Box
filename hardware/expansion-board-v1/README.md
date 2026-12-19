# v1 载板（2.4 寸，8pin LCD 转接）/ v1 Carrier Board (2.4-inch, 8-pin LCD)

> **v1 历史归档**：2.4 寸半透反射屏时代的模块载板，ESP32-P4-WIFI 模组、IMU/GPS/气压计等模块直插本板，使用嘉立创 EDA（EasyEDA Pro）绘制。保留供历史参考。
>
> **v1 Historical Archive**: Modular carrier board from the 2.4-inch transflective-LCD generation (drawn in EasyEDA Pro). Kept for historical reference.

## 板图 / Board Views

| 3D · 正面 / 3D Front | 3D · 背面（电池面）/ 3D Back (battery side) |
|---|---|
| <img src="../../images/pcb-3d-front.png" alt="v1 carrier board 3D front" width="420"> | <img src="../../images/pcb-3d-back.png" alt="v1 carrier board 3D back" width="420"> |

| 布线 · 顶层 / Routing Top | 布线 · 底层 / Routing Bottom |
|---|---|
| <img src="../../images/pcb-front.png" alt="v1 carrier routing top" width="420"> | <img src="../../images/pcb-back.png" alt="v1 carrier routing bottom" width="420"> |

| 已打样实物 / Fabricated | 装配完成 / Assembled |
|---|---|
| <img src="../../images/pcb-finish.jpg" alt="v1 carrier fabricated" width="420"> | <img src="../../images/assemble.jpg" alt="v1 carrier assembled" width="420"> |

## 工程文件 / Project Files

| 路径 / Path | 内容 / Contents |
|---|---|
| [`schematic/lcd-2.4in-8pin.json`](schematic/lcd-2.4in-8pin.json) | 原理图（立创 EDA Pro 原生）/ Schematic (EasyEDA Pro native) |
| [`pcb/lcd-2.4in-8pin.json`](pcb/lcd-2.4in-8pin.json) | PCB（立创 EDA Pro 原生）/ PCB (EasyEDA Pro native) |
| [`project/Pilot-Kit-Box.epro2`](project/Pilot-Kit-Box.epro2) | 立创 EDA Pro 工程包 / EasyEDA Pro project archive |
| [`3d/3dshell.zip`](3d/3dshell.zip) | 3D 外壳 / 3D enclosure archive |

## 硬件版本谱系 / Hardware Lineage

- **v1（本目录）**：2.4 寸模块载板（嘉立创 EDA）
- **v2**：[`../expansion-board-v2/`](../expansion-board-v2/) — 微雪 4.3 屏 SDR RTL 镂空板（嘉立创 EDA）
- **v3**：[`../expansion-board-v3/`](../expansion-board-v3/) — 脱离外置 SDR 的首代集成扩展板（KiCad）
- **v4**：[`../expansion-board-v4/`](../expansion-board-v4/) — 集成电源管理与完整 6 层扩展板（KiCad）
- **v5**：[`../expansion-board-v5/`](../expansion-board-v5/) — 第五代高集成扩展板（制造文件发布）
