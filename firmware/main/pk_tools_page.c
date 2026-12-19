/*
 * pk_tools_page.c — V5 Cockpit-First E6B Tools Page (800x480).
 */
#include "pk_tools_page.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ── Pure Preventive Prefix-Reachability Input Validator ──────────── */

static bool build_candidate(const char *buf, bool pristine, const char *key,
                            const pk_tools_numpad_cfg_t *cfg,
                            char *out, size_t out_cap)
{
    if (!key || !key[0] || !cfg || out_cap < 12) return false;
    const char *cur = (buf && buf[0]) ? buf : "0";

    if (strcmp(key, "+/-") == 0) {
        if (!cfg->allow_neg || cfg->min_v >= 0.0) return false;
        if (pristine || strcmp(cur, "0") == 0) {
            snprintf(out, out_cap, "-");
            return true;
        }
        if (cur[0] == '-') {
            snprintf(out, out_cap, "%s", cur + 1);
            if (!out[0]) snprintf(out, out_cap, "0");
            return true;
        }
        if (strlen(cur) + 1 >= 8) return false;
        snprintf(out, out_cap, "-%s", cur);
        return true;
    }

    if (strcmp(key, ".") == 0) {
        if (!cfg->allow_dec || cfg->max_dec <= 0) return false;
        if (pristine) {
            snprintf(out, out_cap, "0.");
            return true;
        }
        if (strchr(cur, '.') != NULL) return false;
        if (strcmp(cur, "-") == 0) {
            snprintf(out, out_cap, "-0.");
            return true;
        }
        if (strlen(cur) + 1 >= 8) return false;
        snprintf(out, out_cap, "%s.", cur);
        return true;
    }

    if (strcmp(key, "00") == 0) {
        /* "00" is only meaningful when appending to an active non-zero prefix
         * (e.g. "3" -> "300" or "10" -> "1000"), never on pristine/empty/"0". */
        if (pristine || strcmp(cur, "0") == 0 || strcmp(cur, "-") == 0 || strcmp(cur, "-0") == 0)
            return false;
        if (strlen(cur) + 2 > 7) return false;
        const char *dot = strchr(cur, '.');
        if (dot && (int)strlen(dot + 1) + 2 > cfg->max_dec) return false;
        snprintf(out, out_cap, "%s00", cur);
        return true;
    }

    /* Single digit '0'..'9' */
    if (strlen(key) == 1 && key[0] >= '0' && key[0] <= '9') {
        if (pristine || strcmp(cur, "0") == 0) {
            out[0] = key[0];
            out[1] = '\0';
            return true;
        }
        if (strcmp(cur, "-0") == 0) {
            if (key[0] == '0') return false;
            out[0] = '-';
            out[1] = key[0];
            out[2] = '\0';
            return true;
        }
        if (strlen(cur) + 1 > 7) return false;
        const char *dot = strchr(cur, '.');
        if (dot && (int)strlen(dot + 1) + 1 > cfg->max_dec) return false;
        snprintf(out, out_cap, "%s%c", cur, key[0]);
        return true;
    }

    return false;
}

static bool prefix_can_reach_range(const char *s, const pk_tools_numpad_cfg_t *cfg)
{
    if (!s || !s[0] || !cfg) return false;
    const double mn = cfg->min_v;
    const double mx = cfg->max_v;
    const double eps = 1e-6;

    /* Bare "-" is reachable iff negative numbers are allowed and min < 0. */
    if (strcmp(s, "-") == 0) {
        return cfg->allow_neg && (mn < -eps);
    }

    const bool neg = (s[0] == '-');
    if (neg && (!cfg->allow_neg || mn >= -eps)) return false;

    const char *dot = strchr(s, '.');
    if (dot) {
        if (!cfg->allow_dec || cfg->max_dec <= 0) return false;
        const int frac_len = (int)strlen(dot + 1);
        if (frac_len > cfg->max_dec) return false;
        double base = strtod(s, NULL);
        double span = pow(10.0, -(double)frac_len) - pow(10.0, -(double)cfg->max_dec);
        if (span < 0.0) span = 0.0;
        double lo = neg ? (base - span) : base;
        double hi = neg ? base : (base + span);
        return (lo <= mx + eps) && (hi >= mn - eps);
    }

    /* Integer prefix (possibly negative): check extending with k = 0..5 more integer digits. */
    const double abs_val = fabs(strtod(s, NULL));
    const double dec_tail = (cfg->allow_dec && cfg->max_dec > 0)
                          ? (1.0 - pow(10.0, -(double)cfg->max_dec)) : 0.0;

    /* Special case: "0" or "-0" cannot have arbitrary leading digits like "05" -> only k=0. */
    const int max_k = (abs_val == 0.0) ? 0 : 5;
    double p10 = 1.0;
    for (int k = 0; k <= max_k; ++k, p10 *= 10.0) {
        double lo, hi;
        if (!neg) {
            lo = abs_val * p10;
            hi = (k == 0) ? (abs_val + dec_tail)
                          : (abs_val * p10 + (p10 - 1.0) + dec_tail);
        } else {
            hi = -(abs_val * p10);
            lo = (k == 0) ? -(abs_val + dec_tail)
                          : -(abs_val * p10 + (p10 - 1.0) + dec_tail);
        }
        if (lo <= mx + eps && hi >= mn - eps) return true;
        if (!neg && lo > mx + eps) break;
        if (neg && hi < mn - eps) break;
    }
    return false;
}

bool pk_tools_input_can_accept(const char *buf, bool pristine,
                               const char *key,
                               const pk_tools_numpad_cfg_t *cfg)
{
    char cand[16];
    if (!build_candidate(buf, pristine, key, cfg, cand, sizeof(cand)))
        return false;
    return prefix_can_reach_range(cand, cfg);
}

bool pk_tools_input_apply_key(char *buf, size_t cap, bool *pristine_io,
                              const char *key,
                              const pk_tools_numpad_cfg_t *cfg)
{
    if (!buf || cap < 12 || !pristine_io || !key || !cfg) return false;
    char cand[16];
    if (!build_candidate(buf, *pristine_io, key, cfg, cand, sizeof(cand)))
        return false;
    if (!prefix_can_reach_range(cand, cfg))
        return false;
    snprintf(buf, cap, "%s", cand);
    *pristine_io = false;
    return true;
}

#ifndef PK_TOOLS_HOST_TEST

#include "esp_attr.h"
#include "esp_timer.h"

#include "apt_detail_page.h"
#include "baro.h"
#include "display.h"
#include "gps.h"
#include "i18n.h"
#include "imu_task.h"
#include "mag_var.h"
#include "pfd_aa_text.h"
#include "pfd_draw.h"
#include "pfd_layout.h"
#include "pk_aero_db.h"
#include "pk_ui_theme.h"

#define TOOLS_TOP      PFD_BAR_BOT        /* 48 */
#define NAV_Y0         (TOOLS_TOP + 5)    /* 53 */
#define NAV_Y1         (NAV_Y0 + 34)      /* 87 */
#define PANE_Y0        (NAV_Y1 + 7)       /* 94 */
#define PANE_Y1        (PK_DISPLAY_H - 10)/* 470 */
#define LEFT_X0        10
#define LEFT_X1        434                /* 424 px wide */
#define RIGHT_X0       444
#define RIGHT_X1       (PK_DISPLAY_W - 10)/* 346 px wide */

#define MAX_NEAR_RWYS  6
#define MAX_SW_LAPS    12
#define MAX_HITS       80

typedef enum {
    TTAB_XWIND = 0,
    TTAB_WCA,
    TTAB_PERF,
    TTAB_TOD,
    TTAB_FUEL,
    TTAB_UNIT,
    TTAB_TIMER,
} tool_tab_t;

typedef enum {
    FLD_NONE = 0,
    FLD_RWY,
    FLD_WDIR,
    FLD_WSPD,
    FLD_TC,
    FLD_TAS,
    FLD_PA,
    FLD_OAT,
    FLD_IAS,
    FLD_CUR_ALT,
    FLD_TGT_ALT,
    FLD_GS,
    FLD_DIST,
    FLD_FUEL_QTY,
    FLD_FUEL_FLOW,
    FLD_UNIT_VAL,
} tool_field_t;

enum {
    ACT_TAB = 1,
    ACT_FLIP_RWY,
    ACT_PICK_RWY,
    ACT_STEP,       /* arg = (field << 8) | (dir_is_plus ? 1 : 0) */
    ACT_EDIT,       /* arg = field */
    ACT_SYNC_WCA,
    ACT_SYNC_PERF,
    ACT_SYNC_TOD,
    ACT_TOD_MODE,
    ACT_AC_PRESET,
    ACT_UNIT_CAT,
    ACT_UNIT_ROW,
    ACT_KP_CLOSE,
    ACT_KP_KEY,     /* arg = key index 0..15 */
    ACT_KP_PRESET,  /* arg = preset index 0..4 */
    ACT_KP_NUDGE,   /* arg = 0:-s10, 1:-s1, 2:+s1, 3:+s10 */
    ACT_SW_TOGGLE,
    ACT_SW_LAP,
    ACT_SW_RESET,
    ACT_TANK_SET,   /* arg = minutes (0, 15, 30, 45, 60) */
    ACT_ZOOM_OPEN,
    ACT_ZOOM_CLOSE,
};

typedef struct {
    int x0, y0, x1, y1;
    int action;
    int arg;
} hit_t;

typedef struct {
    bool                 open;
    tool_field_t         field;
    char                 title[32];
    char                 unit[12];
    pk_tools_numpad_cfg_t cfg;
    double               step1;
    double               step10;
    double               presets[5];
    int                  n_presets;
    char                 buf[16];
    bool                 pristine;
} inline_kp_t;

typedef struct {
    char desig[8];
    int  hdg_deg;
} near_rwy_t;

/* ── Persistent Tool State ────────────────────────────────────────── */
static int      s_tab = TTAB_XWIND;
static bool     s_zoom_open = false;

/* Shared wind & navigation parameters */
static int      s_rwy       = 20;
static char     s_rwy_tag[8] = "02L";
static int      s_wdir      = 60;
static int      s_wspd      = 15;
static int      s_tc        = 138;
static int      s_tas       = 110;
static int      s_pa        = 2500;
static int      s_oat       = 25;
static int      s_ias       = 105;
static int      s_cur_alt   = 8500;
static int      s_tgt_alt   = 1500;
static int      s_gs        = 115;
static int      s_dist      = 120;
static int      s_tod_mode  = 0; /* 0=3deg, 1=500fpm, 2=700fpm */
static double   s_fuel_qty  = 40.0;
static double   s_fuel_flow = 8.5;
static int      s_ac_preset = 0; /* 0=C172, 1=DA40, 2=SR22, -1=custom */

/* Bidirectional Unit Converter */
static int      s_unit_cat      = 0;
static int      s_unit_row      = 0;
static double   s_unit_base_val = 110.0;

/* Stopwatch & Background Fuel Tank Timer */
static bool     s_sw_running    = false;
static int64_t  s_sw_acc_ms     = 0;
static int64_t  s_sw_start_ms   = 0;
static int64_t  s_sw_reset_arm  = 0;
static int      s_sw_lap_cnt    = 0;
static int      s_sw_lap_seq    = 0;
static int      s_tank_min      = 0;
static int64_t  s_tank_start_ms = 0;

/* Toast inside tools page */
static char     s_toast[48];
static int64_t  s_toast_until_ms = 0;

/* Large / cached arrays in PSRAM */
EXT_RAM_BSS_ATTR static inline_kp_t s_kp;
EXT_RAM_BSS_ATTR static hit_t       s_hits[MAX_HITS];
static int                          s_n_hits;
EXT_RAM_BSS_ATTR static int64_t     s_sw_laps_ms[MAX_SW_LAPS];
EXT_RAM_BSS_ATTR static char        s_near_icao[8];
EXT_RAM_BSS_ATTR static near_rwy_t  s_near_rwys[MAX_NEAR_RWYS];
static int                          s_n_near_rwys;
static uint32_t                     s_near_db_gen;
static int64_t                      s_near_refresh_ms;

static bool is_zh(void) { return pk_i18n_get_lang() == PK_LANG_ZH; }

static void set_toast(const char *msg, int64_t now_ms)
{
    snprintf(s_toast, sizeof(s_toast), "%s", msg ? msg : "");
    s_toast_until_ms = now_ms + 2000;
}

static void add_hit(int x0, int y0, int x1, int y1, int action, int arg)
{
    if (s_n_hits >= MAX_HITS || x0 >= x1 || y0 >= y1) return;
    s_hits[s_n_hits++] = (hit_t){ x0, y0, x1, y1, action, arg };
}

static void draw_text_clip(uint16_t *fb, int x, int y, int max_w,
                           const char *s, uint16_t col, pk_aa_size_t sz)
{
    if (!s || !s[0] || max_w <= 6) return;
    if (pk_aa_text_width(s, sz) <= max_w) {
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x, y, s, col, sz);
        return;
    }
    const int dots_w = pk_aa_text_width("..", sz);
    char tmp[80];
    size_t out = 0;
    int w = 0;
    for (const char *p = s; *p && out + 7 < sizeof(tmp); ) {
        int n = 1;
        unsigned char c = (unsigned char)*p;
        if      ((c & 0xE0) == 0xC0) n = 2;
        else if ((c & 0xF0) == 0xE0) n = 3;
        else if ((c & 0xF8) == 0xF0) n = 4;
        char one[5] = { 0 };
        memcpy(one, p, (size_t)n);
        int cw = pk_aa_text_width(one, sz);
        if (w + cw + dots_w > max_w) break;
        memcpy(tmp + out, one, (size_t)n);
        out += (size_t)n;
        w += cw;
        p += n;
    }
    tmp[out++] = '.';
    tmp[out++] = '.';
    tmp[out] = '\0';
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x, y, tmp, col, sz);
}

static void draw_pill(uint16_t *fb, int x0, int y0, int x1, int y1, int r,
                      uint16_t bg, uint16_t border, const char *txt,
                      uint16_t fg, pk_aa_size_t sz)
{
    pk_pfd_fill_round_rect(fb, x0, y0, x1, y1, r, bg);
    pk_gfx_draw_round_rect_border(fb, x0, y0, x1, y1, r, 1, border);
    if (txt && txt[0]) {
        const int tw = pk_aa_text_width(txt, sz);
        const int th = pk_aa_cell_h(sz);
        const int avail = (x1 - x0) - 8;
        int tx = x0 + ((x1 - x0) - (tw < avail ? tw : avail)) / 2;
        int ty = y0 + ((y1 - y0) - th) / 2;
        draw_text_clip(fb, tx, ty, avail, txt, fg, sz);
    }
}

static void draw_res_card(uint16_t *fb, int x0, int y0, int x1, int y1,
                          uint16_t bg, uint16_t bdr,
                          const char *k, const char *v, const char *sub,
                          uint16_t kcol, uint16_t vcol, uint16_t scol,
                          pk_aa_size_t vsz)
{
    pk_pfd_fill_round_rect(fb, x0, y0, x1, y1, 10, bg);
    pk_gfx_draw_round_rect_border(fb, x0, y0, x1, y1, 10, 1, bdr);
    const int avail = (x1 - x0) - 16;
    draw_text_clip(fb, x0 + 9, y0 + 6, avail, k, kcol, PK_AA_XS);
    draw_text_clip(fb, x0 + 9, y0 + 23, avail, v, vcol, vsz);
    if (sub && sub[0] && (y1 - y0) >= 64) {
        draw_text_clip(fb, x0 + 9, y1 - PK_AA_XS_H - 5, avail, sub, scol, PK_AA_XS);
    }
}

/* Subtle 4-corner expand icon + full-box tap-to-zoom hit region */
static void draw_zoom_badge(uint16_t *fb, const pk_theme_t *th,
                            int vx0, int vy0, int vx1, int vy1)
{
    const int bx1 = vx1 - 6, by0 = vy0 + 6;
    const int bx0 = bx1 - 24, by1 = by0 + 22;
    pk_pfd_fill_round_rect(fb, bx0, by0, bx1, by1, 6, th->surface);
    pk_gfx_draw_round_rect_border(fb, bx0, by0, bx1, by1, 6, 1, th->border);
    /* 4 tiny outward corner brackets */
    const uint16_t c = th->accent;
    /* Top-left */
    pk_pfd_fill_rect(fb, bx0 + 5, by0 + 4, bx0 + 10, by0 + 6, c);
    pk_pfd_fill_rect(fb, bx0 + 5, by0 + 4, bx0 + 7,  by0 + 9, c);
    /* Top-right */
    pk_pfd_fill_rect(fb, bx1 - 10, by0 + 4, bx1 - 5, by0 + 6, c);
    pk_pfd_fill_rect(fb, bx1 - 7,  by0 + 4, bx1 - 5, by0 + 9, c);
    /* Bottom-left */
    pk_pfd_fill_rect(fb, bx0 + 5, by1 - 6, bx0 + 10, by1 - 4, c);
    pk_pfd_fill_rect(fb, bx0 + 5, by1 - 9, bx0 + 7,  by1 - 4, c);
    /* Bottom-right */
    pk_pfd_fill_rect(fb, bx1 - 10, by1 - 6, bx1 - 5, by1 - 4, c);
    pk_pfd_fill_rect(fb, bx1 - 7,  by1 - 9, bx1 - 5, by1 - 4, c);

    add_hit(vx0, vy0, vx1, vy1, ACT_ZOOM_OPEN, 0);
}

static void draw_dashed_line(uint16_t *fb, int x0, int y0, int x1, int y1,
                             int dash_len, uint16_t col)
{
    const float dx = (float)(x1 - x0), dy = (float)(y1 - y0);
    const float len = hypotf(dx, dy);
    if (len < 2.0f || dash_len < 2) return;
    const int steps = (int)(len / (float)(dash_len * 2)) + 1;
    const float ux = dx / len, uy = dy / len;
    for (int i = 0; i < steps; ++i) {
        const float s0 = (float)(i * dash_len * 2);
        const float s1 = fminf(len, s0 + (float)dash_len);
        if (s0 >= len) break;
        pk_pfd_draw_line(fb,
                         x0 + (int)lroundf(ux * s0), y0 + (int)lroundf(uy * s0),
                         x0 + (int)lroundf(ux * s1), y0 + (int)lroundf(uy * s1),
                         col);
    }
}

