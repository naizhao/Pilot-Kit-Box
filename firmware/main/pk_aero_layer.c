/*
 * pk_aero_layer.c — 实现说明见 pk_aero_layer.h。
 *
 * 文件结构：
 *   1) 纯函数区（LOD 表 / Web Mercator / 标签避让）——无 OS、无全局状态，
 *      host 单测 firmware/test/test_pk_aero_layer.c 直接把本文件编进去，
 *      靠 PK_AERO_LAYER_HOST_TEST 把下面两段切掉（照 traffic_geom 那种
 *      "纯计算能在 host 上证明"的路子，只是这里纯的与不纯的同住一个文件）。
 *   2) 快照区——后台任务查 pk_aero_db、写 PSRAM 双缓冲。
 *   3) 渲染区——只读快照，画符号与标签。
 */
#include "pk_aero_layer.h"
#if defined(ESP_PLATFORM)
#include "sdkconfig.h"
#endif

#include <math.h>
#include <stdio.h>
#include <string.h>

/* ══ 1. 纯函数区 ══════════════════════════════════════════════════════ */

/* 枚举取值照抄 Pilot-Kit 仓 scripts/aero_data_pipeline/export_box_bin.py
 * 的 AIRPORT_TYPE_ENUM / CTRL_ENUM / NAVAID_TYPE_ENUM（"固件侧照此写死；
 * 未知值一律归 0"）。生成器改了这里就得跟着改，没有第三方能替我们发现。 */
#define APT_TYPE_OTHER      0
#define APT_TYPE_AD         1   /* 正经机场；2=直升机坪 3=水上 4=超轻 5=滑翔 6=军用 */
#define APT_TYPE_HELIPORT   2
#define APT_TYPE_SEAPLANE   3
#define APT_CTRL_UNKNOWN    0
#define APT_CTRL_UNCTRL     1
#define APT_CTRL_CTRL       2

#define NAV_TYPE_VOR        1
#define NAV_TYPE_VOR_DME    2
#define NAV_TYPE_VORTAC     3
#define NAV_TYPE_NDB        4
#define NAV_TYPE_NDB_DME    5
#define NAV_TYPE_DME        6
#define NAV_TYPE_TACAN      7

#define FIX_SCOPE_ENROUTE   1   /* 0=未知 2=终端区（见 pk_aero_reader.h:63-67）*/
#define FIX_SCOPE_BOTH      3

/* LOD 表。与设计文档 §2.2 的表一一对应，**但 limit 全部被压到 32**：
 * pk_aero_db_nearest_* 的 max 上限是 PK_AERO_NEAR_MAX(=32)，设计表里写的
 * 40/80/120/150 一次查询根本拿不到。要拿到更多只能按九宫格分点多查几次，
 * 那是成倍的毫秒成本，而 800×480 上同时摆 32 个机场 + 32 个导航台 +
 * 32 个 FIX 已经很挤了——先按 32 落地，密度真不够再谈分点查询。 */
pk_aero_lod_t pk_aero_lod_for_zoom(uint8_t zoom)
{
    pk_aero_lod_t l = {0};
    if (zoom <= 6) {
        /* 洲际视野：只留"看得出是个大场"的——有 ICAO 码且跑道够长，
         * 管制机场豁免长度（管制本身就说明它有量）。不画点状要素：
         * 这个尺度上导航台和 FIX 会糊成一片噪点。 */
        l.airport_limit = 20;  l.airport_min_rwy_ft = 8000; l.airport_need_icao = true;
        l.label = 0;
    } else if (zoom <= 8) {
        l.airport_limit = 24;  l.airport_min_rwy_ft = 5000; l.airport_need_icao = true;
        l.navaid_limit  = 16;  l.navaid_vor_only = true;
        l.label = 1;           /* 仅代码 */
    } else if (zoom <= 11) {
        l.airport_limit = 32;  l.airport_min_rwy_ft = 0;
        l.navaid_limit  = 24;
        l.fix_limit     = 24;  l.fix_enroute_only = true;
        l.label = 2;           /* 代码 + 名称 */
    } else {
        l.airport_limit = 32;  l.airport_min_rwy_ft = 0;
        l.navaid_limit  = 32;
        l.fix_limit     = 32;
        l.label = 3;           /* 代码 + 名称 + 标高 */
    }
    return l;
}

bool pk_aero_lod_airport_pass(const pk_aero_lod_t *lod, uint8_t type, uint8_t ctrl,
                              uint16_t longest_rwy_ft, bool has_icao)
{
    if (lod->airport_limit == 0) return false;
    /* 直升机坪 / 水上机场 / 超轻 / 滑翔场只在最大两档露面：它们数量极多、
     * 对固定翼飞行没有落地价值，低 zoom 挤掉真机场就是帮倒忙。 */
    if (type != APT_TYPE_AD && type != APT_TYPE_OTHER && lod->airport_min_rwy_ft > 0)
        return false;
    if (lod->airport_need_icao && !has_icao) return false;
    if (longest_rwy_ft < lod->airport_min_rwy_ft && ctrl != APT_CTRL_CTRL) return false;
    return true;
}

bool pk_aero_lod_navaid_pass(const pk_aero_lod_t *lod, uint8_t type)
{
    if (lod->navaid_limit == 0) return false;
    if (lod->navaid_vor_only)
        return type == NAV_TYPE_VOR || type == NAV_TYPE_VOR_DME || type == NAV_TYPE_VORTAC;
    return type >= NAV_TYPE_VOR && type <= NAV_TYPE_TACAN;
}

bool pk_aero_lod_fix_pass(const pk_aero_lod_t *lod, uint8_t scope)
{
    if (lod->fix_limit == 0) return false;
    if (lod->fix_enroute_only)
        return scope == FIX_SCOPE_ENROUTE || scope == FIX_SCOPE_BOTH;
    return true;
}

/* 密度降级：LOD 表按 zoom 决定"最多能显示到哪一档"，这里再按**当前这一屏
 * 实际有多少个要素**往下压一档。
 *
 * 为什么 LOD 一档不够：LOD 只看 zoom，而同一个 zoom 下珠三角和塔克拉玛干的
 * 密度差一个数量级。Z10 的珠三角一屏 24 个要素，每条标签都是"代码+名称"，
 * 一条 "ZGSZ Shenzhen Baoan..." 就横跨 200 px——压过邻近符号、挤掉后面所有
 * 标签（包括 ADS-B 呼号）。代码是飞行员真正会念、会在频率里听到的东西，
 * 名称只是锦上添花；挤的时候先丢名称，这是航图和 EFB 的通行做法。
 *
 * 阈值取自模拟器最糟情况截图（800×480 的地图区 ≈ 800×432）：
 *   - >10 个：还塞得下代码+名称，但标高那一档（+7 字节）开始互相顶，降到 2；
 *   - >20 个：平均每个要素只剩 34×43 px 的地盘，只有代码才放得下，降到 1。
 * 计数只算**画在屏上**的那些（快照里有一半可能在视野外）。 */
uint8_t pk_aero_label_mode(uint8_t lod_label, int n_visible)
{
    if (lod_label == 0) return 0;
    if (n_visible > 20) return 1;
    if (n_visible > 10 && lod_label > 2) return 2;
    return lod_label;
}

/* 罗盘玫瑰（VOR 系导航台外圈的刻度环）画不画。
 *
 * 用户要求"VOR DME 按规范加一个外层圆圈和标记角度"。航图上那个圈是**方位
 * 基准**：VOR 的径向线从它上面读，所以它只属于 VOR/VOR-DME/VORTAC，NDB 和
 * 单独的 DME/TACAN 没有（NDB 不给方位，DME 只给距离）。
 *
 * 但它是这一层里最占地方的东西：直径 52 px，比一个 VOR 符号大 3 倍。三条闸门：
 *   1) zoom < 11 不画。低 zoom 的一屏跨几百海里，圈上的 10° 刻度对应的地面
 *      距离毫无意义，纯粹是噪点；Z11 起一屏约 30 NM，读径向才开始有用。
 *   2) 屏上 VOR 系导航台 > 4 个不画。每个圈连刻度是 36 条短线 + 一个环，
 *      4 个圈是这一层绘制成本的上限（估算见 draw_compass_rose 的注释）；
 *      更要紧的是版面——5 个圈的外接盒就吃掉地图区 1/6，标签全被顶掉。
 *   3) 屏上要素总数 > 16 不画。跟 pk_aero_label_mode 同一个思路（那边是
 *      >10 降标高、>20 只留代码），密度上来的时候先丢装饰、保代码。
 *
 * 阈值与 label_mode 的 10/20 不同是有意的：一条标签占 ~34×17 px，一个玫瑰
 * 占 52×52 px ≈ 4.7 条标签的面积，所以它的闸门必须更早关上。 */
bool pk_aero_rose_enabled(uint8_t zoom, int n_visible, int n_rose_navaid)
{
    if (zoom < 11) return false;
    if (n_rose_navaid > 4) return false;
    if (n_visible > 16) return false;
    return true;
}

void pk_aero_lonlat_to_world(double lon, double lat, uint8_t z, double *wx, double *wy)
{
    /* 与 map_page.c:110 lonlat_to_world 逐行一致——两边任何一处改了，
     * 另一处必须同步，否则叠加层会整体偏移。 */
    if (lat >  85.0511) lat =  85.0511;
    if (lat < -85.0511) lat = -85.0511;
    double n = (double)(1u << z) * 256.0;
    double latrad = lat * M_PI / 180.0;
    *wx = (lon + 180.0) / 360.0 * n;
    *wy = (0.5 - log(tan(M_PI / 4.0 + latrad / 2.0)) / (2.0 * M_PI)) * n;
}

static int rect_overlap_area(const pk_aero_rect_t *a, const pk_aero_rect_t *b)
{
    int x0 = a->x0 > b->x0 ? a->x0 : b->x0;
    int x1 = a->x1 < b->x1 ? a->x1 : b->x1;
    if (x1 <= x0) return 0;
    int y0 = a->y0 > b->y0 ? a->y0 : b->y0;
    int y1 = a->y1 < b->y1 ? a->y1 : b->y1;
    if (y1 <= y0) return 0;
    return (x1 - x0) * (y1 - y0);
}

