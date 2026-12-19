/*
 * search_page.c — 见 search_page.h。
 *
 * 版面（800×480）
 * ---------------
 *   y=0   ┌──────────────────────────────────────────────┬────────┐
 *         │ SEARCH                                       │ CLOSE  │ 48
 *   y=48  ├──────────────────────────────────────────────┴────────┤
 *         │ ┌──────────────────────────────────────┐  ┌────────┐  │ 52
 *         │ │ ZGGG▌                                │  │ CLEAR  │  │
 *   y=100 ├───────────────────────────────────────────────────────┤
 *         │ NEARBY AIRPORTS                                       │ 28
 *         │ [APT] ZGGG                              12.3NM 045    │ 76/80
 *         │       Guangzhou Baiyun International                  │
 *         │ …（滚动）                                              │
 *   y=480 └───────────────────────────────────────────────────────┘
 *
 * 为什么行高是 76：屏 800 px ≈ 95 mm → 8.4 px/mm，触摸目标通行下限 9 mm
 * ≈ 76 px（口径同 settings_draw.c 的 SEG_MIN_TOUCH_W 与 keyboard_page.c 的
 * KBD_MIN_TOUCH）。列表可视区 480−100 = 380 恰好是 5×76——先按触摸下限定
 * 行高，再让可视区整除，屏底就不会挂半行。默认视图的「附近 / 最近搜索」
 * 再放宽到 80：那两组是"不用打字就能用"的主路径，值得多给 4 px。
 *
 * 为什么每行两行文字：代码（ZGGG）与名称（Guangzhou Baiyun International）
 * 挤一行的话，名称会被右边的距离列压到只剩十来个字符。分成两行之后
 * 名称有整整 692 px，而扫视时视线本来就是"先认代码、再确认名字"。
 *
 * 触摸与 settings_draw.c 同一套约定：render 每帧把几何留在 s_hit[] 里，
 * 触摸回调查表。几何只有绘制那一刻才知道（依赖滚动偏移与分组），分开各算
 * 一次迟早会飘。
 */
#include "search_page.h"

#include <stdio.h>
#include <string.h>

/* ═══════════════════════════════════════════════════════════════════
 * 纯函数区（无 OS / 无全局状态）——host 单测直接把本文件拉进翻译单元。
 * ═══════════════════════════════════════════════════════════════════ */

int pk_search_norm_query(const char *in, char *out, size_t cap)
{
    if (out == NULL || cap == 0) return 0;
    out[0] = '\0';
    if (in == NULL) return 0;

    size_t n = 0;
    for (const char *p = in; *p != '\0' && n + 1 < cap; ++p) {
        unsigned char c = (unsigned char)*p;
        if (c >= 'a' && c <= 'z') c = (unsigned char)(c - 'a' + 'A');
        /* 字符集与键盘一致（A-Z 0-9 - _）。别的字节**丢弃**而不是替换成
         * 占位：查询串是要拿去 memcmp 前缀的，塞一个 '_' 进去只会让本来能
         * 命中的查询查不到，而用户看不出多了个字符。 */
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_')
            out[n++] = (char)c;
    }
    out[n] = '\0';
    return (int)n;
}

bool pk_search_result_add(pk_search_item_t *arr, int *n, int cap,
                          const pk_search_item_t *it)
{
    if (arr == NULL || n == NULL || it == NULL) return false;
    if (*n >= cap) return false;
    for (int i = 0; i < *n; ++i) {
        if (arr[i].kind == it->kind && arr[i].idx == it->idx) return false;
    }
    arr[(*n)++] = *it;
    return true;
}

void pk_search_sort_range(pk_search_item_t *arr, int from, int to)
{
    if (arr == NULL || to - from < 2) return;
    for (int i = from + 1; i < to; ++i) {
        pk_search_item_t key = arr[i];
        int j = i - 1;
        while (j >= from) {
            /* 距离只在两边都有时才比——只有一边有距离是不可能的（本机位置
             * 是整批共用的），但真出现了也不能拿 0 去比：那会把"不知道多远"
             * 排到最前面，读起来像"就在脚下"。 */
            bool swap;
            if (arr[j].have_dist && key.have_dist)
                swap = arr[j].dist_nm > key.dist_nm;
            else
                swap = strcmp(arr[j].code, key.code) > 0;
            if (!swap) break;
            arr[j + 1] = arr[j];
            --j;
        }
        arr[j + 1] = key;
    }
}

void pk_search_hist_push(pk_search_hist_t *h, const char *q)
{
    if (h == NULL || q == NULL || q[0] == '\0') return;
    if (h->n > PK_SEARCH_HIST_MAX) h->n = PK_SEARCH_HIST_MAX;   /* 防越界读 */

    /* 已经在表里就只是提到队首——重复条目会把 14 个格子占成同一个词，
     * 而"最近搜索"的价值全在多样性上。 */
    int at = -1;
    for (int i = 0; i < h->n; ++i) {
        if (strcmp(h->items[i], q) == 0) { at = i; break; }
    }
    if (at < 0) {
        at = (h->n < PK_SEARCH_HIST_MAX) ? h->n++ : (PK_SEARCH_HIST_MAX - 1);
    }
    for (int i = at; i > 0; --i)
        memcpy(h->items[i], h->items[i - 1], sizeof(h->items[0]));
    snprintf(h->items[0], sizeof(h->items[0]), "%s", q);
}

#ifndef PK_SEARCH_PAGE_HOST_TEST

/* ═══════════════════════════════════════════════════════════════════
 * 平台区：后台查询任务 + NVS 历史 + 渲染 + 触摸
 * ═══════════════════════════════════════════════════════════════════ */

#include "apt_detail_page.h"
#include "display.h"
#include "geo.h"
#include "i18n.h"
#include "imu_task.h"
#include "keyboard_page.h"
#include "mag_var.h"
#include "map_page.h"
#include "own_ship.h"
#include "pfd_aa_font.h"
#include "pfd_aa_text.h"
#include "pfd_draw.h"
#include "pfd_layout.h"
#include "pk_aero_db.h"
#include "pk_scroll.h"
#include "pk_ui_nav.h"
#include "pk_ui_theme.h"
#include "traffic_geom.h"
#include "ui_state.h"

#include "esp_attr.h"
#include "esp_timer.h"
#include "sdkconfig.h"

#ifndef PK_SIM_BUILD
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
static const char *TAG = "search";
#endif

/*
 * 真机自检开关。
 *
 * 触摸交互没法在 host 上验（模拟器只跑渲染路径），而验收人也未必总能守在盒子
 * 边上点。打开它之后开机会**自动走一遍用户那条路**：打开搜索页 → 提交
 * "ZGGG" → 读快照 → 点第一条（跳地图 + 落 PIN），全过程打进串口日志。
 * 走的全是公开入口，不是另写一份逻辑。
 *
 * 默认 0：它会在开机后自己把地图挪到查到的机场并盖一枚 PIN，正式固件里
 * 这是个莫名其妙的副作用。要验收时临时改 1、烧一次、看日志，再改回 0 重烧。
 * （pk_aero_db.c 的 PK_AERO_DB_SMOKE 敢常开，是因为它只查不改任何状态。）
 */
#define PK_SEARCH_PAGE_SMOKE  0

/* 查询串不能长过键盘的缓冲，否则会出现"屏上敲得满、提交回来短了两个字符"。
 * 与 settings_page.c 那条同款断言（keyboard_page.h 的夹是**静默**的）。 */
_Static_assert(PK_SEARCH_QUERY_MAX <= PK_KBD_TEXT_MAX,
               "查询串上限超过了键盘编辑器的缓冲，输入会被静默截断");

/* ── UI v2 Split-2 版面常量（与 pk_shell Connect/Tools/Tracks/About 同一套左右两栏）── */

#define SRCH_HDR_H       PFD_BAR_BOT              /* 48，与全局顶栏同高 */
#define SRCH_SPLIT_Y0    58
#define SRCH_SPLIT_Y1    468
#define SRCH_LEFT_X0     12
#define SRCH_LEFT_X1     236                      /* 左栏 224 px：输入/Tab/筛选/状态 */
#define SRCH_RIGHT_X0    248
#define SRCH_RIGHT_X1    788                      /* 右栏 540 px：大圆角结果卡片 */

#define SRCH_CARD_HDR_H  30                       /* 右栏卡片内标题栏 58..88 */
#define SRCH_LIST_TOP    (SRCH_SPLIT_Y0 + SRCH_CARD_HDR_H) /* 88 */
#define SRCH_LIST_BOT    SRCH_SPLIT_Y1            /* 468 */
#define SRCH_VIEW_H      (SRCH_LIST_BOT - SRCH_LIST_TOP)   /* 380 = 5 * 76 */

#define SRCH_ITEM_X0     (SRCH_RIGHT_X0 + 10)     /* 258 */
#define SRCH_ITEM_X1     (SRCH_RIGHT_X1 - 14)     /* 774（右缘留 10 px 滚动条槽） */

#define SRCH_MIN_TOUCH   76                       /* 9 mm，同 KBD_MIN_TOUCH */
#define SRCH_ROW_H       76                       /* 结果行 */
#define SRCH_BIG_ROW_H   76                       /* 附近 / 最近搜索 */
#define SRCH_HIST_ROW_H  62                       /* 最近搜索紧凑卡片 */
_Static_assert(SRCH_ROW_H >= SRCH_MIN_TOUCH, "结果行低于 9 mm 触摸下限");
_Static_assert(SRCH_BIG_ROW_H >= SRCH_MIN_TOUCH, "默认视图行低于 9 mm 触摸下限");
_Static_assert(SRCH_VIEW_H % SRCH_ROW_H == 0, "可视区不是结果行高的整数倍");

/* 左栏控件纵坐标（全部落在 x=12..236） */
#define SRCH_BOX_Y0      SRCH_SPLIT_Y0            /* 58..112 搜索输入框 */
#define SRCH_BOX_H       54
#define SRCH_BOX_Y1      (SRCH_BOX_Y0 + SRCH_BOX_H)
#define SRCH_TAB0_Y0     122                      /* 122..172 附近 / 结果 */
#define SRCH_TAB_H       50
#define SRCH_TAB1_Y0     182                      /* 182..232 最近 / 清除 */
#define SRCH_TAB2_Y0     242                      /* 242..292 有查询时的最近 */
#define SRCH_FLT_Y0      310                      /* 310..352 ALL / APT / NAV 筛选胶囊 */
#define SRCH_FLT_H       42
#define SRCH_STAT_Y0     396                      /* 396..468 数据库与定位状态卡 */
#define SRCH_STAT_Y1     SRCH_SPLIT_Y1

#define SRCH_PAD         PK_UI_PAD_L              /* 16 */
#define SRCH_R           (PK_DISPLAY_W - PK_UI_PAD_L)  /* 784 */

/* 仅 host/sim 顶栏关闭钮用 */
#define SRCH_CLOSE_W     128
#define SRCH_CLOSE_X0    (SRCH_R - SRCH_CLOSE_W)
#define SRCH_CLOSE_H     40
#define SRCH_CLOSE_Y0    ((SRCH_HDR_H - SRCH_CLOSE_H) / 2)

/* 类型徽章 */
#define SRCH_BADGE_W     52
#define SRCH_BADGE_H     24
#define SRCH_ARROW_GAP   6

