/*
 * power_history.c — 电池充放电曲线环形缓冲与纯数学摘要模型。
 * 合同与线程说明见 power_history.h。
 */
#include "power_history.h"

#include <stdlib.h>
#include <string.h>

#if !defined(POWER_HISTORY_HOST_TEST) && !defined(PK_SIM_BUILD)
#include "freertos/FreeRTOS.h"
static portMUX_TYPE s_hist_mux = portMUX_INITIALIZER_UNLOCKED;
#define HIST_LOCK()   portENTER_CRITICAL(&s_hist_mux)
#define HIST_UNLOCK() portEXIT_CRITICAL(&s_hist_mux)
#else
#define HIST_LOCK()   ((void)0)
#define HIST_UNLOCK() ((void)0)
#endif

static power_history_ring_t s_global_ring;
static uint32_t s_time_base_s; /* 回读历史后用于衔接本次开机 uptime_s 的时间基址 */

static uint32_t abs_diff_u32(uint32_t a, uint32_t b)
{
    return (a >= b) ? (a - b) : (b - a);
}

void power_history_ring_reset(power_history_ring_t *r)
{
    if (r == NULL) return;
    r->head  = 0;
    r->count = 0;
}

bool power_history_should_record(const power_history_ring_t *r,
                                 const power_history_sample_t *cand)
{
    if (r == NULL || cand == NULL) return false;
    if (r->count == 0) return true;

    const size_t last_idx = (r->head + POWER_HISTORY_CAP - 1u) % POWER_HISTORY_CAP;
    const power_history_sample_t *last = &r->buf[last_idx];

    if (cand->flags != last->flags || cand->ntc_fault != last->ntc_fault) {
        return true;
    }
    if (cand->uptime_s < last->uptime_s) {
        return true;
    }
    const uint32_t dt = cand->uptime_s - last->uptime_s;
    if (dt >= POWER_HISTORY_PERIOD_S) {
        return true;
    }
    if (dt >= POWER_HISTORY_EVENT_MIN_S) {
        if (abs_diff_u32(cand->pct, last->pct) >= POWER_HISTORY_DELTA_PCT) {
            return true;
        }
        if (abs_diff_u32(cand->batt_mv, last->batt_mv) >= POWER_HISTORY_DELTA_MV) {
            return true;
        }
    }
    return false;
}

void power_history_ring_push(power_history_ring_t *r,
                             const power_history_sample_t *s)
{
    if (r == NULL || s == NULL) return;
    r->buf[r->head] = *s;
    if (r->buf[r->head].pct > 100u) r->buf[r->head].pct = 100u;
    r->head = (r->head + 1u) % POWER_HISTORY_CAP;
    if (r->count < POWER_HISTORY_CAP) r->count++;
}

size_t power_history_ring_copy(const power_history_ring_t *r,
                               power_history_sample_t *out, size_t max_n)
{
    if (r == NULL || out == NULL || max_n == 0 || r->count == 0) return 0;

    const size_t n = (r->count < max_n) ? r->count : max_n;
    /* 取最近 n 个点，按时间从旧到新输出。 */
    const size_t oldest_all =
        (r->count < POWER_HISTORY_CAP) ? 0u : r->head;
    const size_t skip  = r->count - n;
    const size_t start = (oldest_all + skip) % POWER_HISTORY_CAP;

    for (size_t i = 0; i < n; ++i) {
        out[i] = r->buf[(start + i) % POWER_HISTORY_CAP];
    }
    return n;
}

