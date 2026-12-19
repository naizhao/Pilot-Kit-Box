#!/usr/bin/env python3
"""板级元数据的**唯一来源**。改版本号只改这一个文件。

## 为什么单独抽出来

**自研的复核脚本全绿，但板子是错的**——因为复核脚本读的是
它自己那份副本，而 Gerber 用的是另一份。

版本号曾散落多处写死（gen_silk.py / gen_brand_silk.py / gen_assembly.py
各自一份）。「记得同步」这种约定就是给未来的自己挖坑。改成 import 之后，
漏改在物理上不可能发生。

## 版本号规则

每次改动实际影响到板子的**制造输出**
（Gerber / 钻孔 / 丝印）就 +0.1。改脚本、改文档不算。
"""

BOARD_NAME = "Pilot Kit Avionics Board"
BOARD_REV = "V3.11"
BOARD_DATE = "2026-09"
COPYRIGHT = "(c) Pilot Kit"
WEBSITE = "https://air.club"
SUBTITLE = "1090 / 978 ADS-B  +  GNSS  +  IMU  +  BARO"

# ⚠️ **文件名不含小版本号，跟 BOARD_REV 是两回事**，别跟着版本号改。
#
# 目录、KiCad 工程、库名、Gerber 输出名统一用 expansion-board-v3，
# **版本迭代只改 BOARD_REV**。
#
# 改这个名字要动 71 个文件、308 处引用，包括 sym-lib-table / fp-lib-table 的
# 库名、原理图里每个 `expansion-board-v3:符号名`、kicad_mod 的 3D 模型路径、
# 还有 .gitignore 里的 fab/ 路径。别轻易再改。
PCB_BASENAME = "expansion-board-v3"

# 板框。丝印居中要用这个算，别在各脚本里各写一份。
#
# 板框是 49.95~150.05，中线是 100.00。gen_brand_silk 按坐标删上一轮的文字、
# gen_silk 按 (X0+X1)/2 生成，两边一旦对不上（偏 0.05mm 丝印上看不出来），
# 旧的删不掉、新的又加一份，板级丝印在同一处叠两层——幂等失效。
X0, Y0, X1, Y1 = 50.0, 50.0, 150.0, 112.0
CX = (X0 + X1) / 2                   # = 100.0，与板框中线一致
