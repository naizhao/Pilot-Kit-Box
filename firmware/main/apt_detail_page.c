/*
 * apt_detail_page.c — 见 apt_detail_page.h。
 *
 * 版面（800×480）
 * ---------------
 *   y=0   ┌────────┬──────────────────────────────┬──────────────┐
 *         │ BACK   │ ZGGG  CAN                    │ SHOW ON MAP  │ 48
 *   y=48  ├────────┴──────────────────────────────┴──────────────┤
 *         │ Guangzhou Baiyun International Airport                │
 *         │ Guangzhou  CN                                         │ 96
 *         │ [ELEV 50 ft] [CONTROLLED] [12.3NM 045]                │
 *         ├───────────────────────────────────────────────────────┤
 *         │ RUNWAYS                                               │ 28
 *         │ 02L   12467 x 197 ft                                  │ 56
 *         │       ASPH   MAG 022   THR                            │
 *         │ …                                                     │
 *         │ FREQUENCIES                                           │ 28
 *         │ [TWR] GUANGZHOU TOWER              118.250            │ 44
 *   y=480 └───────────────────────────────────────────────────────┘
 *
 * 为什么行高不按 9 mm 触摸下限来：跑道行不是触摸目标；频率行则整行可点，
 * 44 px 在本机 4.3 英寸横屏上由连续行共同形成足够大的命中带。把跑道行也撑到
 * 76 px 只会让 ZGGG 那 10 条方向占掉 760 px、白白多滚一屏。
 *
 * 为什么跑道行是两行：一条方向要同时说清楚"多长多宽""什么道面""磁航向多少"
 * 四件事，挤一行的话每项只剩 190 px，道面那个词就得缩写成两个字母。分两行
 * 之后第一行是扫视用的（跑道号 + 尺寸），第二行是核对用的。
 *
 * 触摸与 search_page.c 同一套约定：按下只记起点，位移超阈值才算拖动，松手时
 * 没拖过才当点击。三页共用同一套判定，手感才一致。本页没有行级命中表——
 * 列表行不可点，也就不需要每帧把几何留下来。
 */
#include "apt_detail_page.h"
#include "airband_frequency_input.h"

#include <stdio.h>
#include <string.h>

/* ═══════════════════════════════════════════════════════════════════
 * 纯函数区（无 OS / 无全局状态）——host 单测直接把本文件拉进翻译单元。
 * ═══════════════════════════════════════════════════════════════════ */

/* SERVICE_ENUM / SURFACE_ENUM 的取值照抄 Pilot-Kit 仓
 * scripts/aero_data_pipeline/export_box_bin.py（与 pk_aero_layer.c 顶部那张
 * AIRPORT_TYPE_ENUM / CTRL_ENUM 表同源：**生成器改了这里就得跟着改，
 * 没有第三方能替我们发现**）。 */
#define SVC_TWR       1
#define SVC_GND       2
#define SVC_APP       3
#define SVC_DEP       4
#define SVC_ATIS      5
#define SVC_CTAF      6
#define SVC_UNICOM    7
#define SVC_CD        8
#define SVC_AWOS      9
#define SVC_RADIO    10
#define SVC_AFIS     11
#define SVC_INFO     12
#define SVC_FSS      13
#define SVC_RADAR    14
#define SVC_VOLMET   15
#define SVC_MULTICOM 16
#define SVC_EMERG    17
#define SVC_FIS      18
#define SVC_ARR      19
#define SVC_STAR     20

pk_ui_modal_t pk_ui_modal_top(bool navgrid_active, bool keyboard_active,
                              bool detail_active, bool search_active)
{
    if (navgrid_active)  return PK_UI_MODAL_NAVGRID;
    if (keyboard_active) return PK_UI_MODAL_KEYBOARD;
    if (detail_active)   return PK_UI_MODAL_DETAIL;
    if (search_active)   return PK_UI_MODAL_SEARCH;
    return PK_UI_MODAL_NONE;
}

bool pk_ui_fab_hidden_for(pk_ui_modal_t top)
{
    return top != PK_UI_MODAL_NONE;
}

pk_sheet_state_t pk_sheet_next(pk_sheet_state_t st, pk_sheet_ev_t ev)
{
    switch (ev) {
    case PK_SHEET_EV_OPEN:
        /* 三个来态都落到 OPEN。COLLAPSED 那一条是"恢复旧内容"而不是"重开"，
         * 差别不在这个返回值里，在调用方要不要重置查询串——见 search_page.c
         * 的 pk_search_page_open()。 */
        return PK_SHEET_OPEN;
    case PK_SHEET_EV_COLLAPSE:
        /* 没开过的收不起来：不然从地图直接进详情、再「在地图上显示」，
         * 会给一枚返回钮把从未打开过的搜索页"恢复"出来。 */
        return (st == PK_SHEET_OPEN) ? PK_SHEET_COLLAPSED : st;
    case PK_SHEET_EV_RESTORE:
        return (st == PK_SHEET_COLLAPSED) ? PK_SHEET_OPEN : st;
    case PK_SHEET_EV_CLOSE:
    default:
        return PK_SHEET_CLOSED;
    }
}

bool pk_sheet_may_requery(pk_sheet_state_t st)
{
    return st == PK_SHEET_OPEN;
}

uint8_t pk_apt_freq_rank(uint8_t service)
{
    switch (service) {
    case SVC_TWR:  return 0;
    case SVC_GND:  return 1;
    case SVC_ATIS: return 2;
    case SVC_APP:  return 3;
    case SVC_DEP:  return 4;
    case SVC_AFIS: return 5;
    default:       return 99;
    }
}

void pk_apt_freq_sort(pk_apt_freq_item_t *arr, int n)
{
    if (arr == NULL || n < 2) return;
    for (int i = 1; i < n; ++i) {
        const pk_apt_freq_item_t key = arr[i];
        const uint8_t kr = pk_apt_freq_rank(key.service);
        int j = i - 1;
        /* 严格大于才往后挪 = 稳定排序：权重相等时 key 停在原有元素之后，
         * 存储序原样保住（主用/备用频率的先后含义不能被打乱）。 */
        while (j >= 0 && pk_apt_freq_rank(arr[j].service) > kr) {
            arr[j + 1] = arr[j];
            --j;
        }
        arr[j + 1] = key;
    }
}

const char *pk_apt_service_tag(uint8_t service)
{
    switch (service) {
    case SVC_TWR:      return "TWR";
    case SVC_GND:      return "GND";
    case SVC_APP:      return "APP";
    case SVC_DEP:      return "DEP";
    case SVC_ATIS:     return "ATIS";
    case SVC_CTAF:     return "CTAF";
    case SVC_UNICOM:   return "UNICOM";
    case SVC_CD:       return "CD";
    case SVC_AWOS:     return "AWOS";
    case SVC_RADIO:    return "RADIO";
    case SVC_AFIS:     return "AFIS";
    case SVC_INFO:     return "INFO";
    case SVC_FSS:      return "FSS";
    case SVC_RADAR:    return "RADAR";
    case SVC_VOLMET:   return "VOLMET";
    case SVC_MULTICOM: return "MULTI";   /* MULTICOM 6 字符顶破 60 px 徽章 */
    case SVC_EMERG:    return "EMERG";
    case SVC_FIS:      return "FIS";
    case SVC_ARR:      return "ARR";
    case SVC_STAR:     return "STAR";
    default:           return "---";
    }
}

const char *pk_apt_surface_tag(uint8_t surface)
{
    switch (surface) {
    case 1: return "ASPH";
    case 2: return "CONC";
    case 3: return "GRASS";
    case 4: return "GRAVEL";
    case 5: return "SOIL";
    case 6: return "SAND";
    case 7: return "WATER";
    case 8: return "SNOW";
    case 9: return "ICE";
    default: return NULL;    /* 未知：整项不画，见头文件 */
    }
}

void pk_apt_format_freq(char *out, size_t cap, uint32_t freq_khz)
{
    if (out == NULL || cap == 0) return;
    /* 整数分解而不是 %.3f：118275 kHz 转成 double 再格式化会落在
     * 118.27499999… 上，靠 printf 的舍入侥幸补回来。频率是要照着念进
     * 无线电的数，不留这种侥幸。 */
    snprintf(out, cap, "%lu.%03lu",
             (unsigned long)(freq_khz / 1000u), (unsigned long)(freq_khz % 1000u));
}

bool pk_apt_airband_frequency_hz(uint32_t freq_khz, uint32_t *out_hz)
{
    return pk_airband_channel_to_carrier_hz(freq_khz, out_hz);
}

int pk_apt_freq_index_at(int screen_y, int scroll_px, int runway_count,
                         int frequency_count, bool dragged)
{
    enum {
        LIST_TOP = 48,
        PLAYER_TOP = 432,
        HEAD_H = 96,
        SECTION_H = 28,
        RUNWAY_H = 56,
        EMPTY_H = 64,
        FREQ_H = 44,
    };
    if (dragged || runway_count < 0 || frequency_count <= 0 ||
        scroll_px < 0 || screen_y < LIST_TOP || screen_y >= PLAYER_TOP)
        return -1;
    const int first_y = LIST_TOP - scroll_px + HEAD_H + SECTION_H +
                        (runway_count > 0 ? runway_count * RUNWAY_H : EMPTY_H) +
                        SECTION_H;
    if (screen_y < first_y) return -1;
    const int index = (screen_y - first_y) / FREQ_H;
    return index < frequency_count ? index : -1;
}

bool pk_apt_rwy_bearing_deg(const pk_apt_rwy_item_t *r, int *out_deg)
{
    if (r == NULL || !r->has_bearing) return false;
    /* 0.1° → 整度，四舍五入后归一到 0..359（360.0 要回到 0，不是画成 "360"）。*/
    int d = ((int)r->mag_bearing_dd + 5) / 10;
    d %= 360;
    if (out_deg) *out_deg = d;
    return true;
}

static bool parse_rwy_desig(const char *desig, int *out_num, char *out_side)
{
    if (desig == NULL || desig[0] < '0' || desig[0] > '9') return false;
    int num = 0;
    int pos = 0;
    while (pos < 2 && desig[pos] >= '0' && desig[pos] <= '9') {
        num = num * 10 + (desig[pos] - '0');
        pos++;
    }
    if (num < 1 || num > 36) return false;
    char side = desig[pos];
    if (side >= 'a' && side <= 'z') side = (char)(side - 'a' + 'A');
    if (side != '\0' && side != 'L' && side != 'C' && side != 'R') return false;
    if (side != '\0' && desig[pos + 1] != '\0') return false;
    if (out_num) *out_num = num;
    if (out_side) *out_side = side;
    return true;
}

bool pk_apt_rwy_effective_hdg(const pk_apt_rwy_item_t *r, int *out_deg)
{
    if (r == NULL) return false;
    if (pk_apt_rwy_bearing_deg(r, out_deg)) return true;
    int num = 0;
    if (!parse_rwy_desig(r->desig, &num, NULL)) return false;
    if (out_deg) *out_deg = (num * 10) % 360;
    return true;
}

static int angle_diff_deg(int a, int b)
{
    int d = ((a - b) % 360 + 360) % 360;
    return (d > 180) ? (360 - d) : d;
}

static int axis_diff_deg(int a, int b)
{
    int d = (((a % 180) - (b % 180)) % 180 + 180) % 180;
    return (d > 90) ? (180 - d) : d;
}

static bool sides_complement(char a, char b)
{
    if (a == 'L' && b == 'R') return true;
    if (a == 'R' && b == 'L') return true;
    if (a == 'C' && b == 'C') return true;
    if (a == '\0' && b == '\0') return true;
    return false;
}

static int side_order(char side)
{
    switch (side) {
    case 'L':  return 0;
    case 'C':  return 1;
    case '\0': return 2;
    case 'R':  return 3;
    default:   return 4;
    }
}

