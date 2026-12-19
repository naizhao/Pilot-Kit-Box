/*
 * adsb_link_task.h — P4 侧 RP2040 ADS-B UART 链路任务。
 *
 * 硬件：UART2，RX=GPIO46（RP2040 TXD，J3-35）、TX=GPIO32（RP2040 RXD，
 * J3-31），921600 8N1（台架候选值，PLAN.md §5.1）。协议 v1 见
 * firmware/PROTOCOL_P4_RP2040_UART.md；编解码用共享组件 adsb_link_codec。
 * 本任务同时承载原 dsp_task 的报文后业务链（CPR/航迹/记录/看板）。
 */
#pragma once

#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "mode_s.h"
#include "modes_ingest.h"

typedef enum {
    PK_ADSB_LINK_NO_LINK = 0,    /* 上电后未收到任何合法帧 */
    PK_ADSB_LINK_PROTO_MISMATCH, /* 收到过 major≠1 的帧：拒绝工作态（规范§3.2） */
    PK_ADSB_LINK_STALLED,        /* 曾 LINKED，>5 s 无合法帧 */
    PK_ADSB_LINK_LINKED,         /* 收到合法帧且 5 s 内有活性 */
} pk_adsb_link_state_t;

typedef struct {
    uint32_t rx_frames;      /* codec 成功递交帧数（含未知类型） */
    uint32_t rx_crc_errors;
    uint32_t rx_seq_gaps;
    uint32_t rx_resyncs;
    uint32_t modes_fed;      /* 实际送入 modes_ingest 的 MODES_RAW 帧数 */
    uint32_t uat_dl_frames;  /* 30/48 B 下行通过 FEC 的帧数 */
    uint32_t uat_aircraft;   /* 已解析并递交融合层的 978 目标报文 */
    uint32_t uat_bad_rs;     /* 非全零下行的 RS/FEC 拒绝数 */
    uint32_t uat_transport_drops; /* 链路布局或 CC 完整性 flags 拒绝数 */
} pk_adsb_link_stats_t;

/* 诊断页只读快照；stats 可传 NULL。 */
pk_adsb_link_state_t pk_adsb_link_state_get(pk_adsb_link_stats_t *stats);
/* V5 maintenance transport uses the same serialized UART/framing/sequence. */
bool pk_adsb_firmware_send(uint8_t type,const uint8_t *payload,size_t length);

/* RP2040 最近一次 HEALTH_STATS 的原始字段（协议 §4；字段数与下标见
 * adsb_link.h 的 ADSB_LINK_HEALTH_FIELDS，out 必须能放下这么多个 u32）：
 * 0=pre 1=f56 2=f112 3=degraded 4=noise 5=ovr 6=tx 7=txdrop 8=rx 9=gap
 * 10=vbus_mid_mV 11=**实际生效**门限(permille) 12=**实际生效** 1090 天线
 * (0=板载 IFA/1=外接 J6)，13..18=UAT RF flags、idle RSSI、最近原始错误、
 * probe 成功/失败与 RF 重初始化次数。返回**有效字段数**，0 = 未收到。
 *
 * 下标 11/12 是扫描/CDC 切换时唯一能反映板上真实配置的来源：P4 本地存的是
 * 用户设定值，扫描期间 RP 的门限由扫描状态机逐点改，两者会不同。对面是
 * v1.2 及更早的 RP2040 时只发 11 个字段，返回 11、下标 11/12 填 0，调用方
 * 据此回退到 P4 本地值（见 rf1090_log.c）。
 *
 * 为什么要暴露：这些数产生在 RP2040 上，而 P4 是唯一能把它们落到 SD 的地方。
 * 不落盘的话，它们的存活就取决于当时有没有插着 USB 线——而射频调试全程在
 * 拔线焊板，这个前提根本不成立（见 rf1090_log.h）。 */
int pk_adsb_rp_health(uint32_t *out);