/* 跳地图时用哪一档 zoom。11 在 800×480 上约 1.4 NM/屏宽（中纬度），
 * 机场跑道与滑行道都看得见，又不至于一屏只剩一块灰。地图页的上限是 12，
 * 留一档给用户自己放大。 */
#define SRCH_GOTO_ZOOM   11

/* ── 屏上文案（全部走 i18n catalog）──────────────────────────────
 *
 * 词条与翻译理由写在 firmware/scripts/i18n_catalog.py 的「航空数据搜索页」
 * 那一段（含宽度账）。这里只留取词的短别名，免得每个调用点都拖一行长枚举名。
 *
 * 两条**故意借用别页的词条**，不在本页另立一份：
 *   TXT_CLEAR    → KBD_CLEAR，与键盘上那枚清除键同词同义同动作；
 *   TXT_NO_POS_HNT → TFC_NO_OWN_HINT，交通页那句已把两条来源说全。
 * 借用的代价是改那一条要顺手看一眼这里；另立一份的代价是两处迟早说岔。
 *
 * 注意本页的**内容**（机场名、navaid ident）仍然只能是 ASCII——那是数据包
 * 里的原文，不经 catalog，也不该被翻译。 */
#define TXT_TITLE        pk_i18n_text(PK_TR_SEARCH_TITLE)
#define TXT_CLOSE        pk_i18n_text(PK_TR_SEARCH_CLOSE)
#define TXT_CLEAR        pk_i18n_text(PK_TR_KBD_CLEAR)
#define TXT_PLACEHOLDER  pk_i18n_text(PK_TR_SEARCH_PLACEHOLDER)
#define TXT_SEC_NEARBY   pk_i18n_text(PK_TR_SEARCH_SEC_NEARBY)
#define TXT_SEC_RECENT   pk_i18n_text(PK_TR_SEARCH_SEC_RECENT)
#define TXT_SEC_RESULTS  pk_i18n_text(PK_TR_SEARCH_SEC_RESULTS)
#define TXT_BUSY         pk_i18n_text(PK_TR_SEARCH_BUSY)
#define TXT_NO_HISTORY   pk_i18n_text(PK_TR_SEARCH_NO_HISTORY)
#define TXT_NO_DB        pk_i18n_text(PK_TR_SEARCH_NO_DB)
#define TXT_NO_DB_ABSENT pk_i18n_text(PK_TR_SEARCH_NO_DB_ABSENT)
#define TXT_NO_DB_LOAD   pk_i18n_text(PK_TR_SEARCH_NO_DB_LOAD)
#define TXT_NO_DB_ERR    pk_i18n_text(PK_TR_SEARCH_NO_DB_ERR)
#define TXT_NO_INDEX     pk_i18n_text(PK_TR_SEARCH_NO_INDEX)
#define TXT_NO_INDEX_HNT pk_i18n_text(PK_TR_SEARCH_NO_INDEX_HINT)
#define TXT_NO_MATCH     pk_i18n_text(PK_TR_SEARCH_NO_MATCH)
#define TXT_NO_MATCH_HNT pk_i18n_text(PK_TR_SEARCH_NO_MATCH_HINT)
#define TXT_NO_POS       pk_i18n_text(PK_TR_SEARCH_NO_POS)
#define TXT_NO_POS_HNT   pk_i18n_text(PK_TR_TFC_NO_OWN_HINT)
#define TXT_NO_NEARBY    pk_i18n_text(PK_TR_SEARCH_NO_NEARBY)

/* ── 发布态 ─────────────────────────────────────────────────────── */

typedef enum {
    ST_IDLE = 0,   /* 还没查过 */
    ST_BUSY,       /* 后台在查（第 5 桶那 65 ms 用户看得见）*/
    ST_OK,
    ST_EMPTY,      /* 库正常但没命中 */
    ST_NO_DB,      /* 未 READY */
    ST_NO_INDEX,   /* v2 bin：搜索索引缺席 */
    ST_NO_POS,     /* 「附近」需要本机位置 */
} status_t;

/* 结果快照双缓冲：后台任务写非活动那份，写完翻 s_res_pub；渲染只读活动那份，
 * 全程无锁。同 pk_aero_layer.c 的手法（那边有一段更长的论证）。 */
EXT_RAM_BSS_ATTR static pk_search_item_t s_res[2][PK_SEARCH_MAX_RESULTS];
static volatile int      s_res_n[2];
static volatile int      s_res_pub;
static volatile uint8_t  s_status = ST_IDLE;
/* 快照对应的 DB 版本，用来把"没命中"与"这张卡搜不了"分开报。 */
static volatile uint16_t s_res_dbver;
/*
 * 快照对应的**库代数**（pk_aero_db_generation：每次发布与卸载各 +1）。
 *
 * 与上面那个 dbver 管的不是一件事：dbver 是数据包的格式版本（v2 无搜索索引），
 * gen 是"手里这份下标还属不属于当前这张卡"。收起态把快照留过了拔卡窗口，
 * 而 pk_search_item_t.idx 是**段内记录下标**——换一张卡，同一个下标指向的
 * 就是另一个机场，拿去开详情页会显示一份张冠李戴的跑道表（比报错危险得多，
 * 因为屏上看着完全正常）。恢复时与点结果时各查一次，不等就重查。
 */
static volatile uint32_t s_res_gen;

#ifndef PK_SIM_BUILD
/* 作业请求。UI 线程写、后台任务读，靠 s_req_lock 串起来——不加锁的话
 * 连点两次会读到半截拼起来的查询串。sim 上没有第二个线程（submit 直接同步
 * 跑完），这三个量一个都用不上。 */
static char              s_req_query[PK_SEARCH_QUERY_MAX + 1];
static volatile uint32_t s_req_seq, s_done_seq;
#endif

/* 当前输入框里的串（UI 线程独占）。与 s_req_query 分开：用户可能敲完不提交。 */
static char s_query[PK_SEARCH_QUERY_MAX + 1];

/* 历史与命中表都进 PSRAM：内部 .bss 是本项目的硬约束（开机调度器启动前
 * 的内部堆余量有下限，见 firmware/scripts/check_early_heap.py 与
 * pk_tile_loader.c 顶部注释），而这两块都是"只有 UI 线程碰、且只在页面
 * 打开时碰"的冷数据，正是该挪出去的那一类。 */
EXT_RAM_BSS_ATTR static pk_search_hist_t s_hist;

/* ── 页面状态 ───────────────────────────────────────────────────── */

/* 三态可见性，取代原来的 `static bool s_active`（见 apt_detail_page.h 的
 * pk_sheet_state_t）。volatile 是因为后台查询任务要读它（那条"库刚加载完
 * 就自己重跑一次"的兜底判据）——原来的 s_active 也被那样读，只是没写出来。 */
static volatile uint8_t s_vis = PK_SHEET_CLOSED;
static int  s_scroll;
static pk_scroll_t s_scroll_phy;
static int  s_content_h;      /* 上一帧的内容总高，drag 的钳位基准 */
static int  s_tab;            /* 0=附近/结果  1=最近搜索 */
static int  s_filter;         /* 0=ALL  1=APT  2=NAV/FIX */

/* 触摸：同 settings/diag——按下只记起点，位移超阈值才算拖动，
 * 松手时没拖过才当点击。三页共用同一套判定，手感才一致。 */
static int  s_press_x, s_press_y, s_press_scroll;
static bool s_press_valid, s_moved;
#define SRCH_DRAG_SLOP  12

/* 命中表：结果 12 + 历史 14 + 两个分组标题的余量。 */
#define SRCH_HIT_MAX  (PK_SEARCH_MAX_RESULTS + PK_SEARCH_HIST_MAX + 4)
typedef struct {
    int16_t y0, y1;
    uint8_t kind;    /* 0=无 1=结果/附近 2=历史 */
    int16_t arg;     /* 对应列表下标 */
} row_hit_t;
EXT_RAM_BSS_ATTR static row_hit_t s_hit[SRCH_HIT_MAX];
static int       s_nhit;

/* ── 配色（UI v2 Day/Night 主题 + 地图叠加层语义色）──────────────── */

static uint16_t col_dim(void)    { return pk_ui_theme_current().muted; }
static uint16_t col_sub(void)    { return pk_ui_theme_current().muted; }
static uint16_t col_amber(void)  { return pk_ui_theme_current().amber; }

static uint16_t col_kind(uint8_t kind)
{
    switch (kind) {
    case PK_SEARCH_KIND_NAVAID: return pk_rgb565( 40, 190, 110);
    case PK_SEARCH_KIND_FIX:    return pk_rgb565(160, 110, 235);
    default:                    return pk_rgb565( 60, 130, 235);
    }
}

static const char *kind_tag(uint8_t kind)
{
    switch (kind) {
    case PK_SEARCH_KIND_NAVAID: return "NAV";
    case PK_SEARCH_KIND_FIX:    return "FIX";
    default:                    return "APT";
    }
}

/* ═══════════════ 查询作业（后台任务里跑）═══════════════════════ */

/* 名称拷贝 + 超长截断。
 *
 * 截断以 "..." 收尾而不是硬切：硬切会在屏上留下半截词（"Zhuhai Jinwan Shequ
 * Zhili Guanli Zhihu"），读的人分不清是名字就这么长还是渲染坏了。不做
 * pk_aero_layer 那套词边界回退——那一层的标签只有几十像素、切在词中间很常见；
 * 这里有 62 个字符的预算，真被截到的是极少数超长音译名，三个点足够表意。 */
static void copy_name(char *dst, size_t cap, const char *src)
{
    if (src == NULL) src = "";
    const size_t n = strlen(src);
    if (n < cap) { memcpy(dst, src, n + 1); return; }
    memcpy(dst, src, cap - 1);
    dst[cap - 1] = '\0';
    if (cap >= 4) memcpy(dst + cap - 4, "...", 4);
}

static void fill_pos(pk_search_item_t *it, double lat, double lon,
                     bool own_ok, double olat, double olon)
{
    it->lat = lat;
    it->lon = lon;
    it->have_dist = own_ok;
    if (own_ok) geo_dist_brg(olat, olon, lat, lon, &it->dist_nm, &it->brg_deg);
}

static bool add_airport(pk_search_item_t *arr, int *n, uint32_t idx,
                        uint8_t bucket, bool own_ok, double olat, double olon)
{
    pk_aero_airport_t a;
    if (!pk_aero_db_airport_get(idx, &a)) return false;
    pk_search_item_t it;
    memset(&it, 0, sizeof(it));
    it.kind = PK_SEARCH_KIND_AIRPORT;
    it.bucket = bucket;
    it.idx = idx;
    /* 无 ICAO 的小场用 IATA 顶上（v3 的全量 key 索引本来就是这么建的）。
     * 两个都没有就摆 "----"：留空会让那一行看着像渲染坏了。 */
    snprintf(it.code, sizeof(it.code), "%s",
             a.icao[0] ? a.icao : (a.iata[0] ? a.iata : "----"));
    /* 字符串必须当场拷走：a.name 指向 PSRAM 池，拔卡即悬空。 */
    copy_name(it.name, sizeof(it.name), a.name[0] ? a.name : a.city);
    fill_pos(&it, a.lat, a.lon, own_ok, olat, olon);
    return pk_search_result_add(arr, n, PK_SEARCH_MAX_RESULTS, &it);
}