int pk_apt_pair_runways(const pk_apt_rwy_item_t *rwys, int n_rwy,
                        pk_apt_rwy_pair_t *out, int max_out)
{
    if (rwys == NULL || n_rwy <= 0 || out == NULL || max_out <= 0) return 0;
    if (n_rwy > PK_APT_DETAIL_RWY_MAX) n_rwy = PK_APT_DETAIL_RWY_MAX;

    bool used[PK_APT_DETAIL_RWY_MAX] = { 0 };
    int  nums[PK_APT_DETAIL_RWY_MAX] = { 0 };
    char sides[PK_APT_DETAIL_RWY_MAX] = { 0 };
    bool parsed[PK_APT_DETAIL_RWY_MAX] = { 0 };
    int  hdgs[PK_APT_DETAIL_RWY_MAX] = { 0 };
    bool has_hdg[PK_APT_DETAIL_RWY_MAX] = { 0 };

    for (int i = 0; i < n_rwy; ++i) {
        parsed[i] = parse_rwy_desig(rwys[i].desig, &nums[i], &sides[i]);
        has_hdg[i] = pk_apt_rwy_effective_hdg(&rwys[i], &hdgs[i]);
    }

    int n_out = 0;
    for (int i = 0; i < n_rwy && n_out < max_out; ++i) {
        if (used[i]) continue;
        used[i] = true;

        int match = -1;
        /* Pass 1: exact reciprocal designator match (e.g. 02L <-> 20R, 15 <-> 33) */
        if (parsed[i]) {
            const int want_num = ((nums[i] + 17) % 36) + 1;
            for (int j = i + 1; j < n_rwy; ++j) {
                if (used[j] || !parsed[j]) continue;
                if (nums[j] == want_num && sides_complement(sides[i], sides[j])) {
                    match = j;
                    break;
                }
            }
        }
        /* Pass 2: fallback reciprocal bearing within 12 deg + matching length */
        if (match < 0 && has_hdg[i]) {
            const int opp = (hdgs[i] + 180) % 360;
            for (int j = i + 1; j < n_rwy; ++j) {
                if (used[j] || !has_hdg[j]) continue;
                if (angle_diff_deg(hdgs[j], opp) > 12) continue;
                if (rwys[i].length_ft > 0 && rwys[j].length_ft > 0) {
                    int diff = (int)rwys[i].length_ft - (int)rwys[j].length_ft;
                    if (diff < 0) diff = -diff;
                    if (diff * 20 > (int)rwys[i].length_ft) continue;
                }
                match = j;
                break;
            }
        }

        int ia = i;
        int ib = match;
        if (ib >= 0) {
            used[ib] = true;
            /* Canonicalize: keep lower runway number (or heading) as end A */
            bool swap = false;
            if (parsed[ia] && parsed[ib]) {
                swap = (nums[ib] < nums[ia]);
            } else if (has_hdg[ia] && has_hdg[ib]) {
                swap = (hdgs[ib] < hdgs[ia]);
            }
            if (swap) {
                int tmp = ia;
                ia = ib;
                ib = tmp;
            }
        }

        pk_apt_rwy_pair_t *p = &out[n_out++];
        memset(p, 0, sizeof(*p));
        p->idx_a = ia;
        p->idx_b = ib;
        p->has_hdg = has_hdg[ia];
        p->hdg_a_deg = has_hdg[ia] ? hdgs[ia] : 0;
        p->length_ft = rwys[ia].length_ft;
        p->width_ft  = rwys[ia].width_ft;
        p->surface   = rwys[ia].surface;
        if (ib >= 0) {
            if (rwys[ib].length_ft > p->length_ft) p->length_ft = rwys[ib].length_ft;
            if (rwys[ib].width_ft  > p->width_ft)  p->width_ft  = rwys[ib].width_ft;
            if (p->surface == 0)                   p->surface   = rwys[ib].surface;
        }
        p->parallel_slot  = 0;
        p->parallel_count = 1;
    }

    /* Group parallel runways (axis within 12 deg) and assign L -> C -> none -> R slots. */
    bool grouped[PK_APT_RWY_PAIR_MAX] = { 0 };
    for (int i = 0; i < n_out && i < PK_APT_RWY_PAIR_MAX; ++i) {
        if (grouped[i] || !out[i].has_hdg) continue;
        int members[PK_APT_RWY_PAIR_MAX];
        int m = 0;
        for (int j = i; j < n_out && j < PK_APT_RWY_PAIR_MAX; ++j) {
            if (grouped[j] || !out[j].has_hdg) continue;
            if (axis_diff_deg(out[i].hdg_a_deg, out[j].hdg_a_deg) <= 12) {
                members[m++] = j;
                grouped[j] = true;
            }
        }
        if (m <= 1) continue;
        /* Sort members left-to-right when facing end A (L < C < none < R, then idx_a) */
        for (int a = 1; a < m; ++a) {
            int key = members[a];
            int k_ord = parsed[out[key].idx_a] ? side_order(sides[out[key].idx_a]) : 2;
            int b = a - 1;
            while (b >= 0) {
                int b_idx = members[b];
                int b_ord = parsed[out[b_idx].idx_a] ? side_order(sides[out[b_idx].idx_a]) : 2;
                if (b_ord < k_ord || (b_ord == k_ord && out[b_idx].idx_a < out[key].idx_a))
                    break;
                members[b + 1] = members[b];
                --b;
            }
            members[b + 1] = key;
        }
        for (int k = 0; k < m; ++k) {
            out[members[k]].parallel_slot  = (int8_t)k;
            out[members[k]].parallel_count = (int8_t)m;
        }
    }

    return n_out;
}

void pk_apt_format_coord(char *out, size_t cap, double lat, double lon)
{
    if (out == NULL || cap == 0) return;
    const char ns = (lat < 0.0) ? 'S' : 'N';
    const char ew = (lon < 0.0) ? 'W' : 'E';
    double alat = (lat < 0.0) ? -lat : lat;
    double alon = (lon < 0.0) ? -lon : lon;
    if (alat > 90.0) alat = 90.0;
    if (alon > 180.0) alon = 180.0;
    unsigned long lat_m = (unsigned long)(alat * 1000.0 + 0.5);
    unsigned long lon_m = (unsigned long)(alon * 1000.0 + 0.5);
    snprintf(out, cap, "%lu.%03lu°%c %lu.%03lu°%c",
             lat_m / 1000ul, lat_m % 1000ul, ns,
             lon_m / 1000ul, lon_m % 1000ul, ew);
}

#ifndef PK_APT_DETAIL_HOST_TEST

/* ═══════════════════════════════════════════════════════════════════
 * 平台区：打开时取数 + 渲染 + 触摸
 * ═══════════════════════════════════════════════════════════════════ */

#include "display.h"
#include "airband.h"
#include "geo.h"
#include "i18n.h"
#include "keyboard_page.h"
#include "map_page.h"
#ifndef ESP_PLATFORM
#include "nav_grid_page.h"
#endif
#include "own_ship.h"
#include "pfd_aa_font.h"
#include "pfd_aa_text.h"
#include "pfd_draw.h"
#include "pfd_layout.h"
#include "pk_aero_db.h"
#include "pk_scroll.h"
#include "pk_ui_nav.h"
#include "pk_ui_theme.h"
#include "search_page.h"
#include "ui_state.h"

#include "esp_attr.h"
#include "esp_timer.h"
#include "sdkconfig.h"

#if defined(CONFIG_PK_BOARD_PROFILE_V5) && defined(ESP_PLATFORM)
#define PK_APTD_V5_UI 1
#include <math.h>
#include "pk_shell.h"
#include "pk_tools_page.h"
#endif

/*
 * FAB 显隐的唯一入口（见 apt_detail_page.h 里这个函数的声明）。
 *
 * 落在本文件是因为模态次序的真源 pk_ui_modal_top() 就在这里，两者是同一条
 * 规则的两个面：谁在最上面决定「点得中谁」，有没有人在上面决定「FAB 露不露」。
 */
void pk_ui_fab_sync(void)
{
    pk_ui_nav_set_fab_hidden(pk_ui_fab_hidden_for(
        pk_ui_modal_top(
#ifdef ESP_PLATFORM
                        false,
#else
                        pk_nav_grid_page_active(),
#endif
                        pk_keyboard_page_active(),
                        pk_apt_detail_page_active(),
                        pk_search_page_active())));
}

/* 收起态的现场版，落在本文件的理由同上：模态栈的真源在这里。 */
bool pk_ui_sheet_has_collapsed(void)
{
    return pk_search_page_collapsed() || pk_apt_detail_page_collapsed();
}

void pk_ui_sheet_restore(void)
{
    /* 先搜索后详情只是书写顺序：两者互不影响，最终由 pk_ui_modal_top
     * 决定屏上是谁（详情在搜索之上）。 */
    pk_search_page_restore();
    pk_apt_detail_page_restore();
    pk_ui_fab_sync();
}

#ifndef PK_SIM_BUILD
#include "esp_log.h"
static const char *TAG = "aptdetail";
#endif

/* ── 版面常量 ───────────────────────────────────────────────────── */

#define APTD_HDR_H      PFD_BAR_BOT                 /* 48，与各页顶栏同高 */
#define APTD_LIST_TOP   APTD_HDR_H
#define APTD_PLAYER_H   48
#define APTD_PLAYER_TOP (PK_DISPLAY_H - APTD_PLAYER_H)
#define APTD_VIEW_H     (APTD_PLAYER_TOP - APTD_LIST_TOP) /* 384 */

#define APTD_PAD        PK_UI_PAD_L                 /* 16 */
#define APTD_R          (PK_DISPLAY_W - PK_UI_PAD_L) /* 784 */

/* 页首两枚按钮。视觉 40 px 高、命中放宽到整条 48 px 的带——同 search_page
 * 「视觉按 spec、命中放宽到整行」那条规矩。 */
#define APTD_BTN_H      40
#define APTD_BTN_Y0     ((APTD_HDR_H - APTD_BTN_H) / 2)
#define APTD_BACK_W     110
#define APTD_BACK_X0    APTD_PAD
#define APTD_BACK_HIT_X1 (APTD_BACK_X0 + APTD_BACK_W + 30)  /* 手指比按钮胖 */
#define APTD_MAP_W      190
#define APTD_MAP_X0     (APTD_R - APTD_MAP_W)
#define APTD_MAP_HIT_X0 (APTD_MAP_X0 - 30)

/* 头部信息块 */
#define APTD_HEAD_H     96
#define APTD_CHIP_H     28
#define APTD_CHIP_GAP   10

/* 分组标题、两种列表行 */
#define APTD_SEC_H      28
#define APTD_RWY_H      56
#define APTD_FREQ_H     44

/* 跑道行的列位：跑道号一列，其余三项在第二行等距排开。x 值按最坏内容量出来
 * ——"GRAVEL" 6 字符 60 px、"MAG 359" 7 字符 70 px，两列之间留 40 px 以上
 * 才不会读成一个词。 */
#define APTD_RWY_COL_X   130
#define APTD_RWY_SURF_X  APTD_RWY_COL_X
#define APTD_RWY_MAG_X   (APTD_RWY_COL_X + 130)
#define APTD_RWY_THR_X   (APTD_RWY_MAG_X + 130)

/* 频率行：服务徽章沿用搜索页那枚类型徽章的形状与高度，宽度按**最长的服务
 * 缩写**放大：UNICOM 6 个 PK_AA_XS 字符 = 60 px，68 px 的胶囊左右各只剩
 * 4 px，屏上是"字贴着圆角边"。76 给到左右各 8 px，与其它胶囊的内边距一致。 */
#define APTD_BADGE_W    76
#define APTD_BADGE_H    26
#define APTD_TEXT_X     (APTD_PAD + APTD_BADGE_W + 16)

/* 跳地图时用哪一档 zoom。与 search_page 的 SRCH_GOTO_ZOOM 同值——同一个
 * 动作（把视口挪到一个点并落 PIN）在两个入口上必须落到同一档，否则"从搜索
 * 跳过去"和"从详情跳过去"看到的是两张不一样的图。 */
#define APTD_GOTO_ZOOM  11

#define APTD_DRAG_SLOP  12

#define APTD_MUTE_X0    480
#define APTD_MUTE_X1    584
#define APTD_VOL_DEC_X0 592
#define APTD_VOL_DEC_X1 648
#define APTD_VOL_INC_X0 728
#define APTD_VOL_INC_X1 784

/* ── 屏上文案（全部走 i18n catalog）────────────────────────────────
 * 词条与翻译理由写在 firmware/scripts/i18n_catalog.py 的「机场详情页」那一段
 * （含宽度账与"哪些缩写不译"的清单）。这里只留取词的短别名。 */
#define TXT_BACK        pk_i18n_text(PK_TR_APTD_BACK)
#define TXT_SHOW_MAP    pk_i18n_text(PK_TR_APTD_SHOW_ON_MAP)
#define TXT_SEC_RWY     pk_i18n_text(PK_TR_APTD_SEC_RUNWAYS)
#define TXT_SEC_FREQ    pk_i18n_text(PK_TR_APTD_SEC_FREQ)
#define TXT_ELEV        pk_i18n_text(PK_TR_APTD_ELEV)
#define TXT_CTRL        pk_i18n_text(PK_TR_APTD_CTRL)
#define TXT_UNCTRL      pk_i18n_text(PK_TR_APTD_UNCTRL)
#define TXT_CTRL_UNK    pk_i18n_text(PK_TR_APTD_CTRL_UNKNOWN)
#define TXT_NO_RWY      pk_i18n_text(PK_TR_APTD_NO_RUNWAY)
#define TXT_NO_FREQ     pk_i18n_text(PK_TR_APTD_NO_FREQ)
#define TXT_UNAVAIL     pk_i18n_text(PK_TR_APTD_UNAVAILABLE)
#define TXT_AIRBAND     pk_i18n_text(PK_TR_APTD_AIRBAND)
#define TXT_MUTED       pk_i18n_text(PK_TR_APTD_MUTED)
#define TXT_SPK_OFFLINE pk_i18n_text(PK_TR_APTD_SPEAKER_OFFLINE)
#define TXT_SQL_CLOSED  pk_i18n_text(PK_TR_APTD_SQUELCH_CLOSED)
#define TXT_PLAYING     pk_i18n_text(PK_TR_APTD_PLAYING)
#define TXT_VOLUME      pk_i18n_text(PK_TR_APTD_VOLUME)

/* ── 页面数据（打开那一刻拷进来，之后每帧只读）────────────────────
 *
 * 全部进 PSRAM：内部 .bss 是本项目的硬约束（见 map_page.c 里那段链接顺序的
 * 记录，以及 firmware/scripts/check_early_heap.py）。本块约 3.3 KB，正是
 * "只有 UI 线程碰、且只在页面打开时碰"的冷数据，该挪出去的那一类。 */
typedef struct {
    bool     valid;                 /* false = 库没就绪 / 下标越界 */
    uint32_t apt_idx;
    char     icao[8], iata[8], country[4];
    char     name[PK_APT_DETAIL_NAME_MAX];
    char     city[PK_APT_DETAIL_NAME_MAX];
    int16_t  elev_ft;
    uint8_t  ctrl;
    double   lat, lon;
    bool     have_dist;             /* 无本机位置时整枚胶囊**不显示** */
    double   dist_nm, brg_deg;
    int      n_rwy, n_freq, n_pairs;
    /* 库里真实有多少条（可能 > 上限）。屏上不显示这两个数，日志与自检用——
     * 有一天真出现 65 条频率的机场，日志里会看得见被截断了。 */
    uint32_t total_rwy, total_freq;
    pk_apt_rwy_item_t  rwy[PK_APT_DETAIL_RWY_MAX];
    pk_apt_freq_item_t freq[PK_APT_DETAIL_FREQ_MAX];
    pk_apt_rwy_pair_t  pairs[PK_APT_RWY_PAIR_MAX];
} detail_t;

EXT_RAM_BSS_ATTR static detail_t s_d;

/* 三态可见性，取代原来的 `static bool s_active`（见 apt_detail_page.h 的
 * pk_sheet_state_t）。s_d 里那份取好的跑道/频率快照在 COLLAPSED 期间原样
 * 留着——它本来就是打开那一刻拷贝下来的值，不含任何指向 PSRAM 池的指针，
 * 拔卡也不会悬空。 */
static uint8_t s_vis = PK_SHEET_CLOSED;
static uint8_t s_from = PK_APT_DETAIL_FROM_MAP;
static int  s_scroll;
static pk_scroll_t s_scroll_phy;
static int  s_content_h;
#ifdef PK_APTD_V5_UI
static int  s_v5_tab;       /* 0 = Frequencies, 1 = Runways */
static int  s_v5_sel_pair;  /* Selected physical runway pair index */
static int  s_v5_sel_end;   /* 0 = end A (idx_a), 1 = end B (idx_b) */
#endif

static int  s_press_x, s_press_y, s_press_scroll;
static bool s_press_valid, s_moved;