static void draw_arrow(uint16_t *fb, int x0, int y0, int x1, int y1,
                       int thick, int head_len, uint16_t col)
{
    for (int k = -thick; k <= thick; ++k) {
        pk_pfd_draw_line(fb, x0 + k, y0, x1 + k, y1, col);
        pk_pfd_draw_line(fb, x0, y0 + k, x1, y1 + k, col);
    }
    const float dx = (float)(x1 - x0), dy = (float)(y1 - y0);
    const float len = hypotf(dx, dy);
    if (len < (float)head_len + 2.0f) return;
    const float ux = dx / len, uy = dy / len;
    const float px = -uy, py = ux;
    const float hl = (float)head_len;
    const float hw = hl * 0.52f;
    pk_pfd_draw_triangle(fb, x1, y1,
                         x1 - (int)lroundf(ux * hl - px * hw),
                         y1 - (int)lroundf(uy * hl - py * hw),
                         x1 - (int)lroundf(ux * hl + px * hw),
                         y1 - (int)lroundf(uy * hl + py * hw),
                         col);
}

/* ── Nearby Airport Runway Auto-Loader (from pk_aero.bin) ─────────── */
static void refresh_nearby_rwys(int64_t now_ms)
{
    const uint32_t gen = pk_aero_db_generation();
    if (s_near_db_gen == gen && s_n_near_rwys > 0 && (now_ms - s_near_refresh_ms) < 30000)
        return;
    s_near_refresh_ms = now_ms;
    if (pk_aero_db_state() != PK_AERO_DB_READY) return;

    double lat = 23.3933, lon = 113.3083; /* ZGGG default if indoors w/o fix */
    pk_gps_state_t gps;
    if (pk_gps_get(&gps) && gps.have_fix) {
        lat = gps.lat;
        lon = gps.lon;
    }

    pk_aero_near_t near[4];
    const int n = pk_aero_db_nearest_airports_with_freqs(lat, lon, near, 4);
    s_n_near_rwys = 0;
    s_near_icao[0] = '\0';
    for (int i = 0; i < n; ++i) {
        pk_aero_airport_t a;
        if (!pk_aero_db_airport_get(near[i].idx, &a)) continue;
        if (!a.icao[0] || a.rwy_count == 0) continue;
        snprintf(s_near_icao, sizeof(s_near_icao), "%s", a.icao);
        uint32_t first = 0, count = 0;
        if (pk_aero_db_airport_runways(near[i].idx, &first, &count)) {
            for (uint32_t j = 0; j < count && s_n_near_rwys < MAX_NEAR_RWYS; ++j) {
                pk_aero_rwy_dir_t r;
                if (!pk_aero_db_rwy_dir_get(first + j, &r)) continue;
                pk_apt_rwy_item_t it = { 0 };
                snprintf(it.desig, sizeof(it.desig), "%s", r.designator);
                it.has_bearing    = r.has_bearing;
                it.mag_bearing_dd = r.mag_bearing_dd;
                int deg = 0;
                if (!pk_apt_rwy_bearing_deg(&it, &deg)) {
                    int rn = atoi(r.designator);
                    if (rn >= 1 && rn <= 36) deg = (rn * 10) % 360;
                }
                snprintf(s_near_rwys[s_n_near_rwys].desig,
                         sizeof(s_near_rwys[s_n_near_rwys].desig), "%s", r.designator);
                s_near_rwys[s_n_near_rwys].hdg_deg = deg;
                s_n_near_rwys++;
            }
        }
        break;
    }
    s_near_db_gen = gen;
}

/* ── Bidirectional Unit Conversion Engine ─────────────────────────── */
static int unit_row_count(int cat)
{
    switch (cat) {
    case 0: return 4; /* kt, km/h, mph, m/s */
    case 1: return 4; /* NM, km, SM, m */
    case 2: return 3; /* ft, m, FL */
    case 3: return 3; /* hPa, inHg, mmHg */
    case 4: return 3; /* C, F, K */
    default: return 4; /* US gal, L, lb, kg */
    }
}

static const char *unit_row_label(int cat, int row)
{
    static const char *const kL[6][4] = {
        { "kt",     "km/h", "mph",       "m/s" },
        { "NM",     "km",   "SM",        "m"   },
        { "ft",     "m",    "FL",        ""    },
        { "hPa",    "inHg", "mmHg",      ""    },
        { "C",      "F",    "K",         ""    },
        { "US gal", "L",    "lb(100LL)", "kg(100LL)" },
    };
    return kL[cat % 6][row % 4];
}

static double unit_from_base(int cat, int row, double b)
{
    switch (cat) {
    case 0: /* base = kt */
        if (row == 1) return b * 1.852;
        if (row == 2) return b * 1.15078;
        if (row == 3) return b * 0.514444;
        return b;
    case 1: /* base = NM */
        if (row == 1) return b * 1.852;
        if (row == 2) return b * 1.15078;
        if (row == 3) return b * 1852.0;
        return b;
    case 2: /* base = ft */
        if (row == 1) return b * 0.3048;
        if (row == 2) return b / 100.0;
        return b;
    case 3: /* base = hPa */
        if (row == 1) return b * 0.02953;
        if (row == 2) return b * 0.750062;
        return b;
    case 4: /* base = C */
        if (row == 1) return b * 1.8 + 32.0;
        if (row == 2) return b + 273.15;
        return b;
    default: /* base = US gal */
        if (row == 1) return b * 3.78541;
        if (row == 2) return b * 6.0;
        if (row == 3) return b * 2.72155;
        return b;
    }
}

static double unit_to_base(int cat, int row, double v)
{
    switch (cat) {
    case 0:
        if (row == 1) return v / 1.852;
        if (row == 2) return v / 1.15078;
        if (row == 3) return v / 0.514444;
        return v;
    case 1:
        if (row == 1) return v / 1.852;
        if (row == 2) return v / 1.15078;
        if (row == 3) return v / 1852.0;
        return v;
    case 2:
        if (row == 1) return v / 0.3048;
        if (row == 2) return v * 100.0;
        return v;
    case 3:
        if (row == 1) return v / 0.02953;
        if (row == 2) return v / 0.750062;
        return v;
    case 4:
        if (row == 1) return (v - 32.0) / 1.8;
        if (row == 2) return v - 273.15;
        return v;
    default:
        if (row == 1) return v / 3.78541;
        if (row == 2) return v / 6.0;
        if (row == 3) return v / 2.72155;
        return v;
    }
}

static void unit_format_val(int cat, int row, double v, char *out, size_t cap)
{
    if (cat == 2 && row == 2) {
        int fl = (int)lround(v);
        if (fl < 0) fl = 0;
        snprintf(out, cap, "FL%03d", fl);
    } else if (cat == 3 && row == 1) {
        snprintf(out, cap, "%.2f", v);
    } else if ((cat == 0 && row == 0) || (cat == 1 && row == 3) ||
               (cat == 2 && row < 2) || (cat == 3 && row == 0) ||
               (cat == 5 && row == 2)) {
        snprintf(out, cap, "%.0f", v);
    } else {
        snprintf(out, cap, "%.1f", v);
    }
}

/* ── Apply Live Value Back to Active Tool Field ───────────────────── */
static void apply_field_value(tool_field_t fld, double v)
{
    switch (fld) {
    case FLD_RWY:       s_rwy = ((int)lround(v) % 360 + 360) % 360; s_rwy_tag[0] = '\0'; break;
    case FLD_WDIR:      s_wdir = ((int)lround(v) % 360 + 360) % 360; break;
    case FLD_WSPD:      s_wspd = (int)lround(v); break;
    case FLD_TC:        s_tc = ((int)lround(v) % 360 + 360) % 360; break;
    case FLD_TAS:       s_tas = (int)lround(v); break;
    case FLD_PA:        s_pa = (int)lround(v); break;
    case FLD_OAT:       s_oat = (int)lround(v); break;
    case FLD_IAS:       s_ias = (int)lround(v); break;
    case FLD_CUR_ALT:   s_cur_alt = (int)lround(v); break;
    case FLD_TGT_ALT:   s_tgt_alt = (int)lround(v); break;
    case FLD_GS:        s_gs = (int)lround(v); break;
    case FLD_DIST:      s_dist = (int)lround(v); break;
    case FLD_FUEL_QTY:  s_fuel_qty = v; s_ac_preset = -1; break;
    case FLD_FUEL_FLOW: s_fuel_flow = v; s_ac_preset = -1; break;
    case FLD_UNIT_VAL:  s_unit_base_val = unit_to_base(s_unit_cat, s_unit_row, v); break;
    default: break;
    }
}

static void open_field_kp(tool_field_t fld)
{
    memset(&s_kp, 0, sizeof(s_kp));
    s_kp.open = true;
    s_kp.field = fld;
    s_kp.pristine = true;
    double cur = 0.0;
    const double *p = NULL;
    int np = 5;

    static const double p_deg[5]  = { 0, 90, 180, 270, 330 };
    static const double p_wspd[5] = { 0, 5, 10, 15, 25 };
    static const double p_spd[5]  = { 80, 100, 115, 140, 170 };
    static const double p_pa[5]   = { 0, 2500, 5000, 8500, 12000 };
    static const double p_oat[5]  = { -10, 0, 15, 25, 35 };
    static const double p_calt[5] = { 3000, 5500, 8500, 10500, 15000 };
    static const double p_talt[5] = { 500, 1000, 1500, 2500, 4000 };
    static const double p_dist[5] = { 25, 50, 100, 150, 300 };
    static const double p_fuel[5] = { 20, 30, 40, 50, 80 };
    static const double p_flow[5] = { 6, 8.5, 10, 12, 15 };

    switch (fld) {
    case FLD_RWY:
        snprintf(s_kp.title, sizeof(s_kp.title), "%s", pk_i18n_text(PK_TR_UIV2_TOOL_RWY));
        snprintf(s_kp.unit, sizeof(s_kp.unit), "deg");
        s_kp.cfg = (pk_tools_numpad_cfg_t){ 0, 360, false, false, 0 };
        s_kp.step1 = 5; s_kp.step10 = 10; cur = s_rwy; p = p_deg;
        break;
    case FLD_WDIR:
        snprintf(s_kp.title, sizeof(s_kp.title), "%s", pk_i18n_text(PK_TR_UIV2_TOOL_WDIR));
        snprintf(s_kp.unit, sizeof(s_kp.unit), "deg");
        s_kp.cfg = (pk_tools_numpad_cfg_t){ 0, 360, false, false, 0 };
        s_kp.step1 = 5; s_kp.step10 = 30; cur = s_wdir; p = p_deg;
        break;
    case FLD_WSPD:
        snprintf(s_kp.title, sizeof(s_kp.title), "%s", pk_i18n_text(PK_TR_UIV2_TOOL_WSPD));
        snprintf(s_kp.unit, sizeof(s_kp.unit), "kt");
        s_kp.cfg = (pk_tools_numpad_cfg_t){ 0, 80, false, false, 0 };
        s_kp.step1 = 1; s_kp.step10 = 5; cur = s_wspd; p = p_wspd;
        break;
    case FLD_TC:
        snprintf(s_kp.title, sizeof(s_kp.title), "%s", pk_i18n_text(PK_TR_UIV2_TOOL_COURSE));
        snprintf(s_kp.unit, sizeof(s_kp.unit), "deg");
        s_kp.cfg = (pk_tools_numpad_cfg_t){ 0, 360, false, false, 0 };
        s_kp.step1 = 5; s_kp.step10 = 30; cur = s_tc; p = p_deg;
        break;
    case FLD_TAS:
        snprintf(s_kp.title, sizeof(s_kp.title), "%s", pk_i18n_text(PK_TR_UIV2_TOOL_TAS));
        snprintf(s_kp.unit, sizeof(s_kp.unit), "kt");
        s_kp.cfg = (pk_tools_numpad_cfg_t){ 40, 450, false, false, 0 };
        s_kp.step1 = 5; s_kp.step10 = 20; cur = s_tas; p = p_spd;
        break;
    case FLD_PA:
        snprintf(s_kp.title, sizeof(s_kp.title), "%s", pk_i18n_text(PK_TR_UIV2_TOOL_PA));
        snprintf(s_kp.unit, sizeof(s_kp.unit), "ft");
        s_kp.cfg = (pk_tools_numpad_cfg_t){ 0, 24000, false, false, 0 };
        s_kp.step1 = 500; s_kp.step10 = 1000; cur = s_pa; p = p_pa;
        break;
    case FLD_OAT:
        snprintf(s_kp.title, sizeof(s_kp.title), "%s", pk_i18n_text(PK_TR_UIV2_TOOL_OAT));
        snprintf(s_kp.unit, sizeof(s_kp.unit), "C");
        s_kp.cfg = (pk_tools_numpad_cfg_t){ -40, 55, true, false, 0 };
        s_kp.step1 = 1; s_kp.step10 = 5; cur = s_oat; p = p_oat;
        break;
    case FLD_IAS:
        snprintf(s_kp.title, sizeof(s_kp.title), "%s", pk_i18n_text(PK_TR_UIV2_TOOL_IAS));
        snprintf(s_kp.unit, sizeof(s_kp.unit), "kt");
        s_kp.cfg = (pk_tools_numpad_cfg_t){ 40, 350, false, false, 0 };
        s_kp.step1 = 5; s_kp.step10 = 10; cur = s_ias; p = p_spd;
        break;
    case FLD_CUR_ALT:
        snprintf(s_kp.title, sizeof(s_kp.title), "%s", pk_i18n_text(PK_TR_UIV2_TOOL_CUR_ALT));
        snprintf(s_kp.unit, sizeof(s_kp.unit), "ft");
        s_kp.cfg = (pk_tools_numpad_cfg_t){ 500, 30000, false, false, 0 };
        s_kp.step1 = 500; s_kp.step10 = 1000; cur = s_cur_alt; p = p_calt;
        break;
    case FLD_TGT_ALT:
        snprintf(s_kp.title, sizeof(s_kp.title), "%s", pk_i18n_text(PK_TR_UIV2_TOOL_TGT_ALT));
        snprintf(s_kp.unit, sizeof(s_kp.unit), "ft");
        s_kp.cfg = (pk_tools_numpad_cfg_t){ 0, 25000, false, false, 0 };
        s_kp.step1 = 500; s_kp.step10 = 1000; cur = s_tgt_alt; p = p_talt;
        break;
    case FLD_GS:
        snprintf(s_kp.title, sizeof(s_kp.title), "%s", pk_i18n_text(PK_TR_UIV2_TOOL_GS));
        snprintf(s_kp.unit, sizeof(s_kp.unit), "kt");
        s_kp.cfg = (pk_tools_numpad_cfg_t){ 40, 450, false, false, 0 };
        s_kp.step1 = 5; s_kp.step10 = 20; cur = s_gs; p = p_spd;
        break;
    case FLD_DIST:
        snprintf(s_kp.title, sizeof(s_kp.title), "%s", pk_i18n_text(PK_TR_UIV2_TOOL_DIST));
        snprintf(s_kp.unit, sizeof(s_kp.unit), "NM");
        s_kp.cfg = (pk_tools_numpad_cfg_t){ 5, 2000, false, false, 0 };
        s_kp.step1 = 10; s_kp.step10 = 50; cur = s_dist; p = p_dist;
        break;
    case FLD_FUEL_QTY:
        snprintf(s_kp.title, sizeof(s_kp.title), "%s", pk_i18n_text(PK_TR_UIV2_TOOL_FUEL_QTY));
        snprintf(s_kp.unit, sizeof(s_kp.unit), "gal");
        s_kp.cfg = (pk_tools_numpad_cfg_t){ 5, 200, false, false, 0 };
        s_kp.step1 = 2; s_kp.step10 = 10; cur = s_fuel_qty; p = p_fuel;
        break;
    case FLD_FUEL_FLOW:
        snprintf(s_kp.title, sizeof(s_kp.title), "%s", pk_i18n_text(PK_TR_UIV2_TOOL_FUEL_FLOW));
        snprintf(s_kp.unit, sizeof(s_kp.unit), "gph");
        s_kp.cfg = (pk_tools_numpad_cfg_t){ 2, 60, false, true, 1 };
        s_kp.step1 = 0.5; s_kp.step10 = 2.0; cur = s_fuel_flow; p = p_flow;
        break;
    case FLD_UNIT_VAL: {
        const char *ul = unit_row_label(s_unit_cat, s_unit_row);
        snprintf(s_kp.title, sizeof(s_kp.title), "%s", ul);
        snprintf(s_kp.unit, sizeof(s_kp.unit), "%s", ul);
        cur = unit_from_base(s_unit_cat, s_unit_row, s_unit_base_val);
        if (s_unit_cat == 3 && s_unit_row == 0) { /* hPa */
            static const double ph[5] = { 995, 1005, 1013, 1020, 1030 };
            s_kp.cfg = (pk_tools_numpad_cfg_t){ 900, 1080, false, false, 0 };
            s_kp.step1 = 1; s_kp.step10 = 5; p = ph;
        } else if (s_unit_cat == 3 && s_unit_row == 1) { /* inHg */
            static const double pi[5] = { 29.5, 29.8, 29.92, 30.1, 30.3 };
            s_kp.cfg = (pk_tools_numpad_cfg_t){ 27.0, 32.0, false, true, 2 };
            s_kp.step1 = 0.05; s_kp.step10 = 0.25; p = pi;
        } else if (s_unit_cat == 4) { /* Temp */
            static const double pt[5] = { -10, 0, 15, 25, 35 };
            static const double pf[5] = { 14, 32, 59, 77, 95 };
            static const double pk[5] = { 263, 273, 288, 298, 308 };
            s_kp.cfg = (pk_tools_numpad_cfg_t){
                s_unit_row == 2 ? 180 : -80, 380, s_unit_row != 2, true, 1
            };
            s_kp.step1 = 1; s_kp.step10 = 5;
            p = (s_unit_row == 0) ? pt : (s_unit_row == 1 ? pf : pk);
        } else if (s_unit_cat == 2) { /* Altitude */
            static const double pf[5] = { 1500, 3000, 5000, 8500, 12000 };
            static const double pm[5] = { 600, 900, 1500, 2400, 3600 };
            static const double pfl[5] = { 50, 85, 100, 180, 240 };
            s_kp.cfg = (pk_tools_numpad_cfg_t){ 0, s_unit_row == 2 ? 450 : 45000, false, false, 0 };
            s_kp.step1 = s_unit_row == 2 ? 5 : 100;
            s_kp.step10 = s_unit_row == 2 ? 20 : 500;
            p = (s_unit_row == 0) ? pf : (s_unit_row == 1 ? pm : pfl);
        } else {
            static const double pg[5] = { 10, 50, 100, 150, 250 };
            s_kp.cfg = (pk_tools_numpad_cfg_t){ 0, 99999, false, true, 1 };
            s_kp.step1 = 1; s_kp.step10 = 10; p = pg;
        }
        break;
    }
    default:
        s_kp.open = false;
        return;
    }

    if (p) {
        s_kp.n_presets = np;
        for (int i = 0; i < np; ++i) s_kp.presets[i] = p[i];
    }
    if (s_kp.cfg.allow_dec && s_kp.cfg.max_dec == 2)
        snprintf(s_kp.buf, sizeof(s_kp.buf), "%.2f", cur);
    else if (s_kp.cfg.allow_dec)
        snprintf(s_kp.buf, sizeof(s_kp.buf), "%.1f", cur);
    else
        snprintf(s_kp.buf, sizeof(s_kp.buf), "%.0f", cur);
}

