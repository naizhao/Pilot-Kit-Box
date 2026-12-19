/* rf_safety.c — F2 实现。向量是纯数据，host 测试直接调；
 * pico 调用全部关在 apply 里并用 RF_SAFETY_HOST_TEST 隔离。 */
#include "board_pins.h"
#include "rf_safety.h"

#ifndef RF_SAFETY_HOST_TEST
#include "pico/stdlib.h"
#if PK_RF_FRONTEND_V5
#include "hardware/sync.h"
#include "rf_v5_protocol.h"
#include <stdio.h>
#endif
#endif

static rf_safety_pin_t s_boot[] = {
#if PK_RF_FRONTEND_V5
    { PIN_V5_BIAS_J6_EN, 0, "J6 bias off (active high)" },
    { PIN_V5_BIAS_J2_EN, 0, "J2 bias off (active high)" },
    { PIN_V5_SOURCE_1090, 0, "1090 internal source" },
    { PIN_V5_GAIN_1090, 0, "1090 bypass" },
    { PIN_V5_SOURCE_GNSS, 0, "GNSS internal source, safe transient only" },
    { PIN_V5_GAIN_GNSS, 0, "GNSS bypass until startup policy implemented" },
    { PIN_V5_SOURCE_978, 0, "978 internal source" },
    { PIN_V5_GAIN_978, 0, "978 bypass" },
#else
#if PK_GNSS_FRONT_V413
    { PIN_GNSS_BIAS_N, 1, "GNSS external bias off" },
    { PIN_GNSS_LNA_EN, 0, "GNSS bypass until atomic command" },
#endif
    { PIN_BIAS_EN_1090, 1, "bias 1090 off (PMOS active-low)" },
    { PIN_BIAS_EN_978,  1, "bias 978 off (PMOS active-low)" },
#if PK_UAT_FRONT_V413
    { PIN_ANT_SEL_978_A, 1, "978 ANT1/internal to RX" },
    { PIN_ANT_SEL_978_B, 0, "978 ANT1/internal to RX" },
#endif
    { PIN_GNSS_SEL_A, RF_SAFETY_DEFAULT_GNSS_A, "GNSS select: legal pair" },
    { PIN_GNSS_SEL_B, RF_SAFETY_DEFAULT_GNSS_B, "GNSS select: legal pair" },
    /* 1090 天线选择：A=1/B=0 → J1-J3 板载 IFA（默认装配，与 GNSS 开关
     * 同一真值表方向：V1 高 + V2 低 = 板载通路）。 */
    { PIN_ANT_SEL_1090_A, 1, "1090 antenna select: onboard IFA" },
    { PIN_ANT_SEL_1090_B, 0, "1090 antenna select: onboard IFA" },
#endif
};

const rf_safety_pin_t *rf_safety_boot_vector(int *count)
{
    if (count) *count = (int)(sizeof(s_boot) / sizeof(s_boot[0]));
    return s_boot;
}

#if PK_RF_FRONTEND_V5 && !defined(RF_SAFETY_HOST_TEST)
static volatile uint8_t s_v5_fault_latch;
/* Core 0 updates the sample only after an INA conversion is read. Keep the
 * fault snapshot through USB mux switching and subsequent conversions. */
typedef struct {
    uint32_t ms;
    int32_t ua, mv;
    bool valid;
} j6_sample_t;
static j6_sample_t j6_latest;
static bool j6_enabled, j6_snapshot_taken;
static uint32_t j6_on_us;
static struct {
    uint32_t count, us, on_us;
    bool enabled;
    j6_sample_t sample;
} j6_fault;

/* Keep the rolling history and eight subsequent INA reads. Only core 0
 * writes rows. The hardware IRQ can mark a trip but never copies the ring. */