#ifndef PK_APTD_V5_UI
/* ── 配色（UI v2 Day / Night 统一设计系统）────────────────────────── */

static uint16_t col_bg(void)     { return pk_ui_theme_current().bg; }
static uint16_t col_panel(void)  { return pk_ui_theme_current().surface; }
static uint16_t col_txt(void)    { return pk_ui_theme_current().text; }
static uint16_t col_dim(void)    { return pk_ui_theme_current().muted; }
static uint16_t col_sub(void)    { return pk_ui_theme_current().muted; }
static uint16_t col_line(void)   { return pk_ui_theme_current().border; }
static uint16_t col_amber(void)  { return pk_ui_theme_current().amber; }
static uint16_t col_apt(void)    { return pk_ui_theme_current().accent; }

/* 频率徽章的底色：**只分两档**。塔台/地面/放行这类"要照着念进无线电的"
 * 用机场蓝，其余（ATIS/AWOS/情报）用灰蓝。不给每种服务各配一个颜色——
 * 20 种服务上 20 种颜色，RGB565 上根本分不开，反而把"哪几条要紧"这个
 * 唯一有用的区分冲掉了。 */
static uint16_t col_freq_badge(uint8_t service)
{
    switch (service) {
    case SVC_TWR: case SVC_GND: case SVC_CD: case SVC_APP: case SVC_DEP:
    case SVC_CTAF: case SVC_UNICOM:
        return col_apt();
    default:
        return pk_rgb565(70, 84, 104);
    }
}
#endif /* !PK_APTD_V5_UI */

/* ═══════════════ 取数（打开那一刻跑一次）═══════════════════════ */

/* 名称拷贝 + 超长截断，写法同 search_page.c 的 copy_name（那边有一段更长的
 * 论证：硬切会在屏上留下半截词，读的人分不清是名字长还是渲染坏了）。 */
static void copy_name(char *dst, size_t cap, const char *src)
{
    if (src == NULL) src = "";
    const size_t n = strlen(src);
    if (n < cap) { memcpy(dst, src, n + 1); return; }
    memcpy(dst, src, cap - 1);
    dst[cap - 1] = '\0';
    if (cap >= 4) memcpy(dst + cap - 4, "...", 4);
}

static void load(uint32_t apt_idx)
{
    memset(&s_d, 0, sizeof(s_d));

    pk_aero_airport_t a;
    if (pk_aero_db_state() != PK_AERO_DB_READY ||
        !pk_aero_db_airport_get(apt_idx, &a))
        return;                                  /* valid 保持 false */

    /* 字符串一律当场拷走：a.name / a.city 指向 PSRAM 池，拔卡即悬空
     * （pk_aero_db.h:23-25）。这一条是本页全部 snprintf 的理由。 */
    s_d.apt_idx = apt_idx;
    snprintf(s_d.icao, sizeof(s_d.icao), "%s", a.icao);
    snprintf(s_d.iata, sizeof(s_d.iata), "%s", a.iata);
    snprintf(s_d.country, sizeof(s_d.country), "%s", a.country);
    copy_name(s_d.name, sizeof(s_d.name), a.name);
    copy_name(s_d.city, sizeof(s_d.city), a.city);
    s_d.elev_ft = a.elev_ft;
    s_d.ctrl    = a.ctrl;
    s_d.lat     = a.lat;
    s_d.lon     = a.lon;

    /* 距离/方位：没有本机位置时整枚胶囊不画，不是画 0.0NM——0 NM 会被读成
     * "就在脚下"（同 search_page 那一列的处置）。 */
    aircraft_t own;
    pk_own_src_t src;
    if (pk_own_ship_resolve(esp_timer_get_time(),
                            (int64_t)CONFIG_PK_OWN_STALE_AGE_MS * 1000LL,
                            &own, &src)) {
        s_d.have_dist = true;
        geo_dist_brg(own.lat, own.lon, a.lat, a.lon, &s_d.dist_nm, &s_d.brg_deg);
    }

    uint32_t first = 0, count = 0;
    if (pk_aero_db_airport_runways(apt_idx, &first, &count)) {
        s_d.total_rwy = count;
        for (uint32_t i = 0; i < count && s_d.n_rwy < PK_APT_DETAIL_RWY_MAX; ++i) {
            pk_aero_rwy_dir_t r;
            if (!pk_aero_db_rwy_dir_get(first + i, &r)) continue;
            pk_apt_rwy_item_t *e = &s_d.rwy[s_d.n_rwy++];
            snprintf(e->desig, sizeof(e->desig), "%s", r.designator);
            e->length_ft      = r.length_ft;
            e->width_ft       = r.width_ft;
            e->surface        = r.surface;
            e->has_bearing    = r.has_bearing;
            e->mag_bearing_dd = r.mag_bearing_dd;
            e->has_coord      = r.has_coord;
        }
    }

    if (pk_aero_db_airport_freqs(apt_idx, &first, &count)) {
        s_d.total_freq = count;
        for (uint32_t i = 0; i < count && s_d.n_freq < PK_APT_DETAIL_FREQ_MAX; ++i) {
            pk_aero_freq_t f;
            if (!pk_aero_db_freq_get(first + i, &f)) continue;
            pk_apt_freq_item_t *e = &s_d.freq[s_d.n_freq++];
            e->freq_khz = f.freq_khz;
            e->service  = f.service;
            snprintf(e->callsign, sizeof(e->callsign), "%s",
                     f.callsign ? f.callsign : "");
        }
        /* 业务序**在这里排一次**，不是每帧排：排序结果不随时间变，而这一页
         * 每帧都要重画 63 行。 */
        pk_apt_freq_sort(s_d.freq, s_d.n_freq);
    }

    s_d.n_pairs = pk_apt_pair_runways(s_d.rwy, s_d.n_rwy,
                                      s_d.pairs, PK_APT_RWY_PAIR_MAX);
    s_d.valid = true;
}

/* ═══════════════ 绘制 ═══════════════════════════════════════════ */

/* 一枚按钮：圆角底 + 居中文字。与 search_page.c 的 draw_button 同款
 * （那份是 static，照抄写法而不是导出——同一套视觉语言，各页各留一份）。 */
static void draw_button(uint16_t *fb, int x0, int y0, int w, int h,
                        const char *label, uint16_t bg, uint16_t fg,
                        pk_aa_size_t size)
{
    pk_pfd_fill_round_rect(fb, x0, y0, x0 + w, y0 + h, 10, bg);
    pk_gfx_draw_round_rect_border(fb, x0, y0, x0 + w, y0 + h, 10, 1,
                                  pk_ui_theme_current().border);
    const int tw = pk_aa_text_width(label, size);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
               x0 + (w - tw) / 2, y0 + (h - pk_aa_cell_h(size)) / 2,
               label, fg, size);
}

#ifndef PK_APTD_V5_UI

/* 一枚信息胶囊，返回它的宽度好让调用点把 x 推下去。 */
static int draw_chip(uint16_t *fb, int x, int y, const char *txt, uint16_t fg)
{
    const int tw = pk_aa_text_width(txt, PK_AA_XS);
    const int w  = tw + 24;
    pk_pfd_fill_round_rect(fb, x, y, x + w, y + APTD_CHIP_H,
                           APTD_CHIP_H / 2, col_panel());
    pk_gfx_draw_round_rect_border(fb, x, y, x + w, y + APTD_CHIP_H,
                                  APTD_CHIP_H / 2, 1, col_line());
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x + 12,
               y + (APTD_CHIP_H - PK_AA_XS_H) / 2, txt, fg, PK_AA_XS);
    return w;
}

/* 分组标题。几何与 search_page.c 的 draw_section 一致。 */
static int draw_section(uint16_t *fb, int y, const char *label)
{
    if (y > APTD_LIST_TOP - APTD_SEC_H && y < PK_DISPLAY_H) {
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, APTD_PAD,
                   y + (APTD_SEC_H - PK_AA_XS_H) / 2, label, col_dim(),
                   PK_AA_XS);
        pk_pfd_fill_rect(fb, APTD_PAD, y + APTD_SEC_H - 1, APTD_R,
                         y + APTD_SEC_H, col_line());
    }
    return APTD_SEC_H;
}

static int draw_empty(uint16_t *fb, int y, const char *title, uint16_t col)
{
    const int h = 64;
    if (y > APTD_LIST_TOP - h && y < PK_DISPLAY_H)
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, APTD_PAD, y + 20, title,
                   col, PK_AA_S);
    return h;
}

static int draw_head(uint16_t *fb, int y)
{
    if (y <= APTD_LIST_TOP - APTD_HEAD_H || y >= PK_DISPLAY_H)
        return APTD_HEAD_H;

    if (s_d.name[0])
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, APTD_PAD, y + 4, s_d.name,
                   col_txt(), PK_AA_S);

    /* 城市与国家拼成一行。两者都可能缺（真库里 city 的缺失率不低），
     * 缺哪个就少哪一段，不留占位符——"—, CN" 读起来像数据坏了。 */
    {
        char sub[PK_APT_DETAIL_NAME_MAX + 8];
        if (s_d.city[0] && s_d.country[0])
            snprintf(sub, sizeof(sub), "%s  %s", s_d.city, s_d.country);
        else
            snprintf(sub, sizeof(sub), "%s",
                     s_d.city[0] ? s_d.city : s_d.country);
        if (sub[0])
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, APTD_PAD, y + 30, sub,
                       col_sub(), PK_AA_XS);
    }

    int x = APTD_PAD;
    const int cy = y + 58;
    char buf[48];
    snprintf(buf, sizeof(buf), "%s %d ft", TXT_ELEV, (int)s_d.elev_ft);
    x += draw_chip(fb, x, cy, buf, col_txt()) + APTD_CHIP_GAP;

    /* 管制三态。CTRL_ENUM：1=uncontrolled 2=controlled，其余（含 0）= 未知。
     * 未知不并进"无管制"——那是替飞行员做一个他没授权的判断。 */
    {
        const char *w = (s_d.ctrl == 2) ? TXT_CTRL
                      : (s_d.ctrl == 1) ? TXT_UNCTRL : TXT_CTRL_UNK;
        x += draw_chip(fb, x, cy, w,
                       (s_d.ctrl == 2) ? col_apt() : col_sub()) + APTD_CHIP_GAP;
    }

    if (s_d.have_dist) {
        snprintf(buf, sizeof(buf), "%.1fNM %03d", s_d.dist_nm,
                 ((int)(s_d.brg_deg + 0.5) % 360 + 360) % 360);
        x += draw_chip(fb, x, cy, buf, col_txt());
    }
    (void)x;

    return APTD_HEAD_H;
}

static void draw_rwy_row(uint16_t *fb, int y, const pk_apt_rwy_item_t *r)
{
    if (y <= APTD_LIST_TOP - APTD_RWY_H || y >= PK_DISPLAY_H) return;

    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, APTD_PAD, y + 14,
               r->desig[0] ? r->desig : "--", col_txt(), PK_AA_M);

    /* 尺寸。**长宽各自可缺**（库里 0 = 无数据），所以三种组合各写一句，
     * 不做 "0 x 0 ft" 那种一定会出现在某个小场上的假数据。 */
    {
        char dim[40];
        if (r->length_ft && r->width_ft)
            snprintf(dim, sizeof(dim), "%u x %u ft",
                     (unsigned)r->length_ft, (unsigned)r->width_ft);
        else if (r->length_ft)
            snprintf(dim, sizeof(dim), "%u ft", (unsigned)r->length_ft);
        else
            dim[0] = '\0';
        if (dim[0])
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, APTD_RWY_COL_X, y + 8,
                       dim, col_txt(), PK_AA_S);
    }

    const char *surf = pk_apt_surface_tag(r->surface);
    if (surf != NULL)
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, APTD_RWY_SURF_X, y + 34,
                   surf, col_sub(), PK_AA_XS);

    int mag = 0;
    if (pk_apt_rwy_bearing_deg(r, &mag)) {
        char b[16];
        snprintf(b, sizeof(b), "MAG %03d", mag);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, APTD_RWY_MAG_X, y + 34, b,
                   col_sub(), PK_AA_XS);
    }

    /* 入口坐标：**约 81% 的跑道方向没有**，所以这里是"有才标"而不是
     * "没有就写无"——64 条里 52 条挂着"无坐标"只是噪音。有坐标意味着将来
     * 能对着入口做进近引导，值得一个记号。 */
    if (r->has_coord)
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, APTD_RWY_THR_X, y + 34,
                   "THR", col_amber(), PK_AA_XS);

    pk_pfd_fill_rect(fb, APTD_PAD, y + APTD_RWY_H - 1, APTD_R,
                     y + APTD_RWY_H, col_line());
}

static void draw_freq_row(uint16_t *fb, int y, const pk_apt_freq_item_t *f)
{
    if (y <= APTD_LIST_TOP - APTD_FREQ_H || y >= PK_DISPLAY_H) return;

    const char *tag = pk_apt_service_tag(f->service);
    const int by = y + (APTD_FREQ_H - APTD_BADGE_H) / 2;
    pk_pfd_fill_round_rect(fb, APTD_PAD, by, APTD_PAD + APTD_BADGE_W,
                           by + APTD_BADGE_H, APTD_BADGE_H / 2,
                           col_freq_badge(f->service));
    {
        const int tw = pk_aa_text_width(tag, PK_AA_XS);
        const uint16_t badge_fg = pk_ui_theme_is_day() ? pk_rgb565(255, 255, 255)
                                                       : pk_rgb565(10, 14, 20);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                   APTD_PAD + (APTD_BADGE_W - tw) / 2,
                   by + (APTD_BADGE_H - PK_AA_XS_H) / 2, tag,
                   badge_fg, PK_AA_XS);
    }

    char mhz[16];
    pk_apt_format_freq(mhz, sizeof(mhz), f->freq_khz);
    const int fw = pk_aa_text_width(mhz, PK_AA_M);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, APTD_R - fw,
               y + (APTD_FREQ_H - PK_AA_M_H) / 2, mhz, col_txt(), PK_AA_M);

    /* 呼号夹在徽章与频率之间，**按剩余宽度截**：一条 "GUANGZHOU APPROACH
     * SECTOR 3" 顶上去会盖住频率数字，而频率是这一行唯一不能读错的东西。 */
    if (f->callsign[0]) {
        const int avail = (APTD_R - fw - 16) - APTD_TEXT_X;
        char cs[PK_APT_DETAIL_CALL_MAX];
        snprintf(cs, sizeof(cs), "%s", f->callsign);
        while (cs[0] && pk_aa_text_width(cs, PK_AA_S) > avail)
            cs[strlen(cs) - 1] = '\0';
        if (cs[0])
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, APTD_TEXT_X,
                       y + (APTD_FREQ_H - PK_AA_S_H) / 2, cs, col_sub(),
                       PK_AA_S);
    }

    pk_pfd_fill_rect(fb, APTD_PAD, y + APTD_FREQ_H - 1, APTD_R,
                     y + APTD_FREQ_H, col_line());
}