bool pk_aero_label_place(int sx, int sy, int sym_r, int lw, int lh,
                         const pk_aero_rect_t *occ, int nocc,
                         pk_aero_rect_t *out)
{
    const int gap = 3, pad = 2;
    const int w = lw + 2 * pad;
    pk_aero_rect_t cand[4];
    /* 顺序 bottom → right → left → top（App 同款）。bottom 排头是因为符号
     * 下方最少与其它要素抢位，且读图时视线自然向下。 */
    cand[0] = (pk_aero_rect_t){ sx - w / 2, sy + sym_r + gap,
                                sx - w / 2 + w, sy + sym_r + gap + lh };
    cand[1] = (pk_aero_rect_t){ sx + sym_r + gap, sy - lh / 2,
                                sx + sym_r + gap + w, sy - lh / 2 + lh };
    cand[2] = (pk_aero_rect_t){ sx - sym_r - gap - w, sy - lh / 2,
                                sx - sym_r - gap, sy - lh / 2 + lh };
    cand[3] = (pk_aero_rect_t){ sx - w / 2, sy - sym_r - gap - lh,
                                sx - w / 2 + w, sy - sym_r - gap };

    int best = -1, best_ov = 0;
    for (int i = 0; i < 4; i++) {
        int ov = 0;
        for (int j = 0; j < nocc; j++) ov += rect_overlap_area(&cand[i], &occ[j]);
        if (ov == 0) { *out = cand[i]; return true; }   /* 零重叠即停 */
        if (best < 0 || ov < best_ov) { best = i; best_ov = ov; }
    }
    /* 四个方向都撞：取最小重叠；重叠超过标签面积一半就整条不画——
     * 半遮的文字比没有文字更坏，读图时会误认成别的机场的代码。 */
    if (best < 0 || best_ov * 2 > w * lh) return false;
    *out = cand[best];
    return true;
}

int pk_aero_hit_pick(const pk_aero_hit_cand_t *cands, int n, int x, int y, int tol)
{
    if (cands == NULL || n <= 0 || tol <= 0) return -1;
    const int tol2 = tol * tol;
    int best_apt = -1, best_apt_d2 = 0;
    int best_any = -1, best_any_d2 = 0;
    for (int i = 0; i < n; i++) {
        const int dx = (int)cands[i].sx - x;
        const int dy = (int)cands[i].sy - y;
        const int d2 = dx * dx + dy * dy;
        if (d2 > tol2) continue;
        if (cands[i].kind == PK_AERO_LAYER_KIND_AIRPORT) {
            if (best_apt < 0 || d2 < best_apt_d2) { best_apt = i; best_apt_d2 = d2; }
        }
        /* 非机场的那一路照样要挑最近的：机场一个都不在容差内时它才出场。
         * 平手（同一像素上两个 FIX）保留先到的那个——快照顺序即距本机由近
         * 及远，稳定优于随机。 */
        if (best_any < 0 || d2 < best_any_d2) { best_any = i; best_any_d2 = d2; }
    }
    return (best_apt >= 0) ? best_apt : best_any;
}

/* 机场名在标签里的显示预算（字节）。**不是**快照 name[28] 的大小——那是存储，
 * 这两个是排版，取值靠屏宽算：
 *   PK_AA_XS 一个 ASCII 字宽 10 px（pfd_aa_font.h:8），put_label 左右各 2 px
 *   padding。单条标签的宽度上限定在屏宽 1/3 ≈ 266 px，也就是 26 个字节：
 *   再宽一条标签就横跨小半个地图，而 pk_aero_label_place 只有 4 个候选位，
 *   标签越宽越容易四向全撞、直接被整条丢掉（下面那条 >50% 隐藏规则），
 *   32 个机场挤在 800×432 的地图区里，宽标签是在拿"多几个字"换"少几条标签"。
 *   - label==3：代码 ≤4（ICAO）+ 两个空格 + 标高 "12345ft" ≤7 = 13 字节开销，
 *     名称剩 26-13 = 13。
 *   - label==2：只有代码 + 空格 = 5 字节开销，名称剩 21。
 * 顺带回答"快照 name[28] 要不要加大"：不加。两档预算都 ≤21 < 27，存着的 27
 * 字节永远吃不完；加大只是白占 PSRAM（每加 1 字节 = 2 份快照 × 32 项 = 64 B），
 * 一个字都多显示不出来。等哪天标签排版真的放宽了，再一起动。 */
#define NAME_CAP_ELEV   13
#define NAME_CAP_PLAIN  21

/* 机场名按"词边界 + 省略号"收进 dst（dst_sz 就是预算：最多 dst_sz-1 个字节）。
 *
 * 为什么非改不可：数据侧把中文机场名做了音译之后，名字从一串 '?' 变成拼音，
 * 平均 29.4 字节、最长 85（"Shenyang Shenfu Gaige Chuangxin Shifanqu Shehui
 * Zhili Guanli Zhihui Zhongxin Heliport"）。原来那种直接 snprintf 硬切，屏上
 * 出来的是 "Shenyang Shenfu Gaige Chuan" 这种半截词——半截词和半遮的文字一样
 * 坏，读图时会当成另一个地名。
 *
 * 规则：
 *   1) 右侧空格一律先修掉（数据里确实有带尾空格的名字）；
 *   2) 修完能装下就原样拷贝，不加省略号；
 *   3) 装不下：留 3 字节给 "..."，在预算内**最后一个完整单词**处断开；
 *   4) 第一个词本身就超预算：硬切 + "..."。
 * 省略号用 ASCII 三个点而不是 U+2026——字库是 catalog 驱动的子集，单字符省略号
 * 不在里面会渲染成 '?'（见 gen_i18n_assets.py 那套流程）。
 *
 * 预算按**字节**算。名称现在是纯 ASCII 拼音，1 字节 = 1 个 PK_AA_XS 字宽；
 * 万一将来又混进多字节字符，硬切那一路会退回到字符起始字节，不会切出半个
 * UTF-8 序列（切一半的后果是渲染成 '?'）。 */
static void name_ellipsize(char *dst, size_t dst_sz, const char *src)
{
    if (dst_sz == 0) return;
    dst[0] = '\0';
    if (src == NULL) return;
    /* 预算连 "..." 都放不下就没得谈，直接给空串——上限是编译期常量，
     * 走到这里说明调用方配错了，画个空标签比画个 "." 诚实。 */
    if (dst_sz < 4) return;

    const size_t cap = dst_sz - 1;
    size_t len = strlen(src);
    while (len > 0 && src[len - 1] == ' ') len--;      /* 规则 1 */

    if (len <= cap) {                                   /* 规则 2 */
        memcpy(dst, src, len);
        dst[len] = '\0';
        return;
    }

    size_t keep = cap - 3;                              /* 给 "..." 留位 */
    size_t cut = keep;
    while (cut > 0 && src[cut] != ' ') cut--;           /* 规则 3：回退到词界 */
    while (cut > 0 && src[cut - 1] == ' ') cut--;       /* 词界左边的空格也不要 */
    if (cut == 0) {                                     /* 规则 4：首词就超长 */
        cut = keep;
        while (cut > 0 && ((unsigned char)src[cut] & 0xC0) == 0x80) cut--;
    }

    memcpy(dst, src, cut);
    memcpy(dst + cut, "...", 3);
    dst[cut + 3] = '\0';
}

#if defined(CONFIG_PK_BOARD_PROFILE_V5) || defined(PK_AERO_LAYER_HOST_TEST)
static bool runway_airport_supported(uint8_t type)
{
    /* The exporter has explicit heliport/seaplane types and no closed flag. */
    return type != APT_TYPE_HELIPORT && type != APT_TYPE_SEAPLANE;
}

static bool runway_width_valid(uint16_t first, uint16_t second)
{
    return first || second;
}

static bool runway_endpoint_valid(double lat, double lon)
{
    return fabs(lat) <= 85.05112878 && fabs(lon) <= 180 && (lat != 0 || lon != 0);
}

static bool runway_reciprocal(const char *a, const char *b)
{
    if (strlen(a) < 2 || strlen(a) > 3 || strlen(a) != strlen(b)) return false;
    if (a[0] < '0' || a[0] > '9' || a[1] < '0' || a[1] > '9' ||
        b[0] < '0' || b[0] > '9' || b[1] < '0' || b[1] > '9') return false;
    unsigned first = (a[0] - '0') * 10 + a[1] - '0';
    unsigned second = (b[0] - '0') * 10 + b[1] - '0';
    if (!first || first > 36 || !second || second > 36 ||
        (first + 17) % 36 + 1 != second) return false;
    switch (a[2]) {
        case 'L': return b[2] == 'R';
        case 'R': return b[2] == 'L';
        case 'C': return b[2] == 'C';
        case 0: return b[2] == 0;
        default: return false;
    }
}
#endif

#ifndef PK_AERO_LAYER_HOST_TEST

/* ══ 2. 快照区（后台任务）═════════════════════════════════════════════ */

#include "esp_attr.h"
#include "esp_timer.h"
#ifndef PK_AERO_LAYER_SIM_IMPL
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#endif

#include "display.h"        /* PK_DISPLAY_W/H、pk_rgb565 */
#include "pfd_layout.h"     /* PFD_BAR_BOT */
#include "pfd_aa_text.h"
#include "pfd_draw.h"
#include "mag_var.h"        /* 罗盘玫瑰要按磁差旋转 */
#include "pk_aero_db.h"
#if defined(CONFIG_PK_BOARD_PROFILE_V5)
#include "pk_tile_loader.h"
#define APT_DIAGRAM_Z 8
#define APT_GEOGRAPHIC_Z 11
#define APT_RUNWAY_MAX 8
typedef struct {
    float ax, ay, bx, by;
    uint16_t width_ft;
} apt_runway_t;
#endif
#include "pk_win.h"          /* pk_win_nearest（W1.5：窗口数据源）*/

#ifndef PK_AERO_LAYER_SIM_IMPL
static const char *TAG = "aero_layer";
#endif