#define J6_TRACE_ROWS 96u
#define J6_POST_ROWS 8u
static struct {
    j6_sample_t sample;
    uint32_t read_us;
#if PK_J6_DIAG_30MS
    uint32_t short_frames,long_frames;
#endif
    bool en,fault;
} j6_rows[J6_TRACE_ROWS];
static unsigned j6_next,j6_rows_used,j6_post;
static uint8_t j6_reason;
static uint32_t j6_trip_us,j6_trace_on_us;

static void j6_mark_locked(uint8_t reason)
{
    if(j6_reason) return;
    j6_reason=reason;
    j6_trip_us=(uint32_t)time_us_64();
    j6_trace_on_us=j6_on_us;
    j6_post=0;
}

void rf_j6_trace_fault(uint8_t reason)
{
    uint32_t saved=save_and_disable_interrupts();
    j6_mark_locked(reason);
    restore_interrupts(saved);
}

#if PK_J6_DIAG_30MS
static uint32_t j6_short_frames,j6_long_frames;
void rf_j6_frame_counts(uint32_t short_frames,uint32_t long_frames)
{
    j6_short_frames=short_frames;
    j6_long_frames=long_frames;
}
#endif

void rf_j6_sample(uint32_t ms,int32_t ua,int32_t mv,bool valid)
{
    uint32_t saved=save_and_disable_interrupts();
    j6_latest=(j6_sample_t){ms,ua,mv,valid};
    if(!j6_reason || j6_post<J6_POST_ROWS) {
        j6_rows[j6_next].sample=j6_latest;
#if PK_J6_DIAG_30MS
        j6_rows[j6_next].short_frames=j6_short_frames;
        j6_rows[j6_next].long_frames=j6_long_frames;
#endif
        j6_rows[j6_next].read_us=(uint32_t)time_us_64();
        j6_rows[j6_next].en=gpio_get(PIN_V5_BIAS_J6_EN);
        j6_rows[j6_next].fault=!gpio_get(PIN_V5_BIAS_J6_FAULT);
        j6_next=(j6_next+1u)%J6_TRACE_ROWS;
        if(j6_rows_used<J6_TRACE_ROWS) j6_rows_used++;
        if(j6_reason) j6_post++;
    }
    restore_interrupts(saved);
}
void rf_j6_fault_dump(void)
{
    uint32_t saved=save_and_disable_interrupts();
    const __typeof__(j6_fault) f=j6_fault;
    restore_interrupts(saved);
    printf("J6 trace reason=%u on_us=%lu trip_us=%lu rows=%u post=%u\n",
           (unsigned)j6_reason,(unsigned long)j6_trace_on_us,
           (unsigned long)j6_trip_us,j6_rows_used,j6_post);
    for(unsigned i=0;i<j6_rows_used;i++) {
        unsigned idx=(j6_next+J6_TRACE_ROWS-j6_rows_used+i)%J6_TRACE_ROWS;
        const j6_sample_t *v=&j6_rows[idx].sample;
        printf("J6 row us=%lu ms=%lu ua=%ld mv=%ld valid=%u en=%u fault=%u"
#if PK_J6_DIAG_30MS
               " f56=%lu f112=%lu"
#endif
               "\n",
               (unsigned long)j6_rows[idx].read_us,(unsigned long)v->ms,(long)v->ua,
               (long)v->mv,(unsigned)v->valid,(unsigned)j6_rows[idx].en,
               (unsigned)j6_rows[idx].fault
#if PK_J6_DIAG_30MS
               ,(unsigned long)j6_rows[idx].short_frames,(unsigned long)j6_rows[idx].long_frames
#endif
               );
    }
    printf("J6 fault_count=%lu off_us=%lu en_before=%u on_us=%lu last_INA_ms=%lu valid=%u ua=%ld mv=%ld\n",
           (unsigned long)f.count,(unsigned long)f.us,(unsigned)f.enabled,
           (unsigned long)f.on_us,(unsigned long)f.sample.ms,(unsigned)f.sample.valid,
           (long)f.sample.ua,(long)f.sample.mv);
}
static void v5_fault_irq(unsigned gpio,uint32_t events)
{
    (void)events;
    if(gpio==PIN_V5_BIAS_J2_FAULT) {
        gpio_put(PIN_V5_BIAS_J2_EN,0); /* Remove power before any bookkeeping. */
        s_v5_fault_latch|=1u;
    } else if(gpio==PIN_V5_BIAS_J6_FAULT) {
        gpio_put(PIN_V5_BIAS_J6_EN,0);
        j6_mark_locked(RF_V5_STATUS_HW_FAULT);
        j6_fault.count++;
        if(!j6_snapshot_taken) {
            j6_fault.us=(uint32_t)time_us_64();
            j6_fault.enabled=j6_enabled;
            j6_fault.on_us=j6_on_us;
            j6_fault.sample=j6_latest;
            j6_snapshot_taken=true;
        }
        j6_enabled=false;
        s_v5_fault_latch|=2u;
    }
}
#endif
uint8_t rf_safety_v5_raw_fault_mask(void)
{
#if PK_RF_FRONTEND_V5 && !defined(RF_SAFETY_HOST_TEST)
    return (uint8_t)((gpio_get(PIN_V5_BIAS_J2_FAULT)?0:1u)|
                     (gpio_get(PIN_V5_BIAS_J6_FAULT)?0:2u));
#else
    return 0;
#endif
}
uint8_t rf_safety_v5_fault_mask(void)
{
#if PK_RF_FRONTEND_V5 && !defined(RF_SAFETY_HOST_TEST)
    return s_v5_fault_latch;
#else
    return 0;
#endif
}
uint8_t rf_safety_apply_v5_front(uint8_t source,uint8_t gain,uint8_t en,uint8_t recover_mask)
{
#if PK_RF_FRONTEND_V5 && !defined(RF_SAFETY_HOST_TEST)
    const uint32_t saved=save_and_disable_interrupts();
    const uint8_t raw=rf_safety_v5_raw_fault_mask();
    s_v5_fault_latch|=raw;
    s_v5_fault_latch&=(uint8_t)~(recover_mask & (uint8_t)~raw & 3u);
    if((recover_mask&2u) && !(raw&2u)) {
        j6_snapshot_taken=false;
        j6_reason=0;
        j6_post=j6_rows_used=0;
    }
    en&=(uint8_t)(source & (uint8_t)~s_v5_fault_latch & 3u);
    /* Bias is removed before a source change; gain stays independent. */
    if((bool)gpio_get(PIN_V5_SOURCE_GNSS)!=(bool)(source&1u)) gpio_put(PIN_V5_BIAS_J2_EN,0);
    if((bool)gpio_get(PIN_V5_SOURCE_1090)!=(bool)(source&2u)) gpio_put(PIN_V5_BIAS_J6_EN,0);
    const uint32_t mask=(1u<<PIN_V5_SOURCE_GNSS)|(1u<<PIN_V5_SOURCE_1090)|(1u<<PIN_V5_SOURCE_978)|
        (1u<<PIN_V5_GAIN_GNSS)|(1u<<PIN_V5_GAIN_1090)|(1u<<PIN_V5_GAIN_978);
    const uint32_t value=((uint32_t)!!(source&1u)<<PIN_V5_SOURCE_GNSS)|
        ((uint32_t)!!(source&2u)<<PIN_V5_SOURCE_1090)|((uint32_t)!!(source&4u)<<PIN_V5_SOURCE_978)|
        ((uint32_t)!!(gain&1u)<<PIN_V5_GAIN_GNSS)|((uint32_t)!!(gain&2u)<<PIN_V5_GAIN_1090)|
        ((uint32_t)!!(gain&4u)<<PIN_V5_GAIN_978);
    gpio_put_masked(mask,value);
    /* Re-read immediately before EN high; a pending falling edge remains safe. */
    s_v5_fault_latch|=rf_safety_v5_raw_fault_mask();
    en&=(uint8_t)~s_v5_fault_latch;
    gpio_put_masked((1u<<PIN_V5_BIAS_J2_EN)|(1u<<PIN_V5_BIAS_J6_EN),
        ((uint32_t)!!(en&1u)<<PIN_V5_BIAS_J2_EN)|((uint32_t)!!(en&2u)<<PIN_V5_BIAS_J6_EN));
    if ((en&2u) && !j6_enabled) j6_on_us=(uint32_t)time_us_64();
    j6_enabled=(en&2u)!=0;
    restore_interrupts(saved);
    return (uint8_t)((gpio_get(PIN_V5_BIAS_J2_EN)?1u:0)|(gpio_get(PIN_V5_BIAS_J6_EN)?2u:0));
#else
    (void)source;(void)gain;(void)en;(void)recover_mask;return 0;
#endif
}