static void draw_airband_player(uint16_t *fb)
{
    pk_airband_control_status_t ctl = {0};
    pk_airband_state_t state = {0};
    const bool have_ctl = pk_airband_control_get(&ctl);
    const bool have_state = pk_airband_get(&state);
    const uint32_t hz = have_ctl ? ctl.requested_hz
                                 : have_state ? state.frequency_hz : 0;
    const uint32_t display_khz = have_ctl && ctl.requested_channel_khz != 0
                                     ? ctl.requested_channel_khz
                                     : hz / 1000u;

    const pk_theme_t th = pk_ui_theme_current();
    pk_pfd_fill_rect(fb, 0, APTD_PLAYER_TOP, PK_DISPLAY_W, PK_DISPLAY_H,
                     th.topbar);
    pk_pfd_fill_rect(fb, 0, APTD_PLAYER_TOP, PK_DISPLAY_W,
                     APTD_PLAYER_TOP + 1, th.accent);

    char label[40];
    if (hz != 0) {
        snprintf(label, sizeof(label), "%s %lu.%03lu",
                 TXT_AIRBAND, (unsigned long)(display_khz / 1000u),
                 (unsigned long)(display_khz % 1000u));
    } else {
        snprintf(label, sizeof(label), "%s ---.---", TXT_AIRBAND);
    }
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, APTD_PAD,
               APTD_PLAYER_TOP + 14, label, th.text, PK_AA_S);

    const char *status = !have_state || !state.online
                           ? pk_i18n_text(PK_TR_AIRBAND_RF_OFFLINE)
                       : !state.speaker_online ? TXT_SPK_OFFLINE
                       : have_ctl && ctl.speaker_muted ? TXT_MUTED
                       : state.squelch_enabled && !state.squelch_open
                             ? TXT_SQL_CLOSED : TXT_PLAYING;
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, 260,
               APTD_PLAYER_TOP + 15, status,
               have_state && state.speaker_online ? th.accent : th.amber,
               PK_AA_XS);

    const bool muted = have_ctl && ctl.speaker_muted;
    draw_button(fb, APTD_MUTE_X0, APTD_PLAYER_TOP + 5,
                APTD_MUTE_X1 - APTD_MUTE_X0, 38, TXT_MUTED,
                muted ? th.accent_bg : th.surface,
                muted ? th.accent : th.text, PK_AA_XS);
    draw_button(fb, APTD_VOL_DEC_X0, APTD_PLAYER_TOP + 5,
                APTD_VOL_DEC_X1 - APTD_VOL_DEC_X0, 38, "-",
                th.surface, th.text, PK_AA_M);
    snprintf(label, sizeof(label), "%s %u", TXT_VOLUME,
             have_ctl ? (unsigned)ctl.speaker_volume : 0u);
    const int vw = pk_aa_text_width(label, PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
               APTD_VOL_DEC_X1 + (APTD_VOL_INC_X0 - APTD_VOL_DEC_X1 - vw) / 2,
               APTD_PLAYER_TOP + 15, label, th.text, PK_AA_XS);
    draw_button(fb, APTD_VOL_INC_X0, APTD_PLAYER_TOP + 5,
                APTD_VOL_INC_X1 - APTD_VOL_INC_X0, 38, "+",
                th.surface, th.text, PK_AA_M);
}

#endif /* !PK_APTD_V5_UI */

#ifdef PK_APTD_V5_UI

/* ═══════════════════════════════════════════════════════════════════
 * V5 机场简报双栏页（800×480）
 *   顶栏 (0..48):    [< 返回]  ZGSZ SZX          [侧风工具] [在地图显示]
 *   左卡 (12..342):  机场全称/城市/经纬度/状态胶囊 + 交互式跑道构型罗盘图
 *                    + 选中跑道摘要 + [侧风计算] [密度高度] 快捷入口
 *   右卡 (352..788): [频率(N)] [跑道(N)] 双标签 + 惯性滚动卡片列表
 *   底栏 (432..480): 航空电台快捷控制栏（点击频点直达电台页）
 * ═══════════════════════════════════════════════════════════════════ */

#define V5_CARD_Y0     56
#define V5_CARD_Y1     424
#define V5_L_X0        12
#define V5_L_X1        342
#define V5_R_X0        352
#define V5_R_X1        788

#define V5_DIAG_X0     24
#define V5_DIAG_X1     330
#define V5_DIAG_Y0     148
#define V5_DIAG_Y1     342

#define V5_ACT_Y0      374
#define V5_ACT_Y1      414
#define V5_ACT_XW_X0   24
#define V5_ACT_XW_X1   173
#define V5_ACT_DA_X0   181
#define V5_ACT_DA_X1   330

#define V5_TAB_Y0      64
#define V5_TAB_Y1      102
#define V5_TAB0_X0     364
#define V5_TAB0_X1     566
#define V5_TAB1_X0     574
#define V5_TAB1_X1     776

#define V5_LIST_Y0     108
#define V5_LIST_Y1     418
#define V5_LIST_H      (V5_LIST_Y1 - V5_LIST_Y0)  /* 310 */
#define V5_ROW_X0      364
#define V5_ROW_X1      774
#define V5_FREQ_ROW_H  52
#define V5_RWY_ROW_H   66
#define V5_RWY_XW_X0   696
#define V5_RWY_XW_X1   766

#define V5_TOP_TOOL_X0 492
#define V5_TOP_TOOL_X1 616
#define V5_TOP_MAP_X0  626
#define V5_TOP_MAP_X1  788

static bool v5_is_zh(void) { return pk_i18n_get_lang() == PK_LANG_ZH; }

static void v5_trunc_fit(const char *src, char *dst, size_t cap,
                         pk_aa_size_t sz, int max_px)
{
    if (!dst || cap == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    snprintf(dst, cap, "%s", src);
    if (pk_aa_text_width(dst, sz) <= max_px) return;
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

static int v5_selected_rwy_index(void)
{
    if (s_d.n_rwy <= 0) return -1;
    if (s_d.n_pairs > 0) {
        int p = s_v5_sel_pair;
        if (p < 0 || p >= s_d.n_pairs) p = 0;
        const pk_apt_rwy_pair_t *pr = &s_d.pairs[p];
        if (s_v5_sel_end == 1 && pr->idx_b >= 0 && pr->idx_b < s_d.n_rwy)
            return pr->idx_b;
        if (pr->idx_a >= 0 && pr->idx_a < s_d.n_rwy)
            return pr->idx_a;
    }
    return 0;
}

static uint32_t v5_current_tuned_khz(void)
{
    pk_airband_control_status_t ctl = {0};
    pk_airband_state_t st = {0};
    if (pk_airband_control_get(&ctl)) {
        if (ctl.requested_channel_khz != 0) return ctl.requested_channel_khz;
        if (ctl.requested_hz != 0) return ctl.requested_hz / 1000u;
    }
    if (pk_airband_get(&st) && st.frequency_hz != 0) {
        return st.frequency_hz / 1000u;
    }
    return 0;
}

static uint16_t v5_freq_badge_col(uint8_t service, const pk_theme_t *th)
{
    switch (service) {
    case SVC_TWR: case SVC_GND: case SVC_CD: case SVC_APP: case SVC_DEP:
    case SVC_CTAF: case SVC_UNICOM:
        return th->accent;
    case SVC_ATIS: case SVC_AWOS: case SVC_VOLMET:
        return th->amber;
    case SVC_EMERG:
        return th->red;
    default:
        return pk_rgb565(70, 84, 104);
    }
}

static int v5_draw_pill(uint16_t *fb, int x, int y, const char *txt,
                        uint16_t bg, uint16_t border, uint16_t fg)
{
    const int tw = pk_aa_text_width(txt, PK_AA_XS);
    const int w = tw + 12;
    const int h = 24;
    pk_pfd_fill_round_rect(fb, x, y, x + w, y + h, 12, bg);
    pk_gfx_draw_round_rect_border(fb, x, y, x + w, y + h, 12, 1, border);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x + 6,
               y + (h - PK_AA_XS_H) / 2, txt, fg, PK_AA_XS);
    return w;
}

static void v5_draw_btn(uint16_t *fb, int x0, int y0, int x1, int y1, int r,
                        const char *lbl, uint16_t bg, uint16_t border,
                        uint16_t fg, pk_aa_size_t sz)
{
    pk_pfd_fill_round_rect(fb, x0, y0, x1, y1, r, bg);
    pk_gfx_draw_round_rect_border(fb, x0, y0, x1, y1, r, 1, border);
    const int tw = pk_aa_text_width(lbl, sz);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
               x0 + ((x1 - x0) - tw) / 2,
               y0 + ((y1 - y0) - pk_aa_cell_h(sz)) / 2,
               lbl, fg, sz);
}

static void v5_draw_runway_diagram(uint16_t *fb, const pk_theme_t *th)
{
    const bool zh = v5_is_zh();
    pk_pfd_fill_round_rect(fb, V5_DIAG_X0, V5_DIAG_Y0, V5_DIAG_X1, V5_DIAG_Y1,
                           10, th->deep);
    pk_gfx_draw_round_rect_border(fb, V5_DIAG_X0, V5_DIAG_Y0, V5_DIAG_X1, V5_DIAG_Y1,
                                  10, 1, th->border);

    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, V5_DIAG_X0 + 10, V5_DIAG_Y0 + 6,
               zh ? "跑道构型" : "RWY DIAGRAM", th->muted, PK_AA_XS);
    if (s_d.n_pairs > 1 || (s_d.n_pairs == 1 && s_d.pairs[0].idx_b >= 0)) {
        const char *hint = zh ? "点击切换" : "TAP NEXT";
        const int hw = pk_aa_text_width(hint, PK_AA_XS);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, V5_DIAG_X1 - 10 - hw,
                   V5_DIAG_Y0 + 6, hint, th->accent, PK_AA_XS);
    }

    const float cx = (float)(V5_DIAG_X0 + V5_DIAG_X1) * 0.5f;
    const float cy = (float)(V5_DIAG_Y0 + V5_DIAG_Y1) * 0.5f + 5.0f;
    const float ring_r = 62.0f;

    /* Compass ring + 30 deg ticks */
    pk_pfd_draw_arc_aa(fb, cx, cy, ring_r, 0.0f, 360.0f, 1.2f, th->border);
    for (int deg = 0; deg < 360; deg += 30) {
        const float rad = (float)deg * 0.0174532925f;
        const float sn = sinf(rad), cs = cosf(rad);
        const bool card = (deg % 90 == 0);
        const float r0 = card ? (ring_r - 6.0f) : (ring_r - 3.5f);
        pk_pfd_draw_line_aa(fb,
                            cx + sn * r0, cy - cs * r0,
                            cx + sn * ring_r, cy - cs * ring_r,
                            card ? 1.6f : 1.0f,
                            (deg == 0) ? th->accent : th->border);
    }

    /* Cardinal letters outside ring */
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, (int)cx - PK_AA_XS_W / 2,
               (int)(cy - ring_r) - PK_AA_XS_H - 1, "N", th->accent, PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, (int)cx - PK_AA_XS_W / 2,
               (int)(cy + ring_r) + 2, "S", th->muted, PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
               (int)(cx - ring_r) - PK_AA_XS_W - 4,
               (int)cy - PK_AA_XS_H / 2, "W", th->muted, PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
               (int)(cx + ring_r) + 5,
               (int)cy - PK_AA_XS_H / 2, "E", th->muted, PK_AA_XS);

    /* Ownship approach direction chevron on compass rim (where ownship is relative to airport) */
    if (s_d.have_dist) {
        const float from_deg = fmodf((float)s_d.brg_deg + 180.0f, 360.0f);
        const float rad = from_deg * 0.0174532925f;
        const float sn = sinf(rad), cs = cosf(rad);
        const float px = -cs, py = -sn; /* perpendicular */
        const float tip_r = ring_r - 1.0f;
        const float base_r = ring_r + 9.0f;
        pk_pfd_draw_triangle(fb,
            (int)lroundf(cx + sn * tip_r),
            (int)lroundf(cy - cs * tip_r),
            (int)lroundf(cx + sn * base_r + px * 5.0f),
            (int)lroundf(cy - cs * base_r + py * 5.0f),
            (int)lroundf(cx + sn * base_r - px * 5.0f),
            (int)lroundf(cy - cs * base_r - py * 5.0f),
            th->green);
    }

    if (s_d.n_pairs == 0) {
        const char *msg = zh ? "无跑道数据" : "NO RUNWAYS";
        const int mw = pk_aa_text_width(msg, PK_AA_XS);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                   (int)cx - mw / 2, (int)cy - PK_AA_XS_H / 2,
                   msg, th->muted, PK_AA_XS);
        return;
    }

    /* Longest runway for proportional bar scaling */
    uint16_t max_len = 0;
    for (int i = 0; i < s_d.n_pairs; ++i) {
        if (s_d.pairs[i].length_ft > max_len) max_len = s_d.pairs[i].length_ft;
    }

    int sel = s_v5_sel_pair;
    if (sel < 0 || sel >= s_d.n_pairs) sel = 0;

    /* Two passes: unselected runways first, selected runway crisp on top */
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < s_d.n_pairs; ++i) {
            const bool is_sel = (i == sel);
            if ((pass == 0 && is_sel) || (pass == 1 && !is_sel)) continue;
            const pk_apt_rwy_pair_t *pr = &s_d.pairs[i];
            if (!pr->has_hdg) continue;

            const float rad = (float)pr->hdg_a_deg * 0.0174532925f;
            /* Runway axis vector pointing along hdg_a_deg (0 deg = up) */
            const float dx = sinf(rad);
            const float dy = -cosf(rad);
            /* Right-hand perpendicular vector when facing hdg_a_deg */
            const float nx = cosf(rad);
            const float ny = sinf(rad);

            float scale = 1.0f;
            if (max_len > 0 && pr->length_ft > 0) {
                scale = (float)pr->length_ft / (float)max_len;
                if (scale < 0.50f) scale = 0.50f;
            }
            const float half_len = 35.0f * scale;
            const float step = (pr->parallel_count <= 2) ? 18.0f
                             : (pr->parallel_count == 3) ? 14.0f : 11.0f;
            const float lat_off = ((float)pr->parallel_slot -
                                   (float)(pr->parallel_count - 1) * 0.5f) * step;

            const float rcx = cx + nx * lat_off;
            const float rcy = cy + ny * lat_off;
            /* Threshold A sits at the approach end (opposite of hdg_a),
             * threshold B sits at the departure end (+hdg_a). */
            const float ax = rcx - dx * half_len;
            const float ay = rcy - dy * half_len;
            const float bx = rcx + dx * half_len;
            const float by = rcy + dy * half_len;

            if (!is_sel) {
                pk_pfd_draw_line_aa(fb, ax, ay, bx, by, 6.0f, th->border);
                pk_pfd_draw_line_aa(fb, ax, ay, bx, by, 3.0f, th->surface2);
            } else {
                pk_pfd_draw_line_aa(fb, ax, ay, bx, by, 9.5f, th->accent);
                /* Crisp dashed centerline inside selected runway */
                const uint16_t cl_col = pk_ui_theme_is_day()
                    ? pk_rgb565(0xFF, 0xFF, 0xFF) : pk_rgb565(0x0B, 0x12, 0x1E);
                for (int d = -2; d <= 2; ++d) {
                    const float t0 = (float)d * 0.30f - 0.08f;
                    const float t1 = (float)d * 0.30f + 0.08f;
                    pk_pfd_draw_line_aa(fb,
                        rcx + dx * (half_len * t0), rcy + dy * (half_len * t0),
                        rcx + dx * (half_len * t1), rcy + dy * (half_len * t1),
                        1.4f, cl_col);
                }
                /* Highlight active threshold direction dot */
                const float hx = (s_v5_sel_end == 1 && pr->idx_b >= 0) ? bx : ax;
                const float hy = (s_v5_sel_end == 1 && pr->idx_b >= 0) ? by : ay;
                pk_pfd_fill_round_rect(fb, (int)hx - 3, (int)hy - 3,
                                       (int)hx + 4, (int)hy + 4, 3, th->amber);

                /* Threshold designator labels outside tips */
                const char *da = s_d.rwy[pr->idx_a].desig;
                if (da[0]) {
                    const int tw = pk_aa_text_width(da, PK_AA_XS);
                    int lx = (int)lroundf(ax - dx * 12.0f) - tw / 2;
                    int ly = (int)lroundf(ay - dy * 12.0f) - PK_AA_XS_H / 2;
                    if (lx < V5_DIAG_X0 + 4) lx = V5_DIAG_X0 + 4;
                    if (lx + tw > V5_DIAG_X1 - 4) lx = V5_DIAG_X1 - 4 - tw;
                    if (ly < V5_DIAG_Y0 + 22) ly = V5_DIAG_Y0 + 22;
                    if (ly + PK_AA_XS_H > V5_DIAG_Y1 - 2) ly = V5_DIAG_Y1 - 2 - PK_AA_XS_H;
                    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, lx, ly, da,
                               (s_v5_sel_end == 0) ? th->amber : th->text, PK_AA_XS);
                }
                if (pr->idx_b >= 0 && s_d.rwy[pr->idx_b].desig[0]) {
                    const char *db = s_d.rwy[pr->idx_b].desig;
                    const int tw = pk_aa_text_width(db, PK_AA_XS);
                    int lx = (int)lroundf(bx + dx * 12.0f) - tw / 2;
                    int ly = (int)lroundf(by + dy * 12.0f) - PK_AA_XS_H / 2;
                    if (lx < V5_DIAG_X0 + 4) lx = V5_DIAG_X0 + 4;
                    if (lx + tw > V5_DIAG_X1 - 4) lx = V5_DIAG_X1 - 4 - tw;
                    if (ly < V5_DIAG_Y0 + 22) ly = V5_DIAG_Y0 + 22;
                    if (ly + PK_AA_XS_H > V5_DIAG_Y1 - 2) ly = V5_DIAG_Y1 - 2 - PK_AA_XS_H;
                    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, lx, ly, db,
                               (s_v5_sel_end == 1) ? th->amber : th->text, PK_AA_XS);
                }
            }
        }
    }
}