static bool add_navaid(pk_search_item_t *arr, int *n, uint32_t idx,
                       uint8_t bucket, bool own_ok, double olat, double olon)
{
    pk_aero_navaid_t v;
    if (!pk_aero_db_navaid_get(idx, &v)) return false;
    pk_search_item_t it;
    memset(&it, 0, sizeof(it));
    it.kind = PK_SEARCH_KIND_NAVAID;
    it.bucket = bucket;
    it.idx = idx;
    snprintf(it.code, sizeof(it.code), "%s", v.ident);
    if (v.freq_khz > 0) {
        /* 导航台没名字的很多，频率反而是飞行员真正要核对的那一项。 */
        char tmp[PK_SEARCH_NAME_MAX + 16];
        snprintf(tmp, sizeof(tmp), "%s%s%.2f MHz",
                 v.name ? v.name : "", (v.name && v.name[0]) ? "  " : "",
                 v.freq_khz / 1000.0);
        copy_name(it.name, sizeof(it.name), tmp);
    } else {
        copy_name(it.name, sizeof(it.name), v.name);
    }
    fill_pos(&it, v.lat, v.lon, own_ok, olat, olon);
    return pk_search_result_add(arr, n, PK_SEARCH_MAX_RESULTS, &it);
}

static bool add_fix(pk_search_item_t *arr, int *n, uint32_t idx,
                    uint8_t bucket, bool own_ok, double olat, double olon)
{
    pk_aero_fix_t f;
    if (!pk_aero_db_fix_get(idx, &f)) return false;
    pk_search_item_t it;
    memset(&it, 0, sizeof(it));
    it.kind = PK_SEARCH_KIND_FIX;
    it.bucket = bucket;
    it.idx = idx;
    snprintf(it.code, sizeof(it.code), "%s", f.ident);
    copy_name(it.name, sizeof(it.name), f.name);
    fill_pos(&it, f.lat, f.lon, own_ok, olat, olon);
    return pk_search_result_add(arr, n, PK_SEARCH_MAX_RESULTS, &it);
}

/*
 * 分桶查询（设计文档 §3.3）。
 *
 *   桶1 机场 ICAO 精确      二分，µs
 *   桶2 机场 key 前缀       二分前缀扫，µs（v3 全量 key，覆盖无 ICAO 的场）
 *   桶3 导航台 ident 前缀   同上
 *   桶4 FIX ident 前缀      同上
 *   桶5 名称/城市子串       顺扫字符串池，65 ms —— 只在前 4 桶不够时才跑
 *
 * 关键取舍：**前 4 桶全是 µs 级**。只有前缀无果时才付那 65 ms，且它已经
 * 是分段让渡的（pk_aero_db_search_substring），不会把地图叠加层堵住。
 */
static int run_buckets(pk_search_item_t *arr, const char *q,
                       bool own_ok, double olat, double olon)
{
    int n = 0;
    uint32_t ids[PK_SEARCH_MAX_RESULTS];

    /* 桶1 */
    const int32_t exact = pk_aero_db_airport_by_icao(q);
    if (exact >= 0) add_airport(arr, &n, (uint32_t)exact, 1, own_ok, olat, olon);

    /* 桶2–4：每桶各自排序。桶序编码的是匹配质量，不能跨桶重排。 */
    struct {
        uint8_t bucket;
        int (*enumerate)(const char *, uint32_t *, int);
        bool (*add)(pk_search_item_t *, int *, uint32_t, uint8_t, bool,
                    double, double);
    } const kBuckets[] = {
        { 2, pk_aero_db_airports_by_prefix, add_airport },
        { 3, pk_aero_db_navaids_by_prefix,  add_navaid  },
        { 4, pk_aero_db_fixes_by_prefix,    add_fix     },
    };
    for (size_t b = 0; b < sizeof(kBuckets) / sizeof(kBuckets[0]); ++b) {
        if (n >= PK_SEARCH_MAX_RESULTS) break;
        const int from = n;
        /* max 必须截断：单字母前缀会枚举出几千条（设计文档 §6 坑 7），
         * 不截就是白扫几千次随机访存去填 12 个格子。 */
        const int k = kBuckets[b].enumerate(q, ids, PK_SEARCH_MAX_RESULTS - n);
        for (int i = 0; i < k; ++i)
            kBuckets[b].add(arr, &n, ids[i], kBuckets[b].bucket,
                            own_ok, olat, olon);
        pk_search_sort_range(arr, from, n);
    }

    /*
     * 桶5：**前 4 桶一条都没有**时才跑，且要求查询串 ≥ 3 字符。
     *
     * 门槛卡在"零结果"而不是"没写满 12 条"，是设计文档 §3.3 的原话：
     * 「只有前缀无果时才付线扫的代价」。这不是抠性能——真机实测这一趟要
     * **好几秒**（顺扫三段共约 3 MB PSRAM 字符串池，而本任务只有 prio 2，
     * 还要给 12 FPS 的渲染让路）。按"没写满就跑"写的话，敲 ZGGG 明明 µs 级
     * 就查到了，用户还要再等几秒才看到那一条，纯亏。
     *
     * 长度门槛同理：子串是"包含"语义，"A" 几乎命中池里每一条串，扫完那几秒
     * 换回来的 12 条与随机取样无异，还会把用户真正想要的前缀命中挤掉。
     */
    if (n == 0 && strlen(q) >= 3) {
        pk_aero_hit_t hits[PK_SEARCH_MAX_RESULTS];
        const int h = pk_aero_db_search_substring(q, hits,
                                                  PK_SEARCH_MAX_RESULTS);
        const int from = n;
        for (int i = 0; i < h && n < PK_SEARCH_MAX_RESULTS; ++i) {
            switch (hits[i].type) {
            case PK_AERO_SEC_AIRPORTS:
                add_airport(arr, &n, hits[i].idx, 5, own_ok, olat, olon); break;
            case PK_AERO_SEC_NAVAIDS:
                add_navaid(arr, &n, hits[i].idx, 5, own_ok, olat, olon);  break;
            case PK_AERO_SEC_WAYPOINTS_FIX:
                add_fix(arr, &n, hits[i].idx, 5, own_ok, olat, olon);     break;
            default: break;
            }
        }
        pk_search_sort_range(arr, from, n);
    }
    return n;
}

/* Optional map-center reference point passed by V5 map side sheet so Nearby
 * works even indoors before GPS acquires a fix (matching APP V3.0). */
static volatile bool   s_ext_ref_valid;
static double          s_ext_ref_lat;
static double          s_ext_ref_lon;

/* 「附近」：不输入直接看，飞行员 90% 的场景（设计文档 §3.2）。 */
static int fill_nearby(pk_search_item_t *arr, double lat, double lon)
{
    int n = 0;
    if (s_ext_ref_valid) {
        /* V5 Map Sheet Nearby: prioritize real airports with frequencies &
         * ICAO/IATA codes so rooftop/hospital heliports (without ICAO) never
         * push major airports like ZGGG out of the top-8 list. */
        const int apt_cap = 8;
        pk_aero_near_t fnear[PK_SEARCH_MAX_RESULTS];
        const int fk = pk_aero_db_nearest_airports_with_freqs(
            lat, lon, fnear, PK_SEARCH_MAX_RESULTS);

        /* Pass 1: airports with ICAO or IATA code. */
        for (int i = 0; i < fk && n < apt_cap; ++i) {
            pk_aero_airport_t a;
            if (!pk_aero_db_airport_get(fnear[i].idx, &a)) continue;
            if (!a.icao[0] && !a.iata[0]) continue;
            const int before = n;
            if (!add_airport(arr, &n, fnear[i].idx, 1, true, lat, lon)) continue;
            if (n > before) {
                arr[n - 1].have_dist = true;
                arr[n - 1].dist_nm   = fnear[i].dist_nm;
                arr[n - 1].brg_deg   = fnear[i].brg_deg;
            }
        }
        /* Pass 2: fill remaining airport slots with runway airports that have freqs. */
        for (int i = 0; i < fk && n < apt_cap; ++i) {
            pk_aero_airport_t a;
            if (!pk_aero_db_airport_get(fnear[i].idx, &a)) continue;
            if (a.icao[0] || a.iata[0] || a.rwy_count == 0) continue;
            const int before = n;
            if (!add_airport(arr, &n, fnear[i].idx, 1, true, lat, lon)) continue;
            if (n > before) {
                arr[n - 1].have_dist = true;
                arr[n - 1].dist_nm   = fnear[i].dist_nm;
                arr[n - 1].brg_deg   = fnear[i].brg_deg;
            }
        }
        /* Pass 3: remote-area fallback if fewer than 4 airports found. */
        if (n < 4) {
            pk_aero_near_t near[PK_SEARCH_MAX_RESULTS];
            const int k = pk_aero_db_nearest_airports(lat, lon, near, apt_cap);
            for (int i = 0; i < k && n < apt_cap; ++i) {
                const int before = n;
                if (!add_airport(arr, &n, near[i].idx, 1, true, lat, lon)) continue;
                if (n > before) {
                    arr[n - 1].have_dist = true;
                    arr[n - 1].dist_nm   = near[i].dist_nm;
                    arr[n - 1].brg_deg   = near[i].brg_deg;
                }
            }
        }
        /* Keep airports strictly sorted by ascending distance. */
        pk_search_sort_range(arr, 0, n);

        /* Pass 4: append up to 4 nearest distinct-ident navaids. */
        if (n < PK_SEARCH_MAX_RESULTS) {
            const int nav_start = n;
            pk_aero_near_t nnear[PK_SEARCH_MAX_RESULTS];
            const int nk = pk_aero_db_nearest_navaids(lat, lon, nnear, PK_SEARCH_MAX_RESULTS);
            for (int i = 0; i < nk && n < PK_SEARCH_MAX_RESULTS && (n - nav_start) < 4; ++i) {
                pk_aero_navaid_t v;
                if (!pk_aero_db_navaid_get(nnear[i].idx, &v)) continue;
                bool dup_ident = false;
                for (int j = nav_start; j < n; ++j) {
                    if (strcmp(arr[j].code, v.ident) == 0) { dup_ident = true; break; }
                }
                if (dup_ident) continue;
                const int before = n;
                if (!add_navaid(arr, &n, nnear[i].idx, 1, true, lat, lon)) continue;
                if (n > before) {
                    arr[n - 1].have_dist = true;
                    arr[n - 1].dist_nm   = nnear[i].dist_nm;
                    arr[n - 1].brg_deg   = nnear[i].brg_deg;
                }
            }
        }
        return n;
    }

    pk_aero_near_t near[PK_SEARCH_MAX_RESULTS];
    const int k = pk_aero_db_nearest_airports(lat, lon, near, PK_SEARCH_MAX_RESULTS);
    for (int i = 0; i < k; ++i) {
        const int before = n;
        if (!add_airport(arr, &n, near[i].idx, 1, true, lat, lon)) continue;
        /* nearest 已经把距离/方位算好了（pk_aero_near_t 自带），直接用——
         * 比再算一遍 Haversine 省，也保证与地图叠加层显示的是同一个数。 */
        if (n > before) {
            arr[n - 1].have_dist = true;
            arr[n - 1].dist_nm   = near[i].dist_nm;
            arr[n - 1].brg_deg   = near[i].brg_deg;
        }
    }
    return n;   /* nearest 本身就是距离升序，不必再排 */
}