#define LAYER_TASK_STACK   (8 * 1024)
#define LAYER_TASK_PRIO    2          /* 同 pk_aero_db 的后台任务，让路给渲染 */
#define LAYER_TASK_CORE    1          /* Pin off CPU0 so pfd/sensors/IDLE0 never starve on MAP */
#define LAYER_POLL_MS      200
/* 两次发布之间的最短间隔。除了限流，它还是双缓冲安全性的**依据**：见下方
 * s_active 的注释。 */
#define LAYER_MIN_REQUERY_MS  500

#define SNAP_MAX  PK_AERO_NEAR_MAX    /* 32；LOD 的 limit 也都收在这个数以内 */

/* idx = 段内记录下标。存它是为了让点击命中之后能回查跑道/频率（详情页）——
 * 快照本身只需要画图用的那几个字段，但"点了这个圆圈是哪条记录"这个信息
 * 只有查询那一刻知道，丢了就得在触摸回调里重查一次库（毫秒级，不许）。 */
typedef struct {
    double   lat, lon;
    double   nx, ny;               /* Normalized Web Mercator [0..1], precomputed off-UI */
    uint32_t idx;
    char     code[8];              /* ICAO；无 ICAO 时退 IATA，再无则 "" */
    char     name[28];
    uint8_t  type, ctrl;
    uint16_t longest_rwy_ft;
    int16_t  elev_ft;
#if defined(CONFIG_PK_BOARD_PROFILE_V5)
    uint8_t runway_count;
    apt_runway_t runway[APT_RUNWAY_MAX];
#endif
} apt_ent_t;

typedef struct {
    double   lat, lon;
    double   nx, ny;
    uint32_t idx;
    char     ident[8];
    uint8_t  type;
} nav_ent_t;

typedef struct {
    double   lat, lon;
    double   nx, ny;
    uint32_t idx;
    char     ident[8];
} fix_ent_t;

static inline void lonlat_to_norm(double lon, double lat, double *nx, double *ny)
{
    if (lat >  85.0511) lat =  85.0511;
    if (lat < -85.0511) lat = -85.0511;
    double latrad = lat * M_PI / 180.0;
    *nx = (lon + 180.0) / 360.0;
    *ny = 0.5 - log(tan(M_PI / 4.0 + latrad / 2.0)) / (2.0 * M_PI);
}

typedef struct {
    uint8_t   zoom;
    double    lat, lon;            /* 生成这份快照时的视图中心 */
    int       n_apt, n_nav, n_fix;
    apt_ent_t apt[SNAP_MAX];
    nav_ent_t nav[SNAP_MAX];
    fix_ent_t fix[SNAP_MAX];
} snapshot_t;

/* 大静态一律进 PSRAM .bss——内部 RAM 是硬约束，理由见 pk_tile_loader.c:52
 * 那段（P4 rev<v3 调度器启动前只有 ~65 KB 可分配窗口，多几 KB 就 boot loop）。
 * 两份快照约 6 KB，放内部 .bss 正好是压垮那个窗口的量级。 */
EXT_RAM_BSS_ATTR static snapshot_t s_snap[2];

/* 双缓冲：后台任务只写"非活动"的那份，填完再把下标写进 s_active 发布。
 * 渲染端每帧读一次 s_active 就一直用那份。
 *
 * 为什么不用锁：渲染线程 30 FPS，等一把可能被毫秒级查询持有的锁就是掉帧。
 * 为什么这样安全：一帧的读取窗口 ≤33 ms，而后台两次发布至少隔
 * LAYER_MIN_REQUERY_MS(500 ms) + 查询耗时——渲染正在读的那份缓冲，要被覆盖
 * 得等后台连发两次，也就是 1 s 之后，窗口宽了一个数量级不止。
 * s_active 本身是 32 位对齐的 int，RV32 上单次读写不会撕裂。
 * -1 = 尚无有效快照（开机 / 拔卡后）。 */
static volatile int s_active = -1;

/* 视图状态：渲染线程写、后台任务读。存 1e-7 定点整数而不是 double，是为了
 * 让每个字段的读写都是单条 32 位访存（RV32 上 double 要两条，会撕裂成
 * "上半新下半旧"的假坐标）。精度 ~1 cm，绰绰有余。 */
static volatile int32_t s_view_lat_e7, s_view_lon_e7;
static volatile uint8_t s_view_zoom = 0xFF;   /* 0xFF = 地图页还没渲染过 */

#if !defined(PK_AERO_LAYER_SIM_IMPL) && defined(CONFIG_PK_BOARD_PROFILE_V5)
static portMUX_TYPE s_view_mux = portMUX_INITIALIZER_UNLOCKED;

static void read_view(int32_t *lat, int32_t *lon, uint8_t *zoom)
{
    portENTER_CRITICAL(&s_view_mux);
    *lat = s_view_lat_e7;
    *lon = s_view_lon_e7;
    *zoom = s_view_zoom;
    portEXIT_CRITICAL(&s_view_mux);
}
#endif

#ifndef PK_AERO_LAYER_SIM_IMPL
void pk_aero_layer_notify_view(double center_lat, double center_lon, uint8_t zoom)
{
    const int32_t lat_e7 = (int32_t)lround(center_lat * 1e7);
    const int32_t lon_e7 = (int32_t)lround(center_lon * 1e7);
#if defined(CONFIG_PK_BOARD_PROFILE_V5)
    portENTER_CRITICAL(&s_view_mux);
#endif
    s_view_lat_e7 = lat_e7;
    s_view_lon_e7 = lon_e7;
    s_view_zoom   = zoom;
#if defined(CONFIG_PK_BOARD_PROFILE_V5)
    portEXIT_CRITICAL(&s_view_mux);
#endif
}
#endif  /* sim 版在文件下方：存完值还要就地查一次，没有后台任务替它查 */

/* 需不需要重查：无快照 / 换 zoom / 中心移动超过视口 1/4。
 * "视口 1/4" 直接在世界像素域上量——这正是 App 那套"视口 20% 扩展 + 包含
 * 判定"的等价简化：屏幕是 800×480，移动不到 200 px 时旧结果仍然盖得住
 * 视野，没必要为此付一次毫秒级查询。 */
static bool need_requery(double lat, double lon, uint8_t zoom, const snapshot_t *cur)
{
    if (cur == NULL || cur->zoom != zoom) return true;
    double wx0, wy0, wx1, wy1;
    pk_aero_lonlat_to_world(cur->lon, cur->lat, zoom, &wx0, &wy0);
    pk_aero_lonlat_to_world(lon, lat, zoom, &wx1, &wy1);
    return fabs(wx1 - wx0) > PK_DISPLAY_W / 4.0 ||
           fabs(wy1 - wy0) > PK_DISPLAY_H / 4.0;
}

#if defined(CONFIG_PK_BOARD_PROFILE_V5)
static bool runway_local(const apt_ent_t *e, const pk_aero_rwy_dir_t *r, float *x, float *y)
{
    if (!r->has_coord || !runway_endpoint_valid(r->lat, r->lon)) return false;
    double dx = remainder(r->lon - e->lon, 360.0) * cos(e->lat * M_PI / 180.0);
    *x = (float)(dx * (40075016.69 / 360.0));
    *y = (float)((e->lat - r->lat) * (40075016.69 / 360.0));
    return hypotf(*x, *y) <= 15000.0f;
}

static void fill_runways(apt_ent_t *e, uint32_t first, uint32_t count)
{
    /* Export records do not retain runway IDs or ordering. Match published
     * reciprocal designators, accepting a single unambiguous counterpart. */
    for (uint32_t i = 0; i < count && e->runway_count < APT_RUNWAY_MAX; ++i) {
        pk_aero_rwy_dir_t a;
        apt_runway_t pair;
        if (!pk_aero_db_rwy_dir_get(first + i, &a) || !runway_local(e, &a, &pair.ax, &pair.ay))
            continue;
        unsigned counterparts = 0;
        uint32_t reciprocal_at = 0;
        for (uint32_t j = 0; j < count; ++j) {
            pk_aero_rwy_dir_t b;
            float x, y;
            if (!pk_aero_db_rwy_dir_get(first + j, &b) ||
                !runway_reciprocal(a.designator, b.designator) ||
                !runway_local(e, &b, &x, &y) || (x == pair.ax && y == pair.ay)) continue;
            reciprocal_at = j;
            pair.bx = x;
            pair.by = y;
            pair.width_ft = a.width_ft ? a.width_ft : b.width_ft;
            ++counterparts;
        }
        if (counterparts == 1 && reciprocal_at > i && runway_width_valid(pair.width_ft, 0))
            e->runway[e->runway_count++] = pair;
    }
}
#endif

static void fill_airports(snapshot_t *s, const pk_aero_lod_t *lod,
                          double lat, double lon)
{
    pk_aero_near_t near[PK_AERO_NEAR_MAX];
    /* W1.5（2026-08-04）：先走窗口 nearest（只扫窗口驻留格，纯内存），返回 0
     * 时（窗口未启用/未覆盖/未就绪）回退全量库。详情查询 airport_get 仍走
     * 全量库——窗口 idx 与全量 idx 同体系（pk_win.h out_first 注释）。 */
    int n = pk_win_nearest(PK_AERO_SEC_AIRPORTS, lat, lon, near, PK_AERO_NEAR_MAX);
    if (n == 0) n = pk_aero_db_nearest_airports(lat, lon, near, PK_AERO_NEAR_MAX);
    for (int i = 0; i < n && s->n_apt < lod->airport_limit; i++) {
        pk_aero_airport_t a;
        if (!pk_aero_db_airport_get(near[i].idx, &a)) continue;
        if (!pk_aero_lod_airport_pass(lod, a.type, a.ctrl, a.longest_rwy_ft,
                                      a.icao[0] != '\0'))
            continue;
        apt_ent_t *e = &s->apt[s->n_apt++];
        e->lat = a.lat;  e->lon = a.lon;  e->idx = near[i].idx;
        lonlat_to_norm(a.lon, a.lat, &e->nx, &e->ny);
        e->type = a.type; e->ctrl = a.ctrl;
        e->longest_rwy_ft = a.longest_rwy_ft;
        e->elev_ft = a.elev_ft;
#if defined(CONFIG_PK_BOARD_PROFILE_V5)
        e->runway_count = 0;
        if (s->zoom >= APT_DIAGRAM_Z && runway_airport_supported(e->type)) {
            uint32_t first, count;
            if (pk_aero_db_airport_runways(e->idx, &first, &count)) fill_runways(e, first, count);
        }
#endif
        /* 字符串必须拷走：a.name/a.icao 指向 PSRAM 池，拔卡即悬空
         * （pk_aero_db.h:23-25）。跨帧留指针 = 迟早读到 free 掉的内存。 */
        snprintf(e->code, sizeof(e->code), "%s",
                 a.icao[0] ? a.icao : (a.iata[0] ? a.iata : ""));
        snprintf(e->name, sizeof(e->name), "%s", a.name ? a.name : "");
    }
}