static void v5_draw_left_card(uint16_t *fb, const pk_theme_t *th)
{
    const bool zh = v5_is_zh();
    pk_pfd_fill_round_rect(fb, V5_L_X0, V5_CARD_Y0, V5_L_X1, V5_CARD_Y1,
                           12, th->surface);
    pk_gfx_draw_round_rect_border(fb, V5_L_X0, V5_CARD_Y0, V5_L_X1, V5_CARD_Y1,
                                  12, 1, th->border);

    /* Full airport name */
    if (s_d.name[0]) {
        char nfit[PK_APT_DETAIL_NAME_MAX];
        v5_trunc_fit(s_d.name, nfit, sizeof(nfit), PK_AA_S, 304);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, V5_DIAG_X0, 66,
                   nfit, th->text, PK_AA_S);
    }

    /* City / Country (left) + Compact Aviation Coordinates (right, never truncated) */
    {
        const char ns = (s_d.lat < 0.0) ? 'S' : 'N';
        const char ew = (s_d.lon < 0.0) ? 'W' : 'E';
        double alat = (s_d.lat < 0.0) ? -s_d.lat : s_d.lat;
        double alon = (s_d.lon < 0.0) ? -s_d.lon : s_d.lon;
        if (alat > 90.0) alat = 90.0;
        if (alon > 180.0) alon = 180.0;
        unsigned long lat2 = (unsigned long)(alat * 100.0 + 0.5);
        unsigned long lon2 = (unsigned long)(alon * 100.0 + 0.5);
        char cstr[36];
        snprintf(cstr, sizeof(cstr), "%lu.%02lu°%c %lu.%02lu°%c",
                 lat2 / 100ul, lat2 % 100ul, ns,
                 lon2 / 100ul, lon2 % 100ul, ew);
        const int cw = pk_aa_text_width(cstr, PK_AA_XS);
        const int cx_r = V5_DIAG_X1 - cw;
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, cx_r, 91,
                   cstr, th->muted, PK_AA_XS);

        char loc[72], lfit[72];
        if (s_d.city[0] && s_d.country[0]) {
            snprintf(loc, sizeof(loc), "%s %s", s_d.city, s_d.country);
        } else if (s_d.city[0] || s_d.country[0]) {
            snprintf(loc, sizeof(loc), "%s", s_d.city[0] ? s_d.city : s_d.country);
        } else {
            loc[0] = '\0';
        }
        if (loc[0] && cx_r - V5_DIAG_X0 > 32) {
            v5_trunc_fit(loc, lfit, sizeof(lfit), PK_AA_XS, (cx_r - 8) - V5_DIAG_X0);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, V5_DIAG_X0, 91,
                       lfit, th->muted, PK_AA_XS);
        }
    }

    /* 3 compact KPI pills: Elevation · Control · Distance/Bearing */
    {
        int px = V5_DIAG_X0;
        const int py = 115;
        char b[32];
        snprintf(b, sizeof(b), "%s %dft", TXT_ELEV, (int)s_d.elev_ft);
        px += v5_draw_pill(fb, px, py, b, th->surface2, th->border, th->text) + 6;

        const char *ct = zh
            ? ((s_d.ctrl == 2) ? TXT_CTRL : (s_d.ctrl == 1) ? TXT_UNCTRL : TXT_CTRL_UNK)
            : ((s_d.ctrl == 2) ? "CTRL"   : (s_d.ctrl == 1) ? "UNCTRL"   : "UNK");
        const uint16_t cbg = (s_d.ctrl == 2) ? th->accent_bg : th->surface2;
        const uint16_t cbd = (s_d.ctrl == 2) ? th->accent : th->border;
        const uint16_t cfg = (s_d.ctrl == 2) ? th->accent : th->muted;
        px += v5_draw_pill(fb, px, py, ct, cbg, cbd, cfg) + 6;

        if (s_d.have_dist) {
            int nm10 = (int)(s_d.dist_nm * 10.0 + 0.5);
            int brg = ((int)(s_d.brg_deg + 0.5) % 360 + 360) % 360;
            snprintf(b, sizeof(b), "%d.%dNM %03d°", nm10 / 10, nm10 % 10, brg);
            if (px + pk_aa_text_width(b, PK_AA_XS) + 12 <= V5_DIAG_X1 + 4) {
                v5_draw_pill(fb, px, py, b, th->surface2, th->border, th->green);
            }
        }
    }

    /* Interactive Runway Geometry Compass Diagram */
    v5_draw_runway_diagram(fb, th);

    /* Selected runway headline summary (compact so all fields fit without truncation) */
    {
        char sum[72], sfit[72];
        const int ri = v5_selected_rwy_index();
        if (ri >= 0 && ri < s_d.n_rwy) {
            const pk_apt_rwy_item_t *r = &s_d.rwy[ri];
            const char *surf = pk_apt_surface_tag(r->surface);
            int hdg = 0;
            const bool hh = pk_apt_rwy_effective_hdg(r, &hdg);
            if (r->length_ft && r->width_ft && hh) {
                snprintf(sum, sizeof(sum), "%s  %ux%uft  %03d°%s%s",
                         r->desig, (unsigned)r->length_ft, (unsigned)r->width_ft,
                         hdg, surf ? "  " : "", surf ? surf : "");
            } else if (r->length_ft && hh) {
                snprintf(sum, sizeof(sum), "%s  %uft  %03d°%s%s",
                         r->desig, (unsigned)r->length_ft, hdg,
                         surf ? "  " : "", surf ? surf : "");
            } else if (hh) {
                snprintf(sum, sizeof(sum), "RWY %s  MAG %03d°%s%s",
                         r->desig, hdg, surf ? "  " : "", surf ? surf : "");
            } else {
                snprintf(sum, sizeof(sum), "RWY %s%s%s",
                         r->desig[0] ? r->desig : "--",
                         surf ? "  " : "", surf ? surf : "");
            }
        } else {
            snprintf(sum, sizeof(sum), "%s %dft", TXT_ELEV, (int)s_d.elev_ft);
        }
        v5_trunc_fit(sum, sfit, sizeof(sfit), PK_AA_XS, 306);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, V5_DIAG_X0, 350,
                   sfit, th->text, PK_AA_XS);
    }

    /* 1-tap E6B Tools launch buttons: Crosswind + Density Altitude */
    v5_draw_btn(fb, V5_ACT_XW_X0, V5_ACT_Y0, V5_ACT_XW_X1, V5_ACT_Y1, 9,
                zh ? "侧风计算" : "CROSSWIND",
                th->accent_bg, th->accent, th->accent, PK_AA_S);
    v5_draw_btn(fb, V5_ACT_DA_X0, V5_ACT_Y0, V5_ACT_DA_X1, V5_ACT_Y1, 9,
                zh ? "密度高度" : "DENSITY ALT",
                th->surface2, th->border, th->text, PK_AA_S);
}

static void v5_draw_freq_row(uint16_t *fb, const pk_theme_t *th, int y,
                             const pk_apt_freq_item_t *f, uint32_t tuned_khz)
{
    if (y <= V5_LIST_Y0 - V5_FREQ_ROW_H || y >= V5_LIST_Y1) return;
    const bool zh = v5_is_zh();
    const bool is_tuned = (tuned_khz != 0 && f->freq_khz == tuned_khz);
    uint32_t dummy_hz = 0;
    const bool tunable = pk_apt_airband_frequency_hz(f->freq_khz, &dummy_hz);

    const int ry0 = y + 3;
    const int ry1 = y + V5_FREQ_ROW_H - 3;
    if (is_tuned) {
        pk_gfx_draw_accent_card(fb, V5_ROW_X0, ry0, V5_ROW_X1, ry1, 9, 5,
                                th->accent, th->accent_bg, th->accent);
    } else {
        pk_pfd_fill_round_rect(fb, V5_ROW_X0, ry0, V5_ROW_X1, ry1, 9, th->surface2);
        pk_gfx_draw_round_rect_border(fb, V5_ROW_X0, ry0, V5_ROW_X1, ry1, 9, 1, th->border);
    }

    /* Service tag pill */
    const char *tag = pk_apt_service_tag(f->service);
    const int bx = V5_ROW_X0 + (is_tuned ? 12 : 10);
    const int bw = 68, bh = 26;
    const int by = ry0 + ((ry1 - ry0) - bh) / 2;
    pk_pfd_fill_round_rect(fb, bx, by, bx + bw, by + bh, bh / 2,
                           v5_freq_badge_col(f->service, th));
    {
        const int tw = pk_aa_text_width(tag, PK_AA_XS);
        const uint16_t bfg = pk_ui_theme_is_day()
            ? pk_rgb565(255, 255, 255) : pk_rgb565(10, 14, 20);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                   bx + (bw - tw) / 2, by + (bh - PK_AA_XS_H) / 2,
                   tag, bfg, PK_AA_XS);
    }

    /* Right-aligned frequency */
    char mhz[16];
    pk_apt_format_freq(mhz, sizeof(mhz), f->freq_khz);
    const int fw = pk_aa_text_width(mhz, PK_AA_M);
    const int fx = V5_ROW_X1 - 12 - fw;
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, fx,
               ry0 + ((ry1 - ry0) - PK_AA_M_H) / 2, mhz,
               is_tuned ? th->accent : (tunable ? th->text : th->muted), PK_AA_M);

    /* Tuned micro badge left of frequency when active */
    int right_lim = fx - 10;
    if (is_tuned) {
        const char *live = zh ? "当前" : "LIVE";
        const int lw = pk_aa_text_width(live, PK_AA_XS);
        const int lx = fx - 10 - lw;
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, lx,
                   ry0 + ((ry1 - ry0) - PK_AA_XS_H) / 2, live,
                   th->green, PK_AA_XS);
        right_lim = lx - 8;
    }

    /* Callsign cleanly truncated (XS gives room for full tower/approach names) */
    if (f->callsign[0]) {
        const int tx = bx + bw + 10;
        if (right_lim > tx + 16) {
            char cs[PK_APT_DETAIL_CALL_MAX];
            v5_trunc_fit(f->callsign, cs, sizeof(cs), PK_AA_XS, right_lim - tx);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, tx,
                       ry0 + ((ry1 - ry0) - PK_AA_XS_H) / 2, cs,
                       is_tuned ? th->text : th->muted, PK_AA_XS);
        }
    }
}