void rf_safety_apply_boot_state(void)
{
#ifndef RF_SAFETY_HOST_TEST
    int n = 0;
    const rf_safety_pin_t *v = rf_safety_boot_vector(&n);
    for (int i = 0; i < n; i++) {
        gpio_init(v[i].gpio);
        /* 先落电平再开输出：active-low 的 bias tee 在引脚转输出的瞬间
         * 绝不能看到意外的低（audit P1：否则上电毛刺会瞬时打开 bias）。 */
        gpio_put(v[i].gpio, v[i].level);
#if PK_RF_FRONTEND_V5
        if (v[i].gpio != PIN_V5_BIAS_J6_EN && v[i].gpio != PIN_V5_BIAS_J2_EN)
            gpio_set_drive_strength(v[i].gpio, GPIO_DRIVE_STRENGTH_12MA);
#endif
        gpio_set_dir(v[i].gpio, GPIO_OUT);
    }
#if PK_RF_FRONTEND_V5
    gpio_init(PIN_V5_BIAS_J6_FAULT);
    gpio_disable_pulls(PIN_V5_BIAS_J6_FAULT);
    gpio_set_dir(PIN_V5_BIAS_J6_FAULT, GPIO_IN);
    gpio_init(PIN_V5_BIAS_J2_FAULT);
    gpio_disable_pulls(PIN_V5_BIAS_J2_FAULT);
    gpio_set_dir(PIN_V5_BIAS_J2_FAULT, GPIO_IN);
    s_v5_fault_latch=0;
    gpio_set_irq_enabled_with_callback(PIN_V5_BIAS_J6_FAULT,GPIO_IRQ_EDGE_FALL,true,v5_fault_irq);
    gpio_set_irq_enabled(PIN_V5_BIAS_J2_FAULT,GPIO_IRQ_EDGE_FALL,true);
    /* Falling-edge IRQs cannot report a fault that was already low at boot. */
    const uint8_t initial=rf_safety_v5_raw_fault_mask();
    if(initial&1u) v5_fault_irq(PIN_V5_BIAS_J2_FAULT,0);
    if(initial&2u) v5_fault_irq(PIN_V5_BIAS_J6_FAULT,0);
#endif
#endif
}

