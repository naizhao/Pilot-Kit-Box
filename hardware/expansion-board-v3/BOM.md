# 器件清单（BOM，由 tools/gen_bom.py 从网表自动导出）

> 网表变更后重跑 `gen_bom.py` 即可；脚本带断言，任何未归类的元件都会报错，不会漏项。


共 174 个元件 / 80 个料号。


| 选料 | 类别 | 值/规格 | 封装 | 数量 | 位号 | 推荐型号 | 立创料号 | 说明 |
|---|---|---|---|---|---|---|---|---|
| 🔴指定料号 | 主芯片 | AD8313ARMZ | MSOP-8_3x3mm_P0.65mm | 1 | U14 | AD8313ARMZ | — |  |
| 🔴指定料号 | 主芯片 | ATGM336H-6N-74 | ATGM336H_LCC-18 | 1 | U7 | ATGM336H-6N-74 | — |  |
| 🔴指定料号 | 主芯片 | BGA2817 | SOT-363_SC-70-6 | 1 | U12 | BGA2817 | — |  |
| 🔴指定料号 | 主芯片 | BMP388 | BMP388_LGA-10 | 1 | U5 | BMP388 | — |  |
| 🔴指定料号 | 主芯片 | BNO085 | BNO085_LGA-28 | 1 | U4 | BNO085 | — |  |
| 🔴指定料号 | 主芯片 | CC1312R1F3RGZR | QFN-48-1EP_7x7mm_P0.5mm_EP5.15x5.15mm | 1 | U10 | CC1312R1F3RGZR | — |  |
| 🔴指定料号 | 主芯片 | ME6211C33M5 | SOT-23-5 | 1 | U1 | ME6211C33M5 | — |  |
| 🔴指定料号 | 主芯片 | QMC5883P | LGA-16_3x3mm_P0.5mm | 1 | U6 | QMC5883P | — |  |
| 🔴指定料号 | 主芯片 | QPL9547TR7 | DFN-8-1EP_2x2mm_P0.5mm_EP0.86x1.55mm | 1 | U11 | QPL9547TR7 | — |  |
| 🔴指定料号 | 主芯片 | RP2040 | QFN-56-1EP_7x7mm_P0.4mm_EP3.2x3.2mm | 1 | U8 | RP2040 | — |  |
| 🔴指定料号 | 主芯片 | TA0970A | TA0970A_SMD3838-6 | 2 | FL1,FL2 | TA0970A | — |  |
| 🔴指定料号 | 主芯片 | TLV3501(TOKMAS) | SOT-23-6 | 1 | U15 | TLV3501(TOKMAS) | — |  |
| 🔴指定料号 | 主芯片 | TPS7A2033PDBVR | SOT-23-5 | 2 | U2,U3 | TPS7A2033PDBVR | — |  |
| 🔴指定料号 | 主芯片 | W25Q128JVSIQ | SOIC-8_5.3x5.3mm_P1.27mm | 1 | U9 | W25Q128JVSIQ | — |  |
| 🔴指定料号 | 低电容ESD | TPESD8L3.3 0.3pFtyp 0.5pFmax | D_0402_1005Metric | 4 | D2,D3,D4,D5 | TECH PUBLIC TPESD8L3.3CT5G | C2830293 | D2/D3 天线口 + D4/D5 USB D+/D−，同一料号。Cj 0.3pF typ / 0.5pF max；普通 5V ESD 管 Cj 20-50pF 会直接吃掉射频信号 |
| 🔴指定料号 | 射频-978匹配 | 2.7pF | C_0402_1005Metric | 1 | C41 | 风华 0402CG2R7C500NT（C0G） | C1561 | ⚠️必须 C0G |
| 🔴指定料号 | 射频-978匹配 | 27nH | L_0402_1005Metric | 1 | L10 | muRata LQW15AN27NH00D（绕线 ±3% SRF3.5G） | C113111 | 备选 Sunltech SCW1005C27NJST C330864；替代料必须核 SRF、Q 和精度 |
| 🔴指定料号 | 射频-978匹配 | 3.6pF | C_0402_1005Metric | 2 | C40,C44 | YAGEO AC0402CRNPO9BN3R6（C0G） | C5552081 | ⚠️必须 C0G/NP0，X7R 调不准匹配 |
| 🔴指定料号 | 射频-978匹配 | 6.2pF | C_0402_1005Metric | 1 | C42 | 风华 0402CG6R2C500NT（C0G） | C41744 | ⚠️必须 C0G |
| 🔴指定料号 | 射频-978匹配 | 6.8nH | L_0402_1005Metric | 2 | L11,L12 | muRata LQW15AN6N8G00D（绕线高Q） | C82919 | 国产替代 Sunltech SCW1005C6N8JST C330847 |
| 🔴指定料号 | 射频-978匹配 | 7.5nH | L_0402_1005Metric | 2 | L13,L9 | muRata LQW15AN7N5G00D（绕线高Q） | C82918 | 国产替代 Sunltech SCW1005C7N5JST C330848 |
| 🔴指定料号 | 射频-LNA偏置 | 3.32k | R_0402_1005Metric | 1 | R11 | 0402 3.32k ±1% | — | QPL9547 pin1 Vbias；按原厂评估板值，禁止用 0Ω 直连 3V3_RF |
| 🔴指定料号 | 射频-LNA去耦 | 470pF C0G | C_0402_1005Metric | 1 | C81 | 0402 470pF C0G/NP0 ±5% | — | BGA2817 pin1 专属 Cdec；贴近 U12 |
| 🔴指定料号 | 射频-LNA馈电扼流 | 18nH 0402CS-18NXGRW | L_0402_1005Metric | 1 | L1 | Coilcraft 0402CS-18NXGRW 或同等高 SRF 绕线 18nH | — | QPL9547 pin7 VDD 馈电；替代料必须核对 1090MHz 时仍为感性 |
| 🔴指定料号 | 射频-偏置扼流 | 100nH | L_0402_1005Metric | 2 | L14,L8 | DDY WI0402IFR10KST-HF（绕线） | C18221115 | ⚠️SRF 1.4GHz。常见的叠层款 SRF 仅 600-700MHz，在 1090MHz 已变电容会把射频短到电源 |
| 🔴指定料号 | 射频-偏置扼流 | 33nH | L_0402_1005Metric | 2 | L15,L2 | APV AHW1005C-33NJTF（绕线） | C6807986 | ⚠️SRF 2.35GHz。GNSS 1575MHz 要求 SRF≥2GHz，叠层款不合格 |
| 🔴指定料号 | 射频-检波耦合 | 100pF C0G | C_0402_1005Metric | 5 | C31,C32,C33,C34,C35 | 风华 0402CG101J500NT（C0G） | C1546 | C34/C35 决定 1090MHz 检波输入高通，必须锁 C0G/NP0 |
| 🔴指定料号 | 射频-检波耦合 | 3pF | C_0402_1005Metric | 1 | C43 | 三环 TCC0402COG3R0C500AT（C0G） | C696883 | ⚠️必须 C0G |
| 🔴指定料号 | 射频-端接 | 52.3R | R_0402_1005Metric | 1 | R19 | YAGEO RC0402FR-0752R3L ±1% | C273696 | 必须 ±1%，不可用 51R±5% 代 |
| 🔴指定料号 | 晶振 | 12MHz CL=10pF ABM8-272-T3 | Crystal_SMD_3225-4Pin_3.2x2.5mm | 1 | Y1 | Abracon ABM8-12.000MHZ-10-1-U-T3 / ABM8-272-T3 | — | RP2040 主晶振，必须 CL=10pF；配 C19/C20=15pF C0G |
| 🔴指定料号 | 晶振负载 | 15pF C0G | C_0603_1608Metric | 2 | C19,C20 | 三星 CL10C150JB8NNNC（C0G） | C1644 | 配 ABM8-272-T3(CL=10pF)，C19/C20 必须同值 |
| 🟡有推荐 | CC1312R DCDC | 6.8uH | L_0805_2012Metric | 1 | L7 | TDK MLZ2012N6R8LT000 | C82157 | ⚠️DCR<300mΩ 且 Isat≥100mA（250mΩ/110mA，刚压线），换替代料时要核对这两项 |
| 🟡有推荐 | PMOS 高边开关 | AO3401A | SOT-23 | 4 | Q2,Q3,Q4,Q5 | UMW(友台) AO3401A | C347476 | AOS 原厂的对应料是 C15127。避坑：ElecSuper C5224202 是 SOT-23-3L 非标准封装；GOODWORK C2938368 的目录描述误写成 N 沟道 |
| 🟡有推荐 | U.FL 座 | U.FL_1090_EXT(经尾线转SMA) | U.FL_Hirose_U.FL-R-SMT-1_Vertical | 1 | J6 | 广濑 U.FL-R-SMT-1(80) | C88374 | 4 个：1090外接/978/GNSS外接/GNSS内置patch。外接的两个另配 U.FL→SMA 尾线 |
| 🟡有推荐 | U.FL 座 | U.FL_978 | U.FL_Hirose_U.FL-R-SMT-1_Vertical | 1 | J5 | 广濑 U.FL-R-SMT-1(80) | C88374 | 4 个：1090外接/978/GNSS外接/GNSS内置patch。外接的两个另配 U.FL→SMA 尾线 |
| 🟡有推荐 | U.FL 座 | U.FL_GNSS_EXT(经尾线转SMA) | U.FL_Hirose_U.FL-R-SMT-1_Vertical | 1 | J2 | 广濑 U.FL-R-SMT-1(80) | C88374 | 4 个：1090外接/978/GNSS外接/GNSS内置patch。外接的两个另配 U.FL→SMA 尾线 |
| 🟡有推荐 | U.FL 座 | U.FL_IFA_TEST(π后调试口) | U.FL_Hirose_U.FL-R-SMT-1_Vertical | 1 | J7 | 广濑 U.FL-R-SMT-1(80) | C88374 | 4 个：1090外接/978/GNSS外接/GNSS内置patch。外接的两个另配 U.FL→SMA 尾线 |
| 🟡有推荐 | U.FL 座 | U.FL→内置patch | U.FL_Hirose_U.FL-R-SMT-1_Vertical | 1 | J8 | 广濑 U.FL-R-SMT-1(80) | C88374 | 4 个：1090外接/978/GNSS外接/GNSS内置patch。外接的两个另配 U.FL→SMA 尾线 |
| 🟡有推荐 | USB-C | USB-C_16P | USB_C_Receptacle_HRO_TYPE-C-31-M-12 | 1 | J4 | HRO TYPE-C-31-M-12 | — | RP2040 刷机口 |
| 🟡有推荐 | VBUS分压滤波 | 10nF C0G | C_0603_1608Metric | 1 | C87 | 0603 10nF C0G/NP0 25V以上 | — | C87，USB_VBUS_SENSE 对地。⚠️ 别被按值配料换成 X7R——搜「10nF C0G」返回的前几名其实都是 X7R |
| 🟡有推荐 | 对插排针 | J3_HAT_2x20_SMD排针 | PinHeader_2x20_P2.54mm_Vertical_SMD | 1 | J1 | 2×20 2.54mm 贴片排针 | — | 排针长 51 mm、贴片脚 2.85 mm，配合板间距 7.0 mm |
| 🟡有推荐 | 射频开关 | XA17-G4K | SOT-363_SC-70-6 | 2 | U16,U17 | 信路达 XA17-G4K | C513494 | pin 兼容 AS179-92LF(C83422)，一个封装双源，但 value 只写实际用料。SOT-363 很小，建议多备 3 颗 |
| 🟡有推荐 | 晶振 | 32.768kHz FC-135 | Crystal_SMD_3215-2Pin_3.2x1.5mm | 1 | Y3 | EPSON Q13FC13500004 | C32346 |  |
| 🟡有推荐 | 晶振 | 48MHz ABM8W-7pF | Crystal_SMD_3225-4Pin_3.2x2.5mm | 1 | Y2 | Abracon ABM8W-48.0000MHZ-7-D1X-T3 | C6732653 | CC1312R 主晶振，7pF 负载 |
| 🟡有推荐 | 晶振负载 | 18pF | C_0603_1608Metric | 2 | C68,C69 | 三星 CL10C180JB8NNNC | C1647 | C68/C69 配 32.768kHz 晶振。两颗必须同值，⚠️必须 C0G |
| 🟡有推荐 | 检波器电源RC | 10R | R_0402_1005Metric | 1 | R54 | UNI-ROYAL 0402WGF100JTCE（±5%） | C25077 | R54，3V3_RF → AD8313 VPOS 的隔离电阻。与 V4 同料 |
| 🟡有推荐 | 源端阻尼 | 33R | R_0603_1608Metric | 1 | R57 | UNI-ROYAL 0603WAF330JT5E | C23140 | R57，TLV3501 输出串阻（P2-10） |
| 🟡有推荐 | 磁力计储能 | 4.7uF | C_0603_1608Metric | 1 | C15 | Samsung CL10A475KO8NNNC | C19666 | 低 ESR，QMC5883P 要求 |
| 🟡有推荐 | 自恢复保险丝 | 6V/200mA | Fuse_0805_2012Metric | 4 | F2,F3,F4,F5 | 金瑞 JK-SMD0805-020-30V | C516070 | Ih=200mA，30V 耐压 |
| 🟢通用件 | IFA 匹配-串联 | 0R 串 | L_0603_1608Metric | 1 | ZS1 | 默认 0R 直通 | — | 需要串联匹配时可换值 |
| 🟢通用件 | IFA 匹配-并联 | DNP 并-天线侧 | C_0603_1608Metric | 1 | ZP1 | 预留位，默认不贴 | — | 0603 封装，便于换值。默认 DNP |
| 🟢通用件 | IFA 匹配-并联 | DNP 并-电台侧 | C_0603_1608Metric | 1 | ZP2 | 预留位，默认不贴 | — | 默认 DNP |
| 🟢通用件 | USB 串阻 | 27R | R_0603_1608Metric | 2 | R10,R9 | 27R（通用件） | — |  |
| 🟢通用件 | USB-C CC 下拉 | 5.1k | R_0603_1608Metric | 2 | R7,R8 | 5.1k（通用件） | — | 两颗都要，缺一台机不认 USB |
| 🟢通用件 | 上/下拉 | 10k | R_0603_1608Metric | 15 | R1,R17,R18,R26,R27,R32…(15) | 10k（通用件） | — |  |
| 🟢通用件 | 上拉 | 4.7k | R_0603_1608Metric | 2 | R2,R3 | 4.7k（通用件） | — |  |
| 🟢通用件 | 储能 | 10uF | C_0805_2012Metric | 2 | C1,C18 | 任意 10uF X5R 0805 | — |  |
| 🟢通用件 | 储能 | 22uF | C_0805_2012Metric | 2 | C60,C66 | 任意 22uF X5R 0805 | — |  |
| 🟢通用件 | 分压/下拉 | 100k | R_0603_1608Metric | 1 | R33 | 100k（通用件） | — |  |
| 🟢通用件 | 去耦 | 100nF | C_0603_1608Metric | 19 | C10,C11,C12,C13,C14,C16…(19) | 100nF X7R（通用件） | — |  |
| 🟢通用件 | 去耦 | 100nF | C_0402_1005Metric | 6 | C37,C52,C82,C83,C85,C86 | 任意 100nF X7R | — |  |
| 🟢通用件 | 去耦 | 1uF | C_0603_1608Metric | 7 | C2,C28,C29,C3,C4,C6…(7) | 1uF X5R（通用件） | — |  |
| 🟢通用件 | 去耦 | 1uF | C_0402_1005Metric | 3 | C48,C5,C84 | 任意 1uF X5R | — |  |
| 🟢通用件 | 实验跳线 | 0R DNP(旁路外接) | R_0402_1005Metric | 1 | R24 | 0R（默认不贴） | — | 旁路外接支路的跳线位，默认不贴 |
| 🟢通用件 | 实验跳线 | 0R DNP(旁路板载) | R_0402_1005Metric | 1 | R25 | 0R（默认不贴） | — | 旁路板载天线的跳线位，默认不贴 |
| 🟢通用件 | 旁路 | 100pF | C_0603_1608Metric | 2 | C55,C56 | 100pF（通用件） | — |  |
| 🟢通用件 | 滤波 | 1nF | C_0603_1608Metric | 1 | C51 | 1nF（通用件） | — |  |
| 🟢通用件 | 滤波 | 200pF | C_0603_1608Metric | 1 | C47 | 200pF（通用件） | — |  |
| 🟢通用件 | 滤波 | 3pF | C_0603_1608Metric | 1 | C46 | 3pF（通用件） | — |  |
| 🟢通用件 | 电阻 | 10k | R_0402_1005Metric | 2 | R52,R53 | 任意 10k ±1% | — |  |
| 🟢通用件 | 肖特基防倒灌 | B5819W | D_SOD-123 | 1 | D1 | JSMSEMI 1N5819W | C963381 | VBUS<200mA 够用；真跑 1A 才值得换低 Vf 的 DIODES C82544 |
| 🟢通用件 | 跳线 | 0R | R_0603_1608Metric | 3 | R21,R22,R23 | 0R（通用件） | — |  |
| 🟢通用件 | 限流/偏置 | 1k | R_0603_1608Metric | 2 | R31,R4 | 1k（通用件） | — |  |
| 🟢通用件 | 隔直/旁路 | 100pF | C_0402_1005Metric | 11 | C21,C30,C36,C38,C39,C45…(11) | 任意 100pF（X7R 即可） | — | X7R 与 C0G 在全路径上只差 0.13dB |
| ⬜无器件/不贴 | DNP-检波器上拉 | 1k DNP | R_0402_1005Metric | 1 | R30 | 不贴 | — | R36 必须 DNP：RF_DET_OUT 与 3V3_RF 之间不得直流相连 |
| ⬜无器件/不贴 | DNP-比较器输出 | 1k DNP | R_0603_1608Metric | 1 | R36 | 不贴 | — | R36 必须 DNP，避免 3V3_RF 与 3V3_DIG 通过上拉直流相连 |
| ⬜无器件/不贴 | 板载1090天线 | IFA_1090 | ANT_IFA_1090MHz | 1 | ANT1 | PCB 铜箔（无器件） | — | 板上铜箔，无器件 |
| ⬜无器件/不贴 | 测试点 | TestPoint | TestPoint_Pad_1.0x1.0mm | 7 | TP1,TP2,TP3,TP4,TP5,TP6…(7) | PCB 焊盘，无器件 | — | PCB 焊盘，无器件 |
| ⬜无器件/不贴 | 短接焊盘 | BOOTSEL短接焊盘 | SolderJumper-2_P1.3mm_Open_Pad1.0x1.5mm | 1 | SW2 | PCB 焊盘，无器件 | — | 同上 |
| ⬜无器件/不贴 | 短接焊盘 | RESET短接焊盘 | SolderJumper-2_P1.3mm_Open_Pad1.0x1.5mm | 1 | SW1 | PCB 焊盘，无器件 | — | 镊子短接 |