/* 跑一次作业并发布快照。q 为空串 = 默认视图的「附近」。 */
static void run_job(const char *q)
{
    const int w = 1 - s_res_pub;
    pk_search_item_t *arr = s_res[w];
    int n = 0;
    status_t st;

    pk_aero_db_status_t db;
    pk_aero_db_status_get(&db);

    aircraft_t own;
    pk_own_src_t src;
    bool ref_ok = pk_own_ship_resolve(
        esp_timer_get_time(), (int64_t)CONFIG_PK_OWN_STALE_AGE_MS * 1000LL,
        &own, &src);
    double ref_lat = ref_ok ? own.lat : 0.0;
    double ref_lon = ref_ok ? own.lon : 0.0;
    if (!ref_ok && s_ext_ref_valid) {
        ref_ok = true;
        ref_lat = s_ext_ref_lat;
        ref_lon = s_ext_ref_lon;
    }

    if (db.state != PK_AERO_DB_READY) {
        st = ST_NO_DB;
    } else if (q[0] == '\0') {
        if (!ref_ok) {
            st = ST_NO_POS;
        } else {
            n = fill_nearby(arr, ref_lat, ref_lon);
            st = (n > 0) ? ST_OK : ST_EMPTY;
        }
    } else {
        n = run_buckets(arr, q, ref_ok, ref_lat, ref_lon);
        /* 没命中要分因：v2 卡上机场/导航台前缀与子串全都返回 0（索引缺席），
         * 那不是"没有这个机场"，是"这张卡搜不了"。混成一句会让用户反复
         * 重敲同一个代码。 */
        st = (n > 0) ? ST_OK : (db.version < 3 ? ST_NO_INDEX : ST_EMPTY);
    }

    s_res_n[w]   = n;
    s_res_dbver  = db.version;
    s_res_gen    = pk_aero_db_generation();
    s_res_pub    = w;
    s_status     = (uint8_t)st;
}

/* ── 后台任务（sim 上退化成同步调用，见文件尾）──────────────────── */

#ifndef PK_SIM_BUILD

static SemaphoreHandle_t s_req_lock;
static TaskHandle_t      s_task;

/* 优先级 2 = 与 aero_db / aero_layer 同级，低于 pfd(4)：整个查询过程都可被
 * 渲染抢占。栈 6 KB——run_buckets 的栈上工作区（near[12] + hits[12] +
 * 逐条记录解码）不到 1.5 KB，snprintf 的浮点格式化是大头。 */
#define SRCH_TASK_STACK  (6 * 1024)
#define SRCH_TASK_PRIO   2

#if PK_SEARCH_PAGE_SMOKE
static void smoke_run(void);
#endif

static void search_task(void *arg)
{
    (void)arg;
#if PK_SEARCH_PAGE_SMOKE
    smoke_run();
#endif
    for (;;) {
        /* 等提交。带超时是为了"库刚加载完"这种外部变化也能自己跟上：
         * 页面开着、卡刚插上时，用户不必再点一次才看到附近机场。 */
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(2000));

        uint32_t seq;
        char q[PK_SEARCH_QUERY_MAX + 1];
        xSemaphoreTake(s_req_lock, portMAX_DELAY);
        seq = s_req_seq;
        memcpy(q, s_req_query, sizeof(q));
        xSemaphoreGive(s_req_lock);

        if (seq == s_done_seq) {
            /*
             * 没有新请求，但**外部状态可能变了**：卡刚插上、GPS 刚定位。
             * 上一次因为"没库/没本机位置"空手而归的话，这里自己重跑一次——
             * 否则页面开着不动，用户得先关掉再打开才看得到附近机场，而他
             * 并不知道自己该做这个动作。只在页面开着时重跑，免得在后台空转。
             */
            /*
             * 只有 OPEN 才重跑（pk_sheet_may_requery）。**收起态绝不重查**：
             * 演示模式下本机一直在动，「附近机场」每跑一次就换一批；用户
             * 从地图把列表拉回来，看到的却是另外五个机场，会以为自己点错了。
             * 这是 sheet 语义的硬约束，不是省 CPU。
             */
            if (pk_sheet_may_requery((pk_sheet_state_t)s_vis) &&
                (s_status == ST_NO_DB || s_status == ST_NO_POS) &&
                pk_aero_db_state() == PK_AERO_DB_READY) {
                run_job(q);
            }
            continue;
        }

        const int64_t t0 = esp_timer_get_time();
        run_job(q);
        s_done_seq = seq;
        ESP_LOGI(TAG, "query \"%s\" -> %d hits (top0=%s), status %u, %lld us",
                 q[0] ? q : "(nearby)", s_res_n[s_res_pub],
                 s_res_n[s_res_pub] > 0 ? s_res[s_res_pub][0].code : "-",
                 (unsigned)s_status, (long long)(esp_timer_get_time() - t0));
    }
}

static void submit(const char *q)
{
    xSemaphoreTake(s_req_lock, portMAX_DELAY);
    snprintf(s_req_query, sizeof(s_req_query), "%s", q);
    s_req_seq++;
    xSemaphoreGive(s_req_lock);
    /* 立刻切 loading：第 5 桶那 65 ms 用户感知得到，屏上不能留"点了没反应"
     * 的空窗。真正的结果由后台任务发布时覆盖掉这一态。 */
    s_status = ST_BUSY;
    if (s_task != NULL) xTaskNotifyGive(s_task);
}

/* ── 历史的 NVS 持久化（namespace 照 config_devname.c 的风格新开一个）── */

#define SRCH_NVS_NAMESPACE  "pk_search"
#define SRCH_NVS_KEY_HIST   "hist"

static void ensure_nvs(void)
{
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }
}

/* 整张表当一个 blob 存。逐条存 14 个键要 14 次 set + 一次 commit，而这张表
 * 每次搜索都要重写一遍——blob 是一次擦写，对 flash 更友好，也天然保住顺序
 * （LRU 的全部信息就在顺序里）。
 *
 * 为什么**仍然跑在触摸路径上**（2026-08-02 复核）：
 * 它不在任何稳态路径上——全项目只有两个调用点（键盘确定、点最近搜索），
 * 都是用户主动动作，且紧跟着 submit() 把整页内容换掉。一次 188 B 的 blob
 * set + commit 就算顶掉一帧，落点也正是用户已经在等页面变化的那一帧。
 * 挪到后台要多一个队列/任务或一个脏标志，还会开出"写之前断电就丢"的窗口，
 * 而这张表的全部价值就是"下次打开还在"。同 config_devname.c 的取舍。
 * 真要再省，省的是**没必要的那次写**——见下面 hist_remember()。 */
static void hist_save(void)
{
    ensure_nvs();
    nvs_handle_t h;
    if (nvs_open(SRCH_NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) return;
    esp_err_t err = nvs_set_blob(h, SRCH_NVS_KEY_HIST, &s_hist, sizeof(s_hist));
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err != ESP_OK) ESP_LOGW(TAG, "history save failed (%s)",
                                esp_err_to_name(err));
}

static void hist_load(void)
{
    ensure_nvs();
    nvs_handle_t h;
    if (nvs_open(SRCH_NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) return;
    size_t len = sizeof(s_hist);
    /* 长度必须精确匹配才收：结构体大小随 PK_SEARCH_HIST_MAX / QUERY_MAX 变，
     * 旧固件写下的 blob 直接按新结构解读会读出半截字符串。不匹配就当没有，
     * 历史丢了无非是少几个快捷入口，比屏上冒出乱码强。 */
    if (nvs_get_blob(h, SRCH_NVS_KEY_HIST, &s_hist, &len) != ESP_OK ||
        len != sizeof(s_hist)) {
        memset(&s_hist, 0, sizeof(s_hist));
    }
    nvs_close(h);

    /* 存回来的内容仍要过一遍归一化与边界钳位：blob 可能来自别的固件版本
     * 或手工工具，屏上多一个控制字符就是一格空白。 */
    if (s_hist.n < 0 || s_hist.n > PK_SEARCH_HIST_MAX) s_hist.n = 0;
    for (int i = 0; i < s_hist.n; ++i) {
        char clean[PK_SEARCH_QUERY_MAX + 1];
        pk_search_norm_query(s_hist.items[i], clean, sizeof(clean));
        memcpy(s_hist.items[i], clean, sizeof(clean));
    }
    ESP_LOGI(TAG, "search history: %d entries", s_hist.n);
}

void pk_search_page_init(void)
{
    if (s_req_lock != NULL) return;   /* 幂等 */
    s_req_lock = xSemaphoreCreateMutex();
    hist_load();
    if (xTaskCreatePinnedToCore(search_task, "aero_search", SRCH_TASK_STACK,
                                NULL, SRCH_TASK_PRIO, &s_task, 0) != pdTRUE)
        ESP_LOGE(TAG, "aero_search task create failed");
}

#else  /* PK_SIM_BUILD：无 FreeRTOS、无 NVS —— 同步跑，历史只在内存里 */

static void submit(const char *q)
{
    s_status = ST_BUSY;
    run_job(q);
}
static void hist_save(void) { }
void pk_search_page_init(void) { }

#endif /* PK_SIM_BUILD */

/* 记一条最近搜索并落盘——**只在 blob 真会变的时候才写 flash**。
 *
 * LRU 的语义决定了"已经在队首的词再搜一次"是个空操作：pk_search_hist_push
 * 会把它从 0 号位挪到 0 号位，整张表逐字节不变。而这恰好是最常见的一下——
 * 点最近搜索的第一条、或者敲完发现结果不对再点一次同一条。不挡住的话，
 * 每一次都白擦一遍 flash，还白顶一帧。
 *
 * 判据只看队首而不是全表 memcmp：不在队首的词一定会引起顺序变化，比出来
 * 也还是要写。 */
static void hist_remember(const char *q)
{
    if (s_hist.n > 0 && strcmp(s_hist.items[0], q) == 0) return;
    pk_search_hist_push(&s_hist, q);
    hist_save();
}

/* ═══════════════ 绘制 ═══════════════════════════════════════════ */

/* 一枚按钮：圆角底 + 1 px 描边 + 居中文字（同 pk_shell Split-2 风格）。 */
static void draw_button(uint16_t *fb, int x0, int y0, int w, int h,
                        const char *label, uint16_t bg, uint16_t border,
                        uint16_t fg, pk_aa_size_t size)
{
    pk_pfd_fill_round_rect(fb, x0, y0, x0 + w, y0 + h, 10, bg);
    pk_gfx_draw_round_rect_border(fb, x0, y0, x0 + w, y0 + h, 10, 1, border);
    const int tw = pk_aa_text_width(label, size);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
               x0 + (w - tw) / 2, y0 + (h - pk_aa_cell_h(size)) / 2,
               label, fg, size);
}

