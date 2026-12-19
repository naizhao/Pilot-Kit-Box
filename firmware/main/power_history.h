/*
 * power_history.h — 电池充放电曲线环形缓冲与纯数学摘要模型。
 *
 * 设计约束：
 *   1. 不依赖 SD 卡或诊断日志开关：由 power_service 的 1 Hz 轮询任务持续采样，
 *      常规每 30 s 记一点（480 点 ≈ 4 小时），遇状态切换（充/放/USB/NTC 故障）
 *      或明显电压/电量变化立即记点，确保短时插拔电也能立刻在曲线上看到。
 *   2. 纯模型与环形缓冲逻辑零 ESP-IDF 依赖（POWER_HISTORY_HOST_TEST /
 *      PK_SIM_BUILD 隔离 portMUX），host 单测 test_power_history.c 直编。
 *   3. 线程合同：单写者（power_service poll 任务）+ 多读者（UI 渲染），
 *      目标端走 portMUX 临界区整体操作。
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "power_service.h"

#define POWER_HISTORY_CAP            480u   /* 30 s/点 ≈ 4 小时 */
#define POWER_HISTORY_PERIOD_S        30u   /* 常规采样周期 */
#define POWER_HISTORY_EVENT_MIN_S      5u   /* 电量/电压突变时的最小记点间隔 */
#define POWER_HISTORY_DELTA_PCT        2u   /* 触发提前记点的电量变化阈值 */
#define POWER_HISTORY_DELTA_MV        40u   /* 触发提前记点的电压变化阈值 */

#define POWER_HIST_FLAG_CHARGING   (1u << 0)
#define POWER_HIST_FLAG_VBUS       (1u << 1)
#define POWER_HIST_FLAG_TERM_DONE  (1u << 2)
#define POWER_HIST_FLAG_PCT_VALID  (1u << 3)

/* 单条历史样本（12 字节紧凑布局，480 点仅 ~5.7 KB 静态内存）。 */
typedef struct {
    uint32_t uptime_s;   /* 开机以来的秒数 */
    uint16_t batt_mv;    /* 电池端电压 mV */
    uint16_t ichg_ma;    /* 充电电流 mA（非充电为 0） */
    uint8_t  pct;        /* 电量估算 0..100 */
    uint8_t  ntc_pct;    /* NTCPCT 整数百分比 0..100（不可用时 0） */
    uint8_t  ntc_fault;  /* SY6970 NTC_FAULT 0..7 */
    uint8_t  flags;      /* POWER_HIST_FLAG_* */
} power_history_sample_t;

typedef struct {
    power_history_sample_t buf[POWER_HISTORY_CAP];
    size_t head;         /* 下一次写入槽位 */
    size_t count;        /* 当前有效点数 0..POWER_HISTORY_CAP */
} power_history_ring_t;

typedef struct {
    size_t   count;
    uint32_t span_s;             /* 首尾时间跨度（秒） */
    uint8_t  first_pct;
    uint8_t  last_pct;
    uint16_t first_mv;
    uint16_t last_mv;
    uint16_t min_mv;
    uint16_t max_mv;
    int32_t  pct_per_hour_x10;   /* 电量变化率 0.1%/h（正=充，负=耗，跨度<60s 为 0） */
    bool     rate_valid;         /* 跨度 >= 60 s 且首尾 pct 均有效时为 true */
    size_t   chg_samples;        /* 充电中点数 */
    size_t   dis_samples;        /* 纯电池消耗点数 */
    size_t   hold_samples;       /* USB 在位但未充点数（满充维持或 NTC 停充） */
} power_history_summary_t;

/* ── 纯模型接口（host 可测）────────────────────────────────────────── */

void power_history_ring_reset(power_history_ring_t *r);