/* ── Right Pane Helpers: Stepper Row & Non-Blocking Preventive Keypad ─ */
static void draw_stepper(uint16_t *fb, const pk_theme_t *th,
                         int x0, int y0, int x1, int h,
                         const char *label, const char *val, tool_field_t fld)
{
    pk_pfd_fill_round_rect(fb, x0, y0, x1, y0 + h, 10, th->surface2);
    pk_gfx_draw_round_rect_border(fb, x0, y0, x1, y0 + h, 10, 1, th->border);

    const int bw = 40, vw = 106;
    const int px0 = x1 - 6 - bw;
    const int vx0 = px0 - 5 - vw;
    const int mx0 = vx0 - 5 - bw;

    const int lmax = (mx0 - x0) - 14;
    draw_text_clip(fb, x0 + 9, y0 + (h - PK_AA_S_H) / 2, lmax > 40 ? lmax : 40,
                   label, th->muted, PK_AA_S);

    draw_pill(fb, mx0, y0 + 5, mx0 + bw, y0 + h - 5, 8,
              th->surface, th->border, "-", th->text, PK_AA_M);
    add_hit(mx0 - 2, y0, mx0 + bw + 2, y0 + h, ACT_STEP, ((int)fld << 8) | 0);

    draw_pill(fb, vx0, y0 + 5, vx0 + vw, y0 + h - 5, 8,
              th->deep, th->accent, val, th->accent, PK_AA_S);
    add_hit(vx0 + 2, y0, vx0 + vw - 2, y0 + h, ACT_EDIT, (int)fld);

    draw_pill(fb, px0, y0 + 5, px0 + bw, y0 + h - 5, 8,
              th->surface, th->border, "+", th->text, PK_AA_M);
    add_hit(px0 - 2, y0, px0 + bw + 2, y0 + h, ACT_STEP, ((int)fld << 8) | 1);
}

static const char *const kKpKeys[16] = {
    "7", "8",  "9",  "DEL",
    "4", "5",  "6",  "CLR",
    "1", "2",  "3",  "+/-",
    "0", "00", ".",  "OK",
};

static void render_inline_kp(uint16_t *fb, const pk_theme_t *th, int x0, int y0, int x1, int y1)
{
    const int w = x1 - x0;
    const bool persistent = (s_tab == TTAB_UNIT);

    /* Top readout + close button */
    const int ry1 = y0 + 38;
    const int rx1 = persistent ? x1 : (x1 - 42);
    pk_pfd_fill_round_rect(fb, x0, y0, rx1, ry1, 9, th->deep);
    pk_gfx_draw_round_rect_border(fb, x0, y0, rx1, ry1, 9, 2, th->accent);
    draw_text_clip(fb, x0 + 9, y0 + 11, 110, s_kp.title, th->muted, PK_AA_XS);

    char disp[32];
    snprintf(disp, sizeof(disp), "%s %s", s_kp.buf, s_kp.unit);
    int dw = pk_aa_text_width(disp, PK_AA_M);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx1 - 9 - dw, y0 + (38 - PK_AA_M_H) / 2,
               disp, th->accent, PK_AA_M);

    if (!persistent) {
        draw_pill(fb, rx1 + 6, y0, x1, ry1, 9, th->surface2, th->border, "X", th->text, PK_AA_S);
        add_hit(rx1 + 4, y0 - 2, x1 + 2, ry1 + 2, ACT_KP_CLOSE, 0);
    }

    /* Quick presets row */
    int cy = ry1 + 6;
    if (s_kp.n_presets > 0) {
        const int gap = 5;
        const int pw = (w - (s_kp.n_presets - 1) * gap) / s_kp.n_presets;
        for (int i = 0; i < s_kp.n_presets; ++i) {
            int px0 = x0 + i * (pw + gap);
            char pbuf[16];
            if (fabs(s_kp.presets[i] - round(s_kp.presets[i])) < 0.01)
                snprintf(pbuf, sizeof(pbuf), "%.0f", s_kp.presets[i]);
            else
                snprintf(pbuf, sizeof(pbuf), "%.2g", s_kp.presets[i]);
            draw_pill(fb, px0, cy, px0 + pw, cy + 28, 7,
                      th->accent_bg, th->accent, pbuf, th->accent, PK_AA_XS);
            add_hit(px0, cy, px0 + pw, cy + 28, ACT_KP_PRESET, i);
        }
        cy += 34;
    }

    /* 4-step fine nudge bar (-s10, -s1, +s1, +s10) */
    {
        const int gap = 5;
        const int fw = (w - 3 * gap) / 4;
        const double deltas[4] = { -s_kp.step10, -s_kp.step1, s_kp.step1, s_kp.step10 };
        for (int i = 0; i < 4; ++i) {
            int fx0 = x0 + i * (fw + gap);
            char dbuf[16];
            if (fabs(deltas[i] - round(deltas[i])) < 0.01)
                snprintf(dbuf, sizeof(dbuf), "%+.0f", deltas[i]);
            else
                snprintf(dbuf, sizeof(dbuf), "%+.2g", deltas[i]);
            draw_pill(fb, fx0, cy, fx0 + fw, cy + 28, 7,
                      th->surface2, th->border, dbuf, th->text, PK_AA_XS);
            add_hit(fx0, cy, fx0 + fw, cy + 28, ACT_KP_NUDGE, i);
        }
        cy += 34;
    }

    /* 4x4 Preventive Validated Keypad */
    const int gap = 6;
    const int kw = (w - 3 * gap) / 4;
    const int kh = ((y1 - cy) - 3 * gap) / 4;
    const bool day = pk_ui_theme_is_day();
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            const int idx = r * 4 + c;
            const char *key = kKpKeys[idx];
            const int kx0 = x0 + c * (kw + gap);
            const int ky0 = cy + r * (kh + gap);

            bool enabled = true;
            uint16_t bg = th->surface2, bdr = th->border, fg = th->text;
            pk_aa_size_t ksz = PK_AA_M;
            const char *lbl = key;

            if (strcmp(key, "DEL") == 0) {
                lbl = pk_i18n_text(PK_TR_KBD_DELETE);
                bg = th->red_bg; bdr = th->red; fg = th->red; ksz = PK_AA_XS;
            } else if (strcmp(key, "CLR") == 0) {
                lbl = pk_i18n_text(PK_TR_KBD_CLEAR);
                ksz = PK_AA_XS;
            } else if (strcmp(key, "OK") == 0) {
                lbl = persistent ? (is_zh() ? "完成" : "OK") : pk_i18n_text(PK_TR_KBD_OK);
                bg = th->accent; bdr = th->accent;
                fg = day ? pk_rgb565(255, 255, 255) : pk_rgb565(6, 16, 26);
                ksz = PK_AA_S;
            } else {
                enabled = pk_tools_input_can_accept(s_kp.buf, s_kp.pristine, key, &s_kp.cfg);
                if (!enabled) {
                    /* Visibly dimmed & non-interactive: prevents invalid entries before entry! */
                    bg  = th->bg;
                    bdr = th->deep;
                    fg  = th->border;
                }
                if (strcmp(key, "+/-") == 0 || strcmp(key, "00") == 0) ksz = PK_AA_S;
            }

            draw_pill(fb, kx0, ky0, kx0 + kw, ky0 + kh, 9, bg, bdr, lbl, fg, ksz);
            if (enabled) {
                add_hit(kx0, ky0, kx0 + kw, ky0 + kh, ACT_KP_KEY, idx);
            }
        }
    }
}

/* ── Tool 0: Crosswind + Runway Wind Dial ─────────────────────────── */
static void draw_circle_outline(uint16_t *fb, int cx, int cy, int r, uint16_t col)
{
    int x = r, y = 0, err = 1 - r;
    while (x >= y) {
        const int pts[8][2] = {
            { cx + x, cy + y }, { cx + y, cy + x }, { cx - y, cy + x }, { cx - x, cy + y },
            { cx - x, cy - y }, { cx - y, cy - x }, { cx + y, cy - x }, { cx + x, cy - y },
        };
        for (int i = 0; i < 8; ++i) {
            if (pts[i][0] >= 0 && pts[i][0] < PK_DISPLAY_W &&
                pts[i][1] >= TOOLS_TOP && pts[i][1] < PK_DISPLAY_H) {
                fb[pts[i][1] * PK_DISPLAY_W + pts[i][0]] = col;
            }
        }
        y++;
        if (err < 0) err += 2 * y + 1;
        else { x--; err += 2 * (y - x) + 1; }
    }
}

static void render_xwind(uint16_t *fb, const pk_theme_t *th, int64_t now_ms)
{
    refresh_nearby_rwys(now_ms);
    const float rad = (float)(s_wdir - s_rwy) * 0.0174532925f;
    const int hw = (int)lroundf((float)s_wspd * cosf(rad));
    const int xw = (int)lroundf((float)s_wspd * sinf(rad));
    const int xw_abs = abs(xw);
    const bool xw_danger = (xw_abs >= 15);
    const bool xw_warn   = (xw_abs >= 10 && xw_abs < 15);

    /* Left Pane: Runway Wind Dial + 2 Big Result Cards */
    const int lx0 = LEFT_X0 + 12, lx1 = LEFT_X1 - 12, ly0 = PANE_Y0 + 10;
    char hdr[36];
    int rwy_no = ((s_rwy % 360 + 360) % 360 + 5) / 10;
    if (rwy_no == 0 || rwy_no > 36) rwy_no = 36;
    if (s_rwy_tag[0]) snprintf(hdr, sizeof(hdr), "RWY %s (%03d)", s_rwy_tag, s_rwy);
    else              snprintf(hdr, sizeof(hdr), "RWY %02d (%03d)", rwy_no, s_rwy);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, lx0, ly0 + 5, hdr, th->text, PK_AA_S);

    draw_pill(fb, lx1 - 86, ly0, lx1, ly0 + 28, 8, th->surface2, th->border,
              "<-> 180", th->accent, PK_AA_XS);
    add_hit(lx1 - 88, ly0 - 2, lx1 + 2, ly0 + 30, ACT_FLIP_RWY, 0);

    /* Visual Dial Box */
    const int vx0 = lx0, vy0 = ly0 + 34, vx1 = lx1, vy1 = PANE_Y1 - 96;
    pk_pfd_fill_round_rect(fb, vx0, vy0, vx1, vy1, 10, th->deep);
    pk_gfx_draw_round_rect_border(fb, vx0, vy0, vx1, vy1, 10, 1, th->border);

    const int cx = (vx0 + vx1) / 2, cy = (vy0 + vy1) / 2;
    const int rad_px = ((vy1 - vy0) / 2) - 18;
    draw_circle_outline(fb, cx, cy, rad_px, th->border);
    draw_circle_outline(fb, cx, cy, (rad_px * 2) / 3, th->surface2);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, cx - 4, cy - rad_px - 15, "N", th->muted, PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, cx + rad_px + 6, cy - 6, "E", th->muted, PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, cx - 4, cy + rad_px + 3, "S", th->muted, PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, cx - rad_px - 16, cy - 6, "W", th->muted, PK_AA_XS);

    /* Rotated Runway Strip (thick dark slate ribbon + white centerline) */
    const float rr = (float)s_rwy * 0.0174532925f;
    const float rdx = sinf(rr), rdy = -cosf(rr);
    const float rpx = -rdy, rpy = rdx;
    const float rlen = (float)(rad_px - 10);
    for (int off = -9; off <= 9; ++off) {
        uint16_t rcol = (abs(off) == 9) ? th->muted
                      : (off == 0)      ? pk_rgb565(235, 240, 248)
                                        : pk_rgb565(48, 62, 82);
        int x0 = cx + (int)lroundf(-rdx * rlen + rpx * (float)off);
        int y0 = cy + (int)lroundf(-rdy * rlen + rpy * (float)off);
        int x1 = cx + (int)lroundf( rdx * rlen + rpx * (float)off);
        int y1 = cy + (int)lroundf( rdy * rlen + rpy * (float)off);
        pk_pfd_draw_line(fb, x0, y0, x1, y1, rcol);
    }

    /* Wind Vector Arrow coming FROM s_wdir into center */
    if (s_wspd > 0) {
        const uint16_t wcol = xw_danger ? th->red : (xw_warn ? th->amber : th->accent);
        const float wr = (float)s_wdir * 0.0174532925f;
        const float wdx = sinf(wr), wdy = -cosf(wr);
        const int sx = cx + (int)lroundf(wdx * (float)(rad_px - 2));
        const int sy = cy + (int)lroundf(wdy * (float)(rad_px - 2));
        const int ex = cx + (int)lroundf(wdx * 16.0f);
        const int ey = cy + (int)lroundf(wdy * 16.0f);
        for (int k = -1; k <= 1; ++k) {
            pk_pfd_draw_line(fb, sx + k, sy, ex + k, ey, wcol);
            pk_pfd_draw_line(fb, sx, sy + k, ex, ey + k, wcol);
        }
        /* Arrowhead pointing inward toward center */
        const float px = -wdy, py = wdx;
        pk_pfd_draw_triangle(fb, ex, ey,
                             ex + (int)lroundf(wdx * 11.0f + px * 6.0f),
                             ey + (int)lroundf(wdy * 11.0f + py * 6.0f),
                             ex + (int)lroundf(wdx * 11.0f - px * 6.0f),
                             ey + (int)lroundf(wdy * 11.0f - py * 6.0f),
                             wcol);
    }
    draw_zoom_badge(fb, th, vx0, vy0, vx1, vy1);

    /* Bottom 2 Result Cards */
    const int cy0 = vy1 + 8, cy1 = PANE_Y1 - 10;
    const int cw = (lx1 - lx0 - 8) / 2;
    char v_hw[24], v_xw[24], s_xw[24];
    snprintf(v_hw, sizeof(v_hw), "%d kt", abs(hw));
    snprintf(v_xw, sizeof(v_xw), "%d kt", xw_abs);
    int rel_ang = abs(((s_wdir - s_rwy + 540) % 360) - 180);
    snprintf(s_xw, sizeof(s_xw), xw_danger ? ">15kt!" : "ANG %d deg", rel_ang);

    draw_res_card(fb, lx0, cy0, lx0 + cw, cy1,
                  hw >= 0 ? th->green_bg : th->deep,
                  hw >= 0 ? th->green : th->amber,
                  pk_i18n_text(hw >= 0 ? PK_TR_UIV2_TOOL_HEADWIND : PK_TR_UIV2_TOOL_TAILWIND),
                  v_hw, hw < 0 ? "TAIL!" : "",
                  th->muted, hw >= 0 ? th->green : th->amber, th->amber, PK_AA_L);

    draw_res_card(fb, lx0 + cw + 8, cy0, lx1, cy1,
                  xw_danger ? th->red_bg : (xw_warn ? th->deep : th->accent_bg),
                  xw_danger ? th->red : (xw_warn ? th->amber : th->accent),
                  pk_i18n_text(xw >= 0 ? PK_TR_UIV2_TOOL_RIGHT_XW : PK_TR_UIV2_TOOL_LEFT_XW),
                  v_xw, s_xw,
                  th->muted, xw_danger ? th->red : (xw_warn ? th->amber : th->accent),
                  xw_danger ? th->red : th->muted, PK_AA_L);

    /* Right Pane: Inline Keypad OR Nearby Airport RWY Chips + Steppers */
    const int rx0 = RIGHT_X0 + 10, rx1 = RIGHT_X1 - 10, ry0 = PANE_Y0 + 10, ry1 = PANE_Y1 - 10;
    if (s_kp.open) {
        render_inline_kp(fb, th, rx0, ry0, rx1, ry1);
        return;
    }

    int y = ry0;
    if (s_n_near_rwys > 0) {
        char nh[32];
        snprintf(nh, sizeof(nh), "%s %s", is_zh() ? "附近跑道" : "NEAR RWY", s_near_icao);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx0, y + 2, nh, th->muted, PK_AA_XS);
        y += 20;
        const int gap = 5;
        const int cols = s_n_near_rwys > 6 ? 6 : s_n_near_rwys;
        const int bw = ((rx1 - rx0) - (cols - 1) * gap) / cols;
        for (int i = 0; i < cols; ++i) {
            int bx0 = rx0 + i * (bw + gap);
            bool on = (strcmp(s_rwy_tag, s_near_rwys[i].desig) == 0);
            draw_pill(fb, bx0, y, bx0 + bw, y + 32, 8,
                      on ? th->accent_bg : th->surface2,
                      on ? th->accent : th->border,
                      s_near_rwys[i].desig, on ? th->accent : th->text, PK_AA_XS);
            add_hit(bx0, y, bx0 + bw, y + 32, ACT_PICK_RWY, i);
        }
        y += 40;
    }

    char v1[20], v2[20], v3[20];
    snprintf(v1, sizeof(v1), "%03d deg", s_rwy);
    snprintf(v2, sizeof(v2), "%03d deg", s_wdir);
    snprintf(v3, sizeof(v3), "%d kt", s_wspd);
    draw_stepper(fb, th, rx0, y,       rx1, 52, pk_i18n_text(PK_TR_UIV2_TOOL_RWY),  v1, FLD_RWY);
    draw_stepper(fb, th, rx0, y + 60,  rx1, 52, pk_i18n_text(PK_TR_UIV2_TOOL_WDIR), v2, FLD_WDIR);
    draw_stepper(fb, th, rx0, y + 120, rx1, 52, pk_i18n_text(PK_TR_UIV2_TOOL_WSPD), v3, FLD_WSPD);

    draw_text_clip(fb, rx0 + 4, ry1 - PK_AA_XS_H - 4, rx1 - rx0 - 8,
                   pk_i18n_text(PK_TR_UIV2_TOOL_TAP_EDIT), th->muted, PK_AA_XS);
}

