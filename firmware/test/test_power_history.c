/*
 * test_power_history.c — power_history 环形缓冲、节流采样、趋势速率与坐标映射单测。
 *
 * 编译运行（run_host_tests.py 自动解析首条 cc 命令）：
 * cc -std=c11 -Wall -Wextra -Werror -DPOWER_HISTORY_HOST_TEST -Ifirmware/main \
 *   firmware/main/power_history.c firmware/test/test_power_history.c \
 *   -o /tmp/test_power_history && /tmp/test_power_history
 */
#include <stdio.h>
#include <string.h>

#include "power_history.h"

static int g_fail;

static void chk_true(const char *msg, bool cond)
{
    if (!cond) {
        printf("FAIL %s\n", msg);
        g_fail++;
    }
}

static void chk_int(const char *msg, int got, int want)
{
    if (got != want) {
        printf("FAIL %s: got=%d want=%d\n", msg, got, want);
        g_fail++;
    }
}

static power_history_sample_t make_sample(uint32_t t_s, uint16_t mv, uint8_t pct,
                                          uint8_t flags, uint8_t ntc_fault)
{
    power_history_sample_t s;
    memset(&s, 0, sizeof(s));
    s.uptime_s  = t_s;
    s.batt_mv   = mv;
    s.pct       = pct;
    s.flags     = flags;
    s.ntc_fault = ntc_fault;
    return s;
}

static void test_should_record_throttle_and_events(void)
{
    power_history_ring_t r;
    power_history_ring_reset(&r);

    const uint8_t f_dis = POWER_HIST_FLAG_PCT_VALID;
    const uint8_t f_chg = POWER_HIST_FLAG_PCT_VALID | POWER_HIST_FLAG_VBUS |
                          POWER_HIST_FLAG_CHARGING;
    const uint8_t f_hld = POWER_HIST_FLAG_PCT_VALID | POWER_HIST_FLAG_VBUS;

    power_history_sample_t s0 = make_sample(10, 3824, 80, f_dis, 0);
    chk_true("空缓冲首拍必录", power_history_should_record(&r, &s0));
    power_history_ring_push(&r, &s0);

    /* 5s 后无变化应被节流 */
    power_history_sample_t s1 = make_sample(15, 3824, 80, f_dis, 0);
    chk_true("5s 无变化应节流", !power_history_should_record(&r, &s1));

    /* 29s 无变化仍应节流 */
    power_history_sample_t s2 = make_sample(39, 3830, 81, f_dis, 0);
    chk_true("29s 小幅抖动应节流", !power_history_should_record(&r, &s2));

    /* 30s 到达常规周期应落点 */
    power_history_sample_t s3 = make_sample(40, 3824, 80, f_dis, 0);
    chk_true("30s 常规周期落点", power_history_should_record(&r, &s3));

    /* 仅 1s 后状态翻转（插电开始充电）应立即落点 */
    power_history_sample_t s4 = make_sample(11, 3824, 80, f_chg, 0);
    chk_true("充电状态切换立即落点", power_history_should_record(&r, &s4));

    /* 仅 1s 后 NTC 故障变化（触发 HOT=6）应立即落点 */
    power_history_sample_t s5 = make_sample(11, 3824, 80, f_dis, 6);
    chk_true("NTC 故障变化立即落点", power_history_should_record(&r, &s5));

    /* 5s 后电量突变 >=2% 应提前落点 */
    power_history_sample_t s6 = make_sample(15, 3824, 78, f_dis, 0);
    chk_true("5s 电量变化 2% 提前落点", power_history_should_record(&r, &s6));

    /* 4s 时即使变化 2% 也不早于最小间隔 */
    power_history_sample_t s7 = make_sample(14, 3824, 78, f_dis, 0);
    chk_true("4s 未满最小事件间隔仍节流", !power_history_should_record(&r, &s7));

    /* 5s 后电压突变 >=40mV 应提前落点 */
    power_history_sample_t s8 = make_sample(15, 3784, 80, f_dis, 0);
    chk_true("5s 电压跌 40mV 提前落点", power_history_should_record(&r, &s8));

    /* 保持态切换也应立即落点 */
    power_history_sample_t s9 = make_sample(11, 3824, 80, f_hld, 0);
    chk_true("USB 维持态切换立即落点", power_history_should_record(&r, &s9));
}