static void fill_navaids(snapshot_t *s, const pk_aero_lod_t *lod,
                         double lat, double lon)
{
    pk_aero_near_t near[PK_AERO_NEAR_MAX];
    int n = pk_win_nearest(PK_AERO_SEC_NAVAIDS, lat, lon, near, PK_AERO_NEAR_MAX);
    if (n == 0) n = pk_aero_db_nearest_navaids(lat, lon, near, PK_AERO_NEAR_MAX);
    for (int i = 0; i < n && s->n_nav < lod->navaid_limit; i++) {
        pk_aero_navaid_t v;
        if (!pk_aero_db_navaid_get(near[i].idx, &v)) continue;
        if (!pk_aero_lod_navaid_pass(lod, v.type)) continue;
        nav_ent_t *e = &s->nav[s->n_nav++];
        e->lat = v.lat;  e->lon = v.lon;  e->type = v.type;  e->idx = near[i].idx;
        lonlat_to_norm(v.lon, v.lat, &e->nx, &e->ny);
        snprintf(e->ident, sizeof(e->ident), "%s", v.ident);
    }
}

static void fill_fixes(snapshot_t *s, const pk_aero_lod_t *lod,
                       double lat, double lon)
{
    pk_aero_near_t near[PK_AERO_NEAR_MAX];
    int n = pk_win_nearest(PK_AERO_SEC_WAYPOINTS_FIX, lat, lon, near, PK_AERO_NEAR_MAX);
    if (n == 0) n = pk_aero_db_nearest_fixes(lat, lon, near, PK_AERO_NEAR_MAX);
    for (int i = 0; i < n && s->n_fix < lod->fix_limit; i++) {
        pk_aero_fix_t f;
        if (!pk_aero_db_fix_get(near[i].idx, &f)) continue;
        if (!pk_aero_lod_fix_pass(lod, f.scope)) continue;
        fix_ent_t *e = &s->fix[s->n_fix++];
        e->lat = f.lat;  e->lon = f.lon;  e->idx = near[i].idx;
        lonlat_to_norm(f.lon, f.lat, &e->nx, &e->ny);
        snprintf(e->ident, sizeof(e->ident), "%s", f.ident);
    }
}

/* 查库 → 填非活动缓冲 → 发布。返回耗时毫秒（日志用）。
 * 提出来是因为 sim 走同步路径要用同一份填充逻辑（见文件末的 sim 分支）——
 * 桩掉的只是 pk_aero_db_*，LOD 过滤与快照结构必须是真实那一份，否则在
 * 模拟器上评审出来的版面在真机上不成立。 */
static int publish_snapshot(double lat, double lon, uint8_t zoom)
{
    const int act = s_active;
    const int nb = (act == 0) ? 1 : 0;
    snapshot_t *s = &s_snap[nb];
    s->zoom = zoom;  s->lat = lat;  s->lon = lon;
    s->n_apt = s->n_nav = s->n_fix = 0;

    const pk_aero_lod_t lod = pk_aero_lod_for_zoom(zoom);
    const int64_t t0 = esp_timer_get_time();
    if (lod.airport_limit) fill_airports(s, &lod, lat, lon);
    if (lod.navaid_limit)  fill_navaids(s, &lod, lat, lon);
    if (lod.fix_limit)     fill_fixes(s, &lod, lat, lon);

#if !defined(PK_AERO_LAYER_SIM_IMPL) && defined(CONFIG_PK_BOARD_PROFILE_V5)
    int32_t latest_lat, latest_lon;
    uint8_t latest_zoom;
    read_view(&latest_lat, &latest_lon, &latest_zoom);
    if (pk_aero_db_state() != PK_AERO_DB_READY ||
        need_requery(latest_lat * 1e-7, latest_lon * 1e-7, latest_zoom, s)) return -1;

    portENTER_CRITICAL(&s_view_mux);
    bool current = latest_zoom == s_view_zoom &&
                   latest_lat == s_view_lat_e7 && latest_lon == s_view_lon_e7;
    if (current) s_active = nb;
    portEXIT_CRITICAL(&s_view_mux);
    if (!current) return -1;
#else
    s_active = nb;                              /* 发布 */
#endif
    return (int)((esp_timer_get_time() - t0) / 1000);
}

#ifndef PK_AERO_LAYER_SIM_IMPL

static void aero_layer_task(void *arg)
{
    (void)arg;
    uint32_t last_pub_ms = 0;

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(LAYER_POLL_MS));

        /* 拔卡 / 还在加载：作废快照，render 立刻什么都不画。留着旧快照更糟
         * ——数据源已经没了，屏上却还有机场，那是在说谎。 */
        if (pk_aero_db_state() != PK_AERO_DB_READY) { s_active = -1; continue; }

#if defined(CONFIG_PK_BOARD_PROFILE_V5)
        int32_t lat_e7, lon_e7;
        uint8_t zoom;
        read_view(&lat_e7, &lon_e7, &zoom);
#else
        const uint8_t zoom = s_view_zoom;
        const int32_t lat_e7 = s_view_lat_e7, lon_e7 = s_view_lon_e7;
#endif
        if (zoom == 0xFF) continue;            /* 地图页还没进过，不预热 */
        const double lat = (double)lat_e7 * 1e-7;
        const double lon = (double)lon_e7 * 1e-7;

        const int act = s_active;
        const snapshot_t *cur = (act >= 0) ? &s_snap[act] : NULL;
        if (!need_requery(lat, lon, zoom, cur)) continue;

        const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
        if (act >= 0 && (uint32_t)(now_ms - last_pub_ms) < LAYER_MIN_REQUERY_MS)
            continue;

        const int dt_ms = publish_snapshot(lat, lon, zoom);
        if (dt_ms < 0) continue;
        last_pub_ms = now_ms;
        const snapshot_t *s = &s_snap[s_active];
        ESP_LOGI(TAG, "snapshot: %d airports, %d navaids, %d fixes @ zoom %u "
                      "(%.4f,%.4f) in %dms",
                 s->n_apt, s->n_nav, s->n_fix, (unsigned)zoom, lat, lon, dt_ms);
    }
}

void pk_aero_layer_init(void)
{
    static bool started = false;
    if (started) return;            /* 幂等 */
    started = true;
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(aero_layer_task, "aero_layer",
                                                    LAYER_TASK_STACK, NULL,
                                                    LAYER_TASK_PRIO, NULL, LAYER_TASK_CORE,
                                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok != pdTRUE) ESP_LOGE(TAG, "aero_layer task create failed");
}

#else  /* PK_AERO_LAYER_SIM_IMPL */

/* sim 是单线程、跑一帧就截图退出的工具，没有 FreeRTOS，也没有"查库会卡帧"
 * 这个要解决的问题（桩数据是内存里的常量表，微秒级）。所以后台任务整个不要，
 * 改成 notify_view 就地查一次——照 compat/pk_tile_loader_sim.c 把异步实现
 * 换成同步实现的先例。渲染端读到的仍是同一套双缓冲快照。 */
void pk_aero_layer_init(void) { }

void pk_aero_layer_notify_view(double center_lat, double center_lon, uint8_t zoom)
{
    s_view_lat_e7 = (int32_t)lround(center_lat * 1e7);
    s_view_lon_e7 = (int32_t)lround(center_lon * 1e7);
    s_view_zoom   = zoom;

    if (pk_aero_db_state() != PK_AERO_DB_READY) { s_active = -1; return; }
    const int act = s_active;
    const snapshot_t *cur = (act >= 0) ? &s_snap[act] : NULL;
    if (!need_requery(center_lat, center_lon, zoom, cur)) return;
    (void)publish_snapshot(center_lat, center_lon, zoom);
}

#endif /* PK_AERO_LAYER_SIM_IMPL */

/* ══ 3. 渲染区（地图页渲染线程）═══════════════════════════════════════ */

/* 视口几何与 map_page.c:44-46 同源。那三个宏是 map_page 的私有宏，这里照抄
 * 一份而不是导出——同上，减少与地图页抢改同一个文件的面。 */
#define AERO_MAP_TOP   PFD_BAR_BOT
#define AERO_MCX       (PK_DISPLAY_W / 2)
#define AERO_MCY       (AERO_MAP_TOP + (PK_DISPLAY_H - AERO_MAP_TOP) / 2)

/* 配色。
 *
 * 2026-08-02 返工，起因是用户实机反馈"机场/导航台/FIX 的标签和 ADS-B 飞机的
 * 标签没有任何区别"。模拟器截图核实，两条根因：
 *
 *   1) **所有航空标签共用一个浅灰白 (226,232,240)**，而 map_page.c:397 的
 *      ADS-B callsign 用的是 (207,211,220)——同一族浅灰白，肉眼不可分。屏上
 *      "TAK"（DME）、"IDUMA"（FIX）、"ZGSZ Shenzhen Baoan..."（管制机场）、
 *      飞机呼号，四种完全不同的东西长得一模一样。符号那一层本来是按类型分色
 *      的，标签却把这份信息全丢了。
 *   2) 上一版这段注释写的"底图是 OSM 栅格，整体偏亮，深色符号才咬得住"
 *      **与出厂的底图包不符**：datafiles/maps 那 4 个 pmtiles（真机同一批）是
 *      深色主题，截图里深青导航台糊在深绿植被上、深紫 FIX 几乎看不见。
 *
 * 现在的规则（按航图/座舱显示惯例）：
 *   - 每个类型一对颜色：**符号取中亮度、标签取同色系亮化版**，标签的颜色
 *     本身就是类型标识，不用再加前缀字符（何况非 ASCII 字符会被 catalog
 *     子集字库渲染成 '?'）。
 *   - 静态设施走蓝/洋红/绿/紫，**动态交通（ADS-B）留给亮青 (0,210,235) 与
 *     浅灰白**——"会动的目标"独占一个色系。导航台因此从深青挪到翠绿，不再
 *     和飞机符号撞色系（改导航台不改 ADS-B：交通是既有功能，且 map_page.c
 *     正在被另一路改动占用）。
 *   - RGB565 只有 5/6/5 位，低饱和度会在暗底衬（darken_rect）上糊成一片，
 *     所以每个类型都取高饱和；灰色那一档是故意的（直升机坪/水上机场本来就
 *     不该抢眼），用偏蓝的浅灰与浅灰白的 ADS-B 拉开一点。 */
