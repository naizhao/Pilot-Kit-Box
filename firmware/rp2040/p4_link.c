/*
 * p4_link.c — RP2040 侧 P4 链路（UART0 @921600，协议 v1）。
 *
 * 发送：uart_write_blocking —— 仅在 core0 sender 语境（p4_link_send_modes
 * 由 Task 14 的 sender 循环独占调用；tick_health/poll_rx 亦在核轮询语境，
 * 不会在解码 ISR 中直发）。接收：poll_rx 逐字节喂共享 codec，收到任何
 * 合法帧即置 linked。HEALTH_STATS payload 直接取 counters 数组的内存字节：
 * RP2040（Cortex-M0+）为小端，与协议 §4 的 u32le 布局一致。
 */
#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "hardware/uart.h"
#include "adsb_link.h"
#include "board_pins.h"
#if PK_GNSS_FRONT_V413 || PK_UAT_FRONT_V413 || PK_RF_FRONTEND_V5
#include "pico/rand.h"
#endif
#include "edge_cap.h"          /* EDGE_CAP_TICK_HZ：tick→µs */
#include "p4_link.h"
#include "rf_safety.h"     /* 天线真值表唯一出处（CONFIG_REQ 应用） */
#include "gnss_front.h"
#include "uat_front_protocol.h"
#include "threshold_ctl.h" /* CONFIG_REQ 的门限 key 直接落到这里 */
#if PK_GNSS_FRONT_V413
#include "rssi_dma.h"
#endif

#define P4_UART uart0           /* SDK 2.1.1 实例名（旧名 UART_ID_UART0 已不存在）*/
#define P4_BAUD 921600

static adsb_link_dec_t s_dec;
static uint8_t  s_seq;
static bool     s_linked;
static uint32_t s_tx, s_rx, s_encode_fail;
static const char BUILD_TAG[16] = "rp2040-mvp";
static uint8_t s_ant_1090;
#if PK_RF_FRONTEND_V5
static uint8_t s_ant_gnss = RF_ANT_GNSS_ONBOARD;
#else
static uint8_t s_ant_gnss;
#endif

static void tx_frame(uint8_t type, const uint8_t *pl, size_t n)
{
    /* 586 B 帧缓冲静态化（WP-E-2 P1 栈审计：UAT 链最深
     * tx_frame 曾 +616 B；单调用者 = core0 发送语境）。 */
    static uint8_t buf[ADSB_LINK_MAX_FRAME];
    size_t len = adsb_link_encode(buf, sizeof buf, type, s_seq++, pl, n);
    if (len == 0) { s_encode_fail++; return; }
    uart_write_blocking(P4_UART, buf, len);   /* core0 sender 语境，允许阻塞 */
    s_tx++;
}

#if PK_RF_FRONTEND_V5
#include "fw_update_protocol.h"
static p4_link_fw_handler_t s_fw_handler;
static p4_link_fw_poll_t s_fw_poll;
static p4_link_fw_busy_t s_fw_busy;
static void *s_fw_user;
void p4_link_register_fw_service(p4_link_fw_handler_t handler,p4_link_fw_poll_t poll,p4_link_fw_busy_t busy,void *user) {
    s_fw_handler=handler;s_fw_poll=poll;s_fw_busy=busy;s_fw_user=user;
}
void p4_link_tx_message(uint8_t type,const uint8_t *payload,size_t n) {tx_frame(type,payload,n);}
void p4_link_tx_flush(void) {uart_tx_wait_blocking(P4_UART);}
#endif