power_history_summary_t power_history_summarize(const power_history_sample_t *samples,
                                                size_t n)
{
    power_history_summary_t sum;
    memset(&sum, 0, sizeof(sum));
    if (samples == NULL || n == 0) return sum;

    sum.count     = n;
    sum.first_pct = samples[0].pct;
    sum.last_pct  = samples[n - 1u].pct;
    sum.first_mv  = samples[0].batt_mv;
    sum.last_mv   = samples[n - 1u].batt_mv;
    sum.min_mv    = samples[0].batt_mv;
    sum.max_mv    = samples[0].batt_mv;

    for (size_t i = 0; i < n; ++i) {
        const power_history_sample_t *s = &samples[i];
        if (s->batt_mv < sum.min_mv) sum.min_mv = s->batt_mv;
        if (s->batt_mv > sum.max_mv) sum.max_mv = s->batt_mv;
        if ((s->flags & POWER_HIST_FLAG_CHARGING) != 0u) {
            sum.chg_samples++;
        } else if ((s->flags & POWER_HIST_FLAG_VBUS) != 0u) {
            sum.hold_samples++;
        } else {
            sum.dis_samples++;
        }
    }

    if (n >= 2u && samples[n - 1u].uptime_s > samples[0].uptime_s) {
        sum.span_s = samples[n - 1u].uptime_s - samples[0].uptime_s;
        /* 趋势速率用最近 15 分钟窗口（若总跨度更短则用全窗口），
         * 这样“先放电 2 小时、刚插上电充了 10 分钟”时显示的是当前充电速率，
         * 而不是被历史放电拉平的平均值。 */
        size_t anchor = 0;
        const uint32_t latest_s = samples[n - 1u].uptime_s;
        if (sum.span_s > 900u) {
            const uint32_t target_s = latest_s - 900u;
            for (size_t i = n - 1u; i > 0; --i) {
                if (samples[i].uptime_s <= target_s) {
                    anchor = i;
                    break;
                }
            }
        }
        const uint32_t win_dt = latest_s - samples[anchor].uptime_s;
        const bool both_valid =
            ((samples[anchor].flags & POWER_HIST_FLAG_PCT_VALID) != 0u) &&
            ((samples[n - 1u].flags & POWER_HIST_FLAG_PCT_VALID) != 0u);
        if (win_dt >= 60u && both_valid) {
            const int32_t dpct = (int32_t)samples[n - 1u].pct -
                                 (int32_t)samples[anchor].pct;
            /* (dpct * 36000) / win_dt，带四舍五入 */
            const int64_t num = (int64_t)dpct * 36000LL;
            const int64_t adj = (num >= 0) ? (int64_t)(win_dt / 2u)
                                           : -(int64_t)(win_dt / 2u);
            sum.pct_per_hour_x10 = (int32_t)((num + adj) / (int64_t)win_dt);
            sum.rate_valid = true;
        }
    }

    return sum;
}

int power_history_map_y(int val, int vmin, int vmax, int y_top, int y_bot)
{
    if (vmax <= vmin || y_bot <= y_top) return y_bot;
    if (val <= vmin) return y_bot;
    if (val >= vmax) return y_top;
    const int64_t span_v = (int64_t)(vmax - vmin);
    const int64_t span_y = (int64_t)(y_bot - y_top);
    const int64_t num    = (int64_t)(val - vmin) * span_y + span_v / 2;
    return y_bot - (int)(num / span_v);
}

const char *power_history_ntc_label(uint8_t ntc_fault)
{
    switch (ntc_fault) {
    case 0: return "OK";
    case 2: return "WARM";
    case 3: return "COOL";
    case 5: return "COLD";
    case 6: return "HOT";
    default: return "FLT";
    }
}

static bool parse_i64_field(const char **pp, int64_t *out)
{
    if (pp == NULL || *pp == NULL || **pp == '\0') return false;
    char *end = NULL;
    const long long v = strtoll(*pp, &end, 10);
    if (end == *pp) return false;
    if (*end == ',') {
        *pp = end + 1;
    } else if (*end == '\0' || *end == '\r' || *end == '\n') {
        *pp = end;
    } else {
        return false;
    }
    *out = (int64_t)v;
    return true;
}