#define COL_APT_CTRL   pk_rgb565( 60, 130, 235)   /* 管制机场：亮蓝 */
#define COL_APT_UNCTRL pk_rgb565(225,  60, 110)   /* 非管制机场：洋红 */
#define COL_APT_OTHER  pk_rgb565(150, 165, 185)   /* 直升机坪/水上/滑翔等：灰蓝 */
#define COL_NAV        pk_rgb565( 40, 190, 110)   /* 导航台：翠绿（避开 ADS-B 青）*/
#define COL_FIX        pk_rgb565(160, 110, 235)   /* FIX：亮紫 */

/* 标签色 = 对应符号的亮化版。亮度都压在 240 以内：纯白级别的字在 130 档
 * 暗底衬上会晕开，反而不如稍暗一点锐利。 */
#define COL_LBL_APT_CTRL   pk_rgb565(140, 195, 255)
#define COL_LBL_APT_UNCTRL pk_rgb565(255, 150, 185)
/* 直升机坪/水上机场这一档最容易与 ADS-B 的浅灰白 (207,211,220) 混：截图对拍
 * 后往蓝里再压一档（去饱和的板岩蓝），既跟浅灰白拉开，又比管制机场的亮蓝暗
 * 一个档次——它本来就不该抢眼。 */
#define COL_LBL_APT_OTHER  pk_rgb565(150, 178, 210)
#define COL_LBL_NAV        pk_rgb565(120, 240, 170)
#define COL_LBL_FIX        pk_rgb565(205, 165, 255)

/* "有硬跑道"这条设计规则在数据侧落不了地：surface 字段在 runway_dirs 记录
 * 里，airport 记录只有 longest_rwy_ft（pk_aero_reader.h:130-141），为一个
 * 圆圈的实心与否再去读一遍跑道段不值当。用跑道长度当代理量：≥3000 ft 基本
 * 就是铺装跑道的量级。同理设计文档里的"关闭灰"没有实现——**数据里没有
 * closed 标志位**，宁可不画这个区分，也不要靠猜给飞行员上色。 */
#define APT_PAVED_FT   3000

static bool on_screen(int sx, int sy)
{
    return sx >= -16 && sx < PK_DISPLAY_W + 16 &&
           sy >= AERO_MAP_TOP - 16 && sy < PK_DISPLAY_H + 16;
}

/* 世界像素 → 屏幕像素，按 (cos_r,sin_r)=(cos,sin)(map_rot_deg) 把内容绕视口
 * 中心旋转——与 map_page.c 的 world_to_screen_rot()/旋转扫描线用的是**同一套
 * 矩阵**（正变换：sx = dx·cos+dy·sin，sy = dy·cos−dx·sin），两边任何一处改
 * 公式都要同步，否则底图转了、机场没转（或转错方向），画面会整体错位。
 * north-up（map_rot_deg=0）时 cos_r=1,sin_r=0，退化成原来的纯平移，函数体不
 * 单独分快路径：本层一帧最多投影 ~96 次，多两次乘法可忽略——真正要抠周期的
 * 是每帧 30 万+ 像素的瓦片采样，见 map_page.c 里的耗时评估。 */
static void proj_screen(double wx, double wy, double cwx, double cwy,
                        double cos_r, double sin_r, int *sx, int *sy)
{
    const double dx = wx - cwx, dy = wy - cwy;
    *sx = AERO_MCX + (int)lround(dx * cos_r + dy * sin_r);
    *sy = AERO_MCY + (int)lround(dy * cos_r - dx * sin_r);
}

/* 圆盘 / 圆环：直接扫描外接正方形，按到圆心的距离落在 [r_in, r_out] 内就上色，
 * 边缘 1 px 用 blend 做抗锯齿。r_in=0 即实心圆盘。
 *
 * 这里**不能**用 pk_pfd_draw_arc_aa 画整圈：它按 1.5° 步进拆线段，一个 360°
 * 的圆就是 240 次 draw_line_aa，填充还要一圈圈套——2026-08-02 第一版这么写，
 * 真机上地图页从 6 FPS 掉到 5 FPS（每帧 +33 ms）。换成扫描线之后 r=7 的符号
 * 只有 225 次像素判定，50 个符号也就万把次，实测帧率回到基线。
 * pfd_draw.h 里确实没有填充圆原语（map_page.c:131 的 draw_btn_plate 也是自己
 * 手写了一份），这是第三份——真要提炼该提到 pfd_draw.c，但那是另一件事。 */
static void draw_disc(uint16_t *fb, int cx, int cy, float r_out, float r_in, uint16_t c)
{
    const int ir = (int)ceilf(r_out) + 1;
    const float r_out_hi = r_out + 0.5f, r_out_hi2 = r_out_hi * r_out_hi;
    const float r_out_lo = (r_out > 0.5f) ? (r_out - 0.5f) : 0.0f;
    const float r_out_lo2 = r_out_lo * r_out_lo;
    const float r_in_lo = (r_in > 0.5f) ? (r_in - 0.5f) : 0.0f;
    const float r_in_lo2 = r_in_lo * r_in_lo;
    const float r_in_hi = (r_in > 0.0f) ? (r_in + 0.5f) : 0.0f;
    const float r_in_hi2 = r_in_hi * r_in_hi;

    for (int dy = -ir; dy <= ir; dy++) {
        const int py = cy + dy;
        if (py < 0 || py >= PK_DISPLAY_H) continue;
        const float fy2 = (float)(dy * dy);
        const float ro2 = r_out_hi2 - fy2;
        if (ro2 < 0.0f) continue;
        const int dx_out = (int)ceilf(sqrtf(ro2));
        int dx_in = -1;
        if (r_in > 0.0f) {
            const float ri2 = r_in_lo2 - fy2;
            if (ri2 > 0.0f) dx_in = (int)sqrtf(ri2);
        }
        uint16_t *row = &fb[(size_t)py * PK_DISPLAY_W];
        for (int dx = -dx_out; dx <= dx_out; dx++) {
            if (dx_in > 0 && dx > -dx_in && dx < dx_in) { dx = dx_in - 1; continue; }
            const int px = cx + dx;
            if (px < 0 || px >= PK_DISPLAY_W) continue;
            const float d2 = (float)(dx * dx) + fy2;
            if (d2 > r_out_hi2 || (r_in > 0.0f && d2 < r_in_lo2)) continue;
            /* Fast interior path: skip sqrtf for opaque pixels away from edges. */
            if (d2 <= r_out_lo2 && (r_in <= 0.0f || d2 >= r_in_hi2)) {
                row[px] = c;
                continue;
            }
            const float d = sqrtf(d2);
            float cov = r_out_hi - d;
            const float cov_in = d - r_in_lo;
            if (r_in > 0.0f && cov_in < cov) cov = cov_in;
            if (cov >= 1.0f) row[px] = c;
            else if (cov > 0.0f) pk_pfd_blend_pixel(fb, px, py, c, (uint8_t)(cov * 255.0f));
        }
    }
}

/* 机场的符号色与标签色是同一条分支算出来的——两者必须永远配对，
 * 分成两处 if 迟早会走偏（比如加一个机场类型只改了一处）。 */
static void apt_colors(const apt_ent_t *e, uint16_t *sym, uint16_t *lbl)
{
    if (e->type != APT_TYPE_AD && e->type != APT_TYPE_OTHER) {
        *sym = COL_APT_OTHER;  *lbl = COL_LBL_APT_OTHER;
    } else if (e->ctrl == APT_CTRL_CTRL) {
        *sym = COL_APT_CTRL;   *lbl = COL_LBL_APT_CTRL;
    } else {
        *sym = COL_APT_UNCTRL; *lbl = COL_LBL_APT_UNCTRL;
    }
}