/* 判断当前样本是否应当落入环形缓冲：
 *   - 空缓冲（首拍）→ true
 *   - 电源状态位（charging/vbus/term/pct_valid）或 ntc_fault 变化 → true
 *   - 距上次已满 POWER_HISTORY_PERIOD_S → true
 *   - 距上次 >= POWER_HISTORY_EVENT_MIN_S 且电量变化 >= 2% 或电压变化 >= 40 mV → true
 *   - 时间倒退（uptime_s < last->uptime_s）→ true（保护异常单调性） */
bool power_history_should_record(const power_history_ring_t *r,
                                 const power_history_sample_t *cand);

void power_history_ring_push(power_history_ring_t *r,
                             const power_history_sample_t *s);

/* 按时间从旧到新拷贝最近样本到 out[0..max_n-1]，返回实际拷贝数。 */
size_t power_history_ring_copy(const power_history_ring_t *r,
                               power_history_sample_t *out, size_t max_n);

/* 汇总样本的跨度、最值、充/放/维持占比与每小时速率（0.1%/h）。 */
power_history_summary_t power_history_summarize(const power_history_sample_t *samples,
                                                size_t n);

/* 把数值 val ∈ [vmin, vmax] 映射到绘图区 Y 坐标（y_top 为 vmax，y_bot 为 vmin）。
 * 越界自动钳位到 [y_top, y_bot]。 */
int power_history_map_y(int val, int vmin, int vmax, int y_top, int y_bot);

/* 把 SY6970 NTC_FAULT 码翻译为简短英文标签（供诊断页/弹窗共用）。 */
const char *power_history_ntc_label(uint8_t ntc_fault);

/* 流式 CSV 加载器状态（32 字节），用于把跨重启的 uptime_s / wall 列
 * 规整为严格单调递增的相对秒轴。 */
typedef struct {
    bool     have_prev;
    uint32_t prev_raw_up_s;
    int64_t  prev_wall_s;
    uint32_t cur_t_s;
} power_history_csv_state_t;

/* 解析 /sdcard/power.csv 的单行数据。注释(#)、表头、空行、损坏行或 batt_mv==0
 * 均静默返回 false。out_wall_s 为 CSV 第二列墙钟秒（未校时为 0）。 */
bool power_history_parse_csv_line(const char *line,
                                  power_history_sample_t *out,
                                  int64_t *out_wall_s);

/* 流式喂入一行 CSV 到环形缓冲 dst（内部自动跳过注释/表头/损坏行，并整理
 * 跨重启时间轴）。返回本行是否成功入队。 */
bool power_history_csv_feed_line(power_history_ring_t *dst,
                                 power_history_csv_state_t *st,
                                 const char *line);

/* 从 CSV 文本块（例如文件末尾 32 KB）解析历史点并整理为单调递增时间轴，
 * 填入 dst 环形缓冲（最多 POWER_HISTORY_CAP 点）。若 from_mid_file=true，
 * 自动跳过开头可能截断的第一行残片。返回解析出的有效点数。 */
size_t power_history_load_csv_buf(power_history_ring_t *dst,
                                  const char *buf, size_t len,
                                  bool from_mid_file);

/* 把历史环形缓冲 hist 合并到全局实时缓冲之前：保留回读期间已经采集的
 * 本次开机实时点并顺延拼接在 hist 末尾，随后更新全局时间基准使后续采样
 * 与历史轴严格连续。hist 为空时静默 no-op。 */
void power_history_seed_global(const power_history_ring_t *hist);

/* ── 全局实时实例（供 power_service 写、diag_page 读）────────────────── */

void power_history_reset_global(void);

/* 记录一次实测点（内部自动按 should_record 节流与加锁）。
 * stale 或 batt_mv==0 的无效快照会被忽略。 */
void power_history_record(int64_t now_us, const power_snapshot_t *snap,
                          uint16_t ichg_ma, uint8_t ntc_pct,
                          uint8_t ntc_fault, bool term_done);

/* 按时间从旧到新拷贝最多 max_n 个点到 out，返回拷贝点数。 */
size_t power_history_snapshot(power_history_sample_t *out, size_t max_n);

size_t power_history_count(void);