static void test_ring_wraparound_order(void)
{
    power_history_ring_t r;
    power_history_ring_reset(&r);

    const size_t total = POWER_HISTORY_CAP + 37u;
    for (size_t i = 0; i < total; ++i) {
        power_history_sample_t s = make_sample(
            (uint32_t)(i * 30u), (uint16_t)(3500u + (i % 500u)),
            (uint8_t)(i % 101u), POWER_HIST_FLAG_PCT_VALID, 0);
        power_history_ring_push(&r, &s);
    }

    chk_int("满环后计数封顶", (int)r.count, (int)POWER_HISTORY_CAP);

    power_history_sample_t out[POWER_HISTORY_CAP];
    const size_t n = power_history_ring_copy(&r, out, POWER_HISTORY_CAP);
    chk_int("全量拷贝点数", (int)n, (int)POWER_HISTORY_CAP);
    chk_int("最旧点时间戳正确", (int)out[0].uptime_s, (int)(37u * 30u));
    chk_int("最新点时间戳正确", (int)out[n - 1u].uptime_s, (int)((total - 1u) * 30u));

    /* 子集拷贝应取最近 10 个点 */
    power_history_sample_t tail[10];
    const size_t m = power_history_ring_copy(&r, tail, 10);
    chk_int("尾部拷贝点数", (int)m, 10);
    chk_int("尾部起点时间正确", (int)tail[0].uptime_s, (int)((total - 10u) * 30u));
    chk_int("尾部终点时间正确", (int)tail[9].uptime_s, (int)((total - 1u) * 30u));
}

static void test_summarize_rates_and_counts(void)
{
    const uint8_t f_dis = POWER_HIST_FLAG_PCT_VALID;
    const uint8_t f_chg = POWER_HIST_FLAG_PCT_VALID | POWER_HIST_FLAG_VBUS |
                          POWER_HIST_FLAG_CHARGING;
    const uint8_t f_hld = POWER_HIST_FLAG_PCT_VALID | POWER_HIST_FLAG_VBUS;

    /* 场景 1：30 分钟充电，从 60% -> 80%（+40.0%/h） */
    power_history_sample_t chg[4] = {
        make_sample(0,    3700, 60, f_chg, 0),
        make_sample(600,  3850, 67, f_chg, 0),
        make_sample(1200, 3980, 73, f_chg, 0),
        make_sample(1800, 4100, 80, f_chg, 0),
    };
    /* 1800s > 900s 窗口：最近窗口锚点在 t=600 (67%) -> t=1800 (80%)，dt=1200s
     * 13% / 1200s * 3600s = +39.0%/h -> x10 = +390 */
    power_history_summary_t s1 = power_history_summarize(chg, 4);
    chk_true("充电速率有效", s1.rate_valid);
    chk_int("充电总跨度", (int)s1.span_s, 1800);
    chk_int("最近窗口充电速率", (int)s1.pct_per_hour_x10, 390);
    chk_int("充电点数", (int)s1.chg_samples, 4);
    chk_int("最低电压", (int)s1.min_mv, 3700);
    chk_int("最高电压", (int)s1.max_mv, 4100);

    /* 场景 2：10 分钟纯电池消耗，80% -> 78%（-12.0%/h） */
    power_history_sample_t dis[2] = {
        make_sample(100, 3824, 80, f_dis, 0),
        make_sample(700, 3784, 78, f_dis, 0),
    };
    power_history_summary_t s2 = power_history_summarize(dis, 2);
    chk_true("放电速率有效", s2.rate_valid);
    chk_int("放电速率 -12.0%/h", (int)s2.pct_per_hour_x10, -120);
    chk_int("放电点数", (int)s2.dis_samples, 2);

    /* 场景 3：NTC HOT 停充维持，电量不动 80% -> 80%（0.0%/h） */
    power_history_sample_t hld[2] = {
        make_sample(100, 3824, 80, f_hld, 6),
        make_sample(400, 3824, 80, f_hld, 6),
    };
    power_history_summary_t s3 = power_history_summarize(hld, 2);
    chk_true("停充维持速率有效", s3.rate_valid);
    chk_int("停充维持速率 0", (int)s3.pct_per_hour_x10, 0);
    chk_int("维持点数", (int)s3.hold_samples, 2);

    /* 场景 4：跨度不足 60s 不编造速率 */
    power_history_sample_t short_win[2] = {
        make_sample(100, 3824, 80, f_dis, 0),
        make_sample(130, 3804, 79, f_dis, 0),
    };
    power_history_summary_t s4 = power_history_summarize(short_win, 2);
    chk_true("跨度<60s 速率无效", !s4.rate_valid);
}