/* ── Tool 1: Wind Correction Angle (WCA) + Vector Triangle ────────── */
static void render_wca(uint16_t *fb, const pk_theme_t *th)
{
    const float tc_r = (float)s_tc * 0.0174532925f;
    const float wd_r = (float)s_wdir * 0.0174532925f;
    const float tas  = (float)(s_tas > 30 ? s_tas : 30);
    float swc = ((float)s_wspd / tas) * sinf(wd_r - tc_r);
    if (swc > 0.99f) swc = 0.99f;
    if (swc < -0.99f) swc = -0.99f;
    const float wca_r = asinf(swc);
    const int wca_d = (int)lroundf(wca_r * 57.2957795f);
    const int th_d  = ((s_tc + wca_d) % 360 + 360) % 360;
    int gs = (int)lroundf(tas * cosf(wca_r) - (float)s_wspd * cosf(wd_r - tc_r));
    if (gs < 0) gs = 0;

    const int lx0 = LEFT_X0 + 12, lx1 = LEFT_X1 - 12, ly0 = PANE_Y0 + 10;
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, lx0, ly0 + 5,
               pk_i18n_text(PK_TR_UIV2_TOOL_WCA), th->text, PK_AA_S);
    draw_pill(fb, lx1 - 116, ly0, lx1, ly0 + 28, 8,
              th->green_bg, th->green, is_zh() ? "同步航向" : "SYNC HDG", th->green, PK_AA_XS);
    add_hit(lx1 - 118, ly0 - 2, lx1 + 2, ly0 + 30, ACT_SYNC_WCA, 0);

    const int vx0 = lx0, vy0 = ly0 + 34, vx1 = lx1, vy1 = PANE_Y1 - 92;
    pk_pfd_fill_round_rect(fb, vx0, vy0, vx1, vy1, 10, th->deep);
    pk_gfx_draw_round_rect_border(fb, vx0, vy0, vx1, vy1, 10, 1, th->border);

    const int cx = (vx0 + vx1) / 2 + 24, cy = (vy0 + vy1) / 2;
    const int rad_px = ((vy1 - vy0) / 2) - 14;
    draw_circle_outline(fb, cx, cy, rad_px, th->border);

    const float max_v = fmaxf(tas, fmaxf((float)gs, 60.0f));
    const float sc = (float)(rad_px - 6) / max_v;
    const float th_r = (float)th_d * 0.0174532925f;
    const int thx = cx + (int)lroundf(sinf(th_r) * tas * sc);
    const int thy = cy - (int)lroundf(cosf(th_r) * tas * sc);
    const int gsx = cx + (int)lroundf(sinf(tc_r) * (float)gs * sc);
    const int gsy = cy - (int)lroundf(cosf(tc_r) * (float)gs * sc);

    for (int k = -1; k <= 1; ++k) {
        pk_pfd_draw_line(fb, cx + k, cy, thx + k, thy, th->accent);
        pk_pfd_draw_line(fb, cx + k, cy, gsx + k, gsy, th->green);
    }
    pk_pfd_draw_line(fb, thx, thy, gsx, gsy, th->amber);
    pk_pfd_fill_round_rect(fb, gsx - 4, gsy - 4, gsx + 4, gsy + 4, 4, th->green);

    /* Legend left */
    char lg1[20], lg2[20], lg3[20];
    snprintf(lg1, sizeof(lg1), "TH %03d", th_d);
    snprintf(lg2, sizeof(lg2), "GS %dkt", gs);
    snprintf(lg3, sizeof(lg3), "W %03d/%d", s_wdir, s_wspd);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, vx0 + 10, vy0 + 12, lg1, th->accent, PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, vx0 + 10, vy0 + 30, lg2, th->green, PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, vx0 + 10, vy0 + 48, lg3, th->amber, PK_AA_XS);
    draw_zoom_badge(fb, th, vx0, vy0, vx1, vy1);

    /* 3 Result Cards */
    const int cy0 = vy1 + 8, cy1 = PANE_Y1 - 10;
    const int cw = (lx1 - lx0 - 16) / 3;
    char o1[16], o2[16], o3[16];
    snprintf(o1, sizeof(o1), "%+d", wca_d);
    snprintf(o2, sizeof(o2), "%03d", th_d);
    snprintf(o3, sizeof(o3), "%d kt", gs);
    draw_res_card(fb, lx0, cy0, lx0 + cw, cy1, th->deep, th->amber,
                  "WCA", o1, "", th->muted, th->amber, th->muted, PK_AA_M);
    draw_res_card(fb, lx0 + cw + 8, cy0, lx0 + 2 * cw + 8, cy1, th->accent_bg, th->accent,
                  "TH", o2, "", th->muted, th->accent, th->muted, PK_AA_M);
    draw_res_card(fb, lx0 + 2 * cw + 16, cy0, lx1, cy1, th->green_bg, th->green,
                  "GS", o3, "", th->muted, th->green, th->muted, PK_AA_M);

    const int rx0 = RIGHT_X0 + 10, rx1 = RIGHT_X1 - 10, ry0 = PANE_Y0 + 10, ry1 = PANE_Y1 - 10;
    if (s_kp.open) {
        render_inline_kp(fb, th, rx0, ry0, rx1, ry1);
        return;
    }
    char v1[20], v2[20], v3[20], v4[20];
    snprintf(v1, sizeof(v1), "%03d deg", s_tc);
    snprintf(v2, sizeof(v2), "%d kt", s_tas);
    snprintf(v3, sizeof(v3), "%03d deg", s_wdir);
    snprintf(v4, sizeof(v4), "%d kt", s_wspd);
    draw_stepper(fb, th, rx0, ry0,       rx1, 52, pk_i18n_text(PK_TR_UIV2_TOOL_COURSE), v1, FLD_TC);
    draw_stepper(fb, th, rx0, ry0 + 60,  rx1, 52, pk_i18n_text(PK_TR_UIV2_TOOL_TAS),    v2, FLD_TAS);
    draw_stepper(fb, th, rx0, ry0 + 120, rx1, 52, pk_i18n_text(PK_TR_UIV2_TOOL_WDIR),   v3, FLD_WDIR);
    draw_stepper(fb, th, rx0, ry0 + 180, rx1, 52, pk_i18n_text(PK_TR_UIV2_TOOL_WSPD),   v4, FLD_WSPD);
}

/* ── Tool 2: Performance (DA + TAS + Standard Rate Turn) ──────────── */
static void render_perf(uint16_t *fb, const pk_theme_t *th)
{
    const float isa = 15.0f - 0.00198f * (float)s_pa;
    const int da = (int)lroundf((float)s_pa + 118.8f * ((float)s_oat - isa));
    const float d_ratio = powf(fmaxf(0.1f, 1.0f - 6.87535e-6f * (float)da), 4.25588f);
    const int tas_est = (int)lroundf((float)s_ias / sqrtf(d_ratio));
    const float to_fac = fmaxf(1.0f, 1.0f + ((float)da / 1000.0f) * 0.12f);
    const float bank_deg = atanf((float)tas_est / 364.0f) * 57.2957795f;
    const float rad_nm = (float)tas_est / (60.0f * (float)M_PI);

    const int lx0 = LEFT_X0 + 12, lx1 = LEFT_X1 - 12, ly0 = PANE_Y0 + 10;
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, lx0, ly0 + 5,
               pk_i18n_text(PK_TR_UIV2_TOOL_DA), th->text, PK_AA_S);
    draw_pill(fb, lx1 - 116, ly0, lx1, ly0 + 28, 8,
              th->green_bg, th->green, is_zh() ? "同步气压高" : "SYNC BARO", th->green, PK_AA_XS);
    add_hit(lx1 - 118, ly0 - 2, lx1 + 2, ly0 + 30, ACT_SYNC_PERF, 0);

    /* Gauge + Std Turn Box */
    const int vx0 = lx0, vy0 = ly0 + 34, vx1 = lx1, vy1 = PANE_Y1 - 96;
    pk_pfd_fill_round_rect(fb, vx0, vy0, vx1, vy1, 10, th->deep);
    pk_gfx_draw_round_rect_border(fb, vx0, vy0, vx1, vy1, 10, 1, th->border);

    char isabuf[36], tobuf[32];
    snprintf(isabuf, sizeof(isabuf), "ISA %+.1f C", (float)s_oat - isa);
    snprintf(tobuf, sizeof(tobuf), "T/O x%.2f", to_fac);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, vx0 + 12, vy0 + 12, isabuf, th->muted, PK_AA_S);
    int tow = pk_aa_text_width(tobuf, PK_AA_S);
    const uint16_t dcol = (da >= 6000) ? th->red : (da >= 3500 ? th->amber : th->green);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, vx1 - 38 - tow, vy0 + 12, tobuf, dcol, PK_AA_S);
    draw_zoom_badge(fb, th, vx0, vy0, vx1, vy1);

    /* Progress bar 0..10000 ft */
    const int bx0 = vx0 + 12, bx1 = vx1 - 12, by0 = vy0 + 44, by1 = by0 + 18;
    pk_pfd_fill_round_rect(fb, bx0, by0, bx1, by1, 7, th->surface2);
    int pct = (da * 100) / 10000;
    if (pct < 4) pct = 4;
    if (pct > 100) pct = 100;
    int fw = ((bx1 - bx0) * pct) / 100;
    if (fw > 4) pk_pfd_fill_round_rect(fb, bx0, by0, bx0 + fw, by1, 7, dcol);

    pk_pfd_fill_rect(fb, vx0 + 12, vy0 + 84, vx1 - 12, vy0 + 85, th->border);

    /* Integrated Standard Rate Turn (3 deg/s) readout */
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, vx0 + 12, vy0 + 96,
               pk_i18n_text(PK_TR_UIV2_TOOL_TURN), th->muted, PK_AA_XS);
    char tbuf[48];
    snprintf(tbuf, sizeof(tbuf), "%s %.1f deg   R %.2f NM",
             is_zh() ? "坡度" : "BANK", bank_deg, rad_nm);
    draw_text_clip(fb, vx0 + 12, vy0 + 118, (vx1 - vx0) - 24, tbuf, th->accent, PK_AA_S);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, vx0 + 12, vy0 + 144,
               "3 deg/s  |  360 deg = 120 s (2 min)", th->muted, PK_AA_XS);

    /* 2 Result Cards */
    const int cy0 = vy1 + 8, cy1 = PANE_Y1 - 10;
    const int cw = (lx1 - lx0 - 8) / 2;
    char o1[24], o2[24];
    snprintf(o1, sizeof(o1), "%d ft", da);
    snprintf(o2, sizeof(o2), "%d kt", tas_est);
    draw_res_card(fb, lx0, cy0, lx0 + cw, cy1,
                  da >= 6000 ? th->red_bg : (da >= 3500 ? th->deep : th->green_bg), dcol,
                  pk_i18n_text(PK_TR_UIV2_TOOL_DA), o1, "", th->muted, dcol, th->muted, PK_AA_L);
    draw_res_card(fb, lx0 + cw + 8, cy0, lx1, cy1, th->accent_bg, th->accent,
                  pk_i18n_text(PK_TR_UIV2_TOOL_TAS), o2, "", th->muted, th->accent, th->muted, PK_AA_L);

    const int rx0 = RIGHT_X0 + 10, rx1 = RIGHT_X1 - 10, ry0 = PANE_Y0 + 10, ry1 = PANE_Y1 - 10;
    if (s_kp.open) {
        render_inline_kp(fb, th, rx0, ry0, rx1, ry1);
        return;
    }
    char v1[20], v2[20], v3[20];
    snprintf(v1, sizeof(v1), "%d ft", s_pa);
    snprintf(v2, sizeof(v2), "%d C", s_oat);
    snprintf(v3, sizeof(v3), "%d kt", s_ias);
    draw_stepper(fb, th, rx0, ry0,       rx1, 56, pk_i18n_text(PK_TR_UIV2_TOOL_PA),  v1, FLD_PA);
    draw_stepper(fb, th, rx0, ry0 + 66,  rx1, 56, pk_i18n_text(PK_TR_UIV2_TOOL_OAT), v2, FLD_OAT);
    draw_stepper(fb, th, rx0, ry0 + 132, rx1, 56, pk_i18n_text(PK_TR_UIV2_TOOL_IAS), v3, FLD_IAS);
}

/* ── Tool 3: Top of Descent (TOD) + 2D Profile ────────────────────── */
static void render_tod(uint16_t *fb, const pk_theme_t *th)
{
    const int diff = (s_cur_alt > s_tgt_alt) ? (s_cur_alt - s_tgt_alt) : 0;
    int vs_fpm = 0;
    float tod_nm = 0.0f, mins = 0.0f;
    if (s_tod_mode == 0) {
        vs_fpm = (int)lroundf((float)s_gs * 5.31f);
        tod_nm = (float)diff / 1000.0f * 3.0f;
        mins   = (vs_fpm > 0) ? ((float)diff / (float)vs_fpm) : 0.0f;
    } else {
        vs_fpm = (s_tod_mode == 1) ? 500 : 700;
        mins   = (float)diff / (float)vs_fpm;
        tod_nm = ((float)s_gs / 60.0f) * mins;
    }

    const int lx0 = LEFT_X0 + 12, lx1 = LEFT_X1 - 12, ly0 = PANE_Y0 + 10;
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, lx0, ly0 + 5,
               pk_i18n_text(PK_TR_UIV2_TOOL_TOD), th->text, PK_AA_S);
    draw_pill(fb, lx1 - 122, ly0, lx1, ly0 + 28, 8,
              th->green_bg, th->green, is_zh() ? "同步高/速" : "SYNC ALT+GS", th->green, PK_AA_XS);
    add_hit(lx1 - 124, ly0 - 2, lx1 + 2, ly0 + 30, ACT_SYNC_TOD, 0);

    const int vx0 = lx0, vy0 = ly0 + 34, vx1 = lx1, vy1 = PANE_Y1 - 96;
    pk_pfd_fill_round_rect(fb, vx0, vy0, vx1, vy1, 10, th->deep);
    pk_gfx_draw_round_rect_border(fb, vx0, vy0, vx1, vy1, 10, 1, th->border);

    /* 2D Descent Profile Graphic */
    const int p0x = vx0 + 20, p0y = vy0 + 44;
    const int todx = vx0 + 115, tody = p0y;
    const int tgtx = vx1 - 74, tgty = vy1 - 36;
    for (int k = -1; k <= 1; ++k) {
        pk_pfd_draw_line(fb, p0x, p0y + k, todx, tody + k, th->accent);
        pk_pfd_draw_line(fb, todx, tody + k, tgtx, tgty + k, th->green);
    }
    pk_pfd_draw_line(fb, tgtx, tgty, vx1 - 18, tgty, th->muted);
    pk_pfd_fill_round_rect(fb, todx - 6, tody - 6, todx + 6, tody + 6, 6, th->amber);
    pk_pfd_fill_round_rect(fb, tgtx - 5, tgty - 5, tgtx + 5, tgty + 5, 5, th->green);

    char b1[24], b2[24], b3[28];
    snprintf(b1, sizeof(b1), "%d ft", s_cur_alt);
    snprintf(b2, sizeof(b2), "%d ft", s_tgt_alt);
    snprintf(b3, sizeof(b3), "TOD %.1f NM", tod_nm);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, p0x, p0y - 22, b1, th->text, PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, todx - 24, tody - 24, b3, th->amber, PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, tgtx - 10, tgty - 20, b2, th->green, PK_AA_XS);
    draw_zoom_badge(fb, th, vx0, vy0, vx1, vy1);

    const int cy0 = vy1 + 8, cy1 = PANE_Y1 - 10;
    const int cw = (lx1 - lx0 - 8) / 2;
    char o1[24], o2[24], s1[24];
    snprintf(o1, sizeof(o1), "%.1f NM", tod_nm);
    snprintf(s1, sizeof(s1), "%.1f min", mins);
    snprintf(o2, sizeof(o2), "-%d fpm", vs_fpm);
    draw_res_card(fb, lx0, cy0, lx0 + cw, cy1, th->accent_bg, th->accent,
                  "TOD", o1, s1, th->muted, th->accent, th->muted, PK_AA_L);
    draw_res_card(fb, lx0 + cw + 8, cy0, lx1, cy1, th->green_bg, th->green,
                  pk_i18n_text(PK_TR_UIV2_TOOL_VSI), o2, "", th->muted, th->green, th->muted, PK_AA_M);

    const int rx0 = RIGHT_X0 + 10, rx1 = RIGHT_X1 - 10, ry0 = PANE_Y0 + 10, ry1 = PANE_Y1 - 10;
    if (s_kp.open) {
        render_inline_kp(fb, th, rx0, ry0, rx1, ry1);
        return;
    }

    /* Mode selector: 3 deg | 500 fpm | 700 fpm */
    const char *ml[3] = { "3 deg", "500 fpm", "700 fpm" };
    const int mw = (rx1 - rx0 - 12) / 3;
    for (int i = 0; i < 3; ++i) {
        int mx0 = rx0 + i * (mw + 6);
        bool on = (s_tod_mode == i);
        draw_pill(fb, mx0, ry0, mx0 + mw, ry0 + 32, 8,
                  on ? th->accent_bg : th->surface2, on ? th->accent : th->border,
                  ml[i], on ? th->accent : th->text, PK_AA_XS);
        add_hit(mx0, ry0, mx0 + mw, ry0 + 32, ACT_TOD_MODE, i);
    }

    char v1[20], v2[20], v3[20];
    snprintf(v1, sizeof(v1), "%d ft", s_cur_alt);
    snprintf(v2, sizeof(v2), "%d ft", s_tgt_alt);
    snprintf(v3, sizeof(v3), "%d kt", s_gs);
    draw_stepper(fb, th, rx0, ry0 + 42,  rx1, 54, pk_i18n_text(PK_TR_UIV2_TOOL_CUR_ALT), v1, FLD_CUR_ALT);
    draw_stepper(fb, th, rx0, ry0 + 104, rx1, 54, pk_i18n_text(PK_TR_UIV2_TOOL_TGT_ALT), v2, FLD_TGT_ALT);
    draw_stepper(fb, th, rx0, ry0 + 166, rx1, 54, pk_i18n_text(PK_TR_UIV2_TOOL_GS),      v3, FLD_GS);
}