/* ── 运行期天线选择（真值表唯一出处，见 rf_safety.h）───────────────── */

/*
 * 1090（U16）：A=1/B=0 → 板载 IFA；A=0/B=1 → 外接 J6。
 * V4.13 SKY13355 DPDT and legacy XA17 retain this same RX source mapping.
 * 与 board_pins.h 的 PIN_ANT_SEL_1090_A 注释同源（netlist U8.6/U8.7）。
 */
void rf_safety_ant_1090_levels(rf_ant_1090_t sel, bool *a, bool *b)
{
    const bool ext = (sel == RF_ANT_1090_EXTERNAL);
#if PK_RF_FRONTEND_V5
    if (a) *a = ext;
    if (b) *b = false; /* Separate gain command stays bypass. */
#else
    if (a) *a = !ext;
    if (b) *b = ext;
#endif
}

/*
 * GNSS（U17）：A=0/B=1 → 外接 J2；A=1/B=0 → 板载 patch。
 *
 * ⚠ 这两根线在 v3/v4 上**兼做偏置馈电门控**（board_pins.h: "U17 V1 / Q4
 * gate（ECO 后配对）"）。未打 ECO 的板子上配对是反的——选中哪一路就给
 * 另一路供电，有源天线拿不到电、收不到星。固件改不了这件事，UI 上必须
 * 标注，见 P4 侧设置页那一行的提示。
 */