/* ── 1090 场强换算（HEALTH_STATS 字段 19）─────────────────────────────
 *
 * 字段 19 是 RP2040 上报的 RSSI 节点**毫伏**。这里把它换算成 AD8313
 * **检波器输入端**的 dBm——不是天线口功率，前面还有 U11/U12 两级 LNA 与
 * FL1/FL2 两级 SAW，那条链的净增益没有实测过。
 *
 * 系数是手册预估值，不是标定值：AD8313 手册 Rev.F Table 2 的 900 MHz
 * 典型值（TA=25°C，slope 18 mV/dB、intercept −93 dBm），1090 MHz 按频率
 * 内插到 −94 dBm。手册给的 intercept 容差是 −110…−80 dBm（全温全压），
 * 所以**绝对值可能差 10 dB 以上；相对比较（换天线、换位置）才可信**。
 *
 * 标定方法：给检波器注入已知功率的 CW（100 MHz–2.5 GHz 任意频点都行，
 * slope 基本不随频率变），用衰减器改变功率，记两组 (mV, dBm)：
 *     slope     = (mV2 − mV1) / (dBm2 − dBm1)
 *     intercept = dBm1 − mV1 / slope
 * 然后改下面三个宏。 */
#define PK_AD8313_SLOPE_MV_PER_DB   18
#define PK_AD8313_INTERCEPT_DBM     (-94)
/* AD8313 的 VOUT 下限（手册 Minimum Output Voltage）。低于它的读数落在
 * 饱和区——再弱的信号也读不出更小的数，只能当作"弱于这个门限"。 */
#define PK_AD8313_FLOOR_MV          50

/* mV → 检波器输入 dBm。低于 PK_AD8313_FLOOR_MV 的输入按地板处理，
 * 返回值即饱和对应的 dBm；调用方若想表达"只是个上界"，自己比较 mV。 */
int pk_adsb_1090_mv_to_dbm(uint32_t mv);
/* Same conversion with 0.5 dB/LSB resolution (dBm * 2). */
int16_t pk_adsb_1090_mv_to_dbm_x2(uint32_t mv);

/* V5 1090 MHz ADS-B front-end net gain compensation before U14 (AD8313):
 *   - Amplify ON  (U11+U12 2xTQP3M9008 ~+39 dB minus FL1/FL2 2xSAW & 3xXA17 ~6 dB) = +33 dB
 *   - Bypass      (U11 bypassed, U12 ~+19.5 dB minus FL1/FL2 & 3xXA17 ~5.5 dB)     = +14 dB
 * Returns antenna-referred dBm on V5 when gain state is known; otherwise detector-input dBm. */
#define PK_V5_1090_FE_GAIN_AMP_DB     33
#define PK_V5_1090_FE_GAIN_BYPASS_DB  14
int     pk_adsb_1090_antenna_dbm(uint32_t mv, bool v5_profile,
                                 bool gain_known, bool gain_on);
int16_t pk_adsb_1090_antenna_dbm_x2(uint32_t mv, bool v5_profile,
                                    bool gain_known, bool gain_on);

/* V5 978 MHz UAT front-end net gain compensation (datasheet typicals):
 *   - Amplify ON  (U45 TQP3M9008 ~+20.5 dB minus FL3 TA0689A & 3xXA17 ~3.5 dB) = +17 dB
 *   - Bypass      (FL3 TA0689A + 3xXA17 insertion loss)                        =  -3 dB
 * Returns antenna-referred dBm on V5 when gain state is known; otherwise chip_dbm. */
#define PK_V5_978_FE_GAIN_AMP_DB     17
#define PK_V5_978_FE_GAIN_BYPASS_DB  (-3)
int pk_adsb_978_antenna_dbm(int8_t chip_dbm, bool v5_profile,
                            bool gain_known, bool gain_on);

/* Returns the peak decoded-packet 1090 detector voltage (mV) observed in the
 * most recent 2-second window (or -1 if no packet with valid RSSI arrived). */
int pk_adsb_1090_pkt_rssi_mv(void);

/* Returns true and writes the peak antenna-referred 978 UAT downlink packet
 * RSSI (dBm) observed in the trailing 2-second window; false if none arrived. */
bool pk_adsb_uat_pkt_rssi_dbm(int *out_dbm);

/* ── 门限扫描结果（RP2040 经 SWEEP_ROW 逐点上报）─────────────────────
 * UI 边收边画，不等整轮结束——一轮 90s。 */
#define PK_SWEEP_MAX_ROWS 12

