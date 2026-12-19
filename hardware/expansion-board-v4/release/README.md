# V4.12 制板与装配文件入口

本页是 V4.12 制造及装配文件的入口。KiCad 工程在 `../kicad/`。目录里的旧版本文件仅供追溯，不用于本版订单。

| 产物 | 文件 |
|---|---|
| Gerber＋钻孔 | [V4.12 制板包](expansion-board-v4-gerber-JLC-V4.12-20261017.zip) |
| KiCad 工程、库、3D 模型 | [配套源包](expansion-board-v4-kicad-V4.12-20261017.zip) |
| 器件清单 | [BOM_PURCHASE-zh_CN.md](../BOM_PURCHASE-zh_CN.md)（中文） |
| 装配资料 | [中文说明](../ASSEMBLY-zh_CN.md) / [装配图 PDF](../ASSEMBLY_MAP-V4.12-zh_CN.pdf) / [核对清单 Excel](../CHECKLIST-V4.12.xlsx) / [核对清单 PDF](../CHECKLIST-V4.12.pdf) |
| 校验 | [SHA256 校验清单](SHA256SUMS-V4.12-20261017.txt) |

## SMT 配套文件

以下四套均为 F 面贴装方案，BOM 与 CPL 必须同名配对；它们是不同的贴装范围，不能混配。无电源版本的选贴规则以装配说明为准。

| 方案 | 位号数 | BOM | CPL |
|---|---:|---|---|
| minimal | 28 | [BOM](smt/BOM-V4.12-minimal.csv) | [CPL](smt/CPL-V4.12-minimal.csv) |
| passives | 92 | [BOM](smt/BOM-V4.12-passives.csv) | [CPL](smt/CPL-V4.12-passives.csv) |
| full | 175 | [BOM](smt/BOM-V4.12-full.csv) | [CPL](smt/CPL-V4.12-full.csv) |
| max | 215 | [BOM](smt/BOM-V4.12-max.csv) | [CPL](smt/CPL-V4.12-max.csv) |

## 本版装配要点

- J7 使用 **ECT818024668**，默认不贴、铜桥导通；需要装座时先切断铜桥。C53 100pF 保留隔直。
- ZS1 默认不贴 0Ω，铜桥导通；需要串联匹配时切桥后再焊器件。J7/ZS1 不进入任何 SMT 方案。
- H3/H4 为 GND 金属化孔（2.7mm 孔、5.4mm 焊环）；H1/H2 保持非金属化孔及天线净空。微雪铜柱不接地，本板两孔接地不代表两板铜柱已共地。
- R7/R8 仅无电源版贴，带电源版不贴。BT1/J9/RT1 位于 B 面，F 面 SMT 后手焊；J11 为裸焊盘，不贴座。
- D8/D9 在 max 中，full 使用自备料后焊；按装配说明使用低 Vf LED。

## 制造数据

- 板框 100.100 × 62.100 mm；235 个封装、1979 段走线、871 个过孔（604 个 GND）。
- DRC：**0 违规、0 未连接**；另有 213 项原理图与 PCB 的一致性提示。
- Gerber 包共 15 个文件：13 个 RS-274-X Gerber（六铜层、双面阻焊、丝印、锡膏、板框），以及分开的 PTH、NPTH 钻孔文件。
- PTH 为 882 个圆孔加 4 个槽孔；NPTH 为 6 个圆孔。H3/H4 在 PTH，H1/H2 在 NPTH。
- `../kicad/expansion-board-v4.kicad_pcb` 的 SHA256：`ed0860d32a93966b40935d9c32209657a62727d3f06423e2ce612110561a2707`。

## 验证边界

V4.12 是定版发布。整机 EMC、GNSS 定位、1090 接收率和反复拆装尚无完整的实测记录。Y4 的 3.3V 供电超出器件手册的推荐范围（2.85–3.15V），这一偏差尚未验证。