static void draw_airport(uint16_t *fb, int sx, int sy, int r, const apt_ent_t *e,
                         float map_rot_deg, uint8_t zoom)
{
    uint16_t col, lbl;
    apt_colors(e, &col, &lbl);
    (void)lbl;                  /* 符号这一路只用 col，标签色在 render 里取 */

#if defined(CONFIG_PK_BOARD_PROFILE_V5)
    const bool geographic = zoom >= APT_GEOGRAPHIC_Z;
    if (e->runway_count && zoom >= APT_DIAGRAM_Z) {
        float rad = map_rot_deg * (float)M_PI / 180.0f;
        float c = cosf(rad), sn = sinf(rad);
        float px_per_m = geographic
            ? ((1u << zoom) * 256.0f) / (40075016.69f * cosf((float)e->lat * (float)M_PI / 180.0f))
            : (33.0f + (zoom - APT_DIAGRAM_Z) * 7.0f) / 3800.0f;
        bool night = pk_tile_loader_is_night();
        uint16_t ink = night ? pk_rgb565(255, 179, 205) : pk_rgb565(131, 37, 72);
        if (!geographic) {
            float ring = 12.0f + (zoom - APT_DIAGRAM_Z) * 1.3f;
            draw_disc(fb, sx, sy, ring, ring - 1.4f, ink);
        }
        for (unsigned i = 0; i < e->runway_count; ++i) {
            const apt_runway_t *strip = &e->runway[i];
            float width_m = strip->width_ft * 0.3048f;
            float width = geographic ? width_m * px_per_m : width_m / 30.0f;
            pk_pfd_draw_line_aa(fb,
                sx + (strip->ax * c + strip->ay * sn) * px_per_m,
                sy + (strip->ay * c - strip->ax * sn) * px_per_m,
                sx + (strip->bx * c + strip->by * sn) * px_per_m,
                sy + (strip->by * c - strip->bx * sn) * px_per_m,
                fmaxf(width, 1.4f), ink);
        }
        return;
    }
#else
    (void)zoom;
#endif
    if (e->longest_rwy_ft >= APT_PAVED_FT) draw_disc(fb, sx, sy, (float)r, 0.0f, col);
    else                                   draw_disc(fb, sx, sy, (float)r, r - 2.0f, col);

    /* 管制机场加 4 个 tick（正北/东/南/西各一根短须）——形状=种类、
     * tick=是否管制、实心=跑道等级，三个维度正交，互不干扰。
     * tick 指向的是**真北**为基准的四个方位，地图旋转后（heading-up）它们要
     * 跟着转，否则"北向 tick"会指向屏幕上错误的方向：screen 方位 = true 方位
     * − map_rot_deg（与 map_page.c 的旋转推导同一个公式）。 */
    if (e->ctrl == APT_CTRL_CTRL) {
        for (int k = 0; k < 4; k++) {
            const float a = ((float)k * 90.0f - map_rot_deg) * (float)M_PI / 180.0f;
            const float dx = sinf(a), dy = -cosf(a);
            pk_pfd_draw_line_aa(fb, sx + dx * r, sy + dy * r,
                                sx + dx * (r + 4), sy + dy * (r + 4), 2.0f, col);
        }
    }
}

static void draw_polygon(uint16_t *fb, int sx, int sy, int r, int sides,
                         float rot_deg, float lw, uint16_t col)
{
    float px = 0, py = 0;
    for (int k = 0; k <= sides; k++) {
        const float a = (rot_deg + 360.0f * (float)k / (float)sides) * (float)M_PI / 180.0f;
        const float x = sx + r * sinf(a), y = sy - r * cosf(a);
        if (k > 0) pk_pfd_draw_line_aa(fb, px, py, x, y, lw, col);
        px = x;  py = y;
    }
}

/* 轴对齐正方形外框，半边长 h。**不能**用 draw_polygon(sides=4, rot=45)：那画
 * 出来的方形半边长只有 r/√2 ≈ 0.71r，边会横穿六角形（2026-08-02 前的画法就是
 * 这样，六角与方形互相切割，是"糊成一个点"的第二个根因）。 */
static void draw_square(uint16_t *fb, int sx, int sy, float h, float w, uint16_t col)
{
    const int ih = (int)lroundf(h);
    const int iw = (int)lroundf(w);
    const int half = iw / 2;
    const int x0 = sx - ih - half, x1 = sx + ih + (iw - half);
    const int y0 = sy - ih - half, y1 = sy + ih + (iw - half);
    pk_pfd_fill_rect(fb, x0, y0, x1, y0 + iw, col);
    pk_pfd_fill_rect(fb, x0, y1 - iw, x1, y1, col);
    pk_pfd_fill_rect(fb, x0, y0 + iw, x0 + iw, y1 - iw, col);
    pk_pfd_fill_rect(fb, x1 - iw, y0 + iw, x1, y1 - iw, col);
}

#define NAV_LW      2.0f    /* 导航台符号线宽。1.8 在 12 px 的六角上会把六个角
                             * 抹平成圆点，放大到 r=9 之后 2.0 才咬得住底图 */

/* 罗盘玫瑰。外圈 + 每 10° 一根刻度（30° 的加长）+ 磁北那根旁边一个 "N"。
 *
 * 磁差：直接用导航台自己的经纬度查 pk_mag_var_lookup（WMM 5° 网格双线性插值，
 * 东偏为正）。north-up 时屏幕上方 = 真北，磁北在真北**东侧** var 度，即整圈
 * 顺时针转 +var；heading-up 时底图整体转了 map_rot_deg，"磁北在屏幕上指向
 * 哪"这件事也要跟着转——调用方（render_symbols）在传参前把 var 减掉
 * map_rot_deg，本函数自己不关心地图有没有转，只管"传进来的角度是磁北的
 * 屏幕方位"这一件事。这正是罗盘玫瑰存在的意义——航图上 VOR 的径向是磁方位，
 * 圈不按磁差转就读错。
 *
 * 性能：外圈走 draw_disc 的环路径（R=26 的细环 ≈ 340 个像素判定），刻度是
 * 36 条长 3~6 px 的短线。**绝不能**用 pk_pfd_draw_arc_aa 画整圈：它按 1.5°
 * 步进拆成 240 次 draw_line_aa，2026-08-02 实测让地图页从 6 掉到 5 FPS。
 * 一个玫瑰 = 1 环 + 36 短线 + 1 个字，闸门（pk_aero_rose_enabled）把同屏
 * 上限压在 4 个，即最坏 144 条短线——与一屏 32 个机场的圆盘同量级。 */
#define R_ROSE          26
#define ROSE_TICK_LONG   7.0f
#define ROSE_TICK_SHORT  3.0f

static void draw_compass_rose(uint16_t *fb, int sx, int sy, float magvar_deg)
{
    const float r_out = (float)R_ROSE;
    draw_disc(fb, sx, sy, r_out + 0.9f, r_out - 0.9f, COL_NAV);

    /* Rotate (dx, dy) in 10 deg increments via recurrence instead of 36 sinf/cosf calls. */
    const float an = magvar_deg * (float)M_PI / 180.0f;
    const float cs10 = 0.98480775f; /* cos(10 deg) */
    const float sn10 = 0.17364818f; /* sin(10 deg) */
    float dx = sinf(an), dy = -cosf(an);
    const float n_dx = dx, n_dy = dy;
    for (int k = 0; k < 36; k++) {
        const bool major = (k % 3 == 0);
        const float len = major ? ROSE_TICK_LONG : ROSE_TICK_SHORT;
        const float r1 = r_out - 1.0f, r0 = r1 - len;
        pk_pfd_draw_line_aa(fb, sx + dx * r0, sy + dy * r0,
                            sx + dx * r1, sy + dy * r1, major ? 2.0f : 1.1f, COL_NAV);
        /* Clockwise 10 deg rotation in screen coords (x=sin, y=-cos):
         * sin(a+10)=sin*c+cos*s = dx*c - dy*s; -cos(a+10) = -cos*c + sin*s = dy*c + dx*s */
        float ndx = dx * cs10 - dy * sn10;
        float ndy = dy * cs10 + dx * sn10;
        dx = ndx; dy = ndy;
    }

    const int nx = sx + (int)lroundf(n_dx * (r_out + 8.0f));
    const int ny = sy + (int)lroundf(n_dy * (r_out + 8.0f));
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
               nx - pk_aa_text_width("N", PK_AA_XS) / 2, ny - PK_AA_XS_H / 2,
               "N", COL_LBL_NAV, PK_AA_XS);
}

/* 导航台符号。按 ICAO/FAA 航图惯例逐类画（尺寸以 800×480 上肉眼可辨为准，
 * 见 2026-08-02 的截图迭代）：
 *   VOR       正六角形，尖角朝上
 *   VOR-DME   六角形 + **外接**正方形（半边长 = 六角外接圆半径，方形正好
 *             切在上下两个尖角上，这是航图的画法）
 *   VORTAC    六角形 + 三片 TACAN 叶：叶片贴在交替的三条边中点外侧，用一根
 *             宽 5 px 的短线表达。真航图的叶是带缺口的梯形，r=9 上画不出缺口
 *             （每片只有 4×5 px），所以退化成实心短块——保留"三片、位置在
 *             交替边上"这两个可辨识特征，不退化成 VOR-DME 那样丢掉信息。
 *   NDB       点圈 + 中心实心点（航图上 NDB 就是一圈点）
 *   NDB-DME   点圈 + 外接正方形
 *   DME/TACAN 单独一个正方形
 *
 * 点圈换掉了原来的 8 段 draw_arc_aa 虚线圆：那是 8×16=128 次 draw_line_aa，
 * 在 r=6 上还糊成一个实心圆环（ZUH 那个"破图标"就是它）。12 个小圆点既是
 * 规范画法，成本也只有 12×(4×4) 像素判定。 */
static void draw_navaid(uint16_t *fb, int sx, int sy, int r, uint8_t type, bool rose,
                        float magvar_deg)
{
    const bool vor = (type == NAV_TYPE_VOR || type == NAV_TYPE_VOR_DME ||
                      type == NAV_TYPE_VORTAC);
    const bool ndb = (type == NAV_TYPE_NDB || type == NAV_TYPE_NDB_DME);
    const bool box = (type == NAV_TYPE_VOR_DME || type == NAV_TYPE_NDB_DME ||
                      type == NAV_TYPE_DME || type == NAV_TYPE_TACAN);

    if (rose) draw_compass_rose(fb, sx, sy, magvar_deg);

    if (vor) draw_polygon(fb, sx, sy, r, 6, 0.0f, NAV_LW, COL_NAV);
    if (type == NAV_TYPE_VORTAC) {
        /* 三片叶贴在 60°/180°/300° 这三条边的中点外（边中点距圆心 r·cos30°）。 */
        for (int k = 0; k < 3; k++) {
            const float a = (60.0f + 120.0f * (float)k) * (float)M_PI / 180.0f;
            const float dx = sinf(a), dy = -cosf(a);
            /* 从边中点**再往外一点**起画，长一点、瘦一点：v1 用 4 长 5 宽，
             * 叶根埋进六角形里，三片连着边框糊成一坨绿疙瘩。 */
            const float r0 = (float)r * 0.866f + 1.0f, r1 = r0 + 5.0f;
            pk_pfd_draw_line_aa(fb, sx + dx * r0, sy + dy * r0,
                                sx + dx * r1, sy + dy * r1, 3.6f, COL_NAV);
        }
    }
    if (ndb) {
        /* 有外接方框时点圈要收进框内：两者同半径的话点正好压在框边上，
         * v1 截图里 ZUH 的点圈和方框粘成一圈毛刺（比返工前还糟）。 */
        const float rr = box ? ((float)r - 3.0f) : ((float)r - 0.5f);
        /* 点数跟着半径走：点直径 3 px，圈上要留得出空隙才叫"点圈"而不是
         * 一圈毛边。r=8.5 的外圈周长 53 px 放 12 个（间距 4.4），r=6 的内圈
         * 周长 38 px 只放得下 8 个（间距 4.7）。 */
        const int ndot = box ? 8 : 12;
        for (int k = 0; k < ndot; k++) {
            const float a = (float)k * (360.0f / (float)ndot) * (float)M_PI / 180.0f;
            draw_disc(fb, sx + (int)lroundf(sinf(a) * rr),
                          sy - (int)lroundf(cosf(a) * rr), 1.5f, 0.0f, COL_NAV);
        }
        draw_disc(fb, sx, sy, box ? 2.0f : 2.6f, 0.0f, COL_NAV);
    }
    if (box) draw_square(fb, sx, sy, (float)r, NAV_LW, COL_NAV);
}