/* ── Tool 4: Fuel & ETE + 45-min Reserve Bar + Aircraft Presets ───── */
static void render_fuel(uint16_t *fb, const pk_theme_t *th)
{
    const float ete_hr   = (s_gs > 0) ? ((float)s_dist / (float)s_gs) : 0.0f;
    const int   ete_m    = (int)lroundf(ete_hr * 60.0f);
    const float endur_hr = (s_fuel_flow > 0.1) ? ((float)s_fuel_qty / (float)s_fuel_flow) : 0.0f;
    const int   end_m    = (int)lroundf(endur_hr * 60.0f);
    const float fuel_req = ete_hr * (float)s_fuel_flow;
    const float rem_gal  = (float)s_fuel_qty - fuel_req;
    const int   rem_m    = (int)lroundf((rem_gal / fmaxf(0.1f, (float)s_fuel_flow)) * 60.0f);
    const float res_gal  = 0.75f * (float)s_fuel_flow;
    const bool  danger   = (rem_gal < 0.0f);
    const bool  warn     = (!danger && rem_m < 45);
    const uint16_t scol  = danger ? th->red : (warn ? th->amber : th->green);

    const int lx0 = LEFT_X0 + 12, lx1 = LEFT_X1 - 12, ly0 = PANE_Y0 + 10;
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, lx0, ly0 + 5,
               pk_i18n_text(PK_TR_UIV2_TOOL_FUEL), th->text, PK_AA_S);

    const int vx0 = lx0, vy0 = ly0 + 34, vx1 = lx1, vy1 = PANE_Y1 - 92;
    pk_pfd_fill_round_rect(fb, vx0, vy0, vx1, vy1, 10, th->deep);
    pk_gfx_draw_round_rect_border(fb, vx0, vy0, vx1, vy1, 10, 1, th->border);

    char t1[32], t2[32];
    snprintf(t1, sizeof(t1), "%s %.1f gal", pk_i18n_text(PK_TR_UIV2_TOOL_FUEL_REQ), fuel_req);
    snprintf(t2, sizeof(t2), danger ? "SHORT %.1fg" : "REM %.1fg (%dm)",
             fabsf(rem_gal), rem_m);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, vx0 + 12, vy0 + 18, t1, th->text, PK_AA_S);
    int w2 = pk_aa_text_width(t2, PK_AA_S);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, vx1 - 38 - w2, vy0 + 18, t2, scol, PK_AA_S);
    draw_zoom_badge(fb, th, vx0, vy0, vx1, vy1);

    /* Fuel usage bar + 45m reserve red marker */
    const int bx0 = vx0 + 12, bx1 = vx1 - 12, by0 = vy0 + 58, by1 = by0 + 26;
    pk_pfd_fill_round_rect(fb, bx0, by0, bx1, by1, 8, th->surface2);
    float pct_use = (s_fuel_qty > 0.1) ? (fuel_req / (float)s_fuel_qty) : 1.0f;
    if (pct_use < 0.0f) pct_use = 0.0f;
    if (pct_use > 1.0f) pct_use = 1.0f;
    int uw = (int)lroundf((float)(bx1 - bx0) * pct_use);
    if (uw > 4) pk_pfd_fill_round_rect(fb, bx0, by0, bx0 + uw, by1, 8, danger ? th->red : (warn ? th->amber : th->accent));

    float pct_res = (s_fuel_qty > 0.1) ? (((float)s_fuel_qty - res_gal) / (float)s_fuel_qty) : 0.0f;
    if (pct_res > 0.05f && pct_res < 0.98f) {
        int rx = bx0 + (int)lroundf((float)(bx1 - bx0) * pct_res);
        pk_pfd_fill_rect(fb, rx - 1, by0 - 4, rx + 2, by1 + 4, th->red);
    }
    char rbuf[40];
    snprintf(rbuf, sizeof(rbuf), "45m RES: %.1f gal / %.0f gal", res_gal, s_fuel_qty);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, bx0, by1 + 14, rbuf, th->red, PK_AA_XS);

    /* 3 Result Cards */
    const int cy0 = vy1 + 8, cy1 = PANE_Y1 - 10;
    const int cw = (lx1 - lx0 - 16) / 3;
    char o1[16], o2[16], o3[16];
    snprintf(o1, sizeof(o1), "%dh%02dm", ete_m / 60, ete_m % 60);
    snprintf(o2, sizeof(o2), "%dh%02dm", end_m / 60, end_m % 60);
    snprintf(o3, sizeof(o3), "%.1fg", rem_gal);
    draw_res_card(fb, lx0, cy0, lx0 + cw, cy1, th->accent_bg, th->accent,
                  pk_i18n_text(PK_TR_UIV2_TOOL_ETE), o1, "", th->muted, th->accent, th->muted, PK_AA_M);
    draw_res_card(fb, lx0 + cw + 8, cy0, lx0 + 2 * cw + 8, cy1, th->surface2, th->border,
                  pk_i18n_text(PK_TR_UIV2_TOOL_ENDUR), o2, "", th->muted, th->text, th->muted, PK_AA_M);
    draw_res_card(fb, lx0 + 2 * cw + 16, cy0, lx1, cy1,
                  danger ? th->red_bg : (warn ? th->deep : th->green_bg), scol,
                  is_zh() ? "剩余" : "REM", o3, "", th->muted, scol, th->muted, PK_AA_M);

    const int rx0 = RIGHT_X0 + 10, rx1 = RIGHT_X1 - 10, ry0 = PANE_Y0 + 10, ry1 = PANE_Y1 - 10;
    if (s_kp.open) {
        render_inline_kp(fb, th, rx0, ry0, rx1, ry1);
        return;
    }

    /* Aircraft quick presets */
    const char *ac_lbl[3] = { "C172", "DA40", "SR22" };
    const int aw = (rx1 - rx0 - 12) / 3;
    for (int i = 0; i < 3; ++i) {
        int ax0 = rx0 + i * (aw + 6);
        bool on = (s_ac_preset == i);
        draw_pill(fb, ax0, ry0, ax0 + aw, ry0 + 30, 8,
                  on ? th->accent_bg : th->surface2, on ? th->accent : th->border,
                  ac_lbl[i], on ? th->accent : th->text, PK_AA_XS);
        add_hit(ax0, ry0, ax0 + aw, ry0 + 30, ACT_AC_PRESET, i);
    }

    char v1[20], v2[20], v3[20], v4[20];
    snprintf(v1, sizeof(v1), "%d NM", s_dist);
    snprintf(v2, sizeof(v2), "%d kt", s_gs);
    snprintf(v3, sizeof(v3), "%.0f gal", s_fuel_qty);
    snprintf(v4, sizeof(v4), "%.1f gph", s_fuel_flow);
    draw_stepper(fb, th, rx0, ry0 + 38,  rx1, 50, pk_i18n_text(PK_TR_UIV2_TOOL_DIST),      v1, FLD_DIST);
    draw_stepper(fb, th, rx0, ry0 + 94,  rx1, 50, pk_i18n_text(PK_TR_UIV2_TOOL_GS),        v2, FLD_GS);
    draw_stepper(fb, th, rx0, ry0 + 150, rx1, 50, pk_i18n_text(PK_TR_UIV2_TOOL_FUEL_QTY),  v3, FLD_FUEL_QTY);
    draw_stepper(fb, th, rx0, ry0 + 206, rx1, 50, pk_i18n_text(PK_TR_UIV2_TOOL_FUEL_FLOW), v4, FLD_FUEL_FLOW);
}

/* ── Tool 5: Bidirectional Unit Converter ─────────────────────────── */
static void render_unit(uint16_t *fb, const pk_theme_t *th)
{
    const int lx0 = LEFT_X0 + 12, lx1 = LEFT_X1 - 12, ly0 = PANE_Y0 + 10;
    static const pk_tr_id_t cats[6] = {
        PK_TR_UIV2_TOOL_SPEED, PK_TR_UIV2_TOOL_DIST_U, PK_TR_UIV2_TOOL_ALTITUDE,
        PK_TR_UIV2_TOOL_PRESSURE, PK_TR_UIV2_TOOL_TEMP, PK_TR_UIV2_TOOL_FUEL_U
    };
    const int cw = ((lx1 - lx0) - 25) / 6;
    for (int i = 0; i < 6; ++i) {
        int cx0 = lx0 + i * (cw + 5);
        bool on = (s_unit_cat == i);
        draw_pill(fb, cx0, ly0, cx0 + cw, ly0 + 34, 8,
                  on ? th->accent_bg : th->surface2, on ? th->accent : th->border,
                  pk_i18n_text(cats[i]), on ? th->accent : th->text, PK_AA_XS);
        add_hit(cx0, ly0, cx0 + cw, ly0 + 34, ACT_UNIT_CAT, i);
    }

    const int n_rows = unit_row_count(s_unit_cat);
    const int rh = 62, gap = 10;
    int y = ly0 + 48;
    for (int r = 0; r < n_rows; ++r, y += rh + gap) {
        const bool active = (s_unit_row == r);
        pk_gfx_draw_accent_card(fb, lx0, y, lx1, y + rh, 10, active ? 5 : 0,
                                th->accent, active ? th->accent_bg : th->surface2,
                                active ? th->accent : th->border);
        const char *uk = unit_row_label(s_unit_cat, r);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, lx0 + 16, y + (rh - PK_AA_S_H) / 2,
                   uk, active ? th->accent : th->muted, PK_AA_S);

        char vbuf[24];
        unit_format_val(s_unit_cat, r, unit_from_base(s_unit_cat, r, s_unit_base_val),
                        vbuf, sizeof(vbuf));
        int vw = pk_aa_text_width(vbuf, PK_AA_L);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, lx1 - 14 - vw, y + (rh - PK_AA_L_H) / 2,
                   vbuf, active ? th->accent : th->text, PK_AA_L);
        add_hit(lx0, y, lx1, y + rh, ACT_UNIT_ROW, r);
    }

    /* Always show inline preventive keypad on the right for zero-click unit typing! */
    if (!s_kp.open || s_kp.field != FLD_UNIT_VAL) {
        open_field_kp(FLD_UNIT_VAL);
    }
    render_inline_kp(fb, th, RIGHT_X0 + 10, PANE_Y0 + 10, RIGHT_X1 - 10, PANE_Y1 - 10);
}

/* ── Tool 6: Cockpit Stopwatch (MM:SS.d) & Persistent Tank Timer ──── */
static void format_sw_tenth(int64_t ms, char *out, size_t cap)
{
    if (ms < 0) ms = 0;
    int64_t t = ms / 100;
    int d = (int)(t % 10);
    int s = (int)((t / 10) % 60);
    int m = (int)(t / 600);
    snprintf(out, cap, "%02d:%02d.%d", m, s, d);
}

static int tank_remain_sec(int64_t now_ms)
{
    if (s_tank_min <= 0) return 0;
    int elapsed = (int)((now_ms - s_tank_start_ms) / 1000);
    int rem = s_tank_min * 60 - elapsed;
    return rem > 0 ? rem : 0;
}

static void render_timer(uint16_t *fb, const pk_theme_t *th, int64_t now_ms)
{
    if (s_sw_reset_arm > 0 && now_ms > s_sw_reset_arm) s_sw_reset_arm = 0;

    const int64_t tot_ms = s_sw_acc_ms + (s_sw_running ? (now_ms - s_sw_start_ms) : 0);
    const int trem = tank_remain_sec(now_ms);
    const bool tank_alert = (s_tank_min > 0 && trem <= 0);
    const bool armed = (s_sw_reset_arm > 0);
    const bool day = pk_ui_theme_is_day();

    const int lx0 = LEFT_X0 + 12, lx1 = LEFT_X1 - 12, ly0 = PANE_Y0 + 10;

    /* Large crisp MM:SS.d display */
    const int dy0 = ly0, dy1 = ly0 + 114;
    pk_pfd_fill_round_rect(fb, lx0, dy0, lx1, dy1, 12, tank_alert ? th->red_bg : th->accent_bg);
    pk_gfx_draw_round_rect_border(fb, lx0, dy0, lx1, dy1, 12, 2, tank_alert ? th->red : th->accent);

    char tbuf[24];
    format_sw_tenth(tot_ms, tbuf, sizeof(tbuf));
    int tw = pk_aa_text_width(tbuf, PK_AA_XL);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, (lx0 + lx1 - tw) / 2, dy0 + 18,
               tbuf, tank_alert ? th->red : th->accent, PK_AA_XL);

    char sub[48];
    if (tank_alert) {
        snprintf(sub, sizeof(sub), "%s", pk_i18n_text(PK_TR_UIV2_TOOL_TANK_ALERT));
    } else if (s_tank_min > 0) {
        snprintf(sub, sizeof(sub), "TANK %02d:%02d", trem / 60, trem % 60);
    } else {
        snprintf(sub, sizeof(sub), "MM:SS.d");
    }
    int sw = pk_aa_text_width(sub, PK_AA_S);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, (lx0 + lx1 - sw) / 2, dy1 - PK_AA_S_H - 12,
               sub, tank_alert ? th->red : th->muted, PK_AA_S);
    draw_zoom_badge(fb, th, lx0, dy0, lx1, dy1);

    /* 3 Main Buttons: Start/Pause | Lap | Reset */
    const int by0 = dy1 + 12, by1 = by0 + 54;
    const int bw = (lx1 - lx0 - 16) / 3;
    draw_pill(fb, lx0, by0, lx0 + bw, by1, 10,
              s_sw_running ? th->deep : th->accent,
              s_sw_running ? th->amber : th->accent,
              pk_i18n_text(s_sw_running ? PK_TR_UIV2_TOOL_PAUSE : PK_TR_UIV2_TOOL_START),
              s_sw_running ? th->amber : (day ? pk_rgb565(255,255,255) : pk_rgb565(6,16,26)),
              PK_AA_S);
    add_hit(lx0, by0, lx0 + bw, by1, ACT_SW_TOGGLE, 0);

    draw_pill(fb, lx0 + bw + 8, by0, lx0 + 2 * bw + 8, by1, 10,
              th->surface2, th->accent, pk_i18n_text(PK_TR_UIV2_TOOL_LAP), th->text, PK_AA_S);
    add_hit(lx0 + bw + 8, by0, lx0 + 2 * bw + 8, by1, ACT_SW_LAP, 0);

    draw_pill(fb, lx0 + 2 * bw + 16, by0, lx1, by1, 10,
              armed ? th->red : th->surface2, armed ? th->red : th->border,
              pk_i18n_text(armed ? PK_TR_UIV2_TOOL_RESET_CONFIRM : PK_TR_UIV2_TOOL_RESET),
              armed ? pk_rgb565(255, 255, 255) : th->text, PK_AA_S);
    add_hit(lx0 + 2 * bw + 16, by0, lx1, by1, ACT_SW_RESET, 0);

    /* Persistent Fuel Tank Countdown Presets: 15 | 30 | 45 | 60 min + Clear */
    const int ty0 = by1 + 24;
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, lx0, ty0,
               is_zh() ? "油箱换油提醒" : "FUEL TANK REMINDER",
               th->muted, PK_AA_XS);
    if (s_tank_min > 0) {
        draw_pill(fb, lx1 - 68, ty0 - 4, lx1, ty0 + 22, 7,
                  th->red_bg, th->red, pk_i18n_text(PK_TR_KBD_CANCEL), th->red, PK_AA_XS);
        add_hit(lx1 - 70, ty0 - 6, lx1 + 2, ty0 + 24, ACT_TANK_SET, 0);
    }

    const int mins[4] = { 15, 30, 45, 60 };
    const int tw4 = (lx1 - lx0 - 18) / 4;
    const int py0 = ty0 + 28, py1 = py0 + 46;
    for (int i = 0; i < 4; ++i) {
        int px0 = lx0 + i * (tw4 + 6);
        bool on = (s_tank_min == mins[i]);
        char ml[12];
        snprintf(ml, sizeof(ml), "%dm", mins[i]);
        draw_pill(fb, px0, py0, px0 + tw4, py1, 10,
                  on ? th->accent_bg : th->surface2,
                  on ? th->accent : th->border,
                  ml, on ? th->accent : th->text, PK_AA_M);
        add_hit(px0, py0, px0 + tw4, py1, ACT_TANK_SET, mins[i]);
    }

    /* Right Pane: Multi-Lap History (latest 7 visible) */
    const int rx0 = RIGHT_X0 + 10, rx1 = RIGHT_X1 - 10, ry0 = PANE_Y0 + 10, ry1 = PANE_Y1 - 10;
    char lhdr[32];
    snprintf(lhdr, sizeof(lhdr), "%s (%d)", pk_i18n_text(PK_TR_UIV2_TOOL_LAP), s_sw_lap_seq);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx0, ry0 + 4, lhdr, th->muted, PK_AA_S);

    const int box_y0 = ry0 + 30;
    pk_pfd_fill_round_rect(fb, rx0, box_y0, rx1, ry1, 10, th->deep);
    pk_gfx_draw_round_rect_border(fb, rx0, box_y0, rx1, ry1, 10, 1, th->border);

    if (s_sw_lap_cnt == 0) {
        const char *nl = pk_i18n_text(PK_TR_UIV2_TOOL_NO_LAPS);
        int nw = pk_aa_text_width(nl, PK_AA_S);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, (rx0 + rx1 - nw) / 2,
                   (box_y0 + ry1 - PK_AA_S_H) / 2, nl, th->muted, PK_AA_S);
    } else {
        const int show = s_sw_lap_cnt > 7 ? 7 : s_sw_lap_cnt;
        for (int i = 0; i < show; ++i) {
            const int idx = s_sw_lap_cnt - 1 - i;
            const int lap_no = s_sw_lap_seq - i;
            const int64_t lap_ms = s_sw_laps_ms[idx];
            const int64_t prev_ms = (idx > 0) ? s_sw_laps_ms[idx - 1] : 0;
            char a_str[16], d_str[16], line[48];
            format_sw_tenth(lap_ms, a_str, sizeof(a_str));
            format_sw_tenth(lap_ms - prev_ms, d_str, sizeof(d_str));
            snprintf(line, sizeof(line), "#%-2d  %s   (+%s)", lap_no, a_str, d_str);
            int ly = box_y0 + 10 + i * 44;
            pk_gfx_draw_accent_card(fb, rx0 + 8, ly, rx1 - 8, ly + 36, 8, i == 0 ? 5 : 0,
                                    th->accent, i == 0 ? th->accent_bg : th->surface2,
                                    i == 0 ? th->accent : th->border);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx0 + 20, ly + (36 - PK_AA_S_H) / 2,
                       line, i == 0 ? th->accent : th->text, PK_AA_S);
        }
    }
}