static void v5_draw_rwy_row(uint16_t *fb, const pk_theme_t *th, int y,
                            int rwy_idx, const pk_apt_rwy_item_t *r)
{
    if (y <= V5_LIST_Y0 - V5_RWY_ROW_H || y >= V5_LIST_Y1) return;
    const bool zh = v5_is_zh();
    const int sel_ri = v5_selected_rwy_index();
    const bool is_sel = (rwy_idx == sel_ri);

    const int ry0 = y + 3;
    const int ry1 = y + V5_RWY_ROW_H - 3;
    if (is_sel) {
        pk_gfx_draw_accent_card(fb, V5_ROW_X0, ry0, V5_ROW_X1, ry1, 9, 5,
                                th->accent, th->accent_bg, th->accent);
    } else {
        pk_pfd_fill_round_rect(fb, V5_ROW_X0, ry0, V5_ROW_X1, ry1, 9, th->surface2);
        pk_gfx_draw_round_rect_border(fb, V5_ROW_X0, ry0, V5_ROW_X1, ry1, 9, 1, th->border);
    }

    /* Left bold designator */
    const int dx = V5_ROW_X0 + (is_sel ? 14 : 12);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, dx,
               ry0 + ((ry1 - ry0) - PK_AA_M_H) / 2,
               r->desig[0] ? r->desig : "--",
               is_sel ? th->accent : th->text, PK_AA_M);

    /* Middle specs (2 lines: dimensions on top, surface / MAG / THR below) */
    const int mx = V5_ROW_X0 + 82;
    {
        char dim[40];
        if (r->length_ft && r->width_ft) {
            snprintf(dim, sizeof(dim), "%u x %u ft",
                     (unsigned)r->length_ft, (unsigned)r->width_ft);
        } else if (r->length_ft) {
            snprintf(dim, sizeof(dim), "%u ft", (unsigned)r->length_ft);
        } else {
            snprintf(dim, sizeof(dim), "---");
        }
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, mx, ry0 + 9,
                   dim, th->text, PK_AA_S);
    }

    {
        int sx = mx;
        const int sy = ry0 + 35;
        const char *surf = pk_apt_surface_tag(r->surface);
        if (surf) {
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, sx, sy, surf, th->muted, PK_AA_XS);
            sx += pk_aa_text_width(surf, PK_AA_XS) + 12;
        }
        int mag = 0;
        if (pk_apt_rwy_bearing_deg(r, &mag)) {
            char b[16];
            snprintf(b, sizeof(b), "MAG %03d°", mag);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, sx, sy, b, th->muted, PK_AA_XS);
            sx += pk_aa_text_width(b, PK_AA_XS) + 12;
        }
        if (r->has_coord) {
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, sx, sy, "THR", th->amber, PK_AA_XS);
        }
    }

    /* Right inline Crosswind quick-launch pill */
    v5_draw_btn(fb, V5_RWY_XW_X0, ry0 + 12, V5_RWY_XW_X1, ry1 - 12, 7,
                zh ? "侧风" : "XWIND",
                is_sel ? th->surface : th->accent_bg,
                th->accent, th->accent, PK_AA_XS);
}

static void v5_draw_right_card(uint16_t *fb, const pk_theme_t *th)
{
    const bool zh = v5_is_zh();
    pk_pfd_fill_round_rect(fb, V5_R_X0, V5_CARD_Y0, V5_R_X1, V5_CARD_Y1,
                           12, th->surface);

    const uint32_t tuned_khz = v5_current_tuned_khz();
    int y = V5_LIST_Y0 - s_scroll;
    if (s_v5_tab == 0) {
        if (s_d.n_freq == 0) {
            const int tw = pk_aa_text_width(TXT_NO_FREQ, PK_AA_S);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                       (V5_R_X0 + V5_R_X1 - tw) / 2, V5_LIST_Y0 + 120,
                       TXT_NO_FREQ, th->muted, PK_AA_S);
            y += 64;
        } else {
            for (int i = 0; i < s_d.n_freq; ++i) {
                v5_draw_freq_row(fb, th, y, &s_d.freq[i], tuned_khz);
                y += V5_FREQ_ROW_H;
            }
        }
    } else {
        if (s_d.n_rwy == 0) {
            const int tw = pk_aa_text_width(TXT_NO_RWY, PK_AA_S);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                       (V5_R_X0 + V5_R_X1 - tw) / 2, V5_LIST_Y0 + 120,
                       TXT_NO_RWY, th->muted, PK_AA_S);
            y += 64;
        } else {
            for (int i = 0; i < s_d.n_rwy; ++i) {
                v5_draw_rwy_row(fb, th, y, i, &s_d.rwy[i]);
                y += V5_RWY_ROW_H;
            }
        }
    }
    s_content_h = y + s_scroll - V5_LIST_Y0;

    /* Mask scrolled overflow cleanly above & below list viewport */
    pk_pfd_fill_rect(fb, V5_R_X0, APTD_HDR_H, V5_R_X1, V5_CARD_Y0, th->bg);
    pk_pfd_fill_rect(fb, V5_R_X0, V5_LIST_Y1, V5_R_X1, APTD_PLAYER_TOP, th->bg);
    pk_pfd_fill_round_rect(fb, V5_R_X0, V5_CARD_Y0, V5_R_X1, V5_LIST_Y0 + 4, 12, th->surface);
    pk_pfd_fill_rect(fb, V5_R_X0 + 1, V5_LIST_Y0 - 1, V5_R_X1 - 1, V5_LIST_Y0, th->border);
    pk_pfd_fill_round_rect(fb, V5_R_X0, V5_LIST_Y1 - 6, V5_R_X1, V5_CARD_Y1, 12, th->surface);
    pk_pfd_fill_rect(fb, V5_R_X0 + 1, V5_LIST_Y1 - 6, V5_R_X1 - 1, V5_LIST_Y1, th->surface);
    pk_gfx_draw_round_rect_border(fb, V5_R_X0, V5_CARD_Y0, V5_R_X1, V5_CARD_Y1,
                                  12, 1, th->border);

    /* Right card tab bar: Frequencies | Runways */
    char t0[24], t1[24];
    snprintf(t0, sizeof(t0), zh ? "频率 (%d)" : "FREQ (%d)", s_d.n_freq);
    snprintf(t1, sizeof(t1), zh ? "跑道 (%d)" : "RWY (%d)", s_d.n_rwy);
    v5_draw_btn(fb, V5_TAB0_X0, V5_TAB_Y0, V5_TAB0_X1, V5_TAB_Y1, 9, t0,
                (s_v5_tab == 0) ? th->accent_bg : th->surface2,
                (s_v5_tab == 0) ? th->accent : th->border,
                (s_v5_tab == 0) ? th->accent : th->muted, PK_AA_S);
    v5_draw_btn(fb, V5_TAB1_X0, V5_TAB_Y0, V5_TAB1_X1, V5_TAB_Y1, 9, t1,
                (s_v5_tab == 1) ? th->accent_bg : th->surface2,
                (s_v5_tab == 1) ? th->accent : th->border,
                (s_v5_tab == 1) ? th->accent : th->muted, PK_AA_S);

    /* Thin right-edge scrollbar inside right card */
    if (s_content_h > V5_LIST_H) {
        const int tx = V5_R_X1 - 7;
        const int track_y0 = V5_LIST_Y0 + 4;
        const int track_h = V5_LIST_H - 8;
        int bar_h = track_h * V5_LIST_H / s_content_h;
        if (bar_h < 22) bar_h = 22;
        const int max_s = s_content_h - V5_LIST_H;
        const int cs = s_scroll < 0 ? 0 : (s_scroll > max_s ? max_s : s_scroll);
        const int bar_y = track_y0 + cs * (track_h - bar_h) / max_s;
        pk_pfd_fill_rect(fb, tx, track_y0, tx + 3, track_y0 + track_h, th->surface2);
        pk_pfd_fill_rect(fb, tx, bar_y, tx + 3, bar_y + bar_h, th->muted);
    }
}

static void v5_draw_airband_bar(uint16_t *fb, const pk_theme_t *th)
{
    pk_airband_control_status_t ctl = {0};
    pk_airband_state_t state = {0};
    const bool have_ctl = pk_airband_control_get(&ctl);
    const bool have_state = pk_airband_get(&state);
    const uint32_t hz = have_ctl ? ctl.requested_hz
                                 : have_state ? state.frequency_hz : 0;
    const uint32_t display_khz = have_ctl && ctl.requested_channel_khz != 0
                                     ? ctl.requested_channel_khz
                                     : hz / 1000u;

    pk_pfd_fill_rect(fb, 0, APTD_PLAYER_TOP, PK_DISPLAY_W, PK_DISPLAY_H, th->topbar);
    pk_pfd_fill_rect(fb, 0, APTD_PLAYER_TOP, PK_DISPLAY_W, APTD_PLAYER_TOP + 1, th->border);

    /* Left clickable Airband pill -> opens full Radio page */
    char label[44];
    if (hz != 0) {
        snprintf(label, sizeof(label), "%s %lu.%03lu >",
                 TXT_AIRBAND, (unsigned long)(display_khz / 1000u),
                 (unsigned long)(display_khz % 1000u));
    } else {
        snprintf(label, sizeof(label), "%s ---.--- >", TXT_AIRBAND);
    }
    v5_draw_btn(fb, 12, APTD_PLAYER_TOP + 5, 252, PK_DISPLAY_H - 5, 8,
                label, th->surface, th->border, th->text, PK_AA_S);

    const char *status = !have_state || !state.online
                           ? pk_i18n_text(PK_TR_AIRBAND_RF_OFFLINE)
                       : !state.speaker_online ? TXT_SPK_OFFLINE
                       : have_ctl && ctl.speaker_muted ? TXT_MUTED
                       : state.squelch_enabled && !state.squelch_open
                             ? TXT_SQL_CLOSED : TXT_PLAYING;
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, 264,
               APTD_PLAYER_TOP + (APTD_PLAYER_H - PK_AA_XS_H) / 2, status,
               have_state && state.speaker_online ? th->accent : th->amber,
               PK_AA_XS);

    const bool muted = have_ctl && ctl.speaker_muted;
    draw_button(fb, APTD_MUTE_X0, APTD_PLAYER_TOP + 5,
                APTD_MUTE_X1 - APTD_MUTE_X0, 38, TXT_MUTED,
                muted ? th->accent_bg : th->surface,
                muted ? th->accent : th->text, PK_AA_XS);
    draw_button(fb, APTD_VOL_DEC_X0, APTD_PLAYER_TOP + 5,
                APTD_VOL_DEC_X1 - APTD_VOL_DEC_X0, 38, "-",
                th->surface, th->text, PK_AA_M);
    snprintf(label, sizeof(label), "%s %u", TXT_VOLUME,
             have_ctl ? (unsigned)ctl.speaker_volume : 0u);
    const int vw = pk_aa_text_width(label, PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
               APTD_VOL_DEC_X1 + (APTD_VOL_INC_X0 - APTD_VOL_DEC_X1 - vw) / 2,
               APTD_PLAYER_TOP + (APTD_PLAYER_H - PK_AA_XS_H) / 2, label,
               th->text, PK_AA_XS);
    draw_button(fb, APTD_VOL_INC_X0, APTD_PLAYER_TOP + 5,
                APTD_VOL_INC_X1 - APTD_VOL_INC_X0, 38, "+",
                th->surface, th->text, PK_AA_M);
}

static void v5_goto_tools(bool open_perf, int explicit_rwy_idx)
{
    int ri = (explicit_rwy_idx >= 0 && explicit_rwy_idx < s_d.n_rwy)
           ? explicit_rwy_idx : v5_selected_rwy_index();
    const char *desig = "";
    int hdg = 0;
    if (ri >= 0 && ri < s_d.n_rwy) {
        desig = s_d.rwy[ri].desig;
        (void)pk_apt_rwy_effective_hdg(&s_d.rwy[ri], &hdg);
    }
    pk_tools_page_preset_airport(s_d.apt_idx, desig, hdg, s_d.elev_ft, open_perf);
    pk_apt_detail_page_collapse();
    pk_search_page_collapse();
    pk_shell_navigate(PK_PAGE_TOOLS);
    pk_ui_fab_sync();
}

static void v5_goto_airband(void)
{
    pk_apt_detail_page_collapse();
    pk_search_page_collapse();
    pk_shell_navigate(PK_PAGE_AIRBAND);
    pk_ui_fab_sync();
}

static void v5_select_rwy_index(int rwy_idx)
{
    for (int i = 0; i < s_d.n_pairs; ++i) {
        if (s_d.pairs[i].idx_a == rwy_idx) {
            s_v5_sel_pair = i;
            s_v5_sel_end = 0;
            return;
        }
        if (s_d.pairs[i].idx_b == rwy_idx) {
            s_v5_sel_pair = i;
            s_v5_sel_end = 1;
            return;
        }
    }
}