static void test_map_y_and_global_record(void)
{
    /* Y 坐标映射：y_top=100(vmax), y_bot=200(vmin) */
    chk_int("下界映射", power_history_map_y(0, 0, 100, 100, 200), 200);
    chk_int("上界映射", power_history_map_y(100, 0, 100, 100, 200), 100);
    chk_int("中点映射", power_history_map_y(50, 0, 100, 100, 200), 150);
    chk_int("下越界钳位", power_history_map_y(-50, 0, 100, 100, 200), 200);
    chk_int("上越界钳位", power_history_map_y(150, 0, 100, 100, 200), 100);

    /* 全局录制拒绝 stale 与 batt_mv==0 */
    power_history_reset_global();
    power_snapshot_t bad;
    memset(&bad, 0, sizeof(bad));
    bad.stale = true;
    bad.batt_mv = 3824;
    power_history_record(10000000LL, &bad, 0, 31, 6, false);
    chk_int("stale 快照不入库", (int)power_history_count(), 0);

    bad.stale = false;
    bad.batt_mv = 0;
    power_history_record(10000000LL, &bad, 0, 31, 6, false);
    chk_int("0mV 快照不入库", (int)power_history_count(), 0);

    power_snapshot_t good;
    memset(&good, 0, sizeof(good));
    good.stale = false;
    good.batt_mv = 3824;
    good.pct_est = 80;
    good.pct_valid = true;
    good.vbus_present = true;
    good.charging = false;
    power_history_record(10000000LL, &good, 700, 31, 6, false);
    chk_int("有效快照入库", (int)power_history_count(), 1);

    power_history_sample_t got[4];
    chk_int("全局快照拷贝 1 点", (int)power_history_snapshot(got, 4), 1);
    chk_int("非充电时不带陈旧 ichg", (int)got[0].ichg_ma, 0);
    chk_int("NTC 故障记录为 HOT(6)", (int)got[0].ntc_fault, 6);
    chk_true("HOT 标签正确", strcmp(power_history_ntc_label(6), "HOT") == 0);
    chk_true("OK 标签正确", strcmp(power_history_ntc_label(0), "OK") == 0);
}