static void srch_trunc_fit(const char *src, char *dst, size_t cap,
                           pk_aa_size_t sz, int max_px)
{
    if (!dst || cap == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    snprintf(dst, cap, "%s", src);
    if (max_px <= 0 || pk_aa_text_width(dst, sz) <= max_px) return;
    size_t len = strlen(dst);
    while (len > 1) {
        do { len--; } while (len > 0 && (((unsigned char)dst[len] & 0xC0u) == 0x80u));
        if (len + 4 <= cap) {
            memcpy(dst + len, "...", 4);
            if (pk_aa_text_width(dst, sz) <= max_px) return;
        }
        dst[len] = '\0';
    }
}

static bool item_matches_filter(const pk_search_item_t *it)
{
    if (s_filter == 1) return it->kind == PK_SEARCH_KIND_AIRPORT;
    if (s_filter == 2) return it->kind != PK_SEARCH_KIND_AIRPORT;
    return true;
}

static void hit_push(int y0, int h, uint8_t kind, int arg)
{
    if (s_nhit >= SRCH_HIT_MAX) return;
    s_hit[s_nhit].y0   = (int16_t)y0;
    s_hit[s_nhit].y1   = (int16_t)(y0 + h);
    s_hit[s_nhit].kind = kind;
    s_hit[s_nhit].arg  = (int16_t)arg;
    s_nhit++;
}

/* 右栏卡片内的空态块：一句结论 + 一句提示，安全折幅不溢出右栏。 */
static int draw_empty(uint16_t *fb, int y, const char *title, const char *hint,
                      uint16_t col)
{
    const int h = 112;
    if (y > SRCH_LIST_TOP - h && y < SRCH_LIST_BOT) {
        const pk_theme_t th = pk_ui_theme_current();
        const int x0 = SRCH_ITEM_X0, x1 = SRCH_ITEM_X1;
        const int max_w = (x1 - x0) - 28;
        pk_pfd_fill_round_rect(fb, x0, y + 10, x1, y + h - 8, 10, th.surface2);
        pk_gfx_draw_round_rect_border(fb, x0, y + 10, x1, y + h - 8, 10, 1, th.border);
        char tbuf[72];
        srch_trunc_fit(title, tbuf, sizeof(tbuf), PK_AA_S, max_w);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + 16, y + 26, tbuf, col, PK_AA_S);
        if (hint != NULL) {
            char hbuf[96];
            srch_trunc_fit(hint, hbuf, sizeof(hbuf), PK_AA_XS, max_w);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + 16, y + 58, hbuf,
                       col_dim(), PK_AA_XS);
        }
    }
    return h;
}

static void draw_item_row(uint16_t *fb, int y, int h,
                          const pk_search_item_t *it, float hdg_ref_true)
{
    if (y <= SRCH_LIST_TOP - h || y >= SRCH_LIST_BOT) return;

    /* 右栏内嵌圆角卡片 + 左侧贴合圆角弧色带（蓝=机场、绿=导航台、紫=FIX） */
    const pk_theme_t th = pk_ui_theme_current();
    const int x0 = SRCH_ITEM_X0, x1 = SRCH_ITEM_X1;
    const uint16_t kc = col_kind(it->kind);
    pk_gfx_draw_accent_card(fb, x0, y + 4, x1, y + h - 4, 10, 5, kc,
                            th.surface2, th.border);

    /* 类型徽章：蓝=机场、绿=导航台、紫=FIX */
    const int bx = x0 + 13;
    const int by = y + (h - SRCH_BADGE_H) / 2;
    pk_pfd_fill_round_rect(fb, bx, by, bx + SRCH_BADGE_W,
                           by + SRCH_BADGE_H, SRCH_BADGE_H / 2, kc);
    {
        const char *tag = kind_tag(it->kind);
        const int tw = pk_aa_text_width(tag, PK_AA_XS);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                   bx + (SRCH_BADGE_W - tw) / 2,
                   by + (SRCH_BADGE_H - PK_AA_XS_H) / 2, tag,
                   pk_rgb565(255, 255, 255), PK_AA_XS);
    }

    const int tx = bx + SRCH_BADGE_W + 12;
    int dist_left = x1 - 12;
    if (it->have_dist) {
        char d[24];
        snprintf(d, sizeof(d), "%.1fNM %03d", it->dist_nm,
                 ((int)(it->brg_deg + 0.5) % 360 + 360) % 360);
        const int dw = pk_aa_text_width(d, PK_AA_S);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x1 - 12 - dw, y + 12, d,
                   th.text, PK_AA_S);

        const char *ar = pk_bearing_arrow((float)it->brg_deg - hdg_ref_true);
        const int aw = pk_aa_text_width(ar, PK_AA_S);
        const int ax = x1 - 12 - dw - SRCH_ARROW_GAP - aw;
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, ax, y + 12, ar,
                   th.accent, PK_AA_S);
        dist_left = ax - 8;
    }

    char code_fit[24];
    srch_trunc_fit(it->code, code_fit, sizeof(code_fit), PK_AA_M, dist_left - tx);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, tx, y + 10,
               code_fit, th.text, PK_AA_M);
    if (it->name[0]) {
        char name_fit[64];
        srch_trunc_fit(it->name, name_fit, sizeof(name_fit), PK_AA_S, (x1 - 12) - tx);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, tx, y + 42,
                   name_fit, th.muted, PK_AA_S);
    }
}

static void draw_hist_row(uint16_t *fb, int y, int h, const char *q)
{
    if (y <= SRCH_LIST_TOP - h || y >= SRCH_LIST_BOT) return;
    const pk_theme_t th = pk_ui_theme_current();
    const int x0 = SRCH_ITEM_X0, x1 = SRCH_ITEM_X1;
    pk_pfd_fill_round_rect(fb, x0, y + 4, x1, y + h - 4, 10, th.surface2);
    pk_gfx_draw_round_rect_border(fb, x0, y + 4, x1, y + h - 4, 10, 1, th.border);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + 16,
               y + (h - PK_AA_M_H) / 2, q, th.text, PK_AA_M);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x1 - 24,
               y + (h - PK_AA_M_H) / 2, ">", th.accent, PK_AA_M);
}

/*
 * 本帧的「箭头参考方向」——真北系下的本机机头朝向。箭头角 = 目标真方位 − 它。
 *
 * 为什么每帧算而不是塞进后台查询作业：航向一直在变，而查询作业几百毫秒才跑
 * 一次；算在那边箭头会明显滞后。距离/方位（dist_nm/brg_deg）正相反——它们只
 * 随位置变，作业里算一次就够，还能与地图叠加层保证是同一个数。
 *
 * 口径照抄 adsb_list.c 里同一段：pk_own_heading_resolve 给出的角度，ADS-B /
 * GPS 来源是真北参考，IMU 来源是磁北参考，后者要加回磁偏角（东偏为正）才回到
 * 真北系——brg_deg 是 geo_dist_brg 算的真方位，两边必须同系。
 *
 * 没有有效航向时返回 0，箭头退化成「正北朝上」：ADS-B 列表页在同一情形下也是
 * 这个表现（那边 own_heading 保持 0，rel_bearing 恒等于 abs_bearing），三页
 * 一致比在这里另发明一个"方向不可用"的空态更重要。
 */
static float arrow_ref_true_deg(bool own_ok, pk_own_src_t own_src,
                                const aircraft_t *own)
{
    pk_imu_sample_t imu;
    const bool have_imu = pk_imu_sample_get(&imu);

    float hdg = 0.0f;
    pk_hdg_src_t hsrc;
    if (!pk_own_heading_resolve(own_ok, own_src, own, have_imu,
                                have_imu ? imu.yaw_deg : 0.0f, &hdg, &hsrc))
        return 0.0f;
    if (hsrc == PK_HDG_SRC_IMU && own_ok)
        hdg += pk_mag_var_lookup(own->lat, own->lon);
    return hdg;
}

/* 库未就绪时的提示分因（照 diag 页 AERO DB 卡片的口径）。 */
static const char *no_db_hint(void)
{
    switch (pk_aero_db_state()) {
    case PK_AERO_DB_LOADING: return TXT_NO_DB_LOAD;
    case PK_AERO_DB_ERROR:   return TXT_NO_DB_ERR;
    default:                 return TXT_NO_DB_ABSENT;
    }
}