static void draw_fix(uint16_t *fb, int sx, int sy, int r)
{
    pk_pfd_draw_triangle(fb, sx, sy - r, sx - r, sy + r - 1, sx + r, sy + r - 1, COL_FIX);
}

/* 标签统一走这里：宽度必须用 pk_aa_text_width（strlen×cell_w 数的是字节，
 * 见 pfd_aa_text.h:47-51），底衬用 darken_rect 保证任何底图上都读得出。
 * col 由调用方按要素类型给（见上面那组 COL_LBL_*）——这一层不再有"统一的
 * 标签色"，颜色本身就是类型标识。 */
static void put_label(uint16_t *fb, int sx, int sy, int sym_r, const char *txt,
                      uint16_t col, pk_aero_rect_t *occ, int *nocc, int occ_max)
{
    if (!txt[0] || *nocc >= occ_max) return;
    const int lw = pk_aa_text_width(txt, PK_AA_XS);
    const int lh = PK_AA_XS_H;
    pk_aero_rect_t r;
    if (!pk_aero_label_place(sx, sy, sym_r, lw, lh, occ, *nocc, &r)) return;
    occ[(*nocc)++] = r;
    pk_pfd_darken_rect(fb, r.x0, r.y0, r.x1, r.y1, 130);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, r.x0 + 2, r.y0, txt, col, PK_AA_XS);
}

/* 把一个符号的包围盒登记进占位池，后面的标签就不会压在它身上。
 *
 * 2026-08-02 起因：截图里 "ZGSZ Shenzhen Baoan..." 这种长条横穿画面、正好
 * 盖住旁边的 VOR 和 FIX。原来的避让只让**标签之间**互斥，符号自己不是障碍物
 * ——于是"没有标签的地方"就被当成空地，其实那里画着要素。符号丢了位置就丢了，
 * 比丢一条标签严重得多。
 *
 * 只在标签趟调用（不在符号趟）：占位池三方共用，登记早了 ADS-B 呼号也得躲
 * 机场符号，目标压在机场上时呼号会被整批挤掉——那正是要修的另一个问题。
 *
 * pad=1 是给抗锯齿的软边留的一像素，不然字会贴着符号边缘糊在一起。 */
static void occ_add_symbol(pk_aero_rect_t *occ, int *nocc, int occ_max,
                           int sx, int sy, int r)
{
    if (*nocc >= occ_max) return;
    const int pad = 1;
    occ[(*nocc)++] = (pk_aero_rect_t){ sx - r - pad, sy - r - pad,
                                       sx + r + pad + 1, sy + r + pad + 1 };
}

/* 两趟渲染之间共享的状态。
 *
 * 为什么要拆成两趟：map_page 要把 ADS-B 目标插在中间——符号层在飞机**之下**
 * （静态设施本来就该垫底），标签层在飞机呼号**之后**（航空安全上交通优先于
 * 机场位置：机场不会撞你，飞机会；机场标签没了符号还在，位置不丢）。
 *
 * 为什么用静态量传快照而不是各查一次 s_active：后台任务随时可能翻缓冲，
 * 两趟各读一次就可能读到不同代的数据，符号画的是 A 代、标签写的是 B 代，
 * 屏上就是"标签指向隔壁那个点"。渲染是单线程按序调用（每帧 symbols →
 * labels），把符号趟当时的快照下标记下来给标签趟用即可，不需要加锁。
 * -1 = 符号趟没画（未 READY / 无快照），标签趟直接返回。 */
static int s_pass_act = -1;
static int s_pass_nvis = 0;      /* 符号趟数出来的"屏上要素数"，喂密度降级 */
static bool s_pass_rose = false;

/* Per-frame projected screen coordinates shared between render_symbols and
 * render_labels (eliminates 384 software double log(tan) calls/frame on RV32). */
typedef struct {
    int16_t sx, sy;
    uint8_t vis;
} aero_proj_t;
EXT_RAM_BSS_ATTR static aero_proj_t s_proj_fix[SNAP_MAX];
EXT_RAM_BSS_ATTR static aero_proj_t s_proj_nav[SNAP_MAX];
EXT_RAM_BSS_ATTR static aero_proj_t s_proj_apt[SNAP_MAX];

#define R_NAV   9
#define R_FIX   4
static int r_apt_for_zoom(uint8_t zoom) { return (zoom >= 10) ? 7 : 5; }

static bool nav_has_rose(uint8_t type, bool rose_on)
{
    return rose_on && (type == NAV_TYPE_VOR || type == NAV_TYPE_VOR_DME ||
                       type == NAV_TYPE_VORTAC);
}

static int nav_occ_r(uint8_t type, bool rose_on)
{
    return nav_has_rose(type, rose_on) ? (R_ROSE + 8 + PK_AA_XS_H / 2) : R_NAV;
}

static bool s_vis_airports = true;
static bool s_vis_navaids  = true;
static bool s_vis_fixes    = true;

void pk_aero_layer_set_visible(bool airports, bool navaids, bool fixes)
{
    s_vis_airports = airports;
    s_vis_navaids  = navaids;
    s_vis_fixes    = fixes;
}

void pk_aero_layer_get_visible(bool *airports, bool *navaids, bool *fixes)
{
    if (airports) *airports = s_vis_airports;
    if (navaids)  *navaids  = s_vis_navaids;
    if (fixes)    *fixes    = s_vis_fixes;
}

void pk_aero_layer_render_symbols(uint16_t *fb, double center_lat, double center_lon,
                                  uint8_t zoom, float map_rot_deg)
{
    s_pass_act = -1;
    s_pass_nvis = 0;
    s_pass_rose = false;
    const int act = s_active;
    if (act < 0 || act > 1) return;          /* 未 READY / 无快照：静默返回 */
    const snapshot_t *s = &s_snap[act];
    s_pass_act = act;

    double cwx, cwy;
    pk_aero_lonlat_to_world(center_lon, center_lat, zoom, &cwx, &cwy);
    const double world_px = (double)(1u << zoom) * 256.0;
    const double cos_r = (map_rot_deg == 0.0f) ? 1.0 : cos((double)map_rot_deg * M_PI / 180.0);
    const double sin_r = (map_rot_deg == 0.0f) ? 0.0 : sin((double)map_rot_deg * M_PI / 180.0);
    const int r_apt = r_apt_for_zoom(zoom);
    int nvis = 0, nvor = 0;

    /* Project every snapshot element ONCE using precomputed normalized Mercator
     * (zero double log(tan) per frame); cached for symbol draw + label pass. */
    for (int i = 0; i < s->n_fix; i++) {
        if (!s_vis_fixes) { s_proj_fix[i].vis = 0; continue; }
        int sx, sy;
        proj_screen(s->fix[i].nx * world_px, s->fix[i].ny * world_px, cwx, cwy, cos_r, sin_r, &sx, &sy);
        uint8_t vis = on_screen(sx, sy) ? 1u : 0u;
        s_proj_fix[i] = (aero_proj_t){ (int16_t)sx, (int16_t)sy, vis };
        if (vis) nvis++;
    }
    for (int i = 0; i < s->n_nav; i++) {
        if (!s_vis_navaids) { s_proj_nav[i].vis = 0; continue; }
        int sx, sy;
        proj_screen(s->nav[i].nx * world_px, s->nav[i].ny * world_px, cwx, cwy, cos_r, sin_r, &sx, &sy);
        uint8_t vis = on_screen(sx, sy) ? 1u : 0u;
        s_proj_nav[i] = (aero_proj_t){ (int16_t)sx, (int16_t)sy, vis };
        if (vis) {
            nvis++;
            if (nav_has_rose(s->nav[i].type, true)) nvor++;
        }
    }
    for (int i = 0; i < s->n_apt; i++) {
        if (!s_vis_airports) { s_proj_apt[i].vis = 0; continue; }
        int sx, sy;
        proj_screen(s->apt[i].nx * world_px, s->apt[i].ny * world_px, cwx, cwy, cos_r, sin_r, &sx, &sy);
        uint8_t vis = on_screen(sx, sy) ? 1u : 0u;
        s_proj_apt[i] = (aero_proj_t){ (int16_t)sx, (int16_t)sy, vis };
        if (vis) nvis++;
    }
    s_pass_nvis = nvis;
    s_pass_rose = pk_aero_rose_enabled(zoom, nvis, nvor);

    /* 符号自下而上：FIX → 导航台 → 机场。 */
    for (int i = 0; i < s->n_fix; i++) {
        if (!s_proj_fix[i].vis) continue;
        draw_fix(fb, s_proj_fix[i].sx, s_proj_fix[i].sy, R_FIX);
    }
    for (int i = 0; i < s->n_nav; i++) {
        if (!s_proj_nav[i].vis) continue;
        const bool rose = nav_has_rose(s->nav[i].type, s_pass_rose);
        const float mv = rose ? pk_mag_var_lookup(s->nav[i].lat, s->nav[i].lon) - map_rot_deg
                              : 0.0f;
        draw_navaid(fb, s_proj_nav[i].sx, s_proj_nav[i].sy, R_NAV, s->nav[i].type, rose, mv);
    }
    for (int i = 0; i < s->n_apt; i++) {
        if (!s_proj_apt[i].vis) continue;
        draw_airport(fb, s_proj_apt[i].sx, s_proj_apt[i].sy, r_apt, &s->apt[i], map_rot_deg, zoom);
    }
}