static void test_csv_load_and_seed_merge(void)
{
    const char *csv =
        "truncated_first_line_when_seeking_mid_file,999\n"
        "uptime_s,wall,batt_mv,sys_mv,pct,pct_valid,ichg_ma,chg,term,vbus,ntc_fault,ntc_pct_x1000,therm,reg0c\n"
        "# boot reset=1\n"
        "60,0,4064,4144,94,1,450,0,0,1,6,30700,0,0x06\n"
        "120,0,4064,4144,94,1,450,0,0,1,6,30300,0,0x06\n"
        "corrupt,line,skip,me\n"
        "180,0,0,0,0,0,0,0,0,0,0,0,0,0x00\n"
        "# boot reset=3\n"
        "60,1796000000,3824,3884,80,1,700,1,0,1,0,51200,0,0x00\n"
        "120,1796000300,3904,3944,86,1,650,1,0,1,0,50800,0,0x00\n";

    power_history_ring_t hist;
    const size_t n = power_history_load_csv_buf(&hist, csv, strlen(csv), true);
    chk_int("CSV 有效加载 4 点（跳过截断行/表头/注释/损坏行/0mV）", (int)n, 4);

    power_history_sample_t pts[8];
    chk_int("拷贝 4 点", (int)power_history_ring_copy(&hist, pts, 8), 4);
    /* 点 0: t=0, 4064mV, pct=94, chg=0 -> ichg=0, ntc_fault=6, ntc_pct=30 */
    chk_int("点0 时间起点为0", (int)pts[0].uptime_s, 0);
    chk_int("点0 电压", (int)pts[0].batt_mv, 4064);
    chk_int("点0 非充电忽略陈旧ichg", (int)pts[0].ichg_ma, 0);
    chk_int("点0 NTC故障", (int)pts[0].ntc_fault, 6);
    chk_int("点0 NTC百分比", (int)pts[0].ntc_pct, 30);

    /* 点 1: 同开机 +60s -> t=60 */
    chk_int("点1 步进60s", (int)pts[1].uptime_s, 60);

    /* 点 2: 跨重启 uptime 归零且上一点无墙钟 -> 兜底步进 60s -> t=120 */
    chk_int("点2 跨重启单调步进", (int)pts[2].uptime_s, 120);
    chk_int("点2 充电中保留ichg", (int)pts[2].ichg_ma, 700);
    chk_true("点2 充电标志位", (pts[2].flags & POWER_HIST_FLAG_CHARGING) != 0u);

    /* 点 3: 有真实墙钟差 300s -> t=420 */
    chk_int("点3 使用真实墙钟间隔300s", (int)pts[3].uptime_s, 420);

    /* 测试 seed 与开机早期实时点无缝衔接 */
    power_history_reset_global();
    power_snapshot_t live;
    memset(&live, 0, sizeof(live));
    live.batt_mv = 3924;
    live.pct_est = 88;
    live.pct_valid = true;
    live.vbus_present = true;
    live.charging = true;
    power_history_record(2000000LL, &live, 600, 50, 0, false); /* uptime=2s */

    power_history_seed_global(&hist);

    /* 后续再记 1 点（uptime=40s，较之前已过 38s >= 30s） */
    live.batt_mv = 3944;
    live.pct_est = 90;
    power_history_record(40000000LL, &live, 550, 50, 0, false);

    power_history_sample_t merged[10];
    const size_t mn = power_history_snapshot(merged, 10);
    chk_int("历史4点 + 早期实时1点 + 后续实时1点 = 6点", (int)mn, 6);
    /* 严格单调递增检查 */
    for (size_t i = 1; i < mn; ++i) {
        chk_true("合并后时间轴严格递增", merged[i].uptime_s > merged[i - 1u].uptime_s);
    }
    chk_int("最新点电压正确", (int)merged[mn - 1u].batt_mv, 3944);

    /* 空缓冲 seed 为安全 no-op */
    power_history_ring_t empty;
    power_history_ring_reset(&empty);
    power_history_seed_global(&empty);
    chk_int("空 seed 不破坏现有缓冲", (int)power_history_count(), 6);
}

int main(void)
{
    test_should_record_throttle_and_events();
    test_ring_wraparound_order();
    test_summarize_rates_and_counts();
    test_map_y_and_global_record();
    test_csv_load_and_seed_merge();

    if (g_fail == 0) {
        printf("test_power_history: all OK\n");
        return 0;
    }
    printf("test_power_history: %d FAIL\n", g_fail);
    return 1;
}