void pk_apt_detail_page_render(uint16_t *fb)
{
    const pk_theme_t th = pk_ui_theme_current();
    const bool zh = v5_is_zh();
    const int prev_max = (s_content_h > V5_LIST_H) ? (s_content_h - V5_LIST_H) : 0;
    pk_scroll_step(&s_scroll_phy, prev_max, esp_timer_get_time());
    s_scroll = pk_scroll_pos_int(&s_scroll_phy);

    pk_pfd_fill_rect(fb, 0, 0, PK_DISPLAY_W, PK_DISPLAY_H, th.bg);

    if (!s_d.valid) {
        const int tw = pk_aa_text_width(TXT_UNAVAIL, PK_AA_M);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                   (PK_DISPLAY_W - tw) / 2, 220, TXT_UNAVAIL, th.amber, PK_AA_M);
        s_content_h = 0;
    } else {
        v5_draw_right_card(fb, &th);
        v5_draw_left_card(fb, &th);
    }

    v5_draw_airband_bar(fb, &th);

    /* Top bar drawn last */
    pk_pfd_fill_rect(fb, 0, 0, PK_DISPLAY_W, APTD_HDR_H, th.topbar);
    pk_pfd_fill_rect(fb, 0, APTD_HDR_H - 1, PK_DISPLAY_W, APTD_HDR_H, th.border);
    v5_draw_btn(fb, 12, 6, 114, 42, 9, TXT_BACK, th.surface, th.border, th.text, PK_AA_S);
    if (s_d.valid) {
        v5_draw_btn(fb, V5_TOP_TOOL_X0, 6, V5_TOP_TOOL_X1, 42, 9,
                    zh ? "侧风工具" : "XWIND/DA",
                    th.surface2, th.amber, th.amber, PK_AA_XS);
        v5_draw_btn(fb, V5_TOP_MAP_X0, 6, V5_TOP_MAP_X1, 42, 9,
                    TXT_SHOW_MAP, th.accent_bg, th.accent, th.accent, PK_AA_S);
    }

    {
        char title[24];
        if (s_d.icao[0] && s_d.iata[0])
            snprintf(title, sizeof(title), "%s  %s", s_d.icao, s_d.iata);
        else if (s_d.icao[0] || s_d.iata[0])
            snprintf(title, sizeof(title), "%s",
                     s_d.icao[0] ? s_d.icao : s_d.iata);
        else
            snprintf(title, sizeof(title), "----");
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, 130, PK_UI_TITLE_Y,
                   title, th.text, PK_UI_TITLE_SIZE);
    }
}

#else /* !PK_APTD_V5_UI (V4 / sim legacy layout preserved verbatim) */

void pk_apt_detail_page_render(uint16_t *fb)
{
    const int prev_max = (s_content_h > APTD_VIEW_H) ? (s_content_h - APTD_VIEW_H) : 0;
    pk_scroll_step(&s_scroll_phy, prev_max, esp_timer_get_time());
    s_scroll = pk_scroll_pos_int(&s_scroll_phy);

    pk_pfd_fill_rect(fb, 0, 0, PK_DISPLAY_W, PK_DISPLAY_H, col_bg());

    int y = APTD_LIST_TOP - s_scroll;

    if (!s_d.valid) {
        y += draw_empty(fb, y, TXT_UNAVAIL, col_amber());
    } else {
        y += draw_head(fb, y);

        y += draw_section(fb, y, TXT_SEC_RWY);
        if (s_d.n_rwy == 0) {
            y += draw_empty(fb, y, TXT_NO_RWY, col_dim());
        } else {
            for (int i = 0; i < s_d.n_rwy; ++i) {
                draw_rwy_row(fb, y, &s_d.rwy[i]);
                y += APTD_RWY_H;
            }
        }

        y += draw_section(fb, y, TXT_SEC_FREQ);
        if (s_d.n_freq == 0) {
            y += draw_empty(fb, y, TXT_NO_FREQ, col_dim());
        } else {
            for (int i = 0; i < s_d.n_freq; ++i) {
                draw_freq_row(fb, y, &s_d.freq[i]);
                y += APTD_FREQ_H;
            }
        }
    }

    s_content_h = y + s_scroll - APTD_LIST_TOP;

    /* 滚动条：贴右缘，只在超出一屏时出现（几何照 diag_page.c:656）。
     * 这一页**必须有**：ZGGG 是 96+28+10×56+28+63×44 = 3484 px 的内容，
     * 八屏多。 */
    const pk_theme_t th = pk_ui_theme_current();
    if (s_content_h > APTD_VIEW_H) {
        const int tx = PK_DISPLAY_W - 6;
        const int bar_h = APTD_VIEW_H * APTD_VIEW_H / s_content_h;
        const int max_s = s_content_h - APTD_VIEW_H;
        const int cs = s_scroll < 0 ? 0 : (s_scroll > max_s ? max_s : s_scroll);
        const int bar_y = APTD_LIST_TOP + cs * (APTD_VIEW_H - bar_h) / max_s;
        pk_pfd_fill_rect(fb, tx, APTD_LIST_TOP, tx + 3, APTD_PLAYER_TOP,
                         th.surface2);
        pk_pfd_fill_rect(fb, tx, bar_y, tx + 3, bar_y + bar_h,
                         th.muted);
    }

    draw_airband_player(fb);

    /* 顶栏最后画：内容从它底下滑过去，而不是压在上面。 */
    pk_pfd_fill_rect(fb, 0, 0, PK_DISPLAY_W, APTD_LIST_TOP, th.topbar);
    pk_pfd_fill_rect(fb, 0, APTD_LIST_TOP - 1, PK_DISPLAY_W, APTD_LIST_TOP, th.border);
    draw_button(fb, APTD_BACK_X0, APTD_BTN_Y0, APTD_BACK_W, APTD_BTN_H,
                TXT_BACK, th.surface, th.text, PK_AA_S);
    if (s_d.valid)
        draw_button(fb, APTD_MAP_X0, APTD_BTN_Y0, APTD_MAP_W, APTD_BTN_H,
                    TXT_SHOW_MAP, th.accent_bg, th.accent, PK_AA_S);

    {
        char title[24];
        if (s_d.icao[0] && s_d.iata[0])
            snprintf(title, sizeof(title), "%s  %s", s_d.icao, s_d.iata);
        else if (s_d.icao[0] || s_d.iata[0])
            snprintf(title, sizeof(title), "%s",
                     s_d.icao[0] ? s_d.icao : s_d.iata);
        else
            snprintf(title, sizeof(title), "----");
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                   APTD_BACK_X0 + APTD_BACK_W + 24, PK_UI_TITLE_Y, title,
                   th.text, PK_UI_TITLE_SIZE);
    }
}

#endif /* PK_APTD_V5_UI */

/* ═══════════════ 打开 / 关闭 / 触摸 ═════════════════════════════ */

#ifdef PK_SIM_BUILD
static void sim_setup_once(void);
#endif

void pk_apt_detail_page_open(uint32_t apt_idx, pk_apt_detail_from_t from)
{
    s_scroll      = 0;
    pk_scroll_reset(&s_scroll_phy, 0.0f);
    s_press_valid = false;
    s_moved       = false;
    s_from        = (uint8_t)from;
    load(apt_idx);
#ifdef PK_APTD_V5_UI
    s_v5_tab      = (s_d.n_freq > 0) ? 0 : (s_d.n_rwy > 0 ? 1 : 0);
    s_v5_sel_pair = 0;
    s_v5_sel_end  = 0;
    s_content_h   = 0;
#endif
    s_vis = (uint8_t)pk_sheet_next((pk_sheet_state_t)s_vis, PK_SHEET_EV_OPEN);
    /* 藏掉 FAB，理由与 search_page / keyboard_page 完全相同：本页铺满全屏、
     * 命中判定排在 LVGL 之前，FAB 留着就是"它自己点不动、又盖住底下的行"。
     * 出口写在屏上：页首的 BACK。s_vis 已经是 OPEN，sync 自己会算出"藏"。 */
    pk_ui_fab_sync();
#ifndef PK_SIM_BUILD
    ESP_LOGI(TAG, "open apt #%lu \"%s\": %d/%lu runways, %d/%lu freqs%s",
             (unsigned long)apt_idx, s_d.icao, s_d.n_rwy,
             (unsigned long)s_d.total_rwy, s_d.n_freq,
             (unsigned long)s_d.total_freq, s_d.valid ? "" : " (no data)");
#else
    sim_setup_once();
#endif
}

bool pk_apt_detail_page_active(void) { return s_vis == PK_SHEET_OPEN; }

bool pk_apt_detail_page_collapsed(void) { return s_vis == PK_SHEET_COLLAPSED; }

/* 收起：状态全留着，只是不再算活跃层。地图上那枚返回钮会把它拉回来。 */
void pk_apt_detail_page_collapse(void)
{
    s_vis = (uint8_t)pk_sheet_next((pk_sheet_state_t)s_vis, PK_SHEET_EV_COLLAPSE);
    s_press_valid = false;
    s_moved       = false;
    /* 不在这里 sync：collapse 通常与 search 的 collapse、set_mode 连着做，
     * 由那条动作收尾统一 sync 一次（goto_map / goto_item）。 */
}

void pk_apt_detail_page_restore(void)
{
    s_vis = (uint8_t)pk_sheet_next((pk_sheet_state_t)s_vis, PK_SHEET_EV_RESTORE);
    s_press_valid = false;
    s_moved       = false;
    /* 滚动位置**故意不重置**：用户翻到第 40 条频率、去地图看了一眼再回来，
     * 该停在他离开的地方。这正是 sheet 与"重新打开一页"的区别。 */
}

void pk_apt_detail_page_close(void)
{
    s_vis         = (uint8_t)pk_sheet_next((pk_sheet_state_t)s_vis,
                                           PK_SHEET_EV_CLOSE);
    s_press_valid = false;
    /*
     * 返回目标就在这一行里。
     *
     * 从搜索进来的话，搜索页从头到尾就没关过（模态层是"盖住"不是"切走"），
     * 分派次序一放开它就重新露出来——FAB 必须**继续藏着**，否则搜索页上会
     * 冒出一枚点不动的悬浮球。从地图进来的则要把 FAB 放回去。
     *
     * 2026-08-04：这一行原来手算成 `s_from == PK_APT_DETAIL_FROM_SEARCH`，
     * 改走 pk_ui_fab_sync()。opener 与"此刻谁还活着"两者在这里恰好等价，但
     * 另外三层各自手算的版本里有两处算错了（见 apt_detail_page.h 里
     * pk_ui_fab_hidden_for 的注释），把四处收成同一条判据比留一个"这里恰好
     * 对"的特例划算。
     */
    pk_ui_fab_sync();
}

/* 「在地图上显示」：把视口挪过去 + 落 PIN + 切到地图页 + **一路收起模态层**。
 *
 * 2026-08-04 起是「收起」而不是「关闭」（sheet 语义，见 apt_detail_page.h 的
 * pk_sheet_state_t）。用户去地图只是"看一眼"，看完多半要回来挑下一个。
 *
 * 收起的是**整叠**：详情与它底下的搜索一起收（搜索没开着时那一下是空操作）。
 * 地图上点返回钮时也整叠一起恢复，于是回到的是详情，再按 BACK 才回搜索——
 * **逐层返回**。为什么选逐层而不是一步回搜索：
 *   - 产品要求是「原来在哪里进来的，那就回哪里去」，从地图回来的上一层
 *     就是详情；
 *   - 详情页装的是跑道长度/道面/塔台频率，"去地图看了眼位置再回来核对跑道"
 *     是真实动作，一步跳回搜索会把它抹掉，而且用户没有别的路回到详情
 *     （回到搜索后要重新点那一条，反而更远）；
 *   - 代价是"挑下一个"多一次点击，但那一次点击落在详情页页首的 BACK 上，
 *     位置固定、不用找。
 * 直接从地图点机场符号进来的详情（搜索是 CLOSED）同样能被收起并恢复——
 * pk_sheet_next 保证没开过的搜索不会被"恢复"出来。
 *
 * 为什么必须显式 pk_ui_set_mode(PK_UI_MODE_MAP)（2026-08-04 修）
 * ------------------------------------------------------------
 * 这里原来写着"不必切 mode：这条链路的两个入口都只可能在 PK_UI_MODE_MAP 下
 * 发生"。那句话在写下的时候是真的——当时搜索页只有一个入口，就是地图页右侧
 * 那枚放大镜。dock 换成全屏导航网格之后（commit f560c8a），网格里多了一格
 * 「搜索」，而网格从**任何一页**都能用 FAB 叫出来。于是"底下那一页一定是
 * 地图"这个前提整体失效：在 PFD 上叫出网格 → 搜索 → 点一个机场 → 详情 →
 * 「在地图上显示」，视口和 PIN 都摆好了，模态层也关干净了，露出来的却是 PFD。
 * 用户看到的现象就是"点了在地图上显示，什么都没发生"。
 *
 * 修法只能是显式切页，不能是"让入口去保证 mode"：入口是会增加的（这次就是
 * 增加了一个），而这个动作的语义本来就是"我要去地图看这个点"——终态由动作
 * 自己负责，才不会每加一个入口就漏一次。
 */
static void goto_map(void)
{
    pk_map_page_set_pin(s_d.lat, s_d.lon,
                        s_d.icao[0] ? s_d.icao : s_d.iata);
    pk_map_page_goto(s_d.lat, s_d.lon, APTD_GOTO_ZOOM);
    pk_apt_detail_page_collapse();
    pk_search_page_collapse();       /* 没开着时是空操作，见 pk_sheet_next */
    pk_ui_set_mode(PK_UI_MODE_MAP);
    /* 收起态不算活跃层 → 这一下把 FAB 放出来，地图也重新点得动。 */
    pk_ui_fab_sync();
}

#ifdef PK_SIM_BUILD
/*
 * 截图钩子（同 search_page.c 的 sim_setup_once、nav_grid_page.c 的 sim_setup）：
 *
 *   PK_SIM_APT_GOTO_MAP=1   打开本页后立刻按一下页首的「在地图上显示」
 *
 * 摆的不是内部状态，是**一次真实的触摸**：坐标取页首右侧那枚按钮的命中区，
 * 走 touch()+touch_up() 与真机逐字相同的那条路，所以截出来的就是用户点完那
 * 一下之后的终态。配 PK_SIM_PAGE=map + PK_SIM_MAP_TAP 用：sim/main.c 在那条
 * 分支里按 pk_apt_detail_page_active() 决定重画详情还是重画地图，于是这一个
 * 钩子就把「地图点机场符号 → 详情 → 在地图上显示 → 回到地图并落 PIN」整条
 * 链路截成了一张图。
 *
 * 唯一截不到的是 pk_ui_set_mode(PK_UI_MODE_MAP) 那一步——模拟器里
 * pk_ui_set_mode 是空壳（sim/compat/page_stub.c），截哪一页由 PK_SIM_PAGE 决定，
 * 不由 mode 决定。那一步只能在真机上验。
 */
#include <stdlib.h>

static void sim_setup_once(void)
{
    if (getenv("PK_SIM_APT_GOTO_MAP") == NULL) return;
    /* 「在地图上显示」按钮的命中区：顶栏内、x ≥ APTD_MAP_HIT_X0。 */
    const int x = (APTD_MAP_HIT_X0 + PK_DISPLAY_W) / 2;
    const int y = APTD_HDR_H / 2;
    pk_apt_detail_page_touch(x, y);
    pk_apt_detail_page_touch_up();
}
#endif /* PK_SIM_BUILD */