void rf_safety_ant_gnss_levels(rf_ant_gnss_t sel, bool *a, bool *b)
{
    const bool onboard = (sel == RF_ANT_GNSS_ONBOARD);
#if PK_RF_FRONTEND_V5
    if (a) *a = !onboard;
    if (b) *b = false;
#else
    if (a) *a = onboard;
    if (b) *b = !onboard;
#endif
}

#if !defined(RF_SAFETY_HOST_TEST) && !PK_RF_FRONTEND_V5
/* U16/U17 datasheets define only complementary controls. Update both outputs
 * in one SIO masked write; do not depend on 00/11 being disconnected. */
static void apply_pair(int gpio_a, int gpio_b, bool a, bool b)
{
    gpio_put_masked((1u << gpio_a) | (1u << gpio_b),
                    ((uint32_t)a << gpio_a) | ((uint32_t)b << gpio_b));
}
#endif

/* 板上实际生效的选择。初值必须与 boot 向量一致（s_boot：1090 = A1/B0 =
 * 板载 IFA；GNSS = RF_SAFETY_DEFAULT_GNSS_*），否则 apply_boot_state 之后
 * 这两个变量就先撒了个谎。枚举取值刻意让 0 = 上电默认，见头文件。 */
#if !PK_RF_FRONTEND_V5 || defined(RF_SAFETY_HOST_TEST)
static rf_ant_1090_t s_cur_1090 = RF_ANT_1090_ONBOARD;
#if PK_RF_FRONTEND_V5
static rf_ant_gnss_t s_cur_gnss = RF_ANT_GNSS_ONBOARD;
#else
static rf_ant_gnss_t s_cur_gnss = RF_ANT_GNSS_EXTERNAL;
#endif
#endif

rf_ant_1090_t rf_safety_get_ant_1090(void) {
#if PK_RF_FRONTEND_V5 && !defined(RF_SAFETY_HOST_TEST)
    return gpio_get(PIN_V5_SOURCE_1090)?RF_ANT_1090_EXTERNAL:RF_ANT_1090_ONBOARD;
#else
    return s_cur_1090;
#endif
}
rf_ant_gnss_t rf_safety_get_ant_gnss(void) {
#if PK_RF_FRONTEND_V5 && !defined(RF_SAFETY_HOST_TEST)
    return gpio_get(PIN_V5_SOURCE_GNSS)?RF_ANT_GNSS_EXTERNAL:RF_ANT_GNSS_ONBOARD;
#else
    return s_cur_gnss;
#endif
}

void rf_safety_set_ant_1090(rf_ant_1090_t sel)
{
#if PK_RF_FRONTEND_V5
    (void)sel; /* Full V5 operations must pass through the fault/lease policy. */
#else
    bool a, b;
    rf_safety_ant_1090_levels(sel, &a, &b);
    /* levels() 把非法枚举归到默认分支，这里跟着它走而不是记原始入参——
     * 否则报出来的会是"请求值"，不是真正驱动到引脚上的那个。 */
    s_cur_1090 = (sel == RF_ANT_1090_EXTERNAL) ? RF_ANT_1090_EXTERNAL
                                               : RF_ANT_1090_ONBOARD;
#ifndef RF_SAFETY_HOST_TEST
#if PK_RF_FRONTEND_V5
    gpio_put(PIN_V5_SOURCE_1090, a);
    (void)b;
#else
    apply_pair(PIN_ANT_SEL_1090_A, PIN_ANT_SEL_1090_B, a, b);
#endif
#else
    (void)a; (void)b;
#endif
#endif
}