void pk_search_page_render(uint16_t *fb)
{
    const pk_theme_t th = pk_ui_theme_current();
    const int prev_max = (s_content_h > SRCH_VIEW_H) ? (s_content_h - SRCH_VIEW_H) : 0;
    pk_scroll_step(&s_scroll_phy, prev_max, esp_timer_get_time());
    s_scroll = pk_scroll_pos_int(&s_scroll_phy);

#ifdef ESP_PLATFORM
    pk_pfd_fill_rect(fb, 0, SRCH_HDR_H, PK_DISPLAY_W, PK_DISPLAY_H, th.bg);
#else
    pk_pfd_fill_rect(fb, 0, 0, PK_DISPLAY_W, PK_DISPLAY_H, th.bg);
#endif
    s_nhit = 0;

    const int pub = s_res_pub;
    const pk_search_item_t *res = s_res[pub];
    const int nres = s_res_n[pub];
    const status_t st = (status_t)s_status;
    const bool has_q = (s_query[0] != '\0');
    const bool show_recent = (s_tab == 1);

    aircraft_t own = {0};
    pk_own_src_t own_src;
    const bool own_ok = pk_own_ship_resolve(
        esp_timer_get_time(), (int64_t)CONFIG_PK_OWN_STALE_AGE_MS * 1000LL,
        &own, &own_src);
    const float hdg_ref = arrow_ref_true_deg(own_ok, own_src, &own);

    /* ── 右栏：大圆角结果主面板（248..788, 58..468）──────────────────── */
    pk_pfd_fill_round_rect(fb, SRCH_RIGHT_X0, SRCH_SPLIT_Y0,
                           SRCH_RIGHT_X1, SRCH_SPLIT_Y1, 12, th.surface);

    int y = SRCH_LIST_TOP - s_scroll;
    int shown_count = 0;

    if (show_recent) {
        if (s_hist.n == 0) {
            y += draw_empty(fb, y, TXT_NO_HISTORY, NULL, col_dim());
        } else {
            shown_count = s_hist.n;
            for (int i = 0; i < s_hist.n; ++i) {
                draw_hist_row(fb, y, SRCH_HIST_ROW_H, s_hist.items[i]);
                hit_push(y, SRCH_HIST_ROW_H, 2, i);
                y += SRCH_HIST_ROW_H;
            }
        }
    } else if (!has_q) {
        if (st == ST_BUSY) {
            y += draw_empty(fb, y, TXT_BUSY, NULL, col_sub());
        } else if (st == ST_NO_DB) {
            y += draw_empty(fb, y, TXT_NO_DB, no_db_hint(), col_amber());
        } else if (st == ST_NO_POS) {
            y += draw_empty(fb, y, TXT_NO_POS, TXT_NO_POS_HNT, col_amber());
        } else {
            for (int i = 0; i < nres; ++i) {
                if (!item_matches_filter(&res[i])) continue;
                draw_item_row(fb, y, SRCH_BIG_ROW_H, &res[i], hdg_ref);
                hit_push(y, SRCH_BIG_ROW_H, 1, i);
                y += SRCH_BIG_ROW_H;
                shown_count++;
            }
            if (shown_count == 0) {
                y += draw_empty(fb, y, TXT_NO_NEARBY, NULL, col_dim());
            }
        }
    } else {
        switch (st) {
        case ST_BUSY:
            y += draw_empty(fb, y, TXT_BUSY, NULL, col_sub());
            break;
        case ST_NO_DB:
            y += draw_empty(fb, y, TXT_NO_DB, no_db_hint(), col_amber());
            break;
        case ST_NO_INDEX:
            y += draw_empty(fb, y, TXT_NO_INDEX, TXT_NO_INDEX_HNT, col_amber());
            break;
        case ST_OK:
            for (int i = 0; i < nres; ++i) {
                if (!item_matches_filter(&res[i])) continue;
                draw_item_row(fb, y, SRCH_ROW_H, &res[i], hdg_ref);
                hit_push(y, SRCH_ROW_H, 1, i);
                y += SRCH_ROW_H;
                shown_count++;
            }
            if (shown_count == 0) {
                y += draw_empty(fb, y, TXT_NO_MATCH, TXT_NO_MATCH_HNT, col_dim());
            }
            break;
        default:
            y += draw_empty(fb, y, TXT_NO_MATCH, TXT_NO_MATCH_HNT, col_dim());
            break;
        }
    }

    s_content_h = y + s_scroll - SRCH_LIST_TOP;

    /* 遮罩上下越界滚动行 + 重绘右栏卡片头与外边框（果冻回弹绝不穿框） */
    pk_pfd_fill_rect(fb, SRCH_RIGHT_X0, SRCH_HDR_H, SRCH_RIGHT_X1, SRCH_SPLIT_Y0, th.bg);
    pk_pfd_fill_rect(fb, SRCH_RIGHT_X0, SRCH_SPLIT_Y1, SRCH_RIGHT_X1, PK_DISPLAY_H, th.bg);
    pk_pfd_fill_round_rect(fb, SRCH_RIGHT_X0, SRCH_SPLIT_Y0,
                           SRCH_RIGHT_X1, SRCH_LIST_TOP + 6, 12, th.surface);
    pk_pfd_fill_rect(fb, SRCH_RIGHT_X0, SRCH_LIST_TOP - 1,
                     SRCH_RIGHT_X1, SRCH_LIST_TOP, th.border);
    {
        const char *hdr_lbl = show_recent ? TXT_SEC_RECENT
                            : has_q       ? TXT_SEC_RESULTS
                                          : TXT_SEC_NEARBY;
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, SRCH_RIGHT_X0 + 14,
                   SRCH_SPLIT_Y0 + (SRCH_CARD_HDR_H - PK_AA_XS_H) / 2,
                   hdr_lbl, th.muted, PK_AA_XS);
        char cbuf[20];
        snprintf(cbuf, sizeof(cbuf), "%d", shown_count);
        const int cw = pk_aa_text_width(cbuf, PK_AA_XS) + 14;
        const int cx0 = SRCH_RIGHT_X1 - 12 - cw;
        pk_pfd_fill_round_rect(fb, cx0, SRCH_SPLIT_Y0 + 5, SRCH_RIGHT_X1 - 12,
                               SRCH_LIST_TOP - 5, 6, th.accent_bg);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, cx0 + 7,
                   SRCH_SPLIT_Y0 + (SRCH_CARD_HDR_H - PK_AA_XS_H) / 2,
                   cbuf, th.accent, PK_AA_XS);
    }

    /* 右栏内嵌滚动条（贴卡片右内缘） */
    if (s_content_h > SRCH_VIEW_H) {
        const int tx = SRCH_RIGHT_X1 - 8;
        const int track_y0 = SRCH_LIST_TOP + 6;
        const int track_h  = SRCH_VIEW_H - 12;
        int bar_h = track_h * SRCH_VIEW_H / s_content_h;
        if (bar_h < 20) bar_h = 20;
        const int max_s = s_content_h - SRCH_VIEW_H;
        const int clamped_s = s_scroll < 0 ? 0 : (s_scroll > max_s ? max_s : s_scroll);
        const int bar_y = track_y0 + clamped_s * (track_h - bar_h) / max_s;
        pk_pfd_fill_rect(fb, tx, track_y0, tx + 3, track_y0 + track_h, th.surface2);
        pk_pfd_fill_rect(fb, tx, bar_y, tx + 3, bar_y + bar_h, th.muted);
    }
    pk_gfx_draw_round_rect_border(fb, SRCH_RIGHT_X0, SRCH_SPLIT_Y0,
                                  SRCH_RIGHT_X1, SRCH_SPLIT_Y1, 12, 1, th.border);

    /* ── 左栏：搜索框 + 模式 Tab + 筛选胶囊 + 状态卡（12..236）──────── */
    const int lw = SRCH_LEFT_X1 - SRCH_LEFT_X0;
    {
        /* 1. 搜索输入框（点击呼出全屏键盘） */
        pk_pfd_fill_round_rect(fb, SRCH_LEFT_X0, SRCH_BOX_Y0,
                               SRCH_LEFT_X1, SRCH_BOX_Y1, 11, th.surface);
        pk_gfx_draw_round_rect_border(fb, SRCH_LEFT_X0, SRCH_BOX_Y0,
                                      SRCH_LEFT_X1, SRCH_BOX_Y1, 11, 1,
                                      has_q ? th.accent : th.border);
        if (has_q) {
            char qfit[24];
            srch_trunc_fit(s_query, qfit, sizeof(qfit), PK_AA_M, lw - 24);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, SRCH_LEFT_X0 + 12,
                       SRCH_BOX_Y0 + (SRCH_BOX_H - PK_AA_M_H) / 2,
                       qfit, th.accent, PK_AA_M);
        } else {
            char pfit[32];
            srch_trunc_fit(TXT_PLACEHOLDER, pfit, sizeof(pfit), PK_AA_S, lw - 24);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, SRCH_LEFT_X0 + 12,
                       SRCH_BOX_Y0 + (SRCH_BOX_H - PK_AA_S_H) / 2,
                       pfit, th.muted, PK_AA_S);
        }

        /* 2. 左栏模式按钮（与 Connect / Tools / Tracks / About 风格统一） */
        const char *tab0_lbl = has_q ? TXT_SEC_RESULTS : TXT_SEC_NEARBY;
        const bool tab0_on = !show_recent;
        char t0_fit[32];
        srch_trunc_fit(tab0_lbl, t0_fit, sizeof(t0_fit), PK_AA_S, lw - 20);
        draw_button(fb, SRCH_LEFT_X0, SRCH_TAB0_Y0, lw, SRCH_TAB_H,
                    t0_fit,
                    tab0_on ? th.accent_bg : th.surface,
                    tab0_on ? th.accent    : th.border,
                    tab0_on ? th.accent    : th.text, PK_AA_S);

        char rec_lbl[36];
        if (s_hist.n > 0) snprintf(rec_lbl, sizeof(rec_lbl), "%s (%d)", TXT_SEC_RECENT, s_hist.n);
        else              snprintf(rec_lbl, sizeof(rec_lbl), "%s", TXT_SEC_RECENT);
        char rec_fit[36];
        srch_trunc_fit(rec_lbl, rec_fit, sizeof(rec_fit), PK_AA_S, lw - 20);

        if (has_q) {
            draw_button(fb, SRCH_LEFT_X0, SRCH_TAB1_Y0, lw, SRCH_TAB_H,
                        TXT_CLEAR, th.red_bg, th.red, th.red, PK_AA_S);
            draw_button(fb, SRCH_LEFT_X0, SRCH_TAB2_Y0, lw, SRCH_TAB_H,
                        rec_fit,
                        show_recent ? th.accent_bg : th.surface,
                        show_recent ? th.accent    : th.border,
                        show_recent ? th.accent    : th.text, PK_AA_S);
        } else {
            draw_button(fb, SRCH_LEFT_X0, SRCH_TAB1_Y0, lw, SRCH_TAB_H,
                        rec_fit,
                        show_recent ? th.accent_bg : th.surface,
                        show_recent ? th.accent    : th.border,
                        show_recent ? th.accent    : th.text, PK_AA_S);
        }

        /* 3. 类型快速筛选（ALL / APT / NAV） */
        static const char *const kFlt[3] = { "ALL", "APT", "NAV" };
        const int fw = 70, fgap = 7;
        for (int f = 0; f < 3; ++f) {
            const int fx = SRCH_LEFT_X0 + f * (fw + fgap);
            const bool on = (s_filter == f);
            draw_button(fb, fx, SRCH_FLT_Y0, fw, SRCH_FLT_H, kFlt[f],
                        on ? th.accent_bg : th.surface,
                        on ? th.accent    : th.border,
                        on ? th.accent    : th.muted, PK_AA_S);
        }

        /* 4. 底部状态卡（AERO DB + GPS 定位状态） */
        pk_pfd_fill_round_rect(fb, SRCH_LEFT_X0, SRCH_STAT_Y0,
                               SRCH_LEFT_X1, SRCH_STAT_Y1, 10, th.surface);
        pk_gfx_draw_round_rect_border(fb, SRCH_LEFT_X0, SRCH_STAT_Y0,
                                      SRCH_LEFT_X1, SRCH_STAT_Y1, 10, 1, th.border);
        const pk_aero_db_state_t dbs = pk_aero_db_state();
        const uint16_t db_col = (dbs == PK_AERO_DB_READY)   ? th.green
                              : (dbs == PK_AERO_DB_LOADING) ? th.amber : th.muted;
        const char *db_str = (dbs == PK_AERO_DB_READY)   ? "READY"
                           : (dbs == PK_AERO_DB_LOADING) ? "LOAD" : "NO DB";
        pk_pfd_fill_round_rect(fb, SRCH_LEFT_X0 + 10, SRCH_STAT_Y0 + 14,
                               SRCH_LEFT_X0 + 18, SRCH_STAT_Y0 + 22, 4, db_col);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, SRCH_LEFT_X0 + 24,
                   SRCH_STAT_Y0 + 11, "AERO DB", th.muted, PK_AA_XS);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                   SRCH_LEFT_X1 - 10 - pk_aa_text_width(db_str, PK_AA_XS),
                   SRCH_STAT_Y0 + 11, db_str, db_col, PK_AA_XS);

        const uint16_t pos_col = own_ok ? th.green : th.amber;
        const char *pos_str = own_ok ? "OK" : "NO POS";
        pk_pfd_fill_round_rect(fb, SRCH_LEFT_X0 + 10, SRCH_STAT_Y0 + 44,
                               SRCH_LEFT_X0 + 18, SRCH_STAT_Y0 + 52, 4, pos_col);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, SRCH_LEFT_X0 + 24,
                   SRCH_STAT_Y0 + 41, "GPS POS", th.muted, PK_AA_XS);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                   SRCH_LEFT_X1 - 10 - pk_aa_text_width(pos_str, PK_AA_XS),
                   SRCH_STAT_Y0 + 41, pos_str, pos_col, PK_AA_XS);
    }

#ifndef ESP_PLATFORM
    pk_pfd_fill_rect(fb, 0, 0, PK_DISPLAY_W, SRCH_HDR_H, th.topbar);
    pk_pfd_fill_rect(fb, 0, SRCH_HDR_H - 1, PK_DISPLAY_W, SRCH_HDR_H, th.border);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, SRCH_PAD, PK_UI_TITLE_Y,
               TXT_TITLE, th.text, PK_UI_TITLE_SIZE);
    draw_button(fb, SRCH_CLOSE_X0, SRCH_CLOSE_Y0, SRCH_CLOSE_W, SRCH_CLOSE_H,
                TXT_CLOSE, th.red_bg, th.red, th.red, PK_AA_S);
#endif
}

/* ═══════════════ 打开 / 关闭 / 触摸 ═════════════════════════════ */

#ifdef PK_SIM_BUILD
static void sim_setup_once(void);
#endif

