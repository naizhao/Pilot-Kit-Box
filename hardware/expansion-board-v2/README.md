# v2 扩展板 —— 微雪 4.3 屏 SDR RTL 镂空板（嘉立创 EDA）

> **v2 历史归档**：配合 **Waveshare ESP32-P4-WIFI6-Touch-LCD-4.3** 使用的 SDR RTL 镂空版底板，RTL-SDR dongle 从板上镂空位插入固定。使用嘉立创 EDA（EasyEDA Pro）绘制，自 v3 起改用 KiCad。保留供历史参考。

## 制造与工程文件

| 路径 | 内容 |
|---|---|
| [`gerber/Pilot_Kit_Box_Waveshare_4.3_PCB_20260731_044820.zip`](gerber/Pilot_Kit_Box_Waveshare_4.3_PCB_20260731_044820.zip) | 2 层板打样 Gerber 制造包（仅含 Gerber 与钻孔/测试数据，无夹带说明） |
| [`schematic/waveshare-esp32-p4-wifi6-touch-lcd-4.3.json`](schematic/waveshare-esp32-p4-wifi6-touch-lcd-4.3.json) | 原理图（立创 EDA Pro 原生） |
| [`pcb/waveshare-esp32-p4-wifi6-touch-lcd-4.3.json`](pcb/waveshare-esp32-p4-wifi6-touch-lcd-4.3.json) | PCB（立创 EDA Pro 原生） |
| [`render/board-top.png`](render/board-top.png) | 顶面铜层渲染图 |

## 基本参数

| 项 | 值 |
|---|---|
| 层数 | 2 层 |
| 板框 | 100.3 × 60.3 mm（由 Gerber 解析） |
| 导出名 | `Pilot_Kit_Box_Waveshare_4.3_PCB` |

## 板图 / Board View

<p align="center">
  <img src="render/board-top.png" alt="v2 board top side" width="860">
</p>

## 硬件版本谱系 / Hardware Lineage

- **v1**：[`../expansion-board-v1/`](../expansion-board-v1/) — 2.4 寸模块载板（嘉立创 EDA）
- **v2（本目录）**：微雪 4.3 屏 SDR RTL 镂空板（嘉立创 EDA）
- **v3**：[`../expansion-board-v3/`](../expansion-board-v3/) — 脱离外置 SDR 的首代集成扩展板（KiCad）
- **v4**：[`../expansion-board-v4/`](../expansion-board-v4/) — 集成电源管理与完整 6 层扩展板（KiCad）
- **v5**：[`../expansion-board-v5/`](../expansion-board-v5/) — 第五代高集成扩展板（制造文件发布）

---

# Expansion Board v2 — RTL-SDR Cutout Board for Waveshare 4.3 (EasyEDA Pro)

> **v2 Historical Archive**: Base board for the **Waveshare ESP32-P4-WIFI6-Touch-LCD-4.3** featuring a cutout to hold an RTL-SDR dongle. Drawn in EasyEDA Pro (from v3 onward, designs moved to KiCad). Kept for historical reference.

| Item | Value |
|---|---|
| Layers | 2 |
| Outline | 100.3 × 60.3 mm (parsed from the Gerber outline) |
| Export | `gerber/Pilot_Kit_Box_Waveshare_4.3_PCB_20260731_044820.zip` |
| Schematic / PCB | `schematic/` & `pcb/` (EasyEDA Pro JSON) |