#if PK_RF_FRONTEND_V5
static rf_v5_t s_rf_v5;
static rf_v5_inputs_t s_rf_v5_inputs;
static bool s_rf_v5_started;
static uint32_t s_rf_v5_report_ms;
static void rf_v5_report(void)
{
    uint8_t payload[RF_V5_STATE_LEN];
    if(rf_v5_state_encode(payload,sizeof payload,&s_rf_v5.state)) {
        tx_frame(ADSB_LINK_MSG_RF_V5_STATE,payload,sizeof payload);
        s_rf_v5_report_ms=(uint32_t)(time_us_64()/1000u);
    }
}
static void rf_v5_poll(void)
{
    if(!s_rf_v5_started) return;
    const rf_v5_state_t before=s_rf_v5.state;
    s_rf_v5_inputs.now_ms=(uint32_t)(time_us_64()/1000u);
    s_rf_v5_inputs.raw_fault_bits=rf_safety_v5_raw_fault_mask();
    s_rf_v5_inputs.hardware_latched_bits=(uint8_t)(rf_safety_v5_fault_mask() & (uint8_t)~s_rf_v5.recover_pending);
    rf_v5_tick(&s_rf_v5,&s_rf_v5_inputs);
    s_rf_v5.state.bias_en_bits=rf_safety_apply_v5_front(s_rf_v5.state.source_bits,
        s_rf_v5.state.gain_bits,s_rf_v5.state.bias_en_bits,s_rf_v5.recover_pending);
    if((s_rf_v5.state.latched_fault_bits&2u) && !s_rf_v5.suspended)
        rf_j6_trace_fault(s_rf_v5.state.status1090);
    s_rf_v5.recover_pending=0;
    /* Capture an IRQ that raced the apply before publishing an enabled state. */
    s_rf_v5_inputs.raw_fault_bits=rf_safety_v5_raw_fault_mask();
    s_rf_v5_inputs.hardware_latched_bits=rf_safety_v5_fault_mask();
    rf_v5_tick(&s_rf_v5,&s_rf_v5_inputs);
    if(before.bias_en_bits!=s_rf_v5.state.bias_en_bits || before.latched_fault_bits!=s_rf_v5.state.latched_fault_bits ||
       before.status_gnss!=s_rf_v5.state.status_gnss || before.status1090!=s_rf_v5.state.status1090 ||
       before.ready!=s_rf_v5.state.ready || before.session!=s_rf_v5.state.session || before.operation!=s_rf_v5.state.operation ||
       (uint32_t)(s_rf_v5_inputs.now_ms-s_rf_v5_report_ms)>=100u) rf_v5_report();
}
void p4_link_rf_v5_start(const rf_v5_policy_t *policy)
{
    uint32_t boot=get_rand_32();if(!boot) boot=1;
    memset(&s_rf_v5_inputs,0,sizeof s_rf_v5_inputs);
    rf_v5_init(&s_rf_v5,boot,policy,(uint32_t)(time_us_64()/1000u));
    s_rf_v5_started=true;rf_v5_poll();
}
void p4_link_rf_v5_tick(const ina3221_sample_t *sample,ina3221_status_t status)
{
    if(!s_rf_v5_started) return;
    if(sample && ((status==INA3221_VALID && sample->valid) || status==INA3221_FULL_SCALE)) {
        s_rf_v5_inputs.sample_ms[0]=s_rf_v5_inputs.sample_ms[1]=sample->sample_ms;
        s_rf_v5_inputs.current_ua[0]=sample->j2.current_ua;s_rf_v5_inputs.bus_mv[0]=sample->j2.bus_mv;
        s_rf_v5_inputs.current_ua[1]=sample->j6.current_ua;s_rf_v5_inputs.bus_mv[1]=sample->j6.bus_mv;
        s_rf_v5_inputs.full_scale_bits=(sample->j2.full_scale?1u:0)|(sample->j6.full_scale?2u:0);
        s_rf_v5_inputs.sample_valid_bits=(uint8_t)(3u & (uint8_t)~s_rf_v5_inputs.full_scale_bits);
    } else if(status!=INA3221_PENDING && status!=INA3221_NOT_READY) s_rf_v5_inputs.sample_valid_bits=0;
    if(status!=INA3221_PENDING && status!=INA3221_NOT_READY)
        rf_j6_sample(s_rf_v5_inputs.sample_ms[1],s_rf_v5_inputs.current_ua[1],
                     s_rf_v5_inputs.bus_mv[1],(s_rf_v5_inputs.sample_valid_bits&2u)!=0);
    rf_v5_poll();
}
uint32_t p4_link_j6_trip_get(rf_v5_trip_sample_t out[2])
{
#if PK_J6_DIAG_30MS
    const rf_v5_trip_sample_t *v=s_rf_v5.j6_relief;
    printf("J6 window_ms=30 limit_ua=%lu relief_count=%lu first_ms=%lu ua=%ld mv=%ld below_ms=%lu ua=%ld mv=%ld\n",
           (unsigned long)s_rf_v5.policy.overcurrent_ua[1],(unsigned long)s_rf_v5.j6_relief_count,(unsigned long)v[0].ms,(long)v[0].ua,(long)v[0].mv,
           (unsigned long)v[1].ms,(long)v[1].ua,(long)v[1].mv);
#endif
    memcpy(out,s_rf_v5.j6_trip,sizeof s_rf_v5.j6_trip);
    return s_rf_v5.j6_trip_count;
}
void p4_link_rf_v5_status_get(rf_v5_state_t *out)
{
    if(out) *out=s_rf_v5.state;
}
#endif