bool pk_apt_detail_page_touch(int x, int y)
{
    if (!pk_apt_detail_page_active()) return false;
#ifdef PK_APTD_V5_UI
    const int max_scroll = (s_content_h > V5_LIST_H)
                         ? (s_content_h - V5_LIST_H) : 0;
    const bool in_list = (x >= V5_R_X0 && x < V5_R_X1 &&
                          y >= V5_LIST_Y0 && y < V5_LIST_Y1);
    const bool was_moving = s_scroll_phy.animating && in_list;
    if (in_list) {
        pk_scroll_begin(&s_scroll_phy, y, max_scroll, esp_timer_get_time());
        s_scroll = pk_scroll_pos_int(&s_scroll_phy);
    }
#else
    const int max_scroll = (s_content_h > APTD_VIEW_H)
                         ? (s_content_h - APTD_VIEW_H) : 0;
    const bool was_moving = s_scroll_phy.animating && (y >= APTD_LIST_TOP && y < APTD_PLAYER_TOP);
    if (y >= APTD_LIST_TOP && y < APTD_PLAYER_TOP) {
        pk_scroll_begin(&s_scroll_phy, y, max_scroll, esp_timer_get_time());
        s_scroll = pk_scroll_pos_int(&s_scroll_phy);
    }
#endif
    s_press_x      = x;
    s_press_y      = y;
    s_press_scroll = s_scroll;
    s_press_valid  = true;
    s_moved        = was_moving;
    return true;
}

bool pk_apt_detail_page_drag(int x, int y)
{
    if (!pk_apt_detail_page_active()) return false;
    if (!s_press_valid) return true;   /* 仍然吃掉：模态 */
    (void)x;
#ifdef PK_APTD_V5_UI
    if (s_press_x < V5_R_X0 || s_press_x >= V5_R_X1 ||
        s_press_y < V5_LIST_Y0 || s_press_y >= V5_LIST_Y1)
        return true;
    const int dy = y - s_press_y;
    if (!s_moved && (dy > APTD_DRAG_SLOP || dy < -APTD_DRAG_SLOP)) s_moved = true;
    if (!s_moved) return true;

    const int max_scroll = (s_content_h > V5_LIST_H)
                         ? (s_content_h - V5_LIST_H) : 0;
#else
    if (s_press_y < APTD_LIST_TOP || s_press_y >= APTD_PLAYER_TOP) return true;
    const int dy = y - s_press_y;
    if (!s_moved && (dy > APTD_DRAG_SLOP || dy < -APTD_DRAG_SLOP)) s_moved = true;
    if (!s_moved) return true;

    const int max_scroll = (s_content_h > APTD_VIEW_H)
                         ? (s_content_h - APTD_VIEW_H) : 0;
#endif
    pk_scroll_drag(&s_scroll_phy, s_press_y, y, max_scroll, esp_timer_get_time());
    s_scroll = pk_scroll_pos_int(&s_scroll_phy);
    return true;
}

void pk_apt_detail_page_touch_cancel(void)
{
#ifdef PK_APTD_V5_UI
    const int max_scroll = (s_content_h > V5_LIST_H)
                         ? (s_content_h - V5_LIST_H) : 0;
#else
    const int max_scroll = (s_content_h > APTD_VIEW_H)
                         ? (s_content_h - APTD_VIEW_H) : 0;
#endif
    pk_scroll_cancel(&s_scroll_phy, max_scroll);
    s_press_valid = false;
    s_moved       = false;
}

void pk_apt_detail_page_touch_up(void)
{
    const bool was_valid = pk_apt_detail_page_active() && s_press_valid;
    const bool was_moved = s_moved;
    const bool click = was_valid && !was_moved;
    const int x = s_press_x, y = s_press_y;
    s_press_valid = false;
    s_moved       = false;
    if (was_valid && (was_moved || s_scroll_phy.dragging)) {
#ifdef PK_APTD_V5_UI
        const int max_scroll = (s_content_h > V5_LIST_H)
                             ? (s_content_h - V5_LIST_H) : 0;
#else
        const int max_scroll = (s_content_h > APTD_VIEW_H)
                             ? (s_content_h - APTD_VIEW_H) : 0;
#endif
        pk_scroll_release(&s_scroll_phy, max_scroll, esp_timer_get_time());
    }
    if (!click) return;

#ifdef PK_APTD_V5_UI
    if (y < APTD_HDR_H) {
        if (x < 132) {
            pk_apt_detail_page_close();
        } else if (x >= V5_TOP_TOOL_X0 - 6 && x < V5_TOP_MAP_X0 && s_d.valid) {
            v5_goto_tools(false, -1);
        } else if (x >= V5_TOP_MAP_X0 && s_d.valid) {
            goto_map();
        }
        return;
    }

    if (y >= APTD_PLAYER_TOP) {
        if (x >= 10 && x < 256) {
            v5_goto_airband();
            return;
        }
        pk_airband_control_status_t ctl = {0};
        if (!pk_airband_control_get(&ctl)) return;
        if (x >= APTD_MUTE_X0 && x < APTD_MUTE_X1) {
            pk_airband_set_speaker_muted(!ctl.speaker_muted);
        } else if (x >= APTD_VOL_DEC_X0 && x < APTD_VOL_DEC_X1) {
            pk_airband_set_speaker_volume(ctl.speaker_volume > 5
                                              ? ctl.speaker_volume - 5 : 0);
        } else if (x >= APTD_VOL_INC_X0 && x < APTD_VOL_INC_X1) {
            pk_airband_set_speaker_volume(ctl.speaker_volume < 95
                                              ? ctl.speaker_volume + 5 : 100);
        }
        return;
    }

    if (!s_d.valid) return;

    /* Left card interactions: runway diagram tap + XWIND / DA launch pills */
    if (x >= V5_L_X0 && x < V5_L_X1) {
        if (x >= V5_DIAG_X0 && x < V5_DIAG_X1 &&
            y >= V5_DIAG_Y0 && y < V5_DIAG_Y1 && s_d.n_pairs > 0) {
            if (s_d.n_pairs > 1) {
                s_v5_sel_pair = (s_v5_sel_pair + 1) % s_d.n_pairs;
                s_v5_sel_end = 0;
            } else if (s_d.pairs[0].idx_b >= 0) {
                s_v5_sel_end = 1 - s_v5_sel_end;
            }
        } else if (y >= V5_ACT_Y0 - 4 && y <= V5_ACT_Y1 + 4) {
            if (x >= V5_ACT_XW_X0 && x < V5_ACT_XW_X1) {
                v5_goto_tools(false, -1);
            } else if (x >= V5_ACT_DA_X0 && x < V5_ACT_DA_X1) {
                v5_goto_tools(true, -1);
            }
        }
        return;
    }

    /* Right card interactions: tabs + scrollable Freq / Runway rows */
    if (x >= V5_R_X0 && x < V5_R_X1) {
        if (y >= V5_TAB_Y0 - 4 && y <= V5_TAB_Y1 + 4) {
            int next_tab = (x < (V5_TAB0_X1 + V5_TAB1_X0) / 2) ? 0 : 1;
            if (next_tab != s_v5_tab) {
                s_v5_tab = next_tab;
                s_scroll = 0;
                pk_scroll_reset(&s_scroll_phy, 0.0f);
            }
            return;
        }
        if (y >= V5_LIST_Y0 && y < V5_LIST_Y1) {
            const int rel_y = (y - V5_LIST_Y0) + s_press_scroll;
            if (rel_y < 0) return;
            if (s_v5_tab == 0) {
                const int idx = rel_y / V5_FREQ_ROW_H;
                uint32_t hz = 0;
                if (idx >= 0 && idx < s_d.n_freq &&
                    pk_apt_airband_frequency_hz(s_d.freq[idx].freq_khz, &hz)) {
                    const bool tuned = pk_airband_set_channel(s_d.freq[idx].freq_khz);
                    ESP_LOGI(TAG, "airport frequency row %d: %lu kHz -> %s",
                             idx, (unsigned long)s_d.freq[idx].freq_khz,
                             tuned ? "tuned" : "rejected");
                }
            } else {
                const int idx = rel_y / V5_RWY_ROW_H;
                if (idx >= 0 && idx < s_d.n_rwy) {
                    v5_select_rwy_index(idx);
                    if (x >= V5_RWY_XW_X0 - 4 && x <= V5_RWY_XW_X1 + 4) {
                        v5_goto_tools(false, idx);
                    }
                }
            }
        }
    }
#else
    if (y < APTD_HDR_H) {
        if (x < APTD_BACK_HIT_X1)          pk_apt_detail_page_close();
        else if (x >= APTD_MAP_HIT_X0 && s_d.valid) goto_map();
        return;
    }

    if (y >= APTD_PLAYER_TOP) {
        pk_airband_control_status_t ctl = {0};
        if (!pk_airband_control_get(&ctl)) return;
        if (x >= APTD_MUTE_X0 && x < APTD_MUTE_X1) {
            pk_airband_set_speaker_muted(!ctl.speaker_muted);
        } else if (x >= APTD_VOL_DEC_X0 && x < APTD_VOL_DEC_X1) {
            pk_airband_set_speaker_volume(ctl.speaker_volume > 5
                                              ? ctl.speaker_volume - 5 : 0);
        } else if (x >= APTD_VOL_INC_X0 && x < APTD_VOL_INC_X1) {
            pk_airband_set_speaker_volume(ctl.speaker_volume < 95
                                              ? ctl.speaker_volume + 5 : 100);
        }
        return;
    }

    if (s_d.valid) {
        const int index = pk_apt_freq_index_at(y, s_press_scroll, s_d.n_rwy,
                                                s_d.n_freq, false);
        uint32_t hz = 0;
        if (index >= 0 &&
            pk_apt_airband_frequency_hz(s_d.freq[index].freq_khz, &hz)) {
            const bool tuned = pk_airband_set_channel(
                s_d.freq[index].freq_khz);
#ifndef PK_SIM_BUILD
            ESP_LOGI(TAG, "airport frequency row %d: %lu kHz -> %s",
                     index, (unsigned long)s_d.freq[index].freq_khz,
                     tuned ? "tuned" : "rejected");
#else
            (void)tuned;
#endif
        }
    }
#endif
}

/* ── 真机自检（见 apt_detail_page.h 的 PK_APT_DETAIL_SMOKE）────────
 *
 * 风格照 search_page.c 的 smoke_run / pk_aero_db.c 的 aero_smoke_check：
 * **只打日志、不断言真值**——跑道与频率的条数随 AIRAC 周期变，硬断言只会
 * 把"换了数据"误报成"坏了"。 */
#if PK_APT_DETAIL_SMOKE && !defined(PK_SIM_BUILD)

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static void smoke_task(void *arg)
{
    (void)arg;
    /* 等库加载完（懒加载定案：开机静默数秒后才开始读卡，全量库约 2 s）。 */
    for (int i = 0; i < 600 && pk_aero_db_state() != PK_AERO_DB_READY; ++i)
        vTaskDelay(pdMS_TO_TICKS(100));
    if (pk_aero_db_state() != PK_AERO_DB_READY) {
        ESP_LOGW(TAG, "smoke: aero DB never became READY — skipped");
        vTaskDelete(NULL);
        return;
    }

    static const char *const kCodes[] = { "ZGGG", "KJFK", "ZGOW" };
    for (size_t k = 0; k < sizeof(kCodes) / sizeof(kCodes[0]); ++k) {
        const int32_t idx = pk_aero_db_airport_by_icao(kCodes[k]);
        if (idx < 0) {
            ESP_LOGW(TAG, "smoke: %s not in this pack", kCodes[k]);
            continue;
        }
        /* load() 只碰 pk_aero_db + own_ship，两者都是线程安全的；它写的是
         * s_d，而页面此刻必然没打开（开机自检），不会与渲染抢。 */
        load((uint32_t)idx);
        ESP_LOGI(TAG, "smoke: %s \"%s\" elev %d ctrl %u  rwy %d/%lu  freq %d/%lu",
                 s_d.icao, s_d.name, (int)s_d.elev_ft, (unsigned)s_d.ctrl,
                 s_d.n_rwy, (unsigned long)s_d.total_rwy,
                 s_d.n_freq, (unsigned long)s_d.total_freq);
        /* 头两条频率：业务序真的跑了的话，第一条应当是 TWR（有塔台的场）。 */
        for (int i = 0; i < s_d.n_freq && i < 2; ++i) {
            char mhz[16];
            pk_apt_format_freq(mhz, sizeof(mhz), s_d.freq[i].freq_khz);
            ESP_LOGI(TAG, "smoke:   freq[%d] %-6s %-8s %s", i,
                     pk_apt_service_tag(s_d.freq[i].service), mhz,
                     s_d.freq[i].callsign);
        }
        /* 头两条跑道方向：缺字段要看得出来是"没显示"而不是"显示成 0"。 */
        for (int i = 0; i < s_d.n_rwy && i < 2; ++i) {
            const pk_apt_rwy_item_t *r = &s_d.rwy[i];
            int mag = 0;
            const bool has_mag = pk_apt_rwy_bearing_deg(r, &mag);
            ESP_LOGI(TAG, "smoke:   rwy[%d] %-4s %ux%u ft  surf %s  mag %s  thr %s",
                     i, r->desig, (unsigned)r->length_ft, (unsigned)r->width_ft,
                     pk_apt_surface_tag(r->surface) ? pk_apt_surface_tag(r->surface)
                                                    : "n/a",
                     has_mag ? "yes" : "n/a", r->has_coord ? "yes" : "n/a");
            if (has_mag) ESP_LOGI(TAG, "smoke:          mag = %03d", mag);
        }
    }
    /* 自检写脏了 s_d，清掉：否则用户点开某个机场之前，页面里躺着 KJFK 的数据。
     * open() 每次都会 memset + 重载，这一步只是不留悬念。 */
    memset(&s_d, 0, sizeof(s_d));
    vTaskDelete(NULL);
}

void pk_apt_detail_smoke_init(void)
{
    if (xTaskCreatePinnedToCore(smoke_task, "aptd_smoke", 4096, NULL, 2,
                                NULL, 0) != pdTRUE)
        ESP_LOGE(TAG, "aptd_smoke task create failed");
}

#else

void pk_apt_detail_smoke_init(void) { }

#endif /* PK_APT_DETAIL_SMOKE */

#endif /* !PK_APT_DETAIL_HOST_TEST */