bool power_history_parse_csv_line(const char *line,
                                  power_history_sample_t *out,
                                  int64_t *out_wall_s)
{
    if (line == NULL || out == NULL) return false;
    /* 跳过前导空白；空行、注释(# boot ...)及表头(非数字开头)静默忽略。 */
    while (*line == ' ' || *line == '\t') line++;
    if (*line < '0' || *line > '9') return false;

    /* power_log.c 格式：
     * uptime_s,wall,batt_mv,sys_mv,pct,pct_valid,ichg_ma,chg,term,vbus,
     * ntc_fault,ntc_pct_x1000,therm,reg0c */
    const char *p = line;
    int64_t f[12];
    for (int i = 0; i < 12; ++i) {
        if (!parse_i64_field(&p, &f[i])) return false;
    }

    const int64_t up_s      = f[0];
    const int64_t wall_s    = f[1];
    const int64_t batt_mv   = f[2];
    const int64_t pct       = f[4];
    const int64_t pct_valid = f[5];
    const int64_t ichg_ma   = f[6];
    const int64_t chg       = f[7];
    const int64_t term      = f[8];
    const int64_t vbus      = f[9];
    const int64_t ntc_fault = f[10];
    const int64_t ntc_x1000 = f[11];

    if (up_s < 0 || batt_mv <= 0 || batt_mv > 6000) return false;

    power_history_sample_t s;
    memset(&s, 0, sizeof(s));
    s.uptime_s  = (uint32_t)up_s;
    s.batt_mv   = (uint16_t)batt_mv;
    s.ichg_ma   = (chg != 0 && ichg_ma > 0 && ichg_ma <= 10000) ? (uint16_t)ichg_ma : 0u;
    s.pct       = (pct < 0) ? 0u : ((pct > 100) ? 100u : (uint8_t)pct);
    s.ntc_pct   = (ntc_x1000 <= 0) ? 0u
                : ((ntc_x1000 >= 100000) ? 100u : (uint8_t)(ntc_x1000 / 1000));
    s.ntc_fault = (ntc_fault < 0 || ntc_fault > 7) ? 0u : (uint8_t)ntc_fault;
    s.flags     = 0u;
    if (chg != 0)       s.flags |= POWER_HIST_FLAG_CHARGING;
    if (vbus != 0)      s.flags |= POWER_HIST_FLAG_VBUS;
    if (term != 0)      s.flags |= POWER_HIST_FLAG_TERM_DONE;
    if (pct_valid != 0) s.flags |= POWER_HIST_FLAG_PCT_VALID;

    *out = s;
    if (out_wall_s != NULL) *out_wall_s = wall_s;
    return true;
}

bool power_history_csv_feed_line(power_history_ring_t *dst,
                                 power_history_csv_state_t *st,
                                 const char *line)
{
    if (dst == NULL || st == NULL || line == NULL) return false;

    power_history_sample_t s;
    int64_t wall_s = 0;
    if (!power_history_parse_csv_line(line, &s, &wall_s)) return false;

    const uint32_t raw_up = s.uptime_s;
    if (!st->have_prev) {
        st->have_prev     = true;
        st->prev_raw_up_s = raw_up;
        st->prev_wall_s   = wall_s;
        st->cur_t_s       = 0u;
    } else {
        uint32_t step = 60u; /* power_log 默认周期；跨重启/无墙钟时兜底步进 */
        if (wall_s > 1700000000LL && st->prev_wall_s > 1700000000LL &&
            wall_s > st->prev_wall_s) {
            const int64_t dw = wall_s - st->prev_wall_s;
            /* 单步跨度封顶 30 分钟，防止多天停机把曲线拉成一条横线 */
            step = (dw > 1800LL) ? 1800u : (uint32_t)dw;
        } else if (raw_up > st->prev_raw_up_s) {
            const uint32_t du = raw_up - st->prev_raw_up_s;
            step = (du > 1800u) ? 1800u : du;
        }
        if (step == 0u) step = 1u;
        st->cur_t_s      += step;
        st->prev_raw_up_s = raw_up;
        st->prev_wall_s   = wall_s;
    }

    s.uptime_s = st->cur_t_s;
    power_history_ring_push(dst, &s);
    return true;
}