#if PK_UAT_FRONT_V413
#define UAT_CONTROL_LEASE_MS 3000u
static uint32_t s_uat_boot,s_uat_operation,s_uat_lease_ms;
static uint8_t s_uat_requested;
static bool s_uat_expired;
static void uat_report(void)
{
    uint8_t p[UAT_FRONT_STATE_LEN]={0};
    uat_front_write32(p,s_uat_boot);
    uat_front_write32(p+4,s_uat_expired?0:s_uat_operation);
    p[8]=(uint8_t)rf_safety_get_ant_978();
    tx_frame(ADSB_LINK_MSG_UAT_FRONT_STATE,p,sizeof p);
}
static void uat_poll(void)
{
    if(s_uat_operation && !s_uat_expired &&
       (uint32_t)((uint32_t)(time_us_64()/1000u)-s_uat_lease_ms)>=UAT_CONTROL_LEASE_MS) {
        (void)rf_safety_set_ant_978(RF_ANT_978_ONBOARD);
        s_uat_expired=true;
        uat_report();
    }
}
#endif

#if PK_GNSS_FRONT_V413
static gnss_front_t s_front;
static uint32_t s_front_sample_ms, s_front_report_ms, s_front_boot;
static bool s_front_applied, s_front_bias, s_front_lna;
static uint8_t s_front_source;
static bool s_front_debug_hold, s_front_report_pending;
static void front_apply(void)
{
    const gnss_front_state_t *s=&s_front.state;
    if (!s_front_applied || s_front_bias!=s->bias || s_front_lna!=s->lna ||
        s_front_source!=s->actual_source) {
        rf_safety_apply_gnss_front(s->actual_source==GNSS_SOURCE_INTERNAL,s->bias,s->lna);
        s_front_applied=true; s_front_bias=s->bias; s_front_lna=s->lna;
        s_front_source=s->actual_source;
        s_ant_gnss=s->actual_source;
    }
}
static void front_report(void)
{
    uint8_t p[GNSS_FRONT_STATE_LEN];
    gnss_state_encode(p,&s_front.state);
    tx_frame(ADSB_LINK_MSG_GNSS_FRONT_STATE,p,sizeof p);
}
static void front_poll(void)
{
    const uint32_t now=(uint32_t)(time_us_64()/1000u);
    if ((uint32_t)(now-s_front_sample_ms)<20u) return;
    s_front_sample_ms=now;
    int ua = -1;
    if (s_front.state.bias) {
        rssi_dma_pause();
        ua = threshold_ctl_read_gnss_current_ua();
        rssi_dma_resume();
    }
    const uint32_t generation=s_front.state.generation;
    const gnss_front_status_t status=s_front.state.status;
    gnss_front_tick(&s_front,now,ua>=0,ua>=0?(uint32_t)ua:0);
    front_apply(); /* Safety outputs always precede telemetry. */
    if (s_front_report_pending || generation!=s_front.state.generation || status!=s_front.state.status ||
        (uint32_t)(now-s_front_report_ms)>=100u) {
        s_front_report_pending=false; s_front_report_ms=now; front_report();
    }
}
#endif

/* CDC 'S' cache: V4.13 GNSS follows the actual hardware selection, including
 * the external/off position used to disable the frontend after a fault. */