/* ── Fullscreen Tap-to-Zoom Result & Radar View ───────────────────── */
static void render_zoom_xwind(uint16_t *fb, const pk_theme_t *th,
                              int x0, int y0, int x1, int y1)
{
    const float rad = (float)(s_wdir - s_rwy) * 0.0174532925f;
    const int hw = (int)lroundf((float)s_wspd * cosf(rad));
    const int xw = (int)lroundf((float)s_wspd * sinf(rad));
    const int xw_abs = abs(xw);
    const bool xw_danger = (xw_abs >= 15);
    const bool xw_warn   = (xw_abs >= 10 && xw_abs < 15);
    const uint16_t wcol  = xw_danger ? th->red : (xw_warn ? th->amber : th->accent);
    const uint16_t hwcol = hw >= 0 ? th->green : th->amber;

    /* Left large radar dial container */
    const int rx1 = x0 + 436;
    pk_pfd_fill_round_rect(fb, x0, y0, rx1, y1, 12, th->deep);
    pk_gfx_draw_round_rect_border(fb, x0, y0, rx1, y1, 12, 1, th->border);

    const int cx = (x0 + rx1) / 2;
    const int cy = (y0 + y1) / 2;
    const int rad_px = ((y1 - y0) / 2) - 28; /* ~144 px */

    draw_circle_outline(fb, cx, cy, rad_px, th->border);
    draw_circle_outline(fb, cx, cy, (rad_px * 3) / 4, th->surface2);
    draw_circle_outline(fb, cx, cy, rad_px / 2, th->surface2);

    /* 30 deg radial ticks & degree markings */
    for (int deg = 0; deg < 360; deg += 30) {
        const float a = (float)deg * 0.0174532925f;
        const float sx = sinf(a), sy = -cosf(a);
        const int inner = (deg % 90 == 0) ? (rad_px - 10) : (rad_px - 6);
        pk_pfd_draw_line(fb,
                         cx + (int)lroundf(sx * (float)inner),
                         cy + (int)lroundf(sy * (float)inner),
                         cx + (int)lroundf(sx * (float)rad_px),
                         cy + (int)lroundf(sy * (float)rad_px),
                         (deg % 90 == 0) ? th->text : th->muted);
        char lbl[8];
        if      (deg == 0)   snprintf(lbl, sizeof(lbl), "N");
        else if (deg == 90)  snprintf(lbl, sizeof(lbl), "E");
        else if (deg == 180) snprintf(lbl, sizeof(lbl), "S");
        else if (deg == 270) snprintf(lbl, sizeof(lbl), "W");
        else                 snprintf(lbl, sizeof(lbl), "%02d", deg / 10);
        const pk_aa_size_t lsz = (deg % 90 == 0) ? PK_AA_S : PK_AA_XS;
        const int lw = pk_aa_text_width(lbl, lsz);
        const int lh = pk_aa_cell_h(lsz);
        const int lr = rad_px + ((deg % 90 == 0) ? 14 : 13);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                   cx + (int)lroundf(sx * (float)lr) - lw / 2,
                   cy + (int)lroundf(sy * (float)lr) - lh / 2,
                   lbl, (deg % 90 == 0) ? th->text : th->muted, lsz);
    }

    /* Wide realistic rotated runway strip + threshold bars */
    const float rr = (float)s_rwy * 0.0174532925f;
    const float rdx = sinf(rr), rdy = -cosf(rr);
    const float rpx = -rdy, rpy = rdx;
    const float rlen = (float)(rad_px - 16);
    for (int off = -13; off <= 13; ++off) {
        uint16_t rcol = (abs(off) == 13) ? pk_rgb565(200, 212, 228)
                                         : pk_rgb565(44, 58, 78);
        int px0 = cx + (int)lroundf(-rdx * rlen + rpx * (float)off);
        int py0 = cy + (int)lroundf(-rdy * rlen + rpy * (float)off);
        int px1 = cx + (int)lroundf( rdx * rlen + rpx * (float)off);
        int py1 = cy + (int)lroundf( rdy * rlen + rpy * (float)off);
        pk_pfd_draw_line(fb, px0, py0, px1, py1, rcol);
    }
    /* Dashed runway centerline */
    draw_dashed_line(fb,
                     cx - (int)lroundf(rdx * (rlen - 18.0f)),
                     cy - (int)lroundf(rdy * (rlen - 18.0f)),
                     cx + (int)lroundf(rdx * (rlen - 18.0f)),
                     cy + (int)lroundf(rdy * (rlen - 18.0f)),
                     10, pk_rgb565(240, 245, 252));
    /* Threshold piano-key bars at both ends */
    for (int end = -1; end <= 1; end += 2) {
        const float b0 = (rlen - 14.0f) * (float)end;
        const float b1 = (rlen - 3.0f) * (float)end;
        for (int off = -9; off <= 9; off += 4) {
            pk_pfd_draw_line(fb,
                             cx + (int)lroundf(rdx * b0 + rpx * (float)off),
                             cy + (int)lroundf(rdy * b0 + rpy * (float)off),
                             cx + (int)lroundf(rdx * b1 + rpx * (float)off),
                             cy + (int)lroundf(rdy * b1 + rpy * (float)off),
                             pk_rgb565(245, 248, 255));
        }
    }

    /* Wind vector + Orthogonal Headwind/Crosswind projection guide lines */
    if (s_wspd > 0) {
        const float wr = (float)s_wdir * 0.0174532925f;
        const float wdx = sinf(wr), wdy = -cosf(wr);
        const float vlen = (float)(rad_px - 8);
        const int sx = cx + (int)lroundf(wdx * vlen);
        const int sy = cy + (int)lroundf(wdy * vlen);
        const int ex = cx + (int)lroundf(wdx * 18.0f);
        const int ey = cy + (int)lroundf(wdy * 18.0f);

        /* Project wind origin onto runway axis to visualize HW & XW components */
        const float proj_hw = (wdx * rdx + wdy * rdy) * vlen;
        const int hpx = cx + (int)lroundf(rdx * proj_hw);
        const int hpy = cy + (int)lroundf(rdy * proj_hw);
        draw_dashed_line(fb, sx, sy, hpx, hpy, 5, wcol);
        draw_dashed_line(fb, cx, cy, hpx, hpy, 5, hwcol);

        /* Bold incoming wind arrow */
        draw_arrow(fb, sx, sy, ex, ey, 2, 14, wcol);
    }

    /* Right Telemetry Column */
    const int tx0 = rx1 + 12, tx1 = x1;
    char rwy_str[32], wind_str[32], ang_str[24];
    int rwy_no = ((s_rwy % 360 + 360) % 360 + 5) / 10;
    if (rwy_no == 0 || rwy_no > 36) rwy_no = 36;
    if (s_rwy_tag[0]) snprintf(rwy_str, sizeof(rwy_str), "RWY %s (%03d deg)", s_rwy_tag, s_rwy);
    else              snprintf(rwy_str, sizeof(rwy_str), "RWY %02d (%03d deg)", rwy_no, s_rwy);
    snprintf(wind_str, sizeof(wind_str), "%03d deg / %d kt", s_wdir, s_wspd);
    int rel_ang = abs(((s_wdir - s_rwy + 540) % 360) - 180);
    snprintf(ang_str, sizeof(ang_str), "ANG %d deg", rel_ang);

    draw_res_card(fb, tx0, y0, tx1, y0 + 88, th->surface2, th->border,
                  rwy_str, wind_str, ang_str, th->text, th->accent, th->muted, PK_AA_M);

    char v_hw[24], v_xw[24], s_xw[28];
    snprintf(v_hw, sizeof(v_hw), "%d kt", abs(hw));
    snprintf(v_xw, sizeof(v_xw), "%d kt", xw_abs);
    snprintf(s_xw, sizeof(s_xw), xw_danger ? "> 15 kt LIMIT!" : (xw >= 0 ? "FROM RIGHT" : "FROM LEFT"));

    draw_res_card(fb, tx0, y0 + 100, tx1, y0 + 218,
                  hw >= 0 ? th->green_bg : th->deep, hwcol,
                  pk_i18n_text(hw >= 0 ? PK_TR_UIV2_TOOL_HEADWIND : PK_TR_UIV2_TOOL_TAILWIND),
                  v_hw, hw < 0 ? "TAILWIND CAUTION" : "OK",
                  th->muted, hwcol, hw < 0 ? th->amber : th->green, PK_AA_XL);

    draw_res_card(fb, tx0, y0 + 230, tx1, y1,
                  xw_danger ? th->red_bg : (xw_warn ? th->deep : th->accent_bg), wcol,
                  pk_i18n_text(xw >= 0 ? PK_TR_UIV2_TOOL_RIGHT_XW : PK_TR_UIV2_TOOL_LEFT_XW),
                  v_xw, s_xw,
                  th->muted, wcol, xw_danger ? th->red : th->muted, PK_AA_XL);
}

static void render_zoom_wca(uint16_t *fb, const pk_theme_t *th,
                            int x0, int y0, int x1, int y1)
{
    const float tc_r = (float)s_tc * 0.0174532925f;
    const float wd_r = (float)s_wdir * 0.0174532925f;
    const float tas  = (float)(s_tas > 30 ? s_tas : 30);
    float swc = ((float)s_wspd / tas) * sinf(wd_r - tc_r);
    if (swc > 0.99f) swc = 0.99f;
    if (swc < -0.99f) swc = -0.99f;
    const float wca_r = asinf(swc);
    const int wca_d = (int)lroundf(wca_r * 57.2957795f);
    const int th_d  = ((s_tc + wca_d) % 360 + 360) % 360;
    int gs = (int)lroundf(tas * cosf(wca_r) - (float)s_wspd * cosf(wd_r - tc_r));
    if (gs < 0) gs = 0;

    const int rx1 = x0 + 436;
    pk_pfd_fill_round_rect(fb, x0, y0, rx1, y1, 12, th->deep);
    pk_gfx_draw_round_rect_border(fb, x0, y0, rx1, y1, 12, 1, th->border);

    const int cx = (x0 + rx1) / 2;
    const int cy = (y0 + y1) / 2;
    const int rad_px = ((y1 - y0) / 2) - 26;
    const float max_v = fmaxf(tas, fmaxf((float)gs, 60.0f));
    const float sc = (float)(rad_px - 8) / max_v;

    draw_circle_outline(fb, cx, cy, rad_px, th->border);
    draw_circle_outline(fb, cx, cy, (rad_px * 2) / 3, th->surface2);
    draw_circle_outline(fb, cx, cy, rad_px / 3, th->surface2);

    /* Ring speed labels & cardinal markers */
    for (int deg = 0; deg < 360; deg += 30) {
        const float a = (float)deg * 0.0174532925f;
        const float sx = sinf(a), sy = -cosf(a);
        const int inner = (deg % 90 == 0) ? (rad_px - 9) : (rad_px - 5);
        pk_pfd_draw_line(fb,
                         cx + (int)lroundf(sx * (float)inner),
                         cy + (int)lroundf(sy * (float)inner),
                         cx + (int)lroundf(sx * (float)rad_px),
                         cy + (int)lroundf(sy * (float)rad_px),
                         (deg % 90 == 0) ? th->text : th->muted);
    }
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, cx - 5, cy - rad_px - 19, "N", th->text, PK_AA_S);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, cx + rad_px + 7, cy - 8, "E", th->text, PK_AA_S);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, cx - 5, cy + rad_px + 4, "S", th->text, PK_AA_S);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, cx - rad_px - 19, cy - 8, "W", th->text, PK_AA_S);

    char sp_lbl[16];
    snprintf(sp_lbl, sizeof(sp_lbl), "%dkt", (int)lroundf(max_v));
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + 10, y0 + 10, sp_lbl, th->muted, PK_AA_XS);

    /* Vector arrows: TH (cyan), GS (green), Wind (amber) */
    const float th_r = (float)th_d * 0.0174532925f;
    const int thx = cx + (int)lroundf(sinf(th_r) * tas * sc);
    const int thy = cy - (int)lroundf(cosf(th_r) * tas * sc);
    const int gsx = cx + (int)lroundf(sinf(tc_r) * (float)gs * sc);
    const int gsy = cy - (int)lroundf(cosf(tc_r) * (float)gs * sc);

    draw_arrow(fb, cx, cy, thx, thy, 2, 12, th->accent);
    draw_arrow(fb, cx, cy, gsx, gsy, 2, 12, th->green);
    if (s_wspd > 0) {
        draw_arrow(fb, thx, thy, gsx, gsy, 1, 10, th->amber);
    }
    pk_pfd_fill_round_rect(fb, cx - 4, cy - 4, cx + 4, cy + 4, 4, th->text);

    /* Legend bottom-left inside radar */
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + 12, y1 - 54, "TH / TAS", th->accent, PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + 12, y1 - 38, "TC / GS",  th->green,  PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + 12, y1 - 22, "WIND",     th->amber,  PK_AA_XS);

    /* Right Telemetry Column */
    const int tx0 = rx1 + 12, tx1 = x1;
    char in1[36], in2[36], o1[20], o2[20], o3[20];
    snprintf(in1, sizeof(in1), "TC %03d  |  TAS %d kt", s_tc, s_tas);
    snprintf(in2, sizeof(in2), "WIND %03d / %d kt", s_wdir, s_wspd);
    snprintf(o1, sizeof(o1), "%+d deg", wca_d);
    snprintf(o2, sizeof(o2), "%03d deg", th_d);
    snprintf(o3, sizeof(o3), "%d kt", gs);

    draw_res_card(fb, tx0, y0,       tx1, y0 + 74, th->surface2, th->border,
                  in1, in2, "", th->muted, th->text, th->muted, PK_AA_S);
    draw_res_card(fb, tx0, y0 + 84,  tx1, y0 + 170, th->deep, th->amber,
                  "WCA", o1, wca_d >= 0 ? "CORRECT RIGHT" : "CORRECT LEFT",
                  th->muted, th->amber, th->muted, PK_AA_L);
    draw_res_card(fb, tx0, y0 + 180, tx1, y0 + 266, th->accent_bg, th->accent,
                  "TRUE HDG (TH)", o2, "", th->muted, th->accent, th->muted, PK_AA_L);
    draw_res_card(fb, tx0, y0 + 276, tx1, y1,       th->green_bg, th->green,
                  "GROUND SPEED (GS)", o3, "", th->muted, th->green, th->muted, PK_AA_L);
}

static void render_zoom_perf(uint16_t *fb, const pk_theme_t *th,
                             int x0, int y0, int x1, int y1)
{
    const float isa = 15.0f - 0.00198f * (float)s_pa;
    const int da = (int)lroundf((float)s_pa + 118.8f * ((float)s_oat - isa));
    const float d_ratio = powf(fmaxf(0.1f, 1.0f - 6.87535e-6f * (float)da), 4.25588f);
    const int tas_est = (int)lroundf((float)s_ias / sqrtf(d_ratio));
    const float to_fac = fmaxf(1.0f, 1.0f + ((float)da / 1000.0f) * 0.12f);
    const float bank_deg = atanf((float)tas_est / 364.0f) * 57.2957795f;
    const float rad_nm = (float)tas_est / (60.0f * (float)M_PI);
    const uint16_t dcol = (da >= 6000) ? th->red : (da >= 3500 ? th->amber : th->green);

    /* Top Wide Density Altitude Gauge */
    const int gy1 = y0 + 144;
    pk_pfd_fill_round_rect(fb, x0, y0, x1, gy1, 12, th->deep);
    pk_gfx_draw_round_rect_border(fb, x0, y0, x1, gy1, 12, 1, dcol);

    char dstr[32], isastr[48], tostr[32];
    snprintf(dstr, sizeof(dstr), "DA %d ft", da);
    snprintf(isastr, sizeof(isastr), "PA %d ft  |  OAT %d C  |  ISA %+.1f C",
             s_pa, s_oat, (float)s_oat - isa);
    snprintf(tostr, sizeof(tostr), "T/O DIST x%.2f", to_fac);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + 16, y0 + 12, dstr, dcol, PK_AA_L);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + 210, y0 + 20, isastr, th->muted, PK_AA_S);
    int tow = pk_aa_text_width(tostr, PK_AA_M);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x1 - 16 - tow, y0 + 16, tostr, dcol, PK_AA_M);

    /* Segmented 0..10000 ft scale bar */
    const int bx0 = x0 + 20, bx1 = x1 - 20, by0 = y0 + 66, by1 = y0 + 96;
    const int bw = bx1 - bx0;
    pk_pfd_fill_round_rect(fb, bx0, by0, bx1, by1, 8, th->surface2);
    int pct = (da * 100) / 10000;
    if (pct < 2) pct = 2;
    if (pct > 100) pct = 100;
    int fw = (bw * pct) / 100;
    if (fw > 4) pk_pfd_fill_round_rect(fb, bx0, by0, bx0 + fw, by1, 8, dcol);

    /* Tick marks every 2000 ft */
    for (int k = 0; k <= 5; ++k) {
        int tx = bx0 + (bw * k) / 5;
        pk_pfd_fill_rect(fb, tx, by1 + 2, tx + 2, by1 + 9, th->muted);
        char tk[16];
        snprintf(tk, sizeof(tk), "%dk", k * 2);
        int tw = pk_aa_text_width(tk, PK_AA_XS);
        int lx = tx - tw / 2;
        if (lx < bx0) lx = bx0;
        if (lx + tw > bx1) lx = bx1 - tw;
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, lx, by1 + 12, tk, th->muted, PK_AA_XS);
    }

    /* Bottom Split: Left Standard Rate Turn Circle + Right Cards */
    const int ty0 = gy1 + 12, midx = x0 + 400;
    pk_pfd_fill_round_rect(fb, x0, ty0, midx, y1, 12, th->deep);
    pk_gfx_draw_round_rect_border(fb, x0, ty0, midx, y1, 12, 1, th->border);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + 14, ty0 + 10,
               pk_i18n_text(PK_TR_UIV2_TOOL_TURN), th->muted, PK_AA_S);

    const int tcx = x0 + 148, tcy = (ty0 + y1) / 2 + 12, tr = 68;
    draw_circle_outline(fb, tcx, tcy, tr, th->accent);
    draw_circle_outline(fb, tcx, tcy, tr - 1, th->accent);
    /* Radius line & label */
    pk_pfd_draw_line(fb, tcx, tcy, tcx + tr, tcy, th->amber);
    pk_pfd_fill_round_rect(fb, tcx - 3, tcy - 3, tcx + 3, tcy + 3, 3, th->amber);
    char rlbl[24];
    snprintf(rlbl, sizeof(rlbl), "R=%.2f NM", rad_nm);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, tcx + 6, tcy - 18, rlbl, th->amber, PK_AA_XS);

    /* Banked aircraft wings indicator on the right half of the turn box */
    const int wcx = midx - 86, wcy = tcy;
    const float br = bank_deg * 0.0174532925f;
    const int wx = (int)lroundf(cosf(br) * 44.0f);
    const int wy = (int)lroundf(sinf(br) * 44.0f);
    draw_dashed_line(fb, wcx - 48, wcy, wcx + 48, wcy, 4, th->border);
    for (int k = -2; k <= 2; ++k) {
        pk_pfd_draw_line(fb, wcx - wx, wcy - wy + k, wcx + wx, wcy + wy + k, th->green);
    }
    pk_pfd_fill_round_rect(fb, wcx - 6, wcy - 6, wcx + 6, wcy + 6, 6, th->text);
    char blbl[20];
    snprintf(blbl, sizeof(blbl), "%.1f deg", bank_deg);
    int bw_lbl = pk_aa_text_width(blbl, PK_AA_S);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, wcx - bw_lbl / 2, wcy + 36, blbl, th->green, PK_AA_S);

    /* Right side cards */
    const int rx0 = midx + 12;
    const int rh = (y1 - ty0 - 10) / 2;
    char o1[24], o2[32];
    snprintf(o1, sizeof(o1), "%d kt", tas_est);
    snprintf(o2, sizeof(o2), "%.1f deg  /  %.2f NM", bank_deg, rad_nm);
    draw_res_card(fb, rx0, ty0, x1, ty0 + rh, th->accent_bg, th->accent,
                  pk_i18n_text(PK_TR_UIV2_TOOL_TAS), o1,
                  "IAS -> TAS", th->muted, th->accent, th->muted, PK_AA_XL);
    draw_res_card(fb, rx0, ty0 + rh + 10, x1, y1, th->surface2, th->border,
                  "3 deg/s (2 MIN = 360 deg)", o2,
                  "STANDARD RATE TURN", th->muted, th->green, th->muted, PK_AA_M);
}