void pk_search_page_open(void)
{
    /*
     * 收起态下"打开"就是**恢复**，不是重开。
     *
     * 两个入口都走这里（地图页放大镜、导航网格的「搜索」格），两个都该恢复：
     * 用户刚才把一条结果点到地图上看了一眼，现在又来点搜索，意图九成是
     * "接着刚才那次挑下一个"，而不是从零重来。重来的成本也只有一下——输入框
     * 旁边就是 CLEAR。反过来（每次都清空重查）会把收起态的价值整个抹掉，
     * 而且要再付一次「附近」查询的钱、还会因本机移动而换一批结果。
     */
    if (s_vis == PK_SHEET_COLLAPSED) {
        pk_search_page_restore();
        return;
    }

    s_query[0]    = '\0';
    s_ext_ref_valid = false;
    s_tab         = 0;
    s_filter      = 0;
    s_scroll      = 0;
    pk_scroll_reset(&s_scroll_phy, 0.0f);
    s_press_valid = false;
    s_moved       = false;
    s_vis = (uint8_t)pk_sheet_next((pk_sheet_state_t)s_vis, PK_SHEET_EV_OPEN);
    /*
     * 藏掉 FAB，理由与 keyboard_page 完全相同：本页铺满全屏、命中判定排在
     * LVGL 之前，FAB 留着就是"它自己点不动、又盖住底下的行"。出口写在屏上：
     * 页首的 CLOSE。
     *
     * 走 sync 而不是 set_fab_hidden(true)：本页可以由导航网格打开，而网格
     * **要到本次触摸松手才关**——两层同时活着的那一小段里，谁都不该单方面
     * 决定 FAB 的显隐。见 apt_detail_page.h 的 pk_ui_fab_hidden_for。
     */
    pk_ui_fab_sync();
    /* 一打开就去查「附近」——无键盘设备上，默认视图有内容才是关键体验。 */
    submit("");
#ifdef PK_SIM_BUILD
    sim_setup_once();
#endif
}

bool pk_search_page_active(void) { return s_vis == PK_SHEET_OPEN; }

bool pk_search_page_collapsed(void) { return s_vis == PK_SHEET_COLLAPSED; }

/*
 * 收起。
 *
 * 一行都不碰 s_query / s_scroll / s_res / s_hist —— 这正是"收起"与"关闭"的
 * 全部区别。结果快照在 EXT_RAM_BSS 的双缓冲里（s_res[2]），唯一会覆盖它的是
 * run_job()，而 run_job 只有三个调用点：submit()（用户动作）、后台任务的
 * 兜底重跑（已由 pk_sheet_may_requery 挡在 OPEN 之外）、真机自检。收起期间
 * 这三条一条都不会发生，快照自然活着。
 *
 * 不在这里 sync FAB：collapse 总是与 set_mode 连着做，由那条动作收尾统一
 * sync 一次（goto_item / apt_detail_page.c 的 goto_map）。
 */
void pk_search_page_collapse(void)
{
    s_vis = (uint8_t)pk_sheet_next((pk_sheet_state_t)s_vis, PK_SHEET_EV_COLLAPSE);
    s_press_valid = false;
    s_moved       = false;
}

void pk_search_page_restore(void)
{
    if (s_vis != PK_SHEET_COLLAPSED) return;
    s_vis = (uint8_t)pk_sheet_next((pk_sheet_state_t)s_vis, PK_SHEET_EV_RESTORE);
    s_press_valid = false;
    s_moved       = false;
    /* s_scroll 故意不重置：用户滚到第 9 条、去地图看了一眼再回来，该停在
     * 他离开的地方。这正是 sheet 与"重新打开一页"的区别。 */
    pk_ui_fab_sync();

    /*
     * 唯一一种"恢复时必须重查"：库换代了（拔卡 / 重挂载 / 换卡）。
     * 快照里的 idx 是段内记录下标，换代之后它指向的是别的记录——照旧显示
     * 会给出一份张冠李戴的列表，而且点进去还是"正常"的详情页。宁可让用户
     * 等一次查询，也不能给他一份编出来的数据。
     */
    if (pk_aero_db_generation() != s_res_gen) submit(s_query);
}

void pk_search_page_close(void)
{
    s_vis         = (uint8_t)pk_sheet_next((pk_sheet_state_t)s_vis,
                                           PK_SHEET_EV_CLOSE);
    s_press_valid = false;
    /* 不能无条件 set_fab_hidden(false)：本页关掉时**上面**可能还压着详情页，
     * 也可能还压着键盘。 */
    pk_ui_fab_sync();
}

/* 键盘编辑器的回调。**必须是本文件的 static 函数指针**，不能再走当年那个
 * 全局弱符号——设置页早就占着它了（见 keyboard_page.h）。 */
static void kbd_commit(const char *text)
{
    char q[PK_SEARCH_QUERY_MAX + 1];
    if (pk_search_norm_query(text, q, sizeof(q)) <= 0) {
        /* 清空 = 回默认视图。用户在编辑器里全删掉再确定，意思就是"算了"。 */
        s_query[0] = '\0';
        s_scroll = 0;
        pk_scroll_reset(&s_scroll_phy, 0.0f);
        submit("");
        return;
    }
    snprintf(s_query, sizeof(s_query), "%s", q);
    s_tab    = 0;
    s_scroll = 0;
    pk_scroll_reset(&s_scroll_phy, 0.0f);
    hist_remember(q);
    submit(q);
}

static void kbd_cancel(void)
{
    /* 什么都不做：取消就是"保持刚才那一屏"。 */
}

#ifdef PK_SIM_BUILD
/*
 * 截图钩子（同 settings_draw.c 的 pk_settings_sim_scroll 那条先例）：
 *
 *   PK_SIM_SEARCH=ZG            直接摆到结果视图
 *   PK_SIM_SEARCH_HIST=A,B,C    预置最近搜索（A 在最上）
 *   PK_SIM_SEARCH_SCROLL=<px>   滚到指定位置，好截到屏外那几行
 *
 * 走的是与真机**同一条** kbd_commit 路径，不是另塞一份状态——截出来的就是
 * 用户敲完按确定看到的那一屏，包括历史被顺手记上这个副作用。
 */
#include <stdlib.h>
static void sim_setup_once(void)
{
    static bool done;
    if (done) return;
    done = true;

    const char *h = getenv("PK_SIM_SEARCH_HIST");
    if (h != NULL && h[0] != '\0') {
        /* 倒着压：LRU 是"后压的在最前"，而环境变量里第一个才是最想看到的。 */
        char buf[256];
        snprintf(buf, sizeof(buf), "%s", h);
        int starts[32], ns = 0;
        starts[ns++] = 0;
        for (size_t i = 0; buf[i] != '\0'; ++i) {
            if (buf[i] == ',') { buf[i] = '\0'; if (ns < 32) starts[ns++] = (int)i + 1; }
        }
        for (int i = ns - 1; i >= 0; --i) {
            char q[PK_SEARCH_QUERY_MAX + 1];
            if (pk_search_norm_query(buf + starts[i], q, sizeof(q)) > 0)
                pk_search_hist_push(&s_hist, q);
        }
    }

    const char *q = getenv("PK_SIM_SEARCH");
    if (q != NULL && q[0] != '\0') kbd_commit(q);

    const char *s = getenv("PK_SIM_SEARCH_SCROLL");
    if (s != NULL) {
        const int v = atoi(s);
        s_scroll = v < 0 ? 0 : v;
    }
}

void pk_search_sim_tap_row(int row)
{
    for (int i = 0; i < s_nhit; ++i) {
        if (s_hit[i].kind != 1 || s_hit[i].arg != row) continue;
        const int y = (s_hit[i].y0 + s_hit[i].y1) / 2;
        pk_search_page_touch((SRCH_RIGHT_X0 + SRCH_RIGHT_X1) / 2, y);
        pk_search_page_touch_up();
        return;
    }
    fprintf(stderr, "PK_SIM_SEARCH_TAP=%d：命中表里没有这一行"
                    "（结果不够多？先渲染过一帧了吗？）\n", row);
}
#endif

static void open_keyboard(void)
{
    pk_keyboard_page_open(TXT_TITLE, s_query, PK_SEARCH_QUERY_MAX,
                          kbd_commit, kbd_cancel);
}

/*
 * 点一条结果，按类型分两条路（2026-08-02 改，设计文档 D3 的"详情二期"）。
 *
 * **机场 → 详情页**：跑道、频率、标高、管制与否，全是飞行员点进一个机场时
 * 真正要的东西；"跳到地图"只回答了"它在哪"。详情页里有一枚「在地图上显示」，
 * 原来那条路一步都没少，只是从默认动作变成了显式动作。
 *
 * **导航台 / FIX → 维持跳地图**：它们在数据包里只有 ident、类型、频率、
 * 坐标——没有跑道、没有频率表，一整页详情摆出来只有两行，而这两行搜索结果
 * 那一行已经写着了（add_navaid 就把频率拼进了名称列）。为它们各开一页是在
 * 用一次额外点击换零信息。真到了要显示航路/进近程序那一天再谈。
 *
 * 详情页是模态层，**不关搜索页**：关掉详情就自然回到这一屏（见
 * apt_detail_page.h 的「三层导航是怎么解决的」）。
 *
 * 导航台 / FIX 那条路为什么要显式切 mode（2026-08-04 修）
 * -------------------------------------------------------
 * 本页最初是"盖在地图页之上的模态层"，入口只有地图页右侧那枚放大镜，所以
 * 「关掉本页 → 露出来的就是地图」这一步不写代码也成立。dock 换成全屏导航
 * 网格之后（commit f560c8a），网格里多了一格「搜索」，而网格从**任何一页**
 * 都能用 FAB 叫出来——在 PFD 上点搜索、点一条导航台，视口挪好了、PIN 也落了，
 * 关掉本页露出来的却是 PFD。这正是评审报的"点击搜索结果后没有打开地图"。
 *
 * 与 apt_detail_page.c 的 goto_map() 同一条修法、同一个理由：终态归动作本身
 * 负责，不能指望每一个入口都恰好停在 PK_UI_MODE_MAP 上。
 */
static void goto_item(const pk_search_item_t *it)
{
    if (it->kind == PK_SEARCH_KIND_AIRPORT) {
        pk_apt_detail_page_open(it->idx, PK_APT_DETAIL_FROM_SEARCH);
        return;
    }
    pk_map_page_set_pin(it->lat, it->lon, it->code);
    /* goto 顺手关掉本机跟随（s_follow=false），否则下一帧本机位置一到就把
     * 视口拽回脚下、用户根本看不到刚查的那个点。判据在 map_page.c。 */
    pk_map_page_goto(it->lat, it->lon, SRCH_GOTO_ZOOM);
    /* **收起而不是关掉**（2026-08-04，sheet 语义）。用户多半只是看一眼这个
     * 导航台在哪，发现不对就要回来点下一条——地图左上那枚返回钮把这一屏
     * 原样拉回来，结果列表连滚动位置都不变。见 apt_detail_page.h 那一段。 */
    pk_search_page_collapse();
    pk_ui_set_mode(PK_UI_MODE_MAP);
    pk_ui_fab_sync();   /* 收起态不算活跃层 → FAB 放出来，地图也点得动 */
}

bool pk_search_page_touch(int x, int y)
{
    if (!pk_search_page_active()) return false;
    const bool in_list = (x >= SRCH_RIGHT_X0 && y >= SRCH_LIST_TOP && y < SRCH_LIST_BOT);
    const int max_scroll = (s_content_h > SRCH_VIEW_H)
                         ? (s_content_h - SRCH_VIEW_H) : 0;
    const bool was_moving = s_scroll_phy.animating && in_list;
    if (in_list) {
        pk_scroll_begin(&s_scroll_phy, y, max_scroll, esp_timer_get_time());
        s_scroll = pk_scroll_pos_int(&s_scroll_phy);
    }
    s_press_x      = x;
    s_press_y      = y;
    s_press_scroll = s_scroll;
    s_press_valid  = true;
    s_moved        = was_moving;
    return true;
}