uint8_t p4_link_ant_1090(void) { return s_ant_1090; }
uint8_t p4_link_ant_gnss(void) { return s_ant_gnss; }

static void on_rx_msg(void *user, const adsb_link_msg_t *m)
{
    (void)user;
    s_linked = true;
    s_rx++;
#if PK_RF_FRONTEND_V5
    if(m->type>=ADSB_LINK_MSG_FW_CAP && m->type<=ADSB_LINK_MSG_FW_STATUS_REQ) {
        if(s_fw_handler) s_fw_handler(s_fw_user,m);else p4_link_send_error(3);
        return;
    }
    if(m->type==ADSB_LINK_MSG_RF_V5_REQ) {
        if(s_fw_busy && s_fw_busy(s_fw_user)) {p4_link_send_error(3);return;}
        rf_v5_poll();
        rf_v5_request_t request;
        if(!s_rf_v5_started || !rf_v5_request_decode(&request,m->payload,m->payload_len) ||
           !rf_v5_request(&s_rf_v5,&request,&s_rf_v5_inputs)) {p4_link_send_error(3);return;}
        s_ant_1090=(request.config.source_bits&RF_V5_1090_BIT)?1u:0u;
        s_ant_gnss=(request.config.source_bits&RF_V5_GNSS_BIT)?0u:1u;
        rf_v5_poll();rf_v5_report();return;
    }
#endif
    if (m->type == ADSB_LINK_MSG_UAT_FRONT_REQ) {
#if PK_UAT_FRONT_V413
        uat_poll(); /* A delayed heartbeat cannot erase a missed deadline. */
        if(!uat_front_request_valid(m->payload,m->payload_len,s_uat_boot)) {
            p4_link_send_error(2);return;
        }
        const uint32_t op=uat_front_read32(m->payload+4);
        const uint8_t source=m->payload[8];
        if(op==s_uat_operation && source!=s_uat_requested) {
            p4_link_send_error(2);return;
        }
        if(op!=s_uat_operation) {
            if(!rf_safety_set_ant_978((rf_ant_978_t)source)) {p4_link_send_error(3);return;}
            s_uat_operation=op;s_uat_requested=source;s_uat_expired=false;
        }
        if(!s_uat_expired) s_uat_lease_ms=(uint32_t)(time_us_64()/1000u);
        uat_report();
#else
        p4_link_send_error(3); /* Legacy never configures GPIO20/21. */
#endif
        return;
    }
    if (m->type == ADSB_LINK_MSG_GNSS_FRONT_REQ) {
#if PK_GNSS_FRONT_V413
        gnss_front_request_t r;
        if (!s_front_debug_hold && gnss_request_decode(&r,m->payload,m->payload_len) &&
            gnss_front_request(&s_front,&r,(uint32_t)(time_us_64()/1000u))) {
            front_apply();
            front_report();
        } else p4_link_send_error(2);
#else
        p4_link_send_error(3); /* Unsupported hardware; never touch GPIO8/9. */
#endif
        return;
    }
    if (m->type == ADSB_LINK_MSG_CONFIG_REQ) {
#if PK_RF_FRONTEND_V5
        if(s_fw_busy && s_fw_busy(s_fw_user)) {p4_link_send_error(3);return;}
#endif
        /* v1.2 规范 §7：一组 key/value，逐条应用，未知 key 只计 rejected
         * 不影响其它项（与 §3.5「未知 msg_type 必须递交」同一条前向兼容
         * 原则——对面比我们新的时候，我们该忽略的是不认识的那一项，不是
         * 整包）。天线真值表只在 rf_safety.c 一处，这里不另抄一份。 */
        adsb_link_cfg_item_t it[ADSB_LINK_CFG_MAX_ITEMS];
        uint8_t n = 0;
        if (!adsb_link_config_decode(m->payload, m->payload_len,
                                     it, ADSB_LINK_CFG_MAX_ITEMS, &n)) {
            uint8_t pl[2] = { 2, 0 };         /* ERROR code=2: payload 不合法 */
            tx_frame(ADSB_LINK_MSG_ERROR, pl, sizeof pl);
            return;
        }
        uint8_t applied = 0, rejected = 0;
        for (uint8_t i = 0; i < n; i++) {
            switch (it[i].key) {
            case ADSB_LINK_CFG_ANT_1090:
#if PK_RF_FRONTEND_V5
                rejected++;
#else
                rf_safety_set_ant_1090(it[i].val ? RF_ANT_1090_EXTERNAL
                                                 : RF_ANT_1090_ONBOARD);
                s_ant_1090 = it[i].val ? 1 : 0;
                applied++;
#endif
                break;
            case ADSB_LINK_CFG_ANT_GNSS:
#if PK_GNSS_FRONT_V413 || PK_RF_FRONTEND_V5
                rejected++; /* old P4 cannot atomically operate this front end */
#else
                rf_safety_set_ant_gnss(it[i].val ? RF_ANT_GNSS_ONBOARD
                                                 : RF_ANT_GNSS_EXTERNAL);
                s_ant_gnss = it[i].val ? 1 : 0;
                applied++;
#endif
                break;
            case ADSB_LINK_CFG_THRESHOLD: {
                /* 三态严格分开（adsb_link.h 的编码说明）：0=用固件默认、
                 * 1..100=10..1000‰、其余无效。无效值计 rejected 而不是
                 * 悄悄套个默认——对面以为设上了、实际跑在别的门限上，
                 * 症状是"一个包都收不到"，最难查。 */
                const int pml = adsb_link_threshold_from_val(it[i].val);
                if (pml < 0) { rejected++; break; }
                threshold_ctl_set_permille(
                    pml ? pml : THRESHOLD_CTL_DEFAULT_PERMILLE);
                applied++;
                break;
            }
            case ADSB_LINK_CFG_SWEEP:
                /* 与 CDC 的 'W' 共用同一个状态机（adsb1090.c），不各抄一份
                 * 真值；扫描结果由那边经 SWEEP_ROW 逐点上报。 */
                if (it[i].val) p4_link_sweep_start_hook();
                else           p4_link_sweep_stop_hook();
                applied++;
                break;
            default:
                rejected++;
                break;
            }
        }
        uint8_t ack[2] = { applied, rejected };
        tx_frame(ADSB_LINK_MSG_CONFIG_ACK, ack, sizeof ack);
        /* 打出来：排障时「屏上选的」和「板上生效的」必须能对上，而这条链路
         * 中间隔着 NVS、UART、两次重启，没有痕迹就只能猜。 */
        printf("CONFIG applied=%u rejected=%u -> ant1090=%s antgnss=%s\n",
               applied, rejected,
               s_ant_1090 ? "EXT-J6" : "ONBOARD-IFA",
               s_ant_gnss ? "ONBOARD-PATCH" : "EXT-J2");
    }
}