static void render_zoom_tod(uint16_t *fb, const pk_theme_t *th,
                            int x0, int y0, int x1, int y1)
{
    const int diff = (s_cur_alt > s_tgt_alt) ? (s_cur_alt - s_tgt_alt) : 0;
    int vs_fpm = 0;
    float tod_nm = 0.0f, mins = 0.0f;
    if (s_tod_mode == 0) {
        vs_fpm = (int)lroundf((float)s_gs * 5.31f);
        tod_nm = (float)diff / 1000.0f * 3.0f;
        mins   = (vs_fpm > 0) ? ((float)diff / (float)vs_fpm) : 0.0f;
    } else {
        vs_fpm = (s_tod_mode == 1) ? 500 : 700;
        mins   = (float)diff / (float)vs_fpm;
        tod_nm = ((float)s_gs / 60.0f) * mins;
    }

    const int py1 = y1 - 104;
    pk_pfd_fill_round_rect(fb, x0, y0, x1, py1, 12, th->deep);
    pk_gfx_draw_round_rect_border(fb, x0, y0, x1, py1, 12, 1, th->border);

    const int p0x = x0 + 88, p0y = y0 + 52;
    const int todx = x0 + 230, tody = p0y;
    const int tgtx = x1 - 110, tgty = py1 - 48;
    const int midy = (p0y + tgty) / 2;

    /* Horizontal altitude grid lines */
    draw_dashed_line(fb, p0x, p0y, x1 - 24, p0y, 6, th->surface2);
    draw_dashed_line(fb, p0x, midy, x1 - 24, midy, 6, th->surface2);
    draw_dashed_line(fb, p0x, tgty, x1 - 24, tgty, 6, th->surface2);

    char a_top[16], a_mid[16], a_bot[16];
    snprintf(a_top, sizeof(a_top), "%dft", s_cur_alt);
    snprintf(a_mid, sizeof(a_mid), "%dft", (s_cur_alt + s_tgt_alt) / 2);
    snprintf(a_bot, sizeof(a_bot), "%dft", s_tgt_alt);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + 12, p0y - 7, a_top, th->text, PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + 12, midy - 7, a_mid, th->muted, PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + 12, tgty - 7, a_bot, th->green, PK_AA_XS);

    /* Vertical TOD drop guide */
    draw_dashed_line(fb, todx, tody, todx, tgty + 18, 5, th->amber);

    /* Cruise + Glide Slope + Level-off */
    for (int k = -2; k <= 2; ++k) {
        pk_pfd_draw_line(fb, p0x, p0y + k, todx, tody + k, th->accent);
        pk_pfd_draw_line(fb, todx, tody + k, tgtx, tgty + k, th->green);
    }
    pk_pfd_draw_line(fb, tgtx, tgty, x1 - 24, tgty, th->muted);
    pk_pfd_fill_round_rect(fb, todx - 8, tody - 8, todx + 8, tody + 8, 8, th->amber);
    pk_pfd_fill_round_rect(fb, tgtx - 7, tgty - 7, tgtx + 7, tgty + 7, 7, th->green);

    char tb[36], sb[48];
    snprintf(tb, sizeof(tb), "TOD  %.1f NM", tod_nm);
    snprintf(sb, sizeof(sb), "-%d fpm  |  %.1f min  |  dALT %d ft", vs_fpm, mins, diff);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, todx - 36, tody - 30, tb, th->amber, PK_AA_S);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, (todx + tgtx) / 2 - 40, midy - 26, sb, th->green, PK_AA_S);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, todx - 20, tgty + 22, "TOD", th->amber, PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, tgtx - 16, tgty + 22, "TGT", th->green, PK_AA_XS);

    /* Bottom 3 KPI Cards */
    const int cy0 = py1 + 10;
    const int cw = (x1 - x0 - 20) / 3;
    char o1[24], o2[24], o3[24];
    snprintf(o1, sizeof(o1), "%.1f NM", tod_nm);
    snprintf(o2, sizeof(o2), "-%d fpm", vs_fpm);
    snprintf(o3, sizeof(o3), "%.1f min", mins);
    draw_res_card(fb, x0, cy0, x0 + cw, y1, th->accent_bg, th->accent,
                  "TOP OF DESCENT", o1, "", th->muted, th->accent, th->muted, PK_AA_L);
    draw_res_card(fb, x0 + cw + 10, cy0, x0 + 2 * cw + 10, y1, th->green_bg, th->green,
                  pk_i18n_text(PK_TR_UIV2_TOOL_VSI), o2,
                  s_tod_mode == 0 ? "3.0 deg GLIDE" : "FIXED FPM",
                  th->muted, th->green, th->muted, PK_AA_L);
    char gs_sub[24];
    snprintf(gs_sub, sizeof(gs_sub), "GS %d kt", s_gs);
    draw_res_card(fb, x0 + 2 * cw + 20, cy0, x1, y1, th->surface2, th->border,
                  "DESCENT TIME", o3, gs_sub, th->muted, th->text, th->muted, PK_AA_L);
}

static void render_zoom_fuel(uint16_t *fb, const pk_theme_t *th,
                             int x0, int y0, int x1, int y1)
{
    const float ete_hr   = (s_gs > 0) ? ((float)s_dist / (float)s_gs) : 0.0f;
    const int   ete_m    = (int)lroundf(ete_hr * 60.0f);
    const float endur_hr = (s_fuel_flow > 0.1) ? ((float)s_fuel_qty / (float)s_fuel_flow) : 0.0f;
    const int   end_m    = (int)lroundf(endur_hr * 60.0f);
    const float fuel_req = ete_hr * (float)s_fuel_flow;
    const float rem_gal  = (float)s_fuel_qty - fuel_req;
    const int   rem_m    = (int)lroundf((rem_gal / fmaxf(0.1f, (float)s_fuel_flow)) * 60.0f);
    const float res_gal  = 0.75f * (float)s_fuel_flow;
    const bool  danger   = (rem_gal < 0.0f);
    const bool  warn     = (!danger && rem_m < 45);
    const uint16_t scol  = danger ? th->red : (warn ? th->amber : th->green);

    const int py1 = y1 - 108;
    pk_pfd_fill_round_rect(fb, x0, y0, x1, py1, 12, th->deep);
    pk_gfx_draw_round_rect_border(fb, x0, y0, x1, py1, 12, 1, scol);

    char h1[48], h2[48];
    snprintf(h1, sizeof(h1), "REQ %.1f gal  /  TOTAL %.0f gal (%.1f gph)",
             fuel_req, s_fuel_qty, s_fuel_flow);
    snprintf(h2, sizeof(h2), danger ? "SHORT %.1f gal!" : "REM %.1f gal (%d min)",
             fabsf(rem_gal), rem_m);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + 20, y0 + 20, h1, th->text, PK_AA_S);
    int w2 = pk_aa_text_width(h2, PK_AA_M);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x1 - 20 - w2, y0 + 16, h2, scol, PK_AA_M);

    /* Full-width tall tank bar + shaded 45m reserve zone + hourly ticks */
    const int bx0 = x0 + 24, bx1 = x1 - 24, by0 = y0 + 78, by1 = y0 + 132;
    const int bw = bx1 - bx0;
    pk_pfd_fill_round_rect(fb, bx0, by0, bx1, by1, 10, th->surface2);

    float pct_res = (s_fuel_qty > 0.1) ? (((float)s_fuel_qty - res_gal) / (float)s_fuel_qty) : 0.0f;
    int rx = bx0 + (int)lroundf((float)bw * fmaxf(0.0f, fminf(1.0f, pct_res)));
    if (rx < bx1 - 6) {
        pk_pfd_fill_round_rect(fb, rx, by0, bx1, by1, 8, th->red_bg);
    }

    float pct_use = (s_fuel_qty > 0.1) ? (fuel_req / (float)s_fuel_qty) : 1.0f;
    if (pct_use < 0.0f) pct_use = 0.0f;
    if (pct_use > 1.0f) pct_use = 1.0f;
    int uw = (int)lroundf((float)bw * pct_use);
    if (uw > 6) {
        pk_pfd_fill_round_rect(fb, bx0, by0, bx0 + uw, by1, 10,
                               danger ? th->red : (warn ? th->amber : th->accent));
    }

    if (pct_res > 0.05f && pct_res < 0.98f) {
        pk_pfd_fill_rect(fb, rx - 2, by0 - 10, rx + 2, by1 + 10, th->red);
        char rlbl[32];
        snprintf(rlbl, sizeof(rlbl), "45m RES (%.1fg)", res_gal);
        int rw = pk_aa_text_width(rlbl, PK_AA_XS);
        int lx = rx - rw / 2;
        if (lx + rw > bx1) lx = bx1 - rw;
        if (lx < bx0) lx = bx0;
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, lx, by0 - 26, rlbl, th->red, PK_AA_XS);
    }

    /* Hourly tick marks underneath */
    const int max_h = (int)ceilf(endur_hr);
    const int step_h = (max_h > 8) ? 2 : 1;
    for (int h = 0; h <= max_h && endur_hr > 0.1f; h += step_h) {
        float frac = (float)h / endur_hr;
        if (frac > 1.01f) break;
        int tx = bx0 + (int)lroundf((float)bw * fminf(1.0f, frac));
        pk_pfd_fill_rect(fb, tx, by1 + 4, tx + 2, by1 + 12, th->muted);
        char hl[16];
        snprintf(hl, sizeof(hl), "%dh", h);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, tx - 6, by1 + 16, hl, th->muted, PK_AA_XS);
    }

    /* Bottom 3 KPI Cards */
    const int cy0 = py1 + 10;
    const int cw = (x1 - x0 - 20) / 3;
    char o1[20], o2[20], o3[20], s1[24];
    snprintf(o1, sizeof(o1), "%dh%02dm", ete_m / 60, ete_m % 60);
    snprintf(o2, sizeof(o2), "%dh%02dm", end_m / 60, end_m % 60);
    snprintf(o3, sizeof(o3), "%.1f gal", rem_gal);
    snprintf(s1, sizeof(s1), "%d NM @ %d kt", s_dist, s_gs);
    draw_res_card(fb, x0, cy0, x0 + cw, y1, th->accent_bg, th->accent,
                  pk_i18n_text(PK_TR_UIV2_TOOL_ETE), o1, s1, th->muted, th->accent, th->muted, PK_AA_L);
    draw_res_card(fb, x0 + cw + 10, cy0, x0 + 2 * cw + 10, y1, th->surface2, th->border,
                  pk_i18n_text(PK_TR_UIV2_TOOL_ENDUR), o2, "TOTAL TANK",
                  th->muted, th->text, th->muted, PK_AA_L);
    draw_res_card(fb, x0 + 2 * cw + 20, cy0, x1, y1,
                  danger ? th->red_bg : (warn ? th->deep : th->green_bg), scol,
                  is_zh() ? "剩余" : "REMAINING", o3,
                  danger ? "INSUFFICIENT!" : (warn ? "< 45m RESERVE" : "VFR SAFE"),
                  th->muted, scol, scol, PK_AA_L);
}

static void render_zoom_timer(uint16_t *fb, const pk_theme_t *th, int64_t now_ms,
                              int x0, int y0, int x1, int y1)
{
    const int64_t tot_ms = s_sw_acc_ms + (s_sw_running ? (now_ms - s_sw_start_ms) : 0);
    const int trem = tank_remain_sec(now_ms);
    const bool tank_alert = (s_tank_min > 0 && trem <= 0);

    pk_pfd_fill_round_rect(fb, x0, y0, x1, y1, 14, tank_alert ? th->red_bg : th->deep);
    pk_gfx_draw_round_rect_border(fb, x0, y0, x1, y1, 14, 2, tank_alert ? th->red : th->accent);

    char tbuf[24];
    format_sw_tenth(tot_ms, tbuf, sizeof(tbuf));
    const int tw = pk_aa_text_width(tbuf, PK_AA_XL);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, (x0 + x1 - tw) / 2, y0 + 82,
               tbuf, tank_alert ? th->red : th->accent, PK_AA_XL);

    const char *st = s_sw_running ? "RUNNING" : "PAUSED";
    const int stw = pk_aa_text_width(st, PK_AA_M);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, (x0 + x1 - stw) / 2, y0 + 150,
               st, s_sw_running ? th->green : th->muted, PK_AA_M);

    if (s_tank_min > 0) {
        char tk[48];
        if (tank_alert) snprintf(tk, sizeof(tk), "%s", pk_i18n_text(PK_TR_UIV2_TOOL_TANK_ALERT));
        else            snprintf(tk, sizeof(tk), "TANK %02d:%02d  /  %d min", trem / 60, trem % 60, s_tank_min);
        const int tkw = pk_aa_text_width(tk, PK_AA_L);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, (x0 + x1 - tkw) / 2, y0 + 210,
                   tk, tank_alert ? th->red : th->amber, PK_AA_L);

        const int bx0 = x0 + 90, bx1 = x1 - 90, by0 = y0 + 266, by1 = y0 + 286;
        pk_pfd_fill_round_rect(fb, bx0, by0, bx1, by1, 8, th->surface2);
        int fw = (s_tank_min > 0) ? ((bx1 - bx0) * trem) / (s_tank_min * 60) : 0;
        if (fw > 4) pk_pfd_fill_round_rect(fb, bx0, by0, bx0 + fw, by1, 8,
                                           tank_alert ? th->red : th->amber);
    } else if (s_sw_lap_cnt > 0) {
        char a_str[16], last_l[48];
        format_sw_tenth(s_sw_laps_ms[s_sw_lap_cnt - 1], a_str, sizeof(a_str));
        snprintf(last_l, sizeof(last_l), "LAST LAP #%d   %s", s_sw_lap_seq, a_str);
        const int lw = pk_aa_text_width(last_l, PK_AA_M);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, (x0 + x1 - lw) / 2, y0 + 220,
                   last_l, th->text, PK_AA_M);
    }
}

static void render_zoom_modal(uint16_t *fb, const pk_theme_t *th, int64_t now_ms)
{
    const int mx0 = 10, my0 = TOOLS_TOP + 6, mx1 = PK_DISPLAY_W - 10, my1 = PK_DISPLAY_H - 10;
    pk_pfd_fill_round_rect(fb, mx0, my0, mx1, my1, 14, th->surface);
    pk_gfx_draw_round_rect_border(fb, mx0, my0, mx1, my1, 14, 2, th->accent);

    /* Tapping ANYWHERE closes the zoom view */
    add_hit(0, TOOLS_TOP, PK_DISPLAY_W, PK_DISPLAY_H, ACT_ZOOM_CLOSE, 0);

    static const char *const kZhTitle[7] = {
        "侧风 · 全屏放大", "风修正 · 全屏放大", "密度高度 · 全屏放大",
        "下降点 · 全屏放大", "航时油量 · 全屏放大", "换算", "秒表 · 全屏放大"
    };
    static const char *const kEnTitle[7] = {
        "CROSSWIND RADAR", "WIND TRIANGLE RADAR", "DENSITY ALT & TURN",
        "DESCENT PROFILE (TOD)", "FUEL & RESERVE CHART", "UNITS", "FLIGHT TIMER"
    };
    const int t = (s_tab >= 0 && s_tab < 7) ? s_tab : 0;
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, mx0 + 16, my0 + 12,
               is_zh() ? kZhTitle[t] : kEnTitle[t], th->text, PK_AA_M);

    draw_pill(fb, mx1 - 126, my0 + 8, mx1 - 12, my0 + 38, 9,
              th->surface2, th->border,
              is_zh() ? "点击关闭" : "TAP CLOSE", th->accent, PK_AA_S);

    const int cx0 = mx0 + 12, cy0 = my0 + 46, cx1 = mx1 - 12, cy1 = my1 - 12;
    switch (s_tab) {
    case TTAB_XWIND: render_zoom_xwind(fb, th, cx0, cy0, cx1, cy1); break;
    case TTAB_WCA:   render_zoom_wca(fb, th, cx0, cy0, cx1, cy1); break;
    case TTAB_PERF:  render_zoom_perf(fb, th, cx0, cy0, cx1, cy1); break;
    case TTAB_TOD:   render_zoom_tod(fb, th, cx0, cy0, cx1, cy1); break;
    case TTAB_FUEL:  render_zoom_fuel(fb, th, cx0, cy0, cx1, cy1); break;
    default:         render_zoom_timer(fb, th, now_ms, cx0, cy0, cx1, cy1); break;
    }
}

