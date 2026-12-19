/*
 * board_pins.h — RP2040 唯一 pin 清单。
 * legacy/V4.13来源：hardware/expansion-board-v4/PINMAP.md §2；V5分支针对V5.3现接法。
 * 引脚更改须先核对应版本正式源与接口文档；V5不沿用旧TCA/GRF/READY或互补source职责。
 */
#pragma once

/* V5.3: production netlist.
 * PIN_V5_SOURCE_* and PIN_V5_GAIN_* are independent commands.
 * Existing legacy bias/complementary selector names below do not define V5 behavior. */
#ifndef PK_RF_FRONTEND_V5
#define PK_RF_FRONTEND_V5 0
#endif
#if PK_RF_FRONTEND_V5 != 0 && PK_RF_FRONTEND_V5 != 1
#error "PK_RF_FRONTEND_V5 must be 0 or 1"
#endif
#if PK_RF_FRONTEND_V5
#define PIN_V5_SOURCE_1090 4
#define PIN_V5_GAIN_1090 5
#define PIN_V5_SOURCE_GNSS 6
#define PIN_V5_GAIN_GNSS 7
#define PIN_V5_SOURCE_978 20
#define PIN_V5_GAIN_978 21
#define PIN_V5_BIAS_J6_EN 2
#define PIN_V5_BIAS_J6_FAULT 29
#define PIN_V5_BIAS_J2_EN 8
#define PIN_V5_BIAS_J2_FAULT 9
#endif

#define PIN_P4_UART_TX    0   /* UART0 TX → P4 GPIO46（J3-35）*/
#define PIN_P4_UART_RX    1   /* UART0 RX ← P4 GPIO32（J3-31）*/
#define PIN_BIAS_EN_1090  2   /* bias tee PMOS gate：低有效，10k 上拉默认关 */
#define PIN_BIAS_EN_978   3   /* 同上（978 支路）*/
#define PIN_GNSS_SEL_A    6   /* U17 V1 / Q4 gate（ECO 后配对）*/
#define PIN_GNSS_SEL_B    7   /* U17 V2 / Q5 gate */
#define PIN_ANT_SEL_1090_A 4  /* U16 V1：A=1/B=0 板载 IFA；A=0/B=1 外接 J6。
                               * V4.13 SKY13355 uses ANT1/ANT2 -> RX; legacy
                               * XA17 uses J3/J2 -> J1. Same GPIO truth table. */
#define PIN_ANT_SEL_1090_B 5  /* U16 SPDT V2（netlist U8.7）*/
#define PIN_SUBG_SCK      10  /* CC1312R SPI1，按实际SPI/BSL控制路径使用 */
#define PIN_SUBG_MOSI     11
#define PIN_SUBG_MISO     12
#define PIN_SUBG_CSN      13
#define PIN_SUBG_IRQ      14
#define PIN_SUBG_SYNC     15
/* CC1312R 的 RESET_N（低有效，板上 R47 10k 上拉）。同一个脚此前在
 * spi_master.c 与 cjtag.h 各有一份本地 #define——新代码一律用这个名字。 */
#define PIN_SUBG_RESET    18
#define PIN_PULSES        19  /* TLV3501 → PIO 上升沿捕获 */
#define PIN_SELFTEST_OUT  24  /* 自检脉冲输出；跳线 24→19 前**先拆下 R57**
                               * （33Ω，TLV3501 输出→PULSES 的串阻：33Ω
                               * 对 1k 串阻分支约 30:1 占优，不拆则节点
                               * 跟随比较器——"串 ≥1k 电平胜出"物理不
                               * 成立，见 selftest_gen.h；拆后直连即可）。
                               * audit P1-4：原 18 是 SUBG_RESET（CC1312R），
                               * PINMAP §2 严禁挪用；24 = RECOVERED_CLK，
                               * 调试网络，空置可安全借用。落点：v4 生产板
                               * TP7 存在（kicad_pcb:38901，audit round 4
                               * 勘误；PINMAP.md:41 的"V4 已删 TP7"与 PCB
                               * 不符，归硬件侧勘误），v3 亦有 TP7 */
#define PIN_TL_PWM        25  /* 门限 PWM → R34/C49（RC≈1ms，F5）→ LEVEL_BIAS */
#define PIN_ADC_LEVEL     26  /* ADC0：门限直流回读 */
#define PIN_ADC_RSSI      27  /* ADC1：AD8313 RSSI */
/* ADC2：USB_VBUS_SENSE 分压中点（PCB 焊盘已核：U8 pad 40 → USB_VBUS_SENSE，
 * pad 39 = RSSI = GPIO27，故 pad 40 = GPIO28）。
 * ⚠ 分压比**随板型不同**：V4/V5 = 30k/10k（4.0），V3 = 10k/10k（2.0）。
 * RP2040 已有显式legacy/V4.13/V5构建；此接口仍不猜板型，本侧只上报**分压
 * 中点的电压**，换算成 VBUS 由 P4 做——那边有 Kconfig 驱动的
 * pk_board_profile()。把比例放这边就得先发明一套板型检测，猜错是静默的
 * 2 倍误差。 */
#define PIN_ADC_VBUS      28

/* legacy/V4.13 的F2默认GNSS天线选择（不用于V5 source/gain命令）：A=0/B=1 → J1-J2（外接）导通且其 bias 路径
 * 被选中（ECO 后选择线即馈电使能）。台架默认外接。 */
#define RF_SAFETY_DEFAULT_GNSS_A 0
#define RF_SAFETY_DEFAULT_GNSS_B 1

/* Explicit build identity. Never infer hardware from a protocol minor/build tag. */
#ifndef PK_GNSS_FRONT_V413
#define PK_GNSS_FRONT_V413 0
#endif
#if PK_GNSS_FRONT_V413 != 0 && PK_GNSS_FRONT_V413 != 1
#error "PK_GNSS_FRONT_V413 must be 0 or 1"
#endif
#define PIN_GNSS_BIAS_N 8     /* V4.13 J2 bias: active low, external pull-up */
#define PIN_GNSS_LNA_EN 9     /* V4.13 LNA power + amplified path; low=bypass */
#define PIN_ADC_GNSS_CURRENT 29 /* INA180A1 x20, 2 ohm: 40 mV/mA */

/* Independent selector build capability; GNSS capability is not sufficient. */
#ifndef PK_UAT_FRONT_V413
#define PK_UAT_FRONT_V413 0
#endif
#if PK_UAT_FRONT_V413 != 0 && PK_UAT_FRONT_V413 != 1
#error "PK_UAT_FRONT_V413 must be 0 or 1"
#endif
#define PIN_ANT_SEL_978_A 20 /* SKY13355 V1(pin5): high selects ANT1/internal -> RX */
#define PIN_ANT_SEL_978_B 21 /* SKY13355 V2(pin2): complementary; low is internal */

#if PK_RF_FRONTEND_V5 && (PK_GNSS_FRONT_V413 || PK_UAT_FRONT_V413)
#error "V5 cannot use V4.13 frontend GPIO or current sensing"
#endif