void p4_link_init(void)
{
    uart_init(P4_UART, P4_BAUD);
    gpio_set_function(PIN_P4_UART_TX, GPIO_FUNC_UART);
    gpio_set_function(PIN_P4_UART_RX, GPIO_FUNC_UART);
    adsb_link_dec_init(&s_dec, on_rx_msg, NULL);
#if PK_UAT_FRONT_V413
    s_uat_boot=get_rand_32();if(!s_uat_boot)s_uat_boot=1;
    s_uat_operation=0;s_uat_requested=0;s_uat_expired=false;
    (void)rf_safety_set_ant_978(RF_ANT_978_ONBOARD);
#endif
#if PK_GNSS_FRONT_V413
    s_front_boot=get_rand_32(); if(!s_front_boot) s_front_boot=1;
    gnss_front_init(&s_front);
    s_front_applied=false; s_front_debug_hold=false; s_front_report_pending=false;
    s_front_sample_ms=s_front_report_ms=(uint32_t)(time_us_64()/1000u);
    front_apply();
#endif
}

bool p4_link_send_modes(const modes_edge_frame_t *f, uint8_t rssi)
{
    size_t nb = (f->nbits == 112) ? 14 : 7;
    uint8_t pl[6 + 14];
    pl[0] = (f->nbits == 112) ? ADSB_LINK_MODES_LONG : 0;
    pl[1] = rssi;                              /* 定标前恒 0xFF（无值）*/
    /* rp_ts_us 回绕合同（PROTOCOL §2 勘误 2026-09-05）：此截断即模 2^32
     * 单调语义（约 71.6 min 回绕）——消费方用 (u32)(ts_now − ts_prev)
     * 无符号差值解释时间差，不把回绕当回跳；0 是合法回绕值（RP2040 MVP
     * 始终提供有效值，无 0=无值 哨兵）。换算走 edgecap_tick_to_us：
     * tick×2/125 无 u64 溢出路径（旧 ×1000000ull 公式 ~82h 即溢出）。 */
    uint32_t ts = edgecap_tick_to_us(f->start_tick);
    pl[2] = (uint8_t)ts; pl[3] = (uint8_t)(ts >> 8);
    pl[4] = (uint8_t)(ts >> 16); pl[5] = (uint8_t)(ts >> 24);
    memcpy(pl + 6, f->frame, nb);
    if (6 + nb > ADSB_LINK_MAX_PAYLOAD) { s_encode_fail++; return false; }
    tx_frame(ADSB_LINK_MSG_MODES_RAW, pl, 6 + nb);
    return true;
}

