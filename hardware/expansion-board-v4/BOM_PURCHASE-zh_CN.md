# V4.12 器件清单（BOM）

网表变更后重跑 `gen_bom.py` 即可重新生成。

共 231 个元件 / 106 个料号。

| 类别 | 值/规格 | 封装 | 数量 | 位号 | 推荐型号 | 立创料号 | 说明 |
|---|---|---|---|---|---|---|---|
| 二极管 | 1N4148WS | D_SOD-323 | 2 | D10,D7 | 1N4148WS | C2128 | 3V3_BKP → GNSS_VBAT 隔离：挡住主电池放空后电池经 LDO 输出倒灌回输入（TPS7A20 手册明确会损坏器件） |
| 低电容ESD | TPESD8L3.3 0.3pFtyp 0.5pFmax | D_0402_1005Metric | 5 | D2,D3,D4,D5,D6 | TECH PUBLIC TPESD8L3.3CT5G | C2830293 | D2/D3 天线口 + D4/D5 USB D+/D−，同一料号。Cj 0.3pF typ / 0.5pF max；普通 5V ESD 管 Cj 20–50pF 会直接吃掉射频信号。双向、无极性 |
| 备份电池 | MS621FE-FL11E(选贴) | MS621FE-FL11E | 1 | BT1 | Seiko MS621FE-FL11E | — | 3V 可充电锂锰 5.5mAh φ6.8×2.1 焊接式；⚠️只能用 ML/MS 体系，LIR 满电 4.2V 会超 GNSS VBAT 的 3.6V 极限。封装自建（官方 FL11E 焊脚中心距 2.5mm，KiCad 官方库那个是 1.5mm，对不上）。手焊，不进 SMT |
| 射频-978匹配 | 2.7pF | C_0402_1005Metric | 1 | C41 | 风华 0402CG2R7C500NT（C0G） | C1561 | ⚠️必须 C0G |
| 射频-978匹配 | 27nH | L_0402_1005Metric | 1 | L10 | muRata LQW15AN27NH00D（绕线 ±3% SRF3.5G） | C113111 | 备选 Sunltech SCW1005C27NJST C330864（±5% SRF3.5G）、APV AHW1005C-27NJTF C6364690（±5% SRF2.48G） |
| 射频-978匹配 | 3.6pF | C_0402_1005Metric | 2 | C40,C44 | YAGEO AC0402CRNPO9BN3R6（C0G） | C5552081 | ⚠️必须 C0G/NP0，X7R 调不准匹配 |
| 射频-978匹配 | 6.2pF | C_0402_1005Metric | 1 | C42 | 风华 0402CG6R2C500NT（C0G） | C41744 | ⚠️必须 C0G |
| 射频-978匹配 | 6.8nH | L_0402_1005Metric | 2 | L11,L12 | muRata LQW15AN6N8G00D（绕线高Q） | C82919 | 国产替代 Sunltech SCW1005C6N8JST C330847 |
| 射频-978匹配 | 7.5nH | L_0402_1005Metric | 2 | L13,L9 | muRata LQW15AN7N5G00D（绕线高Q） | C82918 | 国产替代 Sunltech SCW1005C7N5JST C330848 |
| 射频-LNA偏置 | 3.32k | R_0402_1005Metric | 1 | R11 | 0402 3.32k ±1% | — | QPL9547 pin1 Vbias；按原厂评估板值，禁止用 0Ω 直连 3V3_RF |
| 射频-LNA去耦 | 470pF C0G | C_0402_1005Metric | 1 | C81 | 0402 470pF C0G/NP0 ±5% | — | BGA2817 pin1 专属 Cdec；贴近 U12，替代料必须锁 C0G/NP0 |
| 射频-LNA馈电扼流 | 18nH 0402CS-18NXGRW | L_0402_1005Metric | 1 | L1 | Coilcraft 0402CS-18NXGRW 或同等高 SRF 绕线 18nH | — | QPL9547 pin7 漏极馈电；按原厂评估板 18nH，替代料必须核对 1090MHz 时仍为感性 |
| 射频-偏置扼流 | 100nH | L_0402_1005Metric | 3 | L14,L18,L8 | DDY WI0402IFR10KST-HF（绕线） | C18221115 | ⚠️SRF 1.4GHz。常见的叠层款 SRF 仅 600-700MHz，在 1090MHz 已变电容会把射频短到电源 |
| 射频-偏置扼流 | 33nH | L_0402_1005Metric | 2 | L15,L2 | APV AHW1005C-33NJTF（绕线） | C6807986 | ⚠️SRF 2.35GHz。GNSS 1575MHz 要求 SRF≥2GHz，叠层款不合格 |
| 射频-检波耦合 | 3pF | C_0402_1005Metric | 1 | C43 | 三环 TCC0402COG3R0C500AT（C0G） | C696883 | ⚠️必须 C0G |
| 射频-端接 | 52.3R | R_0402_1005Metric | 1 | R19 | YAGEO RC0402FR-0752R3L ±1% | C273696 | 必须 ±1%，不可用 51R±5% 代 |
| 射频-耦合/旁路 | 100pF C0G | C_0402_1005Metric | 5 | C31,C32,C33,C34,C35 | 风华 0402CG101J500NT（C0G） | C1546 | C34/C35 决定 1090MHz 检波输入高通，必须锁 C0G/NP0 |
| 晶振 | 12MHz CL=10pF ABM8-272-T3 | Crystal_SMD_3225-4Pin_3.2x2.5mm | 1 | Y1 | Abracon ABM8-12.000MHZ-10-1-U-T3 / ABM8-272-T3 | — | RP2040 主晶振，必须 CL=10pF；配 C19/C20=15pF C0G。换晶振必须连 C19/C20 一起重算 |
| 晶振负载 | 15pF C0G | C_0603_1608Metric | 2 | C19,C20 | 三星 CL10C150JB8NNNC（C0G） | C1644 | 配 ABM8-272-T3(CL=10pF)，C19/C20 必须同值 |
| 电源-PD | CH224K | CH224K_ESSOP-10 | 1 | U18 | CH224K | C970725 | PD 诱骗 9V；4-22V 输入 |
| 电源-充电 | SY6970 | QFN-24-1EP_4x4mm_P0.5mm_EP2.6x2.6mm_ThermalVias | 1 | U19 | SY6970QCC | C5357542 | 5A 充电 + I2C 电量计，1.5MHz |
| 电源-升压 | SY7069 | TSOT-23-6 | 1 | U20 | SY7069ADC | — | 同步升压 5V，I_LIM 3.0A |
| 电源-升压电感 | 4.7uH XEL4030-472MEC | L_Coilcraft_XxL4030 | 1 | L17 | Coilcraft XEL4030-472MEC | — | SY7069 功率电感；替代料必须复核 Isat、Irms、DCR、温升和封装 |
| 电源-电容 | 22uF 16V X5R | C_1206_3216Metric | 1 | C77 | 1206 22uF 16V X5R/X7R | — | SY7069 输出储能；必须标 16V，并核对 5V DC bias 下有效容值 |
| 电源-电感 | 1uH | L_Bourns-SRN4018 | 1 | L16 | 1uH SRN4018 Isat>=5A | — | SY6970 开关电感，配 1.5MHz |
| 连接器 | MX1.25WT-2P BAT | MX1.25WT-2P_1x02-1MP_P1.25mm_Horizontal | 1 | J9 | MX1.25 卧贴 1.25WT-2P | — | 电池座；MP 1.8x2.4/外缘距 7.50，与 PicoBlade 不通用 |
| CC1312R DCDC | 6.8uH | L_0805_2012Metric | 1 | L7 | TDK MLZ2012N6R8LT000 | C82157 | ⚠️全站 0805 里只有它 DCR<300mΩ 且 Isat≥100mA（250mΩ/110mA，刚压线） |
| PD输入储能 | 1uF 25V | C_0603_1608Metric | 1 | C80 | SAMSUNG CL10A105KB8NNNC | C15849 | C80 挂 USB_VBUS；PD 诱骗后是 9V，耐压必须 ≥25V |
| PMOS 高边开关 | AO3401A | SOT-23 | 4 | Q2,Q3,Q4,Q5 | AOS AO3401A | C15127 |  |
| U.FL 座 | U.FL_1090_EXT(经尾线转SMA) | U.FL_Hirose_U.FL-R-SMT-1_Vertical | 1 | J6 | 聚兴泰 AIPEX-1 | C41432122 | IPEX1 板端内针 50Ω / DC~6GHz / VSWR1.3。**规格书标注 3 PADS TYPE**，焊盘与板上 U.FL_Hirose_U.FL-R-SMT-1_Vertical 完全匹配（跨距4.00/间距1.90/2.20×1.05）。4 个：1090外接/978/GNSS外接/GNSS内置patch。外接的两个另配 U.FL→SMA 尾线。⚠️ 换牌子必须核对焊盘数——四焊盘款（如品赞 C5299419）会多一脚悬空 |
| U.FL 座 | U.FL_978 | U.FL_Hirose_U.FL-R-SMT-1_Vertical | 1 | J5 | 聚兴泰 AIPEX-1 | C41432122 | IPEX1 板端内针 50Ω / DC~6GHz / VSWR1.3。**规格书标注 3 PADS TYPE**，焊盘与板上 U.FL_Hirose_U.FL-R-SMT-1_Vertical 完全匹配（跨距4.00/间距1.90/2.20×1.05）。4 个：1090外接/978/GNSS外接/GNSS内置patch。外接的两个另配 U.FL→SMA 尾线。⚠️ 换牌子必须核对焊盘数——四焊盘款（如品赞 C5299419）会多一脚悬空 |
| U.FL 座 | U.FL_GNSS_EXT(经尾线转SMA) | U.FL_Hirose_U.FL-R-SMT-1_Vertical | 1 | J2 | 聚兴泰 AIPEX-1 | C41432122 | IPEX1 板端内针 50Ω / DC~6GHz / VSWR1.3。**规格书标注 3 PADS TYPE**，焊盘与板上 U.FL_Hirose_U.FL-R-SMT-1_Vertical 完全匹配（跨距4.00/间距1.90/2.20×1.05）。4 个：1090外接/978/GNSS外接/GNSS内置patch。外接的两个另配 U.FL→SMA 尾线。⚠️ 换牌子必须核对焊盘数——四焊盘款（如品赞 C5299419）会多一脚悬空 |
| U.FL 座 | U.FL_VHF(经尾线转SMA) | U.FL_Hirose_U.FL-R-SMT-1_Vertical | 1 | J10 | 聚兴泰 AIPEX-1 | C41432122 | IPEX1 板端内针 50Ω / DC~6GHz / VSWR1.3。**规格书标注 3 PADS TYPE**，焊盘与板上 U.FL_Hirose_U.FL-R-SMT-1_Vertical 完全匹配（跨距4.00/间距1.90/2.20×1.05）。4 个：1090外接/978/GNSS外接/GNSS内置patch。外接的两个另配 U.FL→SMA 尾线。⚠️ 换牌子必须核对焊盘数——四焊盘款（如品赞 C5299419）会多一脚悬空 |
| U.FL 座 | U.FL→内置patch | U.FL_Hirose_U.FL-R-SMT-1_Vertical | 1 | J8 | 聚兴泰 AIPEX-1 | C41432122 | IPEX1 板端内针 50Ω / DC~6GHz / VSWR1.3。**规格书标注 3 PADS TYPE**，焊盘与板上 U.FL_Hirose_U.FL-R-SMT-1_Vertical 完全匹配（跨距4.00/间距1.90/2.20×1.05）。4 个：1090外接/978/GNSS外接/GNSS内置patch。外接的两个另配 U.FL→SMA 尾线。⚠️ 换牌子必须核对焊盘数——四焊盘款（如品赞 C5299419）会多一脚悬空 |
| USB VBUS分压 | 30k | R_0603_1608Metric | 1 | R50 | UNI-ROYAL 0603WAF3002T5E | C22984 | R50 上臂；R51 下臂 10k |
| USB-C | USB-C_GT-USB-7004B | USB_C_Receptacle_G-Switch_GT-USB-7004B | 1 | J4 | G-Switch GT-USB-7004B（C5368946） | — | RP2040 刷机口；L10.0 长体，口面比 HRO 前伸 2.81mm |
| VBUS分压滤波 | 10nF C0G | C_0603_1608Metric | 1 | C87 | 0603 10nF C0G/NP0 25V以上 | — | C87，USB_VBUS_SENSE 对地，必须 C0G/NP0，不要用 X7R 替代 |
| 储能 | 22uF | C_0805_2012Metric | 2 | C60,C66 | Samsung CL21A226MAQNNNE | C45783 | 25V ±20% X5R。25V 比原设计的 16V 更高，向上兼容；±20% 对储能电容够用（X5R 在直流偏压下本就掉一半容值） |
| 去耦 | 100nF | C_0603_1608Metric | 28 | C10,C100,C11,C12,C13,C14…(28) | 国巨 CC0603KRX7R9BB104 | C14663 |  |
| 射频开关 | XA17-G4K | SOT-363_SC-70-6 | 2 | U16,U17 | 信路达 XA17-G4K | C513494 | 单一料号，不列双源。SOT-363 很小，建议多备 3 颗 |
| 晶振 | 32.768kHz FC-135 | Crystal_SMD_3215-2Pin_3.2x1.5mm | 1 | Y3 | EPSON Q13FC13500004 | C32346 |  |
| 晶振 | 48MHz ABM8W-7pF | Crystal_SMD_3225-4Pin_3.2x2.5mm | 1 | Y2 | Abracon ABM8W-48.0000MHZ-7-D1X-T3 | C6732653 | CC1312R 主晶振，7pF 负载 |
| 晶振负载 | 18pF | C_0603_1608Metric | 3 | C68,C69,C89 | 三星 CL10C180JB8NNNC | C1647 | 配 Y3 Q13FC13500004(FC-135) 的 CL=12.5pF → C=(12.5−3)×2=19pF 取标称 18pF。两颗必须同值，⚠️必须 C0G |
| 检波器电源RC | 10R | R_0402_1005Metric | 1 | R54 | UNI-ROYAL 0402WGF100JTCE（±5%） | C25077 | R54，3V3_RF → AD8313 VPOS 的隔离电阻 |
| 源端阻尼 | 33R | R_0603_1608Metric | 1 | R57 | UNI-ROYAL 0603WAF330JT5E | C23140 | R57，TLV3501 输出串阻（P2-10） |
| 电源-REGN储能 | 4.7uF(带电源版) | C_0603_1608Metric | 1 | C71 | Samsung CL10A475KO8NNNC | C19666 | C71：CHG_REGN 去耦，仅带电源版贴；不带电源版随 U19 整组不贴 |
| 电源-变体电阻 | 5.1k DNP(带电源版) | R_0603_1608Metric | 2 | R7,R8 | 0603 5.1k 1% | — | R7/R8：带电源版不贴；不带电源版必须贴，两种变体不得混装 |
| 电源-热敏 | NCP18XH103F03RB 10k NTC | R_0603_1608Metric | 1 | RT1 | Murata NCP18XH103F03RB / TDK NTCG163JF103FT1 / 国产 0603 10K 1% | — | **必须是贴片 NTC，不是普通电阻**。电池用 3M 胶直接贴 B 面、无间隙，插件玻璃头放不下。B25/85=3428K 与 datasheet 的 103AT-2(3435K) 差 0.2%，分压电阻 R39/R40 不用改 |
| 电源-电容 | 10uF | C_1206_3216Metric | 1 | C72 | 1206 10uF 25V X5R/X7R | — | SY6970 PMID，手册明确要求 10µF；接 9V 侧**耐压必须 25V**，并核对所选料在 9V DC bias 下的有效容值 |
| 电源-电容 | 22uF | C_1206_3216Metric | 1 | C76 | 1206 22uF 10V X5R/X7R | — | 其余 SYS/BAT 储能位；核对工作电压下有效容值 |
| 电源-电容 | 47nF | C_0603_1608Metric | 1 | C70 | 0603 47nF 25V X7R | — | SY6970 BST 自举 |
| 电源-电阻 | 150k | R_0603_1608Metric | 1 | R42 | 0603 150k 1% | — | FB 下分压；470k/150k → 4.96V |
| 电源-电阻 | 180R | R_0603_1608Metric | 1 | R38 | 0603 180R 1% | — | SY6970 R_ILIM；K_ILIM=360A·Ω → 2A |
| 电源-电阻 | 31.6k | R_0603_1608Metric | 1 | R40 | 0603 31.6k 1% | — | NTC 分压下臂（E96 最近值） |
| 电源-电阻 | 470k | R_0603_1608Metric | 1 | R41 | 0603 470k 1% | — | SY7069 FB 上分压 |
| 电源-电阻 | 5.62k | R_0603_1608Metric | 1 | R39 | 0603 5.62k 1% | — | NTC 分压上臂（E96 最近值） |
| 电阻 | 10k | R_0402_1005Metric | 3 | R52,R53,R61 | UNI-ROYAL 0402WGF1002TCE | C25744 | R52/R53，BNO085 ENV 上拉 |
| 磁力计储能 | 4.7uF | C_0603_1608Metric | 1 | C15 | Samsung CL10A475KO8NNNC | C19666 | 低 ESR，QMC5883P 要求 |
| 自恢复保险丝 | 6V/200mA | Fuse_0805_2012Metric | 4 | F2,F3,F4,F5 | 金瑞 JK-SMD0805-020-30V | C516070 | Ih=200mA，30V 耐压 |
| 隔直/旁路 | 100pF | C_0402_1005Metric | 11 | C21,C30,C36,C38,C39,C45…(11) | 风华 0402CG101J500NT（C0G） | C1546 | 隔直非匹配位，技术上 X7R 也够用（1090MHz 阻抗 1.46Ω，全路径实算差 0.13dB）。 |
| IFA 匹配-并联 | DNP 并-天线侧 | C_0603_1608Metric | 1 | ZP1 | 预留位，默认不贴 | — | 0603 封装，便于换值。 |
| IFA 匹配-并联 | DNP 并-电台侧 | C_0603_1608Metric | 1 | ZP2 | 预留位，默认不贴 | — | 默认 DNP |
| 储能 | 10uF | C_0805_2012Metric | 8 | C1,C18,C73,C74,C75,C91…(8) | 任意 10uF X5R 0805 | — |  |
| 去耦 | 1uF | C_0402_1005Metric | 2 | C48,C5 | 任意 1uF X5R | — |  |
| 去耦/隔直 | 100nF | C_0402_1005Metric | 3 | C37,C52,C99 | Samsung CL05B104KB54PNC（100nF 50V X7R ±10%） | C307331 | C99 为 TCXO 隔直，100nF 满足 Epson Cc≥10nF |
| 实验跳线 | 0R DNP(旁路外接) | R_0402_1005Metric | 1 | R24 | 0R（默认不贴） | — | 拆开关后硬跳外接支路，做「有开关 vs 无开关」灵敏度对比 |
| 实验跳线 | 0R DNP(旁路板载) | R_0402_1005Metric | 1 | R25 | 0R（默认不贴） | — | 同上，硬跳板载 IFA |
| 指示灯 | LED 红/黄(Vf2.0-2.2) | LED_0805_2012Metric | 2 | D8,D9 | TF-C170KRKT(红) / TF-C170KSKT(黄) | — | 20mA 是额定值，本板按 ~1mA 用（R64/R65 限流 1k），1mA 已经很亮且省电 |
| 电阻 | 2.2k | R_0603_1608Metric | 1 | R63 | 任意 2.2k ±1% | — | BT1 充放电限流；充电 0.4mA(0.07C)、放电压降 22mV。 |
| 调试跳线 | 0R DNP(TCXO探测隔离) | R_0603_1608Metric | 1 | R66 | 0R（默认不贴） | — | R66：把 J11.pin1 的 26MHz 探测点与 BK4819 振荡节点隔开。那根分支 120mm 走 In2，贴上就给 TG-5006CG 加约 17pF，而手册负载预算只有 10pF ±10%——幅度不够可能不起振。只在要用测试夹看 26MHz 时手焊一颗 0Ω，用完拆掉 |
| DNP-检波器上拉 | 1k DNP | R_0402_1005Metric | 1 | R30 | 不采购/不贴 | — | R30 必须 DNP：RF_DET_OUT 与 3V3_RF 之间不得直流相连 |
| DNP-比较器输出 | 1k DNP | R_0603_1608Metric | 1 | R36 | 不采购/不贴 | — | R36 必须 DNP，避免 3V3_RF 与 3V3_DIG 通过上拉直流相连 |
| IFA 匹配-串联 | CUT BRIDGE / 0603 | L_0603_1608Metric_Bridged | 1 | ZS1 | 无器件（默认铜桥） | — | ZS1 默认 DNP，由独立铜桥直通；调试切桥后可焊 0603 串联匹配件。禁止铜桥未切时并焊匹配件 |
| USB 串阻 | 27R | R_0603_1608Metric | 2 | R10,R9 | 通用件 | — |  |
| 上/下拉 | 10k | R_0603_1608Metric | 19 | R1,R17,R18,R26,R27,R32…(19) | 通用件 | — |  |
| 上拉 | 4.7k | R_0603_1608Metric | 2 | R2,R3 | 通用件 | — |  |
| 主电源键 | TS24CA | SW_TS24CA_2x4_SideAct | 1 | SW3 | 深圳首韩 TS24CA 侧按轻触开关 2x4 | — | 50mA/12VDC、行程 0.15±0.05mm、驱动力 160±50gf、寿命 2 万次；需 2 个 φ0.55 NPTH 定位孔；外壳按压销按它的按钮中心高 0.95mm 定孔位。 |
| 主芯片 | AD8313ARMZ | MSOP-8_3x3mm_P0.65mm | 1 | U14 | AD8313ARMZ | — |  |
| 主芯片 | ATGM336H-6N-74 | ATGM336H_LCC-18 | 1 | U7 | ATGM336H-6N-74 | — |  |
| 主芯片 | BGA2817 | SOT-363_SC-70-6 | 1 | U12 | BGA2817 | — |  |
| 主芯片 | BMP388 | BMP388_LGA-10 | 1 | U5 | BMP388 | — |  |
| 主芯片 | BNO085 | BNO085_LGA-28 | 1 | U4 | BNO085 | — |  |
| 主芯片 | CC1312R1F3RGZR | QFN-48-1EP_7x7mm_P0.5mm_EP5.15x5.15mm | 1 | U10 | CC1312R1F3RGZR | — |  |
| 主芯片 | ME6211C33M5 | SOT-23-5 | 1 | U1 | ME6211C33M5 | — |  |
| 主芯片 | QMC5883P | LGA-16_3x3mm_P0.5mm | 1 | U6 | QMC5883P | — |  |
| 主芯片 | QPL9547TR7 | DFN-8-1EP_2x2mm_P0.5mm_EP0.86x1.55mm | 1 | U11 | QPL9547TR7 | — |  |
| 主芯片 | RP2040 | QFN-56-1EP_7x7mm_P0.4mm_EP3.2x3.2mm | 1 | U8 | RP2040 | — |  |
| 主芯片 | TA0970A | TA0970A_SMD3838-6 | 2 | FL1,FL2 | TA0970A | — |  |
| 主芯片 | TLV3501(TOKMAS) | SOT-23-6 | 1 | U15 | TLV3501(TOKMAS) | — |  |
| 主芯片 | TPS7A2033PDBVR | SOT-23-5 | 3 | U2,U23,U3 | TPS7A2033PDBVR | — |  |
| 主芯片 | W25Q128JVSIQ | SOIC-8_5.3x5.3mm_P1.27mm | 1 | U9 | W25Q128JVSIQ | — |  |
| 主芯片-航空射频 | BK4819QN32SC | QFN-32-1EP_4x4mm_P0.4mm_EP2.65x2.65mm | 1 | U21 | BK4819QN32SC（博通 Beken） | — | 18–660MHz 收发器，只用接收；PAOUT 不接、PA 不使能（RX-only） |
| 分压/下拉 | 100k | R_0603_1608Metric | 1 | R33 | 通用件 | — |  |
| 去耦 | 1uF | C_0603_1608Metric | 13 | C101,C102,C2,C28,C29,C3…(13) | 通用件 | — |  |
| 对插排针 | J3_HAT_2x20_SMD排针 | PinHeader_2x20_P2.54mm_Vertical_SMD | 1 | J1 | 2×20 2.54mm 贴片排针 | — | 排针长 51 mm、贴片脚 2.85 mm，配合板间距 7.0 mm |
| 射频开关测试座 | 818024668 (DNP) | ECT818024668_Bridged | 1 | J7 | ECT818024668 | — | 默认 DNP，独立铜桥导通；需要装座时先切断铜桥。818024666 仅后续备选，不与本封装混用 |
| 旁路 | 100pF | C_0603_1608Metric | 3 | C55,C56,C88 | 通用件 | — |  |
| 晶振-航空参考 | 26MHz TCXO <=2.5ppm | Crystal_SMD_2520-4Pin_2.5x2.0mm | 1 | Y4 | Epson TG-5006CG-12H（2520） | — | BK4819 要求参考 ≤±2.5ppm；输出削峰正弦，需交流耦合进 XI |
| 板载1090天线 | IFA_1090 | ANT_IFA_1090MHz | 1 | ANT1 | PCB 铜箔（无器件） | — | PCB 铜箔，无器件，不占 BOM |
| 滤波 | 1nF | C_0603_1608Metric | 1 | C51 | 通用件 | — |  |
| 滤波 | 200pF | C_0603_1608Metric | 1 | C47 | 通用件 | — |  |
| 滤波 | 3pF | C_0603_1608Metric | 1 | C46 | 通用件 | — |  |
| 调试焊盘 | 调试焊盘阵列 2x10 | TestPad_2x10_P2.54mm | 1 | J11 | PCB 焊盘，无器件 | — | CC1312R 的 cJTAG(TMSC/TCKC/RESET) + RP2040 的 SWD/BOOTSEL/复位/自检回环 + airband 四根，20 路一个夹子夹完；配 2x10p 测试夹，不采购 |
| 跳线 | 0R | R_0603_1608Metric | 7 | R21,R22,R23,R37,R48,R49…(7) | 通用件 | — |  |
| 限流/偏置 | 1k | R_0603_1608Metric | 6 | R31,R4,R43,R64,R65,R67 | 通用件 | — |  |
| 音频ADC | PCM1808PWR | TSSOP-14_4.4x5mm_P0.65mm | 1 | U22 | PCM1808PWR（TI） | C55513 | 24bit/96kHz 立体声 ADC，SNR99dB，无 I²C（避免与载板 ES7210 0x40 冲突） |