typedef struct {
    uint16_t permille;   /* 已解码成 permille，UI 不再碰协议标度 */
    uint16_t level_mv;
    uint32_t frames, pre, noise, ovr;
} pk_sweep_row_t;

/* 拷出已收到的行；返回行数。total 出参是本轮总点数（0 = 还没收到任何行）。
 * 拷贝而不是回指内部数组：这张表由链路任务写、UI 任务读，回指等于把撕裂
 * 风险交给调用方。 */
int  pk_sweep_snapshot(pk_sweep_row_t *out, int cap, int *total);

/* 本轮是否还在进行（收到的行数 < total）。UI 用它决定显示"扫描中"还是
 * 结果，也用它在扫描期间禁掉天线切换——切了整张表就跨了两种条件。 */
bool pk_sweep_running(void);

/* 启动/中止扫描（经 CONFIG_REQ 的 SWEEP key 下发）。启动会清空上一轮结果。 */
void pk_sweep_start(void);
void pk_sweep_stop(void);

/* 存一行结果。参数是**已解码**的值——生产路径由 SWEEP_ROW 的处理分支解出
 * 后调用。拆成这个形状是为了让表本身的行为（下标推进、越界拒收、清空语义）
 * 能被 host 直接驱动；payload 的解码另由 codec 单测覆盖，两边不重复。 */
void pk_sweep_ingest_row(uint8_t idx, uint8_t total, uint16_t permille,
                         uint16_t level_mv, uint32_t frames, uint32_t pre,
                         uint32_t noise, uint32_t ovr);

/* 创建链路任务。前置：record sinks 与 pk_rec_ingest_init() 已就绪
 * （调用点保持在 app_main 末尾，即旧 sdr/dsp 的位置）。 */
void pk_adsb_link_start(void);

/*
 * 把当前天线配置下发给 RP2040（CONFIG_REQ，协议 v1.2 §7）。
 *
 * 两个调用时机：用户在设置页改了值；以及**每次收到 RP2040 的 HELLO**——
 * RP2040 不持久化配置，上电只回到 rf_safety 的安全默认，所以它每重启一次
 * 都要重新推一次。挂在 HELLO 上而不是"只在 linked 边沿推一次"，是因为
 * RP 侧未 linked 时就是 1 Hz 发 HELLO，边沿判定漏一次就要等到下次开机。
 *
 * 线程安全：内部自己加锁，可从 UI 任务直接调。
 */
void pk_adsb_link_push_config(void);

#ifdef PK_HOST_TEST
/* Host dispatch proof: the task loop cannot run under FreeRTOS stubs, but the
 * production modes_ingest sink must still be exercised without copying it. */
void on_ingest_msg(const struct mode_s_msg *mm,
                   const modes_ingest_meta_t *meta,
                   void *user);
/* 同理，配置 ACK 的确认状态机由 host 直接喂生产 dispatcher。 */
void pk_adsb_link_test_dispatch(const void *msg);
void pk_adsb_link_test_tick(void);
#endif

#include "gnss_front_protocol.h"
typedef struct {
    bool supported, state_known;
    gnss_front_state_t state; /* commanded path confirmation, not GPIO readback */
} pk_gnss_front_status_t;
void pk_adsb_gnss_front_status_get(pk_gnss_front_status_t *out);
void pk_adsb_link_gnss_reapply(void);

/* A command confirmation, not a measurement of antenna matching or pin voltage. */
typedef struct {
    bool supported, state_known;
    uint8_t requested, actual;
} pk_uat_front_status_t;
void pk_adsb_uat_front_status_get(pk_uat_front_status_t *out);

#include "rf_v5_protocol.h"
typedef struct {
    bool supported, requested_known, state_known, applied, pending;
    uint8_t bias_guard_bits;
    rf_v5_config_t requested;
    rf_v5_state_t state;
} pk_rf_v5_status_t;
void pk_adsb_rf_v5_status_get(pk_rf_v5_status_t *out);
bool pk_adsb_rf_v5_recover(uint8_t mask);
bool pk_adsb_rf_v5_maintenance_hold(bool enabled);
bool pk_adsb_rf_v5_maintenance_safe(void);