/* UAT_UPLINK（协议 v1.1 §6，type 0x11）：CC1312R 的 978 上行帧经
 * SPI（RX_DESCRIPTOR/分片）由 spi_master 重组完成后经此转发 P4。
 * 557 B payload = rssi + ts_us + 552 B 交织帧原样（单位不改写，
 * 时钟域=CC1312R 描述符时钟——见 uat_ingest.h 的域警告）；
 * 解交织/RS/消息层解码在 P4 侧（uat_ingest 前门）。 */
bool p4_link_send_uat(const uint8_t frame552[552], uint8_t rssi,
                      uint32_t ts_us)
{
    /* 557 B 载荷缓冲静态化（审计 WP-E-2 P1 栈越界：SPI digest →
     * 本回调链曾达 3448 B > core0 栈 2048 B）。单调用者：core0。 */
    static uint8_t pl[ADSB_LINK_UAT_PAYLOAD_LEN];
    if (adsb_link_uat_uplink_encode(pl, sizeof(pl), rssi, ts_us,
                                    frame552) != ADSB_LINK_UAT_PAYLOAD_LEN) {
        s_encode_fail++;
        return false;
    }
    tx_frame(ADSB_LINK_MSG_UAT_UPLINK, pl, sizeof(pl));
    return true;
}

bool p4_link_send_uat_rx(const uint8_t *frame, size_t len,
                         const rp_cc13xx_rx_meta_t *meta)
{
    static uint8_t pl[ADSB_LINK_MAX_PAYLOAD];
    uint8_t msg_type = 0;
    const size_t n = p4_link_pack_uat_auto(pl, sizeof(pl), &msg_type,
                                           frame, len, meta);
    if (!n) { s_encode_fail++; return false; }
    tx_frame(msg_type, pl, n);
    return true;
}

void p4_link_gnss_debug_hold(bool hold)
{
#if PK_RF_FRONTEND_V5
    if(s_rf_v5_started && hold!=s_rf_v5.suspended) {
        if(hold) {
            /* No report/UART wait may precede the shutdown apply. */
            s_rf_v5_inputs.now_ms=(uint32_t)(time_us_64()/1000u);
            s_rf_v5_inputs.raw_fault_bits=rf_safety_v5_raw_fault_mask();
            s_rf_v5_inputs.hardware_latched_bits=rf_safety_v5_fault_mask();
            rf_v5_suspend(&s_rf_v5,&s_rf_v5_inputs);
        } else s_rf_v5.suspended=false; /* Release never clears a safety latch. */
        rf_v5_poll();
        if(hold) rf_v5_report(); /* One transition report, never an idle-loop heartbeat. */
    }
#endif
#if PK_GNSS_FRONT_V413
    if(hold && !s_front_debug_hold) {
        gnss_front_suspend(&s_front,(uint32_t)(time_us_64()/1000u));
        front_apply(); /* No logging/UART wait may precede hardware shutdown. */
        s_front_report_pending=true;
    }
    s_front_debug_hold=hold;
#else
    (void)hold;
#endif
}