void pk_aero_layer_render_labels(uint16_t *fb, double center_lat, double center_lon,
                                 uint8_t zoom, pk_aero_rect_t *occ, int *nocc,
                                 int occ_max, float map_rot_deg)
{
    (void)center_lat; (void)center_lon; (void)map_rot_deg;
    const int act = s_pass_act;
    if (act < 0 || act > 1) return;          /* 符号趟没画：标签也不画 */
    const snapshot_t *s = &s_snap[act];

    const pk_aero_lod_t lod = pk_aero_lod_for_zoom(zoom);
    const uint8_t label = pk_aero_label_mode(lod.label, s_pass_nvis);
    if (label == 0) return;

    const int r_apt = r_apt_for_zoom(zoom);

    /* Register visible symbols as obstacles using cached screen projections. */
    for (int i = 0; i < s->n_fix; i++) {
        if (s_proj_fix[i].vis)
            occ_add_symbol(occ, nocc, occ_max, s_proj_fix[i].sx, s_proj_fix[i].sy, R_FIX);
    }
    for (int i = 0; i < s->n_nav; i++) {
        if (s_proj_nav[i].vis)
            occ_add_symbol(occ, nocc, occ_max, s_proj_nav[i].sx, s_proj_nav[i].sy,
                           nav_occ_r(s->nav[i].type, s_pass_rose));
    }
    for (int i = 0; i < s->n_apt; i++) {
        if (s_proj_apt[i].vis)
            occ_add_symbol(occ, nocc, occ_max, s_proj_apt[i].sx, s_proj_apt[i].sy,
                           r_apt + (s->apt[i].ctrl == APT_CTRL_CTRL ? 4 : 0));
    }

    /* Labels: airports -> navaids -> fixes. */
    for (int i = 0; i < s->n_apt; i++) {
        if (!s_proj_apt[i].vis) continue;
        const apt_ent_t *e = &s->apt[i];
        char txt[64], nm[NAME_CAP_PLAIN + 1];
        if (label >= 3 && e->name[0]) {
            name_ellipsize(nm, NAME_CAP_ELEV + 1, e->name);
            snprintf(txt, sizeof(txt), "%s %s %dft", e->code, nm, (int)e->elev_ft);
        } else if (label >= 2 && e->name[0]) {
            name_ellipsize(nm, sizeof(nm), e->name);
            snprintf(txt, sizeof(txt), "%s %s", e->code, nm);
        } else {
            snprintf(txt, sizeof(txt), "%s", e->code);
        }
        uint16_t sym_col, lbl_col;
        apt_colors(e, &sym_col, &lbl_col);
        (void)sym_col;
        put_label(fb, s_proj_apt[i].sx, s_proj_apt[i].sy,
                  r_apt + (e->ctrl == APT_CTRL_CTRL ? 4 : 0),
                  txt, lbl_col, occ, nocc, occ_max);
    }
    for (int i = 0; i < s->n_nav; i++) {
        if (s_proj_nav[i].vis)
            put_label(fb, s_proj_nav[i].sx, s_proj_nav[i].sy,
                      nav_occ_r(s->nav[i].type, s_pass_rose),
                      s->nav[i].ident, COL_LBL_NAV,
                      occ, nocc, occ_max);
    }
    if (label < 2) return;   /* 仅代码档不给 FIX 加标签，太挤 */
    for (int i = 0; i < s->n_fix; i++) {
        if (s_proj_fix[i].vis)
            put_label(fb, s_proj_fix[i].sx, s_proj_fix[i].sy,
                      R_FIX, s->fix[i].ident, COL_LBL_FIX,
                      occ, nocc, occ_max);
    }
}

/* ══ 4. 命中测试（触摸线程 = 渲染线程，见 touch_gt911.c）════════════════
 *
 * 三条约束决定了这个函数长什么样：
 *   1) **不查库**。候选全部来自已发布的快照（≤96 条），投影一遍就是几十次
 *      三角函数——与标签趟每帧都要做的那次重投影同量级，一次点击付得起。
 *   2) 读快照用**一次** s_active，全程用同一份：跟符号趟/标签趟一样，中途
 *      重读会拿到后台刚翻过去的另一代数据，点中的和看见的就不是一个东西。
 *      后台两次发布至少隔 LAYER_MIN_REQUERY_MS(500 ms)，而这个函数是微秒级，
 *      窗口宽了三个数量级（论证同 s_active 那段注释）。
 *   3) 用**当前帧**的投影参数（调用方传进来的 center/zoom），不是快照里那份
 *      ——符号画在哪就该点在哪，刚平移完的 200 ms 里符号是跟手的。
 *
 * 候选顺序：机场 → 导航台 → FIX。pk_aero_hit_pick 内部按类优先，与这里的
 * 顺序无关，排这个序只是让"同类平手取先到"落在离本机更近的那一个上。
 */
bool pk_aero_layer_hit_test(int x, int y, double center_lat, double center_lon,
                            uint8_t zoom, float map_rot_deg, pk_aero_layer_hit_t *out)
{
    if (out == NULL) return false;
    const int act = s_active;
    if (act < 0 || act > 1) return false;
    const snapshot_t *s = &s_snap[act];

    double cwx, cwy;
    pk_aero_lonlat_to_world(center_lon, center_lat, zoom, &cwx, &cwy);
    const double cos_r = cos((double)map_rot_deg * M_PI / 180.0);
    const double sin_r = sin((double)map_rot_deg * M_PI / 180.0);

    /* 栈预算是硬的：本函数跑在触摸 read_cb 里，而那是 pfd 任务
     * （xTaskCreate "pfd", 6 KB，pfd.c:503）的 lv_timer_handler 内层调用。
     * 所以候选表只存**屏幕坐标 + 类别 + 快照槽位**，一共 3×32×7 = 672 B；
     * 经纬度/idx/代码一律等挑中之后再回快照里取一条。
     * 第一版把这些字段也塞进了一张并行表，96 项 × 32 B ≈ 3 KB —— 一半的
     * 任务栈，为了省一次数组回读。 */
    pk_aero_hit_cand_t cand[3 * SNAP_MAX];
    uint8_t slot[3 * SNAP_MAX];        /* 候选 i 在它自己那一类数组里的下标 */
    _Static_assert(SNAP_MAX <= 256, "快照槽位放不进 uint8_t");
    const int cap = (int)(sizeof(cand) / sizeof(cand[0]));
    int n = 0;

    /* 三类各投影一遍。顺序机场 → 导航台 → FIX，见函数头。 */
    for (int i = 0; s_vis_airports && i < s->n_apt && n < cap; i++) {
        double wx, wy; int sx, sy;
        pk_aero_lonlat_to_world(s->apt[i].lon, s->apt[i].lat, zoom, &wx, &wy);
        proj_screen(wx, wy, cwx, cwy, cos_r, sin_r, &sx, &sy);
        if (!on_screen(sx, sy)) continue;
        cand[n] = (pk_aero_hit_cand_t){ (int16_t)sx, (int16_t)sy,
                                        PK_AERO_LAYER_KIND_AIRPORT };
        slot[n++] = (uint8_t)i;
    }
    for (int i = 0; s_vis_navaids && i < s->n_nav && n < cap; i++) {
        double wx, wy; int sx, sy;
        pk_aero_lonlat_to_world(s->nav[i].lon, s->nav[i].lat, zoom, &wx, &wy);
        proj_screen(wx, wy, cwx, cwy, cos_r, sin_r, &sx, &sy);
        if (!on_screen(sx, sy)) continue;
        cand[n] = (pk_aero_hit_cand_t){ (int16_t)sx, (int16_t)sy,
                                        PK_AERO_LAYER_KIND_NAVAID };
        slot[n++] = (uint8_t)i;
    }
    for (int i = 0; s_vis_fixes && i < s->n_fix && n < cap; i++) {
        double wx, wy; int sx, sy;
        pk_aero_lonlat_to_world(s->fix[i].lon, s->fix[i].lat, zoom, &wx, &wy);
        proj_screen(wx, wy, cwx, cwy, cos_r, sin_r, &sx, &sy);
        if (!on_screen(sx, sy)) continue;
        cand[n] = (pk_aero_hit_cand_t){ (int16_t)sx, (int16_t)sy,
                                        PK_AERO_LAYER_KIND_FIX };
        slot[n++] = (uint8_t)i;
    }

    const int k = pk_aero_hit_pick(cand, n, x, y, PK_AERO_HIT_TOL_PX);
    if (k < 0) return false;

    /* 回快照取那一条。用的仍是 act（本函数开头读的那一次），不重读 s_active
     * ——中途后台翻了缓冲的话，挑中的坐标与取出的记录就不是同一代数据。 */
    const int j = slot[k];
    out->kind = cand[k].kind;
    switch (cand[k].kind) {
    case PK_AERO_LAYER_KIND_AIRPORT:
        out->idx = s->apt[j].idx;  out->lat = s->apt[j].lat;
        out->lon = s->apt[j].lon;
        /* 快照里的 code 本身就是拷贝，这里仍然再拷一次：调用方拿到 out 之后
         * 可能跨帧留着（详情页的 PIN 标签就是），而快照缓冲会被后台覆盖。 */
        snprintf(out->code, sizeof(out->code), "%s", s->apt[j].code);
        break;
    case PK_AERO_LAYER_KIND_NAVAID:
        out->idx = s->nav[j].idx;  out->lat = s->nav[j].lat;
        out->lon = s->nav[j].lon;
        snprintf(out->code, sizeof(out->code), "%s", s->nav[j].ident);
        break;
    default:
        out->idx = s->fix[j].idx;  out->lat = s->fix[j].lat;
        out->lon = s->fix[j].lon;
        snprintf(out->code, sizeof(out->code), "%s", s->fix[j].ident);
        break;
    }
    return true;
}

#endif /* !PK_AERO_LAYER_HOST_TEST */