void rf_safety_set_ant_gnss(rf_ant_gnss_t sel)
{
#if PK_RF_FRONTEND_V5
    (void)sel;
#else
    bool a, b;
    rf_safety_ant_gnss_levels(sel, &a, &b);
    s_cur_gnss = (sel == RF_ANT_GNSS_ONBOARD) ? RF_ANT_GNSS_ONBOARD
                                              : RF_ANT_GNSS_EXTERNAL;
#ifndef RF_SAFETY_HOST_TEST
#if PK_RF_FRONTEND_V5
    gpio_put(PIN_V5_SOURCE_GNSS, a);
    (void)b;
#else
    apply_pair(PIN_GNSS_SEL_A, PIN_GNSS_SEL_B, a, b);
#endif
#else
    (void)a; (void)b;
#endif
#endif
}

void rf_safety_apply_gnss_front(bool onboard, bool bias, bool lna)
{
#if PK_GNSS_FRONT_V413 && !defined(RF_SAFETY_HOST_TEST)
    gpio_put(PIN_GNSS_BIAS_N, 1);
    /* V4.13 CA-G01 is passive, without Q5/J8. Internal reception always uses
     * the shared LNA; external bias stays off regardless of caller input. */
    if (onboard) { bias = false; lna = true; }
    gpio_put_masked((1u<<PIN_GNSS_SEL_A)|(1u<<PIN_GNSS_SEL_B)|(1u<<PIN_GNSS_LNA_EN),
        ((uint32_t)onboard<<PIN_GNSS_SEL_A)|((uint32_t)!onboard<<PIN_GNSS_SEL_B)|
        ((uint32_t)lna<<PIN_GNSS_LNA_EN));
    gpio_put(PIN_GNSS_BIAS_N, !bias);
    s_cur_gnss = onboard ? RF_ANT_GNSS_ONBOARD : RF_ANT_GNSS_EXTERNAL;
#else
    (void)onboard; (void)bias; (void)lna;
#endif
}

#if !PK_RF_FRONTEND_V5 || defined(RF_SAFETY_HOST_TEST)
#if PK_UAT_FRONT_V413 || PK_RF_FRONTEND_V5
static rf_ant_978_t s_cur_978=RF_ANT_978_ONBOARD;
#else
static rf_ant_978_t s_cur_978=RF_ANT_978_EXTERNAL; /* Legacy is physically fixed to J5. */
#endif
#endif
rf_ant_978_t rf_safety_get_ant_978(void) {
#if PK_RF_FRONTEND_V5 && !defined(RF_SAFETY_HOST_TEST)
    return gpio_get(PIN_V5_SOURCE_978)?RF_ANT_978_EXTERNAL:RF_ANT_978_ONBOARD;
#else
    return s_cur_978;
#endif
}
bool rf_safety_set_ant_978(rf_ant_978_t sel)
{
#if PK_UAT_FRONT_V413
    if (sel!=RF_ANT_978_ONBOARD && sel!=RF_ANT_978_EXTERNAL) return false;
#ifndef RF_SAFETY_HOST_TEST
    /* SKY13355-374LF: V1=H/V2=L connects ANT1(pin6) to RX(pin3).
     * Both controls update atomically; never use undefined 00/11 as isolation. */
#if PK_RF_FRONTEND_V5
    gpio_put(PIN_V5_SOURCE_978, sel==RF_ANT_978_EXTERNAL);
#else
    gpio_put(PIN_BIAS_EN_978,1);
    apply_pair(PIN_ANT_SEL_978_A,PIN_ANT_SEL_978_B,
               sel==RF_ANT_978_ONBOARD,sel==RF_ANT_978_EXTERNAL);
#endif
#endif
    s_cur_978=sel;
    return true;
#else
    (void)sel;
    return false;
#endif
}