void p4_link_poll_rx(void)
{
#if PK_RF_FRONTEND_V5
    if(s_fw_poll) s_fw_poll(s_fw_user);
    rf_v5_poll();
#endif
#if PK_UAT_FRONT_V413
    uat_poll();
#endif
    uint8_t b;
    while (uart_is_readable(P4_UART)) {
#if PK_RF_FRONTEND_V5
        if(s_fw_poll) s_fw_poll(s_fw_user);
        rf_v5_poll(); /* Continuous RX cannot starve protection deadlines. */
#endif
        b = (uint8_t)uart_getc(P4_UART);
        adsb_link_dec_feed(&s_dec, &b, 1);
#if PK_UAT_FRONT_V413
        uat_poll();
#endif
#if PK_GNSS_FRONT_V413
        front_poll(); /* Continuous UART RX must not starve current sampling. */
#endif
    }
#if PK_GNSS_FRONT_V413
    front_poll();
#endif
}

void p4_link_tick_health(const uint32_t counters[ADSB_LINK_HEALTH_FIELDS])
{
#if PK_RF_FRONTEND_V5
    if(s_fw_poll) s_fw_poll(s_fw_user);
    if(s_rf_v5_started) {
        rf_v5_poll();
        uint8_t cap[RF_V5_CAP_LEN]={RF_V5_PROTOCOL,RF_V5_HARDWARE};
        rf_v5_write32(cap+2,s_rf_v5.state.boot);
        tx_frame(ADSB_LINK_MSG_RF_V5_CAP,cap,sizeof cap);rf_v5_report();
    }
#endif
#if PK_UAT_FRONT_V413
    uint8_t uat_cap[UAT_FRONT_CAP_LEN]={UAT_FRONT_PROTOCOL,UAT_FRONT_HW_V413};
    uat_front_write32(uat_cap+2,s_uat_boot);
    tx_frame(ADSB_LINK_MSG_UAT_FRONT_CAP,uat_cap,sizeof uat_cap);
#endif
#if PK_GNSS_FRONT_V413
    /* Periodic explicit identity also recovers when only the P4 reboots. */
    uint8_t cap[GNSS_FRONT_CAP_LEN]={GNSS_FRONT_PROTOCOL,GNSS_FRONT_HW_V413};
    gnss_write32(cap+2,s_front_boot);
    tx_frame(ADSB_LINK_MSG_GNSS_FRONT_CAP,cap,sizeof cap);
#endif
    if (!s_linked) {
        uint8_t pl[17] = { 0 };
        memcpy(pl + 1, BUILD_TAG, sizeof BUILD_TAG);
        tx_frame(ADSB_LINK_MSG_HELLO, pl, sizeof pl);
    }
    if (counters)
        tx_frame(ADSB_LINK_MSG_HEALTH_STATS, (const uint8_t *)counters,
                 ADSB_LINK_HEALTH_FIELDS * 4u);
}

bool p4_link_linked(void)                  { return s_linked; }

void p4_link_send_error(uint8_t code)
{
    uint8_t pl[2] = { code, 0 };
    tx_frame(ADSB_LINK_MSG_ERROR, pl, sizeof pl);
}

void p4_link_send_sweep_row(uint8_t idx, uint8_t total, uint8_t permille_val,
                            uint16_t level_mv, uint32_t frames, uint32_t pre,
                            uint32_t noise, uint32_t ovr)
{
    uint8_t pl[ADSB_LINK_SWEEP_ROW_LEN];
    const size_t n = adsb_link_sweep_row_encode(pl, sizeof pl, idx, total,
                                                permille_val, level_mv,
                                                frames, pre, noise, ovr);
    if (n) tx_frame(ADSB_LINK_MSG_SWEEP_ROW, pl, n);
}

void p4_link_get_stats(uint32_t *tx, uint32_t *rx, uint32_t *gaps)
{
    if (tx)   *tx   = s_tx;
    if (rx)   *rx   = s_rx;
    if (gaps) *gaps = s_dec.seq_gaps;
}