bool pk_search_page_drag(int x, int y)
{
    if (!pk_search_page_active()) return false;
    if (!s_press_valid) return true;   /* 仍然吃掉：模态 */
    (void)x;
    if (s_press_x < SRCH_RIGHT_X0 || s_press_y < SRCH_LIST_TOP) return true;
    const int dy = y - s_press_y;
    if (!s_moved && (dy > SRCH_DRAG_SLOP || dy < -SRCH_DRAG_SLOP)) s_moved = true;
    if (!s_moved) return true;

    const int max_scroll = (s_content_h > SRCH_VIEW_H)
                         ? (s_content_h - SRCH_VIEW_H) : 0;
    pk_scroll_drag(&s_scroll_phy, s_press_y, y, max_scroll, esp_timer_get_time());
    s_scroll = pk_scroll_pos_int(&s_scroll_phy);
    return true;
}

void pk_search_page_touch_up(void)
{
    const bool was_valid = pk_search_page_active() && s_press_valid;
    const bool was_moved = s_moved;
    const bool click = was_valid && !was_moved;
    const int x = s_press_x, y = s_press_y;
    s_press_valid = false;
    s_moved       = false;
    if (was_valid && (was_moved || s_scroll_phy.dragging)) {
        const int max_scroll = (s_content_h > SRCH_VIEW_H)
                             ? (s_content_h - SRCH_VIEW_H) : 0;
        pk_scroll_release(&s_scroll_phy, max_scroll, esp_timer_get_time());
    }
    if (!click) return;

    /* 页首：CLOSE（固件侧由全局顶栏拦截） */
    if (y < SRCH_HDR_H) {
        if (x >= SRCH_CLOSE_X0) pk_search_page_close();
        return;
    }

    /* ── 左栏点击（12..236）：输入框 / 模式 Tab / 筛选胶囊 ─────────── */
    if (x >= SRCH_LEFT_X0 && x < SRCH_LEFT_X1) {
        const bool has_q = (s_query[0] != '\0');
        if (y >= SRCH_BOX_Y0 && y < SRCH_BOX_Y1) {
            open_keyboard();
            return;
        }
        if (y >= SRCH_TAB0_Y0 && y < SRCH_TAB0_Y0 + SRCH_TAB_H) {
            s_tab = 0;
            s_scroll = 0;
            pk_scroll_reset(&s_scroll_phy, 0.0f);
            return;
        }
        if (y >= SRCH_TAB1_Y0 && y < SRCH_TAB1_Y0 + SRCH_TAB_H) {
            if (has_q) {
                s_query[0] = '\0';
                s_tab = 0;
                s_scroll = 0;
                pk_scroll_reset(&s_scroll_phy, 0.0f);
                submit("");
            } else {
                s_tab = 1;
                s_scroll = 0;
                pk_scroll_reset(&s_scroll_phy, 0.0f);
            }
            return;
        }
        if (has_q && y >= SRCH_TAB2_Y0 && y < SRCH_TAB2_Y0 + SRCH_TAB_H) {
            s_tab = 1;
            s_scroll = 0;
            pk_scroll_reset(&s_scroll_phy, 0.0f);
            return;
        }
        if (y >= SRCH_FLT_Y0 && y < SRCH_FLT_Y0 + SRCH_FLT_H) {
            const int fw = 70, fgap = 7;
            for (int f = 0; f < 3; ++f) {
                const int fx = SRCH_LEFT_X0 + f * (fw + fgap);
                if (x >= fx && x < fx + fw) {
                    s_filter = f;
                    s_scroll = 0;
                    pk_scroll_reset(&s_scroll_phy, 0.0f);
                    break;
                }
            }
            return;
        }
        return;
    }

    /* ── 右栏列表项命中（248..788, 88..468）─────────────────────────── */
    if (x < SRCH_RIGHT_X0 || y < SRCH_LIST_TOP || y >= SRCH_LIST_BOT) return;

    for (int i = 0; i < s_nhit; ++i) {
        const row_hit_t *h = &s_hit[i];
        if (y < h->y0 || y >= h->y1) continue;
        if (h->kind == 1) {
            if (pk_aero_db_generation() != s_res_gen) {
                submit(s_query);
                return;
            }
            const int pub = s_res_pub;
            if (h->arg >= 0 && h->arg < s_res_n[pub])
                goto_item(&s_res[pub][h->arg]);
        } else if (h->kind == 2) {
            if (h->arg >= 0 && h->arg < s_hist.n) {
                snprintf(s_query, sizeof(s_query), "%s", s_hist.items[h->arg]);
                s_tab = 0;
                s_scroll = 0;
                pk_scroll_reset(&s_scroll_phy, 0.0f);
                hist_remember(s_query);
                submit(s_query);
            }
        }
        return;
    }
}

/* ── 真机自检（见文件上方 PK_SEARCH_PAGE_SMOKE）────────────────────
 *
 * 风格照 pk_aero_db.c 的 aero_smoke_check：只打日志、不断言真值——真值随
 * AIRAC 周期变，硬断言只会把"换了数据"误报成"坏了"。 */
#if PK_SEARCH_PAGE_SMOKE && !defined(PK_SIM_BUILD)
static void smoke_run(void)
{
    /* 等库加载完（懒加载定案：开机静默 5 s 后才开始读卡，全量库约 2 s）。 */
    for (int i = 0; i < 600 && pk_aero_db_state() != PK_AERO_DB_READY; ++i)
        vTaskDelay(pdMS_TO_TICKS(100));
    if (pk_aero_db_state() != PK_AERO_DB_READY) {
        ESP_LOGW(TAG, "smoke: aero DB never became READY — skipped");
        return;
    }

    /*
     * 这里**刻意不调** pk_search_page_open() / _close()。
     *
     * 那两个函数会碰 pk_ui_nav_set_fab_hidden()，而它是 LVGL 对象操作——本项目
     * 的 LVGL 没有开 LV_OS 锁，整个控件树由 pfd 任务独占（触摸回调也跑在那个
     * 任务里，所以真机上的用户路径没问题）。从本后台任务里调进去实测会把 LVGL
     * 卡死：2026-08-02 第一版自检就停在 "open page" 之后一行不出，随后 task_wdt
     * 每 15 s 点名 pfd。
     *
     * 所以自检只跑**数据链路**：提交查询 → 读快照 → 跳地图 + 落 PIN。页面的
     * 开关归触摸路径，那条路径本来就在正确的任务里。
     */
    ESP_LOGI(TAG, "smoke: query ZGGG (数据链路；页面开关归触摸路径)");
    /* submit() 只是置 BUSY + 通知；本函数就跑在那个后台任务自己身上，
     * 干等不会有人来做，所以直接同步跑一遍作业。 */
    run_job("ZGGG");

    const int pub = s_res_pub;
    ESP_LOGI(TAG, "smoke: status=%u hits=%d (db v%u)",
             (unsigned)s_status, s_res_n[pub], (unsigned)s_res_dbver);
    for (int i = 0; i < s_res_n[pub] && i < 3; ++i) {
        const pk_search_item_t *it = &s_res[pub][i];
        ESP_LOGI(TAG, "smoke:   [%d] %s %-4s \"%s\" (%.4f,%.4f) %s",
                 i, kind_tag(it->kind), it->code, it->name, it->lat, it->lon,
                 it->have_dist ? "dist ok" : "no own pos");
    }
    if (s_res_n[pub] > 0) {
        /* 点结果那一下真正做的两件事（goto_item 里除关页之外的全部）。 */
        const pk_search_item_t *it = &s_res[pub][0];
        pk_map_page_set_pin(it->lat, it->lon, it->code);
        pk_map_page_goto(it->lat, it->lon, SRCH_GOTO_ZOOM);
        ESP_LOGI(TAG, "smoke: goto %s (%.4f,%.4f) z%d -> map centred + PIN set",
                 it->code, it->lat, it->lon, SRCH_GOTO_ZOOM);
    } else {
        ESP_LOGW(TAG, "smoke: no hits — v2 card or regional data set?");
    }

    /* 第 5 桶（子串 + 分段让渡锁）的真机耗时，两头都量：
     *   典型：命中够 max 就提前收工；
     *   最坏：一条都不命中 → 三段字符串池全扫一遍。
     * 这两个数决定了"要不要给它 loading 态"（要）和"能不能在没写满 12 条时
     * 就顺手跑一趟"（不能，见 run_buckets 里桶 5 的门槛）。 */
    pk_aero_hit_t hits[PK_SEARCH_MAX_RESULTS];
    int64_t t0 = esp_timer_get_time();
    int nh = pk_aero_db_search_substring("GUANGZHOU", hits, PK_SEARCH_MAX_RESULTS);
    ESP_LOGI(TAG, "smoke: substring 典型 \"GUANGZHOU\" -> %d hits in %lld ms",
             nh, (long long)((esp_timer_get_time() - t0) / 1000));

    t0 = esp_timer_get_time();
    nh = pk_aero_db_search_substring("QQZZXX", hits, PK_SEARCH_MAX_RESULTS);
    ESP_LOGI(TAG, "smoke: substring 最坏 \"QQZZXX\" -> %d hits in %lld ms "
                  "(全池顺扫；期间 IDLE0 必须还能喂狗)",
             nh, (long long)((esp_timer_get_time() - t0) / 1000));

    /* 切到地图页：让验收人在屏上直接看到 PIN，也顺便量一次地图页帧率
     * （基线 8 FPS）。pk_ui_set_mode 是 ui_state 里的线程安全 setter，
     * 不碰 LVGL，可以从本任务调。 */
    pk_ui_set_mode(PK_UI_MODE_MAP);
    ESP_LOGI(TAG, "smoke: switched to MAP page — PIN should be on screen");
}
#endif /* PK_SEARCH_PAGE_SMOKE */

void pk_search_submit_query(const char *query, double ref_lat, double ref_lon, bool ref_valid)
{
    char clean[PK_SEARCH_QUERY_MAX + 1];
    pk_search_norm_query(query ? query : "", clean, sizeof(clean));
    s_ext_ref_lat = ref_lat;
    s_ext_ref_lon = ref_lon;
    s_ext_ref_valid = ref_valid;
    submit(clean);
}

int pk_search_get_snapshot(pk_search_item_t *out, int max, bool *out_busy, bool *out_no_db)
{
    const status_t st = (status_t)s_status;
    if (out_busy)  *out_busy  = (st == ST_BUSY);
    if (out_no_db) *out_no_db = (st == ST_NO_DB);
    if (st != ST_OK || !out || max <= 0) return 0;
    const int pub = s_res_pub;
    int n = s_res_n[pub];
    if (n > max) n = max;
    if (n > 0) memcpy(out, s_res[pub], (size_t)n * sizeof(pk_search_item_t));
    return n;
}

int pk_search_get_history(char out[][PK_SEARCH_QUERY_MAX + 1], int max)
{
    if (!out || max <= 0) return 0;
    int n = s_hist.n;
    if (n > max) n = max;
    for (int i = 0; i < n; ++i) {
        snprintf(out[i], PK_SEARCH_QUERY_MAX + 1, "%s", s_hist.items[i]);
    }
    return n;
}

void pk_search_record_history(const char *query)
{
    if (!query || !query[0]) return;
    char clean[PK_SEARCH_QUERY_MAX + 1];
    pk_search_norm_query(query, clean, sizeof(clean));
    if (clean[0]) hist_remember(clean);
}

#endif /* !PK_SEARCH_PAGE_HOST_TEST */