/* ── Main Render Entry ────────────────────────────────────────────── */
void pk_tools_page_render(uint16_t *fb, int64_t now_ms)
{
    s_n_hits = 0;
    const pk_theme_t th = pk_ui_theme_current();

    pk_pfd_fill_rect(fb, 0, TOOLS_TOP, PK_DISPLAY_W, PK_DISPLAY_H, th.bg);

    if (s_zoom_open) {
        render_zoom_modal(fb, &th, now_ms);
        return;
    }

    /* Top 7-Capsule Navigation Bar (reclaiming 100% of 800 px width!) */
    const char *zh_tabs[7] = { "侧风", "风修正", "密度高", "下降点", "航时油", "换算", "秒表" };
    const char *en_tabs[7] = { "XWIND", "WCA", "DA·TRN", "TOD", "FUEL", "UNIT", "TIMER" };
    const int gap = 6;
    const int tw = ((PK_DISPLAY_W - 20) - 6 * gap) / 7;
    for (int i = 0; i < 7; ++i) {
        int tx0 = 10 + i * (tw + gap);
        bool on = (s_tab == i);
        draw_pill(fb, tx0, NAV_Y0, tx0 + tw, NAV_Y1, 9,
                  on ? th.accent_bg : th.surface,
                  on ? th.accent : th.border,
                  is_zh() ? zh_tabs[i] : en_tabs[i],
                  on ? th.accent : th.muted, PK_AA_S);
        add_hit(tx0, NAV_Y0 - 2, tx0 + tw, NAV_Y1 + 2, ACT_TAB, i);
    }

    /* Left & Right Split Containers */
    pk_pfd_fill_round_rect(fb, LEFT_X0, PANE_Y0, LEFT_X1, PANE_Y1, 12, th.surface);
    pk_gfx_draw_round_rect_border(fb, LEFT_X0, PANE_Y0, LEFT_X1, PANE_Y1, 12, 1, th.border);
    pk_pfd_fill_round_rect(fb, RIGHT_X0, PANE_Y0, RIGHT_X1, PANE_Y1, 12, th.surface);
    pk_gfx_draw_round_rect_border(fb, RIGHT_X0, PANE_Y0, RIGHT_X1, PANE_Y1, 12, 1, th.border);

    switch (s_tab) {
    case TTAB_XWIND: render_xwind(fb, &th, now_ms); break;
    case TTAB_WCA:   render_wca(fb, &th); break;
    case TTAB_PERF:  render_perf(fb, &th); break;
    case TTAB_TOD:   render_tod(fb, &th); break;
    case TTAB_FUEL:  render_fuel(fb, &th); break;
    case TTAB_UNIT:  render_unit(fb, &th); break;
    default:         render_timer(fb, &th, now_ms); break;
    }

    if (now_ms < s_toast_until_ms && s_toast[0]) {
        int w = pk_aa_text_width(s_toast, PK_AA_S) + 24;
        int tx0 = (PK_DISPLAY_W - w) / 2;
        draw_pill(fb, tx0, TOOLS_TOP + 6, tx0 + w, TOOLS_TOP + 36, 9,
                  th.deep, th.green, s_toast, th.green, PK_AA_S);
    }
}

/* ── Touch Handler ────────────────────────────────────────────────── */
static void step_field(tool_field_t fld, int dir)
{
    switch (fld) {
    case FLD_RWY:       s_rwy = (s_rwy + dir * 10 + 360) % 360; s_rwy_tag[0] = '\0'; break;
    case FLD_WDIR:      s_wdir = (s_wdir + dir * 10 + 360) % 360; break;
    case FLD_WSPD:      s_wspd += dir * 2; if (s_wspd < 0) s_wspd = 0; if (s_wspd > 80) s_wspd = 80; break;
    case FLD_TC:        s_tc = (s_tc + dir * 10 + 360) % 360; break;
    case FLD_TAS:       s_tas += dir * 10; if (s_tas < 40) s_tas = 40; if (s_tas > 450) s_tas = 450; break;
    case FLD_PA:        s_pa += dir * 500; if (s_pa < 0) s_pa = 0; if (s_pa > 24000) s_pa = 24000; break;
    case FLD_OAT:       s_oat += dir * 2; if (s_oat < -40) s_oat = -40; if (s_oat > 55) s_oat = 55; break;
    case FLD_IAS:       s_ias += dir * 5; if (s_ias < 40) s_ias = 40; if (s_ias > 350) s_ias = 350; break;
    case FLD_CUR_ALT:   s_cur_alt += dir * 500; if (s_cur_alt < 500) s_cur_alt = 500; if (s_cur_alt > 30000) s_cur_alt = 30000; break;
    case FLD_TGT_ALT:   s_tgt_alt += dir * 500; if (s_tgt_alt < 0) s_tgt_alt = 0; if (s_tgt_alt > 25000) s_tgt_alt = 25000; break;
    case FLD_GS:        s_gs += dir * 10; if (s_gs < 40) s_gs = 40; if (s_gs > 450) s_gs = 450; break;
    case FLD_DIST:      s_dist += dir * 10; if (s_dist < 5) s_dist = 5; if (s_dist > 2000) s_dist = 2000; break;
    case FLD_FUEL_QTY:  s_fuel_qty += dir * 5.0; if (s_fuel_qty < 5) s_fuel_qty = 5; if (s_fuel_qty > 200) s_fuel_qty = 200; s_ac_preset = -1; break;
    case FLD_FUEL_FLOW: s_fuel_flow += dir * 0.5; if (s_fuel_flow < 2) s_fuel_flow = 2; if (s_fuel_flow > 60) s_fuel_flow = 60; s_ac_preset = -1; break;
    default: break;
    }
}

bool pk_tools_page_touch(int x, int y, int64_t now_ms)
{
    for (int i = s_n_hits - 1; i >= 0; --i) {
        const hit_t *h = &s_hits[i];
        if (x < h->x0 || x >= h->x1 || y < h->y0 || y >= h->y1) continue;

        switch (h->action) {
        case ACT_TAB:
            s_tab = h->arg;
            s_kp.open = false;
            s_zoom_open = false;
            s_sw_reset_arm = 0;
            return true;
        case ACT_ZOOM_OPEN:
            s_zoom_open = true;
            return true;
        case ACT_ZOOM_CLOSE:
            s_zoom_open = false;
            return true;
        case ACT_FLIP_RWY:
            s_rwy = (s_rwy + 180) % 360;
            s_rwy_tag[0] = '\0';
            return true;
        case ACT_PICK_RWY:
            if (h->arg >= 0 && h->arg < s_n_near_rwys) {
                s_rwy = s_near_rwys[h->arg].hdg_deg;
                snprintf(s_rwy_tag, sizeof(s_rwy_tag), "%s", s_near_rwys[h->arg].desig);
            }
            return true;
        case ACT_STEP:
            step_field((tool_field_t)(h->arg >> 8), (h->arg & 1) ? +1 : -1);
            return true;
        case ACT_EDIT:
            open_field_kp((tool_field_t)h->arg);
            return true;
        case ACT_SYNC_WCA: {
            pk_imu_sample_t imu;
            pk_gps_state_t gps;
            if (pk_imu_sample_get(&imu) && imu.valid) {
                double lat = 23.39, lon = 113.30;
                if (pk_gps_get(&gps) && gps.have_fix) { lat = gps.lat; lon = gps.lon; }
                int hdg = ((int)lroundf(imu.yaw_deg + pk_mag_var_lookup(lat, lon)) % 360 + 360) % 360;
                s_tc = hdg;
                char msg[32];
                snprintf(msg, sizeof(msg), "HDG %03d deg", hdg);
                set_toast(msg, now_ms);
            } else if (pk_gps_get(&gps) && gps.have_fix && gps.have_track) {
                s_tc = ((int)lround(gps.track_deg) % 360 + 360) % 360;
                set_toast("GPS TRK", now_ms);
            }
            return true;
        }
        case ACT_SYNC_PERF: {
            pk_baro_state_t b;
            if (pk_baro_get(&b) && b.valid) {
                int pa = (int)lroundf(b.alt_ft);
                if (pa < 0) pa = 0;
                if (pa > 24000) pa = 24000;
                s_pa = pa;
                char msg[32];
                snprintf(msg, sizeof(msg), "PA %d ft", pa);
                set_toast(msg, now_ms);
            }
            return true;
        }
        case ACT_SYNC_TOD: {
            pk_baro_state_t b;
            pk_gps_state_t gps;
            bool any = false;
            if (pk_baro_get(&b) && b.valid) {
                int a = (int)lroundf(b.alt_ft);
                if (a < 500) a = 500;
                if (a > 30000) a = 30000;
                s_cur_alt = a;
                any = true;
            }
            if (pk_gps_get(&gps) && gps.have_fix && gps.have_ground_speed && gps.ground_speed_kt >= 40) {
                int g = gps.ground_speed_kt;
                if (g > 450) g = 450;
                s_gs = g;
                any = true;
            }
            if (any) set_toast(is_zh() ? "已同步实测" : "SYNCED", now_ms);
            return true;
        }
        case ACT_TOD_MODE:
            s_tod_mode = h->arg;
            return true;
        case ACT_AC_PRESET: {
            static const int    kGs[3]   = { 105, 125, 170 };
            static const double kFuel[3] = { 40.0, 39.0, 81.0 };
            static const double kFlow[3] = { 8.5, 9.0, 14.5 };
            if (h->arg >= 0 && h->arg < 3) {
                s_ac_preset = h->arg;
                s_gs = kGs[h->arg];
                s_fuel_qty = kFuel[h->arg];
                s_fuel_flow = kFlow[h->arg];
            }
            return true;
        }
        case ACT_UNIT_CAT:
            if (h->arg >= 0 && h->arg < 6) {
                static const double kDefBase[6] = { 110.0, 50.0, 5000.0, 1013.0, 15.0, 30.0 };
                s_unit_cat = h->arg;
                s_unit_row = 0;
                s_unit_base_val = kDefBase[s_unit_cat];
                open_field_kp(FLD_UNIT_VAL);
            }
            return true;
        case ACT_UNIT_ROW:
            s_unit_row = h->arg;
            open_field_kp(FLD_UNIT_VAL);
            return true;
        case ACT_KP_CLOSE:
            s_kp.open = false;
            return true;
        case ACT_KP_PRESET:
            if (s_kp.open && h->arg >= 0 && h->arg < s_kp.n_presets) {
                double v = s_kp.presets[h->arg];
                if (s_kp.cfg.allow_dec && s_kp.cfg.max_dec == 2)
                    snprintf(s_kp.buf, sizeof(s_kp.buf), "%.2f", v);
                else if (s_kp.cfg.allow_dec)
                    snprintf(s_kp.buf, sizeof(s_kp.buf), "%.1f", v);
                else
                    snprintf(s_kp.buf, sizeof(s_kp.buf), "%.0f", v);
                s_kp.pristine = true;
                apply_field_value(s_kp.field, v);
            }
            return true;
        case ACT_KP_NUDGE:
            if (s_kp.open) {
                const double deltas[4] = { -s_kp.step10, -s_kp.step1, s_kp.step1, s_kp.step10 };
                double v = strtod(s_kp.buf, NULL) + deltas[h->arg & 3];
                if (v < s_kp.cfg.min_v) v = s_kp.cfg.min_v;
                if (v > s_kp.cfg.max_v) v = s_kp.cfg.max_v;
                if (s_kp.cfg.allow_dec && s_kp.cfg.max_dec == 2)
                    snprintf(s_kp.buf, sizeof(s_kp.buf), "%.2f", v);
                else if (s_kp.cfg.allow_dec)
                    snprintf(s_kp.buf, sizeof(s_kp.buf), "%.1f", v);
                else
                    snprintf(s_kp.buf, sizeof(s_kp.buf), "%.0f", v);
                s_kp.pristine = true;
                apply_field_value(s_kp.field, v);
            }
            return true;
        case ACT_KP_KEY:
            if (s_kp.open && h->arg >= 0 && h->arg < 16) {
                const char *key = kKpKeys[h->arg];
                if (strcmp(key, "OK") == 0) {
                    if (strcmp(s_kp.buf, "-") != 0) {
                        double v = strtod(s_kp.buf, NULL);
                        if (v < s_kp.cfg.min_v) v = s_kp.cfg.min_v;
                        if (v > s_kp.cfg.max_v) v = s_kp.cfg.max_v;
                        apply_field_value(s_kp.field, v);
                    }
                    if (s_tab != TTAB_UNIT) s_kp.open = false;
                } else if (strcmp(key, "DEL") == 0) {
                    size_t len = strlen(s_kp.buf);
                    if (len > 1) s_kp.buf[len - 1] = '\0';
                    else snprintf(s_kp.buf, sizeof(s_kp.buf), "0");
                    s_kp.pristine = false;
                    if (strcmp(s_kp.buf, "-") != 0) {
                        double v = strtod(s_kp.buf, NULL);
                        if (v >= s_kp.cfg.min_v && v <= s_kp.cfg.max_v)
                            apply_field_value(s_kp.field, v);
                    }
                } else if (strcmp(key, "CLR") == 0) {
                    snprintf(s_kp.buf, sizeof(s_kp.buf), "0");
                    s_kp.pristine = true;
                    if (0.0 >= s_kp.cfg.min_v && 0.0 <= s_kp.cfg.max_v)
                        apply_field_value(s_kp.field, 0.0);
                } else {
                    if (pk_tools_input_apply_key(s_kp.buf, sizeof(s_kp.buf),
                                                 &s_kp.pristine, key, &s_kp.cfg)) {
                        if (strcmp(s_kp.buf, "-") != 0) {
                            double v = strtod(s_kp.buf, NULL);
                            if (v >= s_kp.cfg.min_v && v <= s_kp.cfg.max_v) {
                                apply_field_value(s_kp.field, v);
                            }
                        }
                    }
                }
            }
            return true;
        case ACT_SW_TOGGLE:
            s_sw_reset_arm = 0;
            if (s_sw_running) {
                s_sw_acc_ms += (now_ms - s_sw_start_ms);
                s_sw_running = false;
            } else {
                s_sw_start_ms = now_ms;
                s_sw_running = true;
            }
            return true;
        case ACT_SW_LAP: {
            s_sw_reset_arm = 0;
            int64_t cur = s_sw_acc_ms + (s_sw_running ? (now_ms - s_sw_start_ms) : 0);
            if (cur > 0 || s_sw_running) {
                if (s_sw_lap_cnt < MAX_SW_LAPS) {
                    s_sw_laps_ms[s_sw_lap_cnt++] = cur;
                } else {
                    memmove(&s_sw_laps_ms[0], &s_sw_laps_ms[1],
                            (MAX_SW_LAPS - 1) * sizeof(s_sw_laps_ms[0]));
                    s_sw_laps_ms[MAX_SW_LAPS - 1] = cur;
                }
                s_sw_lap_seq++;
            }
            return true;
        }
        case ACT_SW_RESET: {
            int64_t cur = s_sw_acc_ms + (s_sw_running ? (now_ms - s_sw_start_ms) : 0);
            if (s_sw_reset_arm > 0 && now_ms <= s_sw_reset_arm) {
                s_sw_running = false;
                s_sw_acc_ms = 0;
                s_sw_lap_cnt = 0;
                s_sw_lap_seq = 0;
                s_sw_reset_arm = 0;
            } else if (cur > 0 || s_sw_lap_cnt > 0 || s_sw_running) {
                s_sw_reset_arm = now_ms + 3500;
            }
            return true;
        }
        case ACT_TANK_SET:
            if (h->arg <= 0 || s_tank_min == h->arg) {
                s_tank_min = 0;
            } else {
                s_tank_min = h->arg;
                s_tank_start_ms = now_ms;
                char msg[32];
                snprintf(msg, sizeof(msg), "TANK %dm", s_tank_min);
                set_toast(msg, now_ms);
            }
            return true;
        default:
            break;
        }
    }
    return true;
}

bool pk_tools_page_needs_animation(int64_t now_ms)
{
    if (s_tab == TTAB_TIMER && (s_sw_running || s_tank_min > 0 || s_sw_reset_arm > 0))
        return true;
    if (now_ms < s_toast_until_ms) return true;
    return false;
}

void pk_tools_page_open_timer_tab(void)
{
    s_tab = TTAB_TIMER;
    s_kp.open = false;
    s_zoom_open = false;
}

void pk_tools_page_preset_airport(uint32_t apt_idx, const char *rwy_desig,
                                  int rwy_hdg_deg, int elev_ft, bool open_perf)
{
    s_rwy = ((rwy_hdg_deg % 360) + 360) % 360;
    if (rwy_desig && rwy_desig[0]) {
        snprintf(s_rwy_tag, sizeof(s_rwy_tag), "%.7s", rwy_desig);
    } else {
        s_rwy_tag[0] = '\0';
    }
    int pa = elev_ft;
    if (pa < 0) pa = 0;
    if (pa > 24000) pa = 24000;
    s_pa = pa;

    /* Populate the airport's runways into the XWIND quick-pick strip and pin
     * for 60 s so GPS auto-refresh does not immediately overwrite it. */
    if (pk_aero_db_state() == PK_AERO_DB_READY) {
        pk_aero_airport_t a;
        if (pk_aero_db_airport_get(apt_idx, &a) && a.icao[0]) {
            snprintf(s_near_icao, sizeof(s_near_icao), "%.7s", a.icao);
            s_n_near_rwys = 0;
            uint32_t first = 0, count = 0;
            if (pk_aero_db_airport_runways(apt_idx, &first, &count)) {
                for (uint32_t j = 0; j < count && s_n_near_rwys < MAX_NEAR_RWYS; ++j) {
                    pk_aero_rwy_dir_t r;
                    if (!pk_aero_db_rwy_dir_get(first + j, &r)) continue;
                    pk_apt_rwy_item_t it = { 0 };
                    snprintf(it.desig, sizeof(it.desig), "%.5s", r.designator);
                    it.has_bearing    = r.has_bearing;
                    it.mag_bearing_dd = r.mag_bearing_dd;
                    int deg = 0;
                    if (!pk_apt_rwy_effective_hdg(&it, &deg)) continue;
                    snprintf(s_near_rwys[s_n_near_rwys].desig,
                             sizeof(s_near_rwys[s_n_near_rwys].desig),
                             "%.7s", r.designator);
                    s_near_rwys[s_n_near_rwys].hdg_deg = deg;
                    s_n_near_rwys++;
                }
            }
            s_near_db_gen = pk_aero_db_generation();
            s_near_refresh_ms = (esp_timer_get_time() / 1000LL) + 60000LL;
        }
    }

    s_tab = open_perf ? TTAB_PERF : TTAB_XWIND;
    s_kp.open = false;
    s_zoom_open = false;
}

bool pk_tools_page_handle_back(void)
{
    if (s_zoom_open) {
        s_zoom_open = false;
        return true;
    }
    if (s_kp.open) {
        s_kp.open = false;
        return true;
    }
    return false;
}

bool pk_tools_get_tank_badge(char *out, size_t cap, bool *out_alert, int64_t now_ms)
{
    if (s_tank_min <= 0) return false;
    const int rem = tank_remain_sec(now_ms);
    const bool alert = (rem <= 0);
    if (out_alert) *out_alert = alert;
    if (out && cap > 0) {
        if (alert) snprintf(out, cap, "TANK!");
        else       snprintf(out, cap, "T %02d:%02d", rem / 60, rem % 60);
    }
    return true;
}

#endif /* !PK_TOOLS_HOST_TEST */