size_t power_history_load_csv_buf(power_history_ring_t *dst,
                                  const char *buf, size_t len,
                                  bool from_mid_file)
{
    if (dst == NULL || buf == NULL || len == 0u) return 0u;
    power_history_ring_reset(dst);

    power_history_csv_state_t st;
    memset(&st, 0, sizeof(st));

    size_t pos = 0u;
    if (from_mid_file) {
        /* 跳过从文件中间 seek 进来的第一行残片 */
        while (pos < len && buf[pos] != '\n') pos++;
        if (pos < len) pos++;
    }

    char line[192];
    size_t loaded = 0u;
    while (pos < len) {
        size_t nl = pos;
        while (nl < len && buf[nl] != '\n') nl++;
        size_t llen = nl - pos;
        if (llen > 0u && llen < sizeof(line)) {
            memcpy(line, buf + pos, llen);
            line[llen] = '\0';
            if (power_history_csv_feed_line(dst, &st, line)) loaded++;
        }
        pos = (nl < len) ? (nl + 1u) : len;
    }
    return loaded;
}

void power_history_seed_global(const power_history_ring_t *hist)
{
    if (hist == NULL || hist->count == 0u) return;

    HIST_LOCK();
    /* 把回读前已经采集到的本次开机实时点暂存下来，拼在历史点之后 */
    power_history_sample_t live[32];
    const size_t n_live = power_history_ring_copy(&s_global_ring, live,
                                                  sizeof(live) / sizeof(live[0]));

    s_global_ring = *hist;
    const size_t last_idx =
        (s_global_ring.head + POWER_HISTORY_CAP - 1u) % POWER_HISTORY_CAP;
    const uint32_t hist_last_s = s_global_ring.buf[last_idx].uptime_s;
    const uint32_t base_s      = hist_last_s + 60u;
    s_time_base_s              = base_s;

    for (size_t i = 0; i < n_live; ++i) {
        power_history_sample_t s = live[i];
        s.uptime_s = base_s + live[i].uptime_s;
        if (power_history_should_record(&s_global_ring, &s)) {
            power_history_ring_push(&s_global_ring, &s);
        }
    }
    HIST_UNLOCK();
}

void power_history_reset_global(void)
{
    HIST_LOCK();
    power_history_ring_reset(&s_global_ring);
    s_time_base_s = 0u;
    HIST_UNLOCK();
}

void power_history_record(int64_t now_us, const power_snapshot_t *snap,
                          uint16_t ichg_ma, uint8_t ntc_pct,
                          uint8_t ntc_fault, bool term_done)
{
    if (snap == NULL || snap->stale || snap->batt_mv == 0u) return;

    power_history_sample_t cand;
    const uint32_t raw_up_s = (now_us > 0) ? (uint32_t)(now_us / 1000000LL) : 0u;
    cand.batt_mv   = snap->batt_mv;
    cand.ichg_ma   = snap->charging ? ichg_ma : 0u;
    cand.pct       = (snap->pct_est > 100u) ? 100u : snap->pct_est;
    cand.ntc_pct   = (ntc_pct > 100u) ? 100u : ntc_pct;
    cand.ntc_fault = ntc_fault;
    cand.flags     = 0u;
    if (snap->charging)     cand.flags |= POWER_HIST_FLAG_CHARGING;
    if (snap->vbus_present) cand.flags |= POWER_HIST_FLAG_VBUS;
    if (term_done)          cand.flags |= POWER_HIST_FLAG_TERM_DONE;
    if (snap->pct_valid)    cand.flags |= POWER_HIST_FLAG_PCT_VALID;

    HIST_LOCK();
    cand.uptime_s = s_time_base_s + raw_up_s;
    if (power_history_should_record(&s_global_ring, &cand)) {
        power_history_ring_push(&s_global_ring, &cand);
    }
    HIST_UNLOCK();
}

size_t power_history_snapshot(power_history_sample_t *out, size_t max_n)
{
    HIST_LOCK();
    const size_t n = power_history_ring_copy(&s_global_ring, out, max_n);
    HIST_UNLOCK();
    return n;
}

size_t power_history_count(void)
{
    HIST_LOCK();
    const size_t n = s_global_ring.count;
    HIST_UNLOCK();
    return n;
}
