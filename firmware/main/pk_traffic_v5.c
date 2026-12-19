/*
 * pk_traffic_v5.c — Pilot Kit Box V5 Traffic Radar UX V3.0.
 *
 * Pure pixel pushing — zero SD/flash I/O, zero blocking.
 * Large snapshot/trail buffers live in PSRAM (EXT_RAM_BSS_ATTR).
 */
#include "pk_traffic_v5.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ── Pure Host-Testable CPA, Fast-Breathing & Ring-Hit Geometry ───── */
pk_traffic_cpa_t pk_traffic_calc_cpa(float dist_nm, float abs_brg_deg,
                                     bool own_vel_ok, float own_trk_deg, float own_gs_kt,
                                     bool tgt_vel_ok, float tgt_trk_deg, float tgt_gs_kt,
                                     bool rel_alt_ok, int rel_alt_ft, bool on_ground)
{
    pk_traffic_cpa_t out = {
        .closing  = false,
        .is_ta    = false,
        .d_cpa_nm = dist_nm,
        .t_cpa_s  = 0.0f,
    };
    if (on_ground || dist_nm < 0.0f) return out;

    const float br = abs_brg_deg * 0.0174532925f;
    const float rx = sinf(br) * dist_nm; /* East NM */
    const float ry = cosf(br) * dist_nm; /* North NM */

    float ovx = 0.0f, ovy = 0.0f;
    if (own_vel_ok && own_gs_kt > 3.0f) {
        const float orad = own_trk_deg * 0.0174532925f;
        ovx = sinf(orad) * (own_gs_kt / 3600.0f);
        ovy = cosf(orad) * (own_gs_kt / 3600.0f);
    }

    float tvx = 0.0f, tvy = 0.0f;
    if (tgt_vel_ok && tgt_gs_kt > 3.0f) {
        const float trad = tgt_trk_deg * 0.0174532925f;
        tvx = sinf(trad) * (tgt_gs_kt / 3600.0f);
        tvy = cosf(trad) * (tgt_gs_kt / 3600.0f);
    }

    const float rvx = tvx - ovx;
    const float rvy = tvy - ovy;
    const float rv2 = rvx * rvx + rvy * rvy;
    if (rv2 > 1e-9f) {
        const float dot = -(rx * rvx + ry * rvy);
        if (dot > 0.0f) {
            out.closing = true;
            float t = dot / rv2;
            if (t > 180.0f) t = 180.0f;
            out.t_cpa_s = t;
            out.d_cpa_nm = hypotf(rx + rvx * t, ry + rvy * t);
        }
    }

    const bool alt_close = (!rel_alt_ok) ? (dist_nm < 1.2f)
                                         : (abs(rel_alt_ft) < 1200);
    if (out.closing && out.d_cpa_nm < 1.8f && out.t_cpa_s < 90.0f && alt_close) {
        out.is_ta = true;
    } else if (dist_nm < 0.8f && rel_alt_ok && abs(rel_alt_ft) < 800) {
        out.closing = true;
        out.is_ta = true;
    }
    return out;
}

uint8_t pk_traffic_breath_alpha(int64_t now_us)
{
    /* Fast breathing: 460 ms period (~2.17 Hz), smooth raised cosine 55..255 */
    const double phase = (double)((now_us / 1000LL) % 460LL) / 460.0;
    const double s = 0.5 + 0.5 * cos(phase * 6.28318530718);
    int v = (int)lround(55.0 + s * 200.0);
    if (v < 0) v = 0;
    if (v > 255) v = 255;
    return (uint8_t)v;
}

float pk_traffic_sweep_angle_deg(int64_t now_us)
{
    /* Smooth clockwise radar sweep: 4.0 s per 360 deg revolution (90 deg/s) */
    const int64_t period_us = 4000000LL;
    int64_t mod = now_us % period_us;
    if (mod < 0) mod += period_us;
    return (float)((double)mod * 360.0 / (double)period_us);
}

bool pk_traffic_is_outside_ring(int x, int y, int cx, int cy, int rmax)
{
    const int dx = x - cx;
    const int dy = y - cy;
    return (dx * dx + dy * dy) > (rmax * rmax);
}

#ifndef PK_TRAFFIC_V5_HOST_TEST

#include "esp_attr.h"
#include "esp_timer.h"
#include "sdkconfig.h"

#include "aircraft_db.h"
#include "aircraft_state.h"
#include "airline_codes.h"
#include "baro.h"
#include "config_traffic.h"
#include "display.h"
#include "gps.h"
#include "i18n.h"
#include "icao_country.h"
#include "imu_task.h"
#include "mag_var.h"
#include "map_page.h"
#include "own_ship.h"
#include "pfd_aa_font.h"
#include "pfd_aa_text.h"
#include "pfd_draw.h"
#include "pfd_icon_font.h"
#include "pfd_layout.h"
#include "pk_aviation_icons.h"
#include "pk_callsign.h"
#include "pk_map_sheet.h"
#include "pk_own_sampler.h"
#include "pk_shell.h"
#include "pk_ui_theme.h"
#include "traffic_geom.h"
#include "ui_state.h"

#define TFC_TOP         PFD_BAR_BOT        /* 48 */
#define CARD_Y0         58
#define CARD_Y1         468
#define SPLIT_RX0       10
#define SPLIT_RX1       512                /* 502 x 410 */
#define SPLIT_SX0       522
#define SPLIT_SX1       790                /* 268 x 410 */
#define FULL_RX0        10
#define FULL_RX1        790                /* 780 x 410 */

#define TRAIL_SLOTS     64
#define TRAIL_PTS       12
#define TRAIL_STALE_US  240000000LL
#define MAX_HITS        48

enum {
    ACT_ORIENT = 1,
    ACT_RANGE_IN,
    ACT_RANGE_OUT,
    ACT_ALT_FILTER,
    ACT_TOGGLE_VEC,
    ACT_TOGGLE_FULL,
    ACT_TOGGLE_SORT,
    ACT_SELECT_AC,     /* arg = icao24 */
    ACT_DESELECT,
    ACT_OPEN_LIST,
    ACT_SHOW_ON_MAP,   /* arg = icao24 */
};

typedef struct {
    int x0, y0, x1, y1;
    int act;
    uint32_t arg;
} hit_t;

typedef struct {
    aircraft_t       *ac;
    pk_traffic_rel_t  rel;
    pk_traffic_cpa_t  cpa;
    int               tx, ty;
} vis_t;

typedef struct {
    uint32_t icao;
    int64_t  last_seen_us;
    int64_t  last_pt_us;
    uint8_t  head;
    uint8_t  count;
    float    lat[TRAIL_PTS];
    float    lon[TRAIL_PTS];
} trail_slot_t;

/* Extended range table: 0..3 mirror config_traffic (2/5/10/20), 4 adds 40 NM */
static const int kRanges[5] = { 2, 5, 10, 20, 40 };
static const int kRings[5][3] = {
    {  1,  2,  0 },
    {  1,  3,  5 },
    {  2,  5, 10 },
    {  5, 10, 20 },
    { 10, 20, 40 },
};

static bool     s_full_mode   = false;
static bool     s_show_vec    = true;
static bool     s_range_40nm  = false;
static int      s_alt_filt    = 0; /* 0=ALL, 1=±3000ft, 2=±1500ft */
static int      s_sort_threat = 1; /* 1=threat first, 0=dist */
static uint32_t s_sel_icao    = 0;
static int      s_btn_down    = -1;

/* Saved radar circle geometry of the last rendered frame for outside-ring tap */
static int s_last_cx = 261, s_last_cy = 263, s_last_rmax = 186;
static int s_last_rx0 = SPLIT_RX0, s_last_rx1 = SPLIT_RX1;

static EXT_RAM_BSS_ATTR aircraft_t   s_scratch[AIRCRAFT_TABLE_CAPACITY];
static EXT_RAM_BSS_ATTR vis_t        s_vis[AIRCRAFT_TABLE_CAPACITY];
static EXT_RAM_BSS_ATTR trail_slot_t s_trails[TRAIL_SLOTS];
static EXT_RAM_BSS_ATTR hit_t        s_hits[MAX_HITS];
static int s_n_hits = 0;

static bool is_zh(void) { return pk_i18n_get_lang() == PK_LANG_ZH; }

static void add_hit(int x0, int y0, int x1, int y1, int act, uint32_t arg)
{
    if (s_n_hits >= MAX_HITS) return;
    s_hits[s_n_hits++] = (hit_t){ x0, y0, x1, y1, act, arg };
}

static int current_range_idx(void)
{
    if (s_range_40nm) return 4;
    int idx = pk_traffic_range_idx_get();
    if (idx < 0) idx = 0;
    if (idx > 3) idx = 3;
    return idx;
}

static void step_range(int delta)
{
    int idx = current_range_idx() + delta;
    if (idx < 0) idx = 0;
    if (idx > 4) idx = 4;
    if (idx == 4) {
        s_range_40nm = true;
    } else {
        s_range_40nm = false;
        pk_traffic_range_idx_set(idx);
    }
}

/* ── Typography Auto-Fit Helpers ──────────────────────────────────── */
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

static pk_aa_size_t fit_size(const char *s, int max_w, pk_aa_size_t want)
{
    pk_aa_size_t sz = want;
    while (sz > PK_AA_XS && pk_aa_text_width(s, sz) > max_w) {
        sz = (pk_aa_size_t)((int)sz - 1);
    }
    return sz;
}

static void draw_text_fit(uint16_t *fb, int x, int y, int max_w,
                          const char *s, uint16_t col, pk_aa_size_t want)
{
    if (!s || !s[0] || max_w <= 6) return;
    draw_text_clip(fb, x, y, max_w, s, col, fit_size(s, max_w, want));
}

static void draw_pill(uint16_t *fb, int x0, int y0, int x1, int y1, int r,
                      uint16_t bg, uint16_t bdr, const char *txt,
                      uint16_t fg, pk_aa_size_t want)
{
    pk_pfd_fill_round_rect(fb, x0, y0, x1, y1, r, bg);
    pk_gfx_draw_round_rect_border(fb, x0, y0, x1, y1, r, 1, bdr);
    if (txt && txt[0]) {
        const int avail = (x1 - x0) - 8;
        const pk_aa_size_t sz = fit_size(txt, avail, want);
        const int tw = pk_aa_text_width(txt, sz);
        const int th = pk_aa_cell_h(sz);
        int tx = x0 + ((x1 - x0) - (tw < avail ? tw : avail)) / 2;
        int ty = y0 + ((y1 - y0) - th) / 2;
        draw_text_clip(fb, tx, ty, avail, txt, fg, sz);
    }
}

static void draw_dashed_line(uint16_t *fb, int x0, int y0, int x1, int y1,
                             int dash_len, uint16_t col)
{
    const float dx = (float)(x1 - x0), dy = (float)(y1 - y0);
    const float len = hypotf(dx, dy);
    if (len < 2.0f || dash_len < 2) return;
    const float ux = dx / len, uy = dy / len;
    const int steps = (int)(len / (float)(dash_len * 2)) + 1;
    for (int i = 0; i < steps; ++i) {
        const float s0 = (float)(i * dash_len * 2);
        if (s0 >= len) break;
        const float s1 = fminf(len, s0 + (float)dash_len);
        pk_pfd_draw_line(fb,
                         x0 + (int)lroundf(ux * s0), y0 + (int)lroundf(uy * s0),
                         x0 + (int)lroundf(ux * s1), y0 + (int)lroundf(uy * s1),
                         col);
    }
}

static uint16_t lerp_rgb565(uint16_t a, uint16_t b, uint8_t t)
{
    int ra = (a >> 11) & 0x1F, ga = (a >> 5) & 0x3F, ba = a & 0x1F;
    int rb = (b >> 11) & 0x1F, gb = (b >> 5) & 0x3F, bb = b & 0x1F;
    int r = ra + ((rb - ra) * (int)t) / 255;
    int g = ga + ((gb - ga) * (int)t) / 255;
    int bl = ba + ((bb - ba) * (int)t) / 255;
    return (uint16_t)((r << 11) | (g << 5) | bl);
}

/* ── Per-Aircraft Trail Observation (in PSRAM) ────────────────────── */
static void observe_trails(const aircraft_t *list, size_t n, int64_t now_us)
{
    for (size_t i = 0; i < n; ++i) {
        const aircraft_t *a = &list[i];
        if (!a->have_position || a->icao24 == 0u) continue;
        int slot = -1, free_s = -1, lru_s = 0;
        int64_t lru_t = INT64_MAX;
        for (int s = 0; s < TRAIL_SLOTS; ++s) {
            if (s_trails[s].icao == a->icao24) { slot = s; break; }
            if (free_s < 0 && (s_trails[s].icao == 0u ||
                               (now_us - s_trails[s].last_seen_us) > TRAIL_STALE_US)) {
                free_s = s;
            }
            if (s_trails[s].last_seen_us < lru_t) {
                lru_t = s_trails[s].last_seen_us;
                lru_s = s;
            }
        }
        if (slot < 0) {
            slot = (free_s >= 0) ? free_s : lru_s;
            memset(&s_trails[slot], 0, sizeof(s_trails[slot]));
            s_trails[slot].icao = a->icao24;
        }
        trail_slot_t *t = &s_trails[slot];
        t->last_seen_us = now_us;
        if (t->count == 0u || (now_us - t->last_pt_us) >= 3500000LL) {
            t->lat[t->head] = (float)a->lat;
            t->lon[t->head] = (float)a->lon;
            t->head = (uint8_t)((t->head + 1u) % TRAIL_PTS);
            if (t->count < TRAIL_PTS) t->count++;
            t->last_pt_us = now_us;
        }
    }
}

static const trail_slot_t *find_trail(uint32_t icao)
{
    for (int s = 0; s < TRAIL_SLOTS; ++s) {
        if (s_trails[s].icao == icao && s_trails[s].count > 0u) return &s_trails[s];
    }
    return NULL;
}

/* ── Display Identity Helper (IATA preferred, e.g. CZ3340) ────────── */
static void format_ident(const aircraft_t *a, char *out, size_t cap,
                         const pk_airline_t **out_al)
{
    const char *fnum = NULL;
    const pk_airline_t *al = a->have_callsign
                           ? pk_airline_from_callsign(a->callsign, &fnum) : NULL;
    if (out_al) *out_al = al;
    if (al && al->iata2 && al->iata2[0] && fnum && fnum[0]) {
        snprintf(out, cap, "%s%s", al->iata2, fnum);
        return;
    }
    pk_callsign_display(a->have_callsign, a->callsign,
                        pk_aircraft_registration(a->icao24), a->icao24, out, cap);
}

static void polar_xy(int cx, int cy, float screen_deg, float r, int *ox, int *oy)
{
    const float a = (screen_deg - 90.0f) * 0.0174532925f;
    *ox = cx + (int)lroundf(r * cosf(a));
    *oy = cy + (int)lroundf(r * sinf(a));
}

static void draw_expand_btn(uint16_t *fb, const pk_theme_t *th,
                            int x0, int y0, int x1, int y1, bool active)
{
    pk_pfd_fill_round_rect(fb, x0, y0, x1, y1, 7,
                           active ? th->accent_bg : pk_rgb565(18, 28, 42));
    pk_gfx_draw_round_rect_border(fb, x0, y0, x1, y1, 7, 1,
                                  active ? th->accent : pk_rgb565(64, 88, 118));
    const uint16_t c = active ? th->accent : pk_rgb565(220, 232, 246);
    if (!active) {
        /* Outward expand brackets */
        pk_pfd_fill_rect(fb, x0 + 7,  y0 + 6,  x0 + 13, y0 + 8,  c);
        pk_pfd_fill_rect(fb, x0 + 7,  y0 + 6,  x0 + 9,  y0 + 12, c);
        pk_pfd_fill_rect(fb, x1 - 13, y0 + 6,  x1 - 7,  y0 + 8,  c);
        pk_pfd_fill_rect(fb, x1 - 9,  y0 + 6,  x1 - 7,  y0 + 12, c);
        pk_pfd_fill_rect(fb, x0 + 7,  y1 - 8,  x0 + 13, y1 - 6,  c);
        pk_pfd_fill_rect(fb, x0 + 7,  y1 - 12, x0 + 9,  y1 - 6,  c);
        pk_pfd_fill_rect(fb, x1 - 13, y1 - 8,  x1 - 7,  y1 - 6,  c);
        pk_pfd_fill_rect(fb, x1 - 9,  y1 - 12, x1 - 7,  y1 - 6,  c);
    } else {
        /* Crisp X to collapse fullscreen */
        pk_pfd_draw_line(fb, x0 + 9, y0 + 7, x1 - 9, y1 - 7, c);
        pk_pfd_draw_line(fb, x0 + 10, y0 + 7, x1 - 8, y1 - 7, c);
        pk_pfd_draw_line(fb, x1 - 9, y0 + 7, x0 + 9, y1 - 7, c);
        pk_pfd_draw_line(fb, x1 - 10, y0 + 7, x0 + 8, y1 - 7, c);
    }
}

static void draw_circle_btn(uint16_t *fb, int cx, int cy, int r, bool down)
{
    const uint16_t face = down ? pk_rgb565(56, 78, 108) : pk_rgb565(20, 30, 44);
    const uint16_t edge = down ? pk_rgb565(210, 228, 248) : pk_rgb565(96, 124, 158);
    const int r2 = r * r, r_in2 = (r - 2) * (r - 2);
    for (int dy = -r; dy <= r; ++dy) {
        int py = cy + dy;
        if (py < TFC_TOP || py >= PK_DISPLAY_H) continue;
        uint16_t *row = fb + py * PK_DISPLAY_W;
        for (int dx = -r; dx <= r; ++dx) {
            int d2 = dx * dx + dy * dy;
            if (d2 > r2) continue;
            int px = cx + dx;
            if (px >= 0 && px < PK_DISPLAY_W) row[px] = (d2 >= r_in2) ? edge : face;
        }
    }
}

static inline void fill_span_u16_fast(uint16_t *dst, int count, uint16_t c)
{
    if (count <= 0) return;
    if (((uintptr_t)dst & 2u) != 0) {
        *dst++ = c;
        --count;
    }
    const uint32_t pair = (uint32_t)c | ((uint32_t)c << 16);
    uint32_t *dst32 = (uint32_t *)dst;
    int pairs = count >> 1;
    while (pairs >= 4) {
        dst32[0] = pair;
        dst32[1] = pair;
        dst32[2] = pair;
        dst32[3] = pair;
        dst32 += 4;
        pairs -= 4;
    }
    while (pairs-- > 0) *dst32++ = pair;
    if (count & 1) *(uint16_t *)dst32 = c;
}

static uint16_t blend_rgb565_swapped(uint16_t dst_sw, uint16_t src_sw, uint8_t alpha)
{
    if (alpha == 0u) return dst_sw;
    if (alpha == 255u) return src_sw;
    const uint16_t dst = (uint16_t)((dst_sw >> 8) | (dst_sw << 8));
    const uint16_t src = (uint16_t)((src_sw >> 8) | (src_sw << 8));
    const int sr = (src >> 11) & 0x1F, sg = (src >> 5) & 0x3F, sb = src & 0x1F;
    const int dr = (dst >> 11) & 0x1F, dg = (dst >> 5) & 0x3F, db = dst & 0x1F;
    const int a = alpha, ia = 255 - a;
    const int rv = sr * a + dr * ia + 127;
    const int gv = sg * a + dg * ia + 127;
    const int bv = sb * a + db * ia + 127;
    const int r = (rv + 1 + (rv >> 8)) >> 8;
    const int g = (gv + 1 + (gv >> 8)) >> 8;
    const int b = (bv + 1 + (bv >> 8)) >> 8;
    const uint16_t out = (uint16_t)((r << 11) | (g << 5) | b);
    return (uint16_t)((out >> 8) | (out << 8));
}

static void draw_hsi_cone(uint16_t *fb, int cx, int cy, int rmax,
                          int rx0, int rx1,
                          pk_map_orient_t orient, float own_hdg, bool hdg_ok,
                          uint16_t col_cone)
{
    if (orient != PK_MAP_HEADING_UP && !hdg_ok) return;
    const float center = (orient == PK_MAP_HEADING_UP) ? 0.0f : own_hdg;
    /* Excluded rear 170-deg wedge spans clockwise from center+95 to center-95 */
    const float a1 = (center + 95.0f) * 0.0174532925f;
    const float a2 = (center - 95.0f) * 0.0174532925f;
    const float ux1 = sinf(a1), uy1 = -cosf(a1);
    const float ux2 = sinf(a2), uy2 = -cosf(a2);
    const float R2 = (float)rmax * (float)rmax;

    int y0 = cy - rmax, y1 = cy + rmax;
    if (y0 < CARD_Y0 + 2) y0 = CARD_Y0 + 2;
    if (y1 > CARD_Y1 - 2) y1 = CARD_Y1 - 2;
    const int x_min_b = rx0 + 2;
    const int x_max_b = rx1 - 2;

    for (int y = y0; y <= y1; ++y) {
        const float dy = ((float)y + 0.5f) - (float)cy;
        const float rem = R2 - dy * dy;
        if (rem <= 0.0f) continue;
        const float xc = sqrtf(rem);

        /* Convex excluded interval [ex_lo, ex_hi]: uy1*dx < ux1*dy AND uy2*dx > ux2*dy */
        float ex_lo = -xc, ex_hi = xc;
        bool has_ex = true;
        if (uy1 > 1e-6f) {
            const float lim = (ux1 * dy) / uy1;
            if (lim < ex_hi) ex_hi = lim;
        } else if (uy1 < -1e-6f) {
            const float lim = (ux1 * dy) / uy1;
            if (lim > ex_lo) ex_lo = lim;
        } else if (ux1 * dy <= 0.0f) {
            has_ex = false;
        }

        if (has_ex) {
            if (uy2 > 1e-6f) {
                const float lim = (ux2 * dy) / uy2;
                if (lim > ex_lo) ex_lo = lim;
            } else if (uy2 < -1e-6f) {
                const float lim = (ux2 * dy) / uy2;
                if (lim < ex_hi) ex_hi = lim;
            } else if (ux2 * dy >= 0.0f) {
                has_ex = false;
            }
        }

        uint16_t *row = fb + y * PK_DISPLAY_W;
        const int c_lo = (int)ceilf((float)cx - xc - 0.5f);
        const int c_hi = (int)floorf((float)cx + xc - 0.5f);

        if (!has_ex || ex_lo >= ex_hi) {
            int sx0 = (c_lo > x_min_b) ? c_lo : x_min_b;
            int sx1 = (c_hi < x_max_b) ? c_hi : x_max_b;
            if (sx1 >= sx0) fill_span_u16_fast(row + sx0, sx1 - sx0 + 1, col_cone);
        } else {
            /* Left included span: [c_lo, floor(cx + ex_lo - 0.5)] */
            int l_hi = (int)floorf((float)cx + ex_lo - 0.5f);
            int sx0 = (c_lo > x_min_b) ? c_lo : x_min_b;
            int sx1 = (l_hi < c_hi) ? l_hi : c_hi;
            if (sx1 > x_max_b) sx1 = x_max_b;
            if (sx1 >= sx0) fill_span_u16_fast(row + sx0, sx1 - sx0 + 1, col_cone);

            /* Right included span: [ceil(cx + ex_hi - 0.5), c_hi] */
            int r_lo = (int)ceilf((float)cx + ex_hi - 0.5f);
            sx0 = (r_lo > c_lo) ? r_lo : c_lo;
            if (sx0 < x_min_b) sx0 = x_min_b;
            sx1 = (c_hi < x_max_b) ? c_hi : x_max_b;
            if (sx1 >= sx0) fill_span_u16_fast(row + sx0, sx1 - sx0 + 1, col_cone);
        }
    }
}

static uint16_t s_sweep_row[400];
static uint16_t s_sweep_lut_scope[64];
static uint16_t s_sweep_lut_cone[64];
static bool     s_sweep_lut_ready = false;

static void draw_radar_sweep(uint16_t *fb, int cx, int cy, int rmax,
                             int rx0, int rx1, float sweep_deg,
                             uint16_t col_scope, uint16_t col_cone)
{
    if (rmax <= 4) return;
    if (!s_sweep_lut_ready) {
        const uint16_t phosphor = pk_rgb565(34, 211, 238);
        for (int i = 0; i < 64; ++i) {
            const float u = (float)i / 63.0f;
            const uint8_t a = (uint8_t)(u * u * 110.0f);
            s_sweep_lut_scope[i] = blend_rgb565_swapped(col_scope, phosphor, a);
            s_sweep_lut_cone[i]  = blend_rgb565_swapped(col_cone,  phosphor, a);
        }
        s_sweep_lut_ready = true;
    }

    const float trail_span_deg = 48.0f;
    const float lead_rad  = sweep_deg * 0.0174532925f;
    const float trail_rad = (sweep_deg - trail_span_deg) * 0.0174532925f;
    const float lx = sinf(lead_rad),  ly = -cosf(lead_rad);
    const float tx = sinf(trail_rad), ty = -cosf(trail_rad);
    const float r_lim = (float)(rmax - 1);
    const float R2 = r_lim * r_lim;

    /* Tight vertical bounding box of the 48-deg wedge */
    float min_y = (float)cy, max_y = (float)cy;
    const float py1 = (float)cy + r_lim * ly;
    const float py2 = (float)cy + r_lim * ty;
    if (py1 < min_y) min_y = py1;
    if (py1 > max_y) max_y = py1;
    if (py2 < min_y) min_y = py2;
    if (py2 > max_y) max_y = py2;
    /* North (0,-1) and South (0,+1) extremes if enclosed */
    if (-tx >= 0.0f && lx >= 0.0f) {
        const float ny = (float)cy - r_lim;
        if (ny < min_y) min_y = ny;
    }
    if (tx >= 0.0f && -lx >= 0.0f) {
        const float sy = (float)cy + r_lim;
        if (sy > max_y) max_y = sy;
    }

    int y0 = (int)floorf(min_y) - 1;
    int y1 = (int)ceilf(max_y) + 1;
    if (y0 < CARD_Y0 + 2) y0 = CARD_Y0 + 2;
    if (y1 > CARD_Y1 - 2) y1 = CARD_Y1 - 2;
    const int x_min_b = rx0 + 2;
    const int x_max_b = rx1 - 2;

    for (int y = y0; y <= y1; ++y) {
        const float dy = ((float)y + 0.5f) - (float)cy;
        const float rem = R2 - dy * dy;
        if (rem <= 0.0f) continue;
        const float xc = sqrtf(rem);

        /* Convex included wedge: ty*dx < tx*dy AND ly*dx >= lx*dy */
        float lo = -xc, hi = xc;
        if (ty > 1e-6f) {
            const float lim = (tx * dy) / ty;
            if (lim < hi) hi = lim;
        } else if (ty < -1e-6f) {
            const float lim = (tx * dy) / ty;
            if (lim > lo) lo = lim;
        } else if (tx * dy <= 0.0f) {
            continue;
        }

        if (ly > 1e-6f) {
            const float lim = (lx * dy) / ly;
            if (lim > lo) lo = lim;
        } else if (ly < -1e-6f) {
            const float lim = (lx * dy) / ly;
            if (lim < hi) hi = lim;
        } else if (lx * dy > 0.0f) {
            continue;
        }

        if (lo > hi) continue;

        int ix0 = (int)ceilf((float)cx + lo - 0.5f);
        int ix1 = (int)floorf((float)cx + hi - 0.5f);
        if (ix0 < x_min_b) ix0 = x_min_b;
        if (ix1 > x_max_b) ix1 = x_max_b;
        const int len = ix1 - ix0 + 1;
        if (len <= 0 || len > (int)(sizeof(s_sweep_row) / sizeof(s_sweep_row[0]))) continue;

        uint16_t *dst = fb + y * PK_DISPLAY_W + ix0;
        memcpy(s_sweep_row, dst, (size_t)len * sizeof(uint16_t));

        const float dx0 = ((float)ix0 + 0.5f) - (float)cx;
        float c_trail = tx * dy - ty * dx0;
        float c_lead  = dx0 * ly - dy * lx;
        for (int k = 0; k < len; ++k) {
            const float denom = c_trail + c_lead;
            if (denom > 1e-6f && c_trail > 0.0f) {
                int idx = (int)((c_trail * 63.0f) / denom);
                if (idx > 63) idx = 63;
                if (idx > 0) {
                    s_sweep_row[k] = (s_sweep_row[k] == col_cone)
                                     ? s_sweep_lut_cone[idx]
                                     : s_sweep_lut_scope[idx];
                }
            }
            c_trail -= ty;
            c_lead  += ly;
        }
        memcpy(dst, s_sweep_row, (size_t)len * sizeof(uint16_t));
    }

    /* Crisp AA leading radar sweep beam */
    pk_pfd_draw_line_aa(fb,
                        (float)cx, (float)cy,
                        (float)cx + r_lim * lx, (float)cy + r_lim * ly,
                        1.8f, pk_rgb565(138, 240, 255));
}

static uint16_t target_color(const vis_t *v, bool sel, uint8_t breath)
{
    if (sel) return pk_rgb565(250, 204, 21); /* Bright Gold */
    if (v->cpa.is_ta) {
        return lerp_rgb565(pk_rgb565(180, 32, 32), pk_rgb565(255, 76, 76), breath);
    }
    if (v->ac->on_ground) return pk_rgb565(150, 190, 70);
    if (!v->rel.rel_alt_valid) return pk_rgb565(155, 165, 180);
    if (v->rel.rel_alt_ft > 1000)  return pk_rgb565(56, 189, 248);  /* Cyan above */
    if (v->rel.rel_alt_ft < -1000) return pk_rgb565(96, 150, 190);  /* Steel below */
    return pk_rgb565(245, 168, 12); /* Amber level */
}

/* ── Right Vertical Relative-Altitude Profile (Fullscreen Mode) ───── */
static void render_vertical_profile(uint16_t *fb, const pk_theme_t *th,
                                    const vis_t *vis, int nv, int range_nm,
                                    uint8_t breath)
{
    const int vx0 = 626, vy0 = 104, vx1 = 776, vy1 = 352;
    pk_pfd_fill_round_rect(fb, vx0, vy0, vx1, vy1, 10, pk_rgb565(11, 18, 29));
    pk_gfx_draw_round_rect_border(fb, vx0, vy0, vx1, vy1, 10, 1, pk_rgb565(44, 64, 90));

    draw_text_fit(fb, vx0 + 8, vy0 + 6, vx1 - vx0 - 16,
                  is_zh() ? "相对高度 (ft)" : "REL ALT (ft)", th->muted, PK_AA_XS);

    const int gx0 = vx0 + 34, gx1 = vx1 - 10;
    const int gy0 = vy0 + 28, gy1 = vy1 - 12;
    const int midy = (gy0 + gy1) / 2;
    const int half_h = (gy1 - gy0) / 2 - 8;

    draw_dashed_line(fb, gx0, midy, gx1, midy, 4, pk_rgb565(225, 236, 248));
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, vx0 + 8, midy - PK_AA_XS_H / 2, "0", pk_rgb565(255, 255, 255), PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, vx0 + 4, gy0, "+80", pk_rgb565(56, 189, 248), PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, vx0 + 4, gy1 - PK_AA_XS_H, "-80", pk_rgb565(96, 150, 190), PK_AA_XS);

    for (int i = 0; i < nv; ++i) {
        const vis_t *v = &vis[i];
        if (!v->rel.rel_alt_valid && !v->ac->on_ground) continue;
        const bool sel = (v->ac->icao24 == s_sel_icao);
        const uint16_t col = target_color(v, sel, breath);
        float frac = v->ac->on_ground ? -0.9f : ((float)v->rel.rel_alt_ft / 8000.0f);
        if (frac > 1.0f) frac = 1.0f;
        if (frac < -1.0f) frac = -1.0f;
        int py = midy - (int)lroundf(frac * (float)half_h);
        int px = gx0 + (int)lroundf(fminf(1.0f, v->rel.dist_nm / (float)range_nm) * (float)(gx1 - gx0 - 28));
        int rad = sel ? 5 : 4;
        pk_pfd_fill_round_rect(fb, px - rad, py - rad, px + rad, py + rad, rad, col);
        char al[16];
        if (v->ac->on_ground) snprintf(al, sizeof(al), "G");
        else                  snprintf(al, sizeof(al), "%+d", v->rel.rel_alt_ft / 100);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, px + 7, py - PK_AA_XS_H / 2, al, col, PK_AA_XS);
    }
}

/* ── Right Panel: Context-Aware Traffic List OR Target Inspector ──── */
static void render_side_panel(uint16_t *fb, const pk_theme_t *th,
                              const vis_t *vis, int nv, int sel_idx,
                              uint8_t breath)
{
    pk_pfd_fill_round_rect(fb, SPLIT_SX0, CARD_Y0, SPLIT_SX1, CARD_Y1, 12, th->surface);
    pk_gfx_draw_round_rect_border(fb, SPLIT_SX0, CARD_Y0, SPLIT_SX1, CARD_Y1, 12, 1, th->border);

    const int x0 = SPLIT_SX0 + 10, x1 = SPLIT_SX1 - 10;

    /* Mode B: Selected Target Inspector */
    if (sel_idx >= 0 && sel_idx < nv) {
        const vis_t *v = &vis[sel_idx];
        const aircraft_t *a = v->ac;
        const pk_airline_t *al = NULL;
        char ident[16];
        format_ident(a, ident, sizeof(ident), &al);
        const pk_country_t *cn = pk_country_from_icao24(a->icao24);
        const char *tcode = pk_aircraft_type_code(a->icao24);
        const char *reg   = pk_aircraft_registration(a->icao24);

        /* Header: Flag + Airline Badge + IATA/Callsign + Close X */
        int hx = x0;
        const int hy = CARD_Y0 + 10;
        if (cn && cn->iso2 && cn->iso2[0]) {
            hx += pk_draw_country_flag(fb, hx, hy + 2, cn->iso2, th->border) + 5;
        }
        if (al) {
            hx += pk_draw_airline_badge(fb, hx, hy + 1, al, th) + 5;
        }
        draw_text_fit(fb, hx, hy, (x1 - 32) - hx, ident, pk_rgb565(250, 204, 21), PK_AA_M);

        draw_pill(fb, x1 - 28, hy - 2, x1, hy + 26, 7, th->surface2, th->border, "X", th->text, PK_AA_XS);
        add_hit(x1 - 34, hy - 6, x1 + 4, hy + 30, ACT_DESELECT, 0u);

        /* Airline / Country / Type / Reg Sub-lines */
        char sub1[64], sub2[64];
        snprintf(sub1, sizeof(sub1), "%s%s%s",
                 (al && al->name && al->name[0]) ? al->name : (a->have_callsign ? a->callsign : "---"),
                 (cn && cn->iso2 && cn->iso2[0]) ? " · " : "",
                 (cn && cn->iso2 && cn->iso2[0]) ? cn->iso2 : "");
        snprintf(sub2, sizeof(sub2), "%s  %s",
                 (tcode && tcode[0]) ? tcode : "---",
                 (reg && reg[0]) ? reg : "");
        draw_text_clip(fb, x0, CARD_Y0 + 40, x1 - x0, sub1, th->text, PK_AA_XS);
        draw_text_clip(fb, x0, CARD_Y0 + 59, x1 - x0, sub2, th->muted, PK_AA_XS);

        /* Fast-Breathing CPA / TA Banner */
        const int cy0 = CARD_Y0 + 82, cy1 = cy0 + 36;
        uint16_t cbg, cbdr, ctxt;
        char cstr[44];
        if (v->cpa.is_ta) {
            cbg  = lerp_rgb565(pk_rgb565(72, 14, 18), pk_rgb565(220, 38, 38), breath);
            cbdr = lerp_rgb565(pk_rgb565(190, 40, 40), pk_rgb565(255, 170, 170), breath);
            ctxt = pk_rgb565(255, 255, 255);
            snprintf(cstr, sizeof(cstr), "TA! CPA %.1fNM / %ds", (double)v->cpa.d_cpa_nm, (int)lroundf(v->cpa.t_cpa_s));
        } else if (v->cpa.closing) {
            cbg = th->deep; cbdr = th->amber; ctxt = th->amber;
            snprintf(cstr, sizeof(cstr), "CPA %.1fNM · %ds", (double)v->cpa.d_cpa_nm, (int)lroundf(v->cpa.t_cpa_s));
        } else {
            cbg = th->green_bg; cbdr = th->green; ctxt = th->green;
            snprintf(cstr, sizeof(cstr), "%s · %.1fNM", is_zh() ? "安全" : "CLEAR", (double)v->rel.dist_nm);
        }
        draw_pill(fb, x0, cy0, x1, cy1, 8, cbg, cbdr, cstr, ctxt, PK_AA_S);

        /* 2x2 Tactical Telemetry Grid */
        const int gy0 = cy1 + 10, gw = (x1 - x0 - 8) / 2, gh = 78;
        int clk = (int)lroundf(fmodf(v->rel.rel_bearing + 360.0f, 360.0f) / 30.0f);
        if (clk == 0 || clk > 12) clk = 12;
        int brg = ((int)lroundf(v->rel.abs_bearing) % 360 + 360) % 360;

        char k_v[24], k_s[32];
        /* Cell 0: Dist / Brg */
        snprintf(k_v, sizeof(k_v), "%.1f NM", (double)v->rel.dist_nm);
        snprintf(k_s, sizeof(k_s), "%03d · %d%s", brg, clk, is_zh() ? "点钟" : "h");
        pk_pfd_fill_round_rect(fb, x0, gy0, x0 + gw, gy0 + gh, 9, th->surface2);
        draw_text_clip(fb, x0 + 7, gy0 + 5, gw - 14, is_zh() ? "距离/方位" : "DIST/BRG", th->muted, PK_AA_XS);
        draw_text_fit(fb, x0 + 7, gy0 + 25, gw - 14, k_v, th->text, PK_AA_S);
        draw_text_clip(fb, x0 + 7, gy0 + gh - PK_AA_XS_H - 4, gw - 14, k_s, th->accent, PK_AA_XS);

        /* Cell 1: Alt / Rel */
        if (a->on_ground) snprintf(k_v, sizeof(k_v), "GND");
        else if (a->have_altitude) snprintf(k_v, sizeof(k_v), "%dft", a->altitude_ft);
        else snprintf(k_v, sizeof(k_v), "---");
        if (v->rel.rel_alt_valid) snprintf(k_s, sizeof(k_s), "%+dft %s", v->rel.rel_alt_ft,
                                           v->rel.vs_valid ? (v->rel.vs_fpm > 200 ? "\u2191" : (v->rel.vs_fpm < -200 ? "\u2193" : "")) : "");
        else snprintf(k_s, sizeof(k_s), "---");
        pk_pfd_fill_round_rect(fb, x0 + gw + 8, gy0, x1, gy0 + gh, 9, th->surface2);
        draw_text_clip(fb, x0 + gw + 15, gy0 + 5, gw - 14, is_zh() ? "高度/相对" : "ALT/REL", th->muted, PK_AA_XS);
        draw_text_fit(fb, x0 + gw + 15, gy0 + 25, gw - 14, k_v, th->text, PK_AA_S);
        draw_text_clip(fb, x0 + gw + 15, gy0 + gh - PK_AA_XS_H - 4, gw - 14, k_s,
                       (v->rel.rel_alt_valid && abs(v->rel.rel_alt_ft) <= 1000) ? th->amber : th->accent, PK_AA_XS);

        /* Cell 2: GS / Track */
        const int gy1 = gy0 + gh + 8;
        if (a->have_ground_speed) snprintf(k_v, sizeof(k_v), "%d kt", a->ground_speed_kt);
        else snprintf(k_v, sizeof(k_v), "---");
        if (a->have_heading) snprintf(k_s, sizeof(k_s), "TRK %03d", a->heading_deg);
        else snprintf(k_s, sizeof(k_s), "TRK ---");
        pk_pfd_fill_round_rect(fb, x0, gy1, x0 + gw, gy1 + gh, 9, th->surface2);
        draw_text_clip(fb, x0 + 7, gy1 + 5, gw - 14, is_zh() ? "地速/航迹" : "GS/TRK", th->muted, PK_AA_XS);
        draw_text_fit(fb, x0 + 7, gy1 + 25, gw - 14, k_v, th->text, PK_AA_S);
        draw_text_clip(fb, x0 + 7, gy1 + gh - PK_AA_XS_H - 4, gw - 14, k_s, th->muted, PK_AA_XS);

        /* Cell 3: Squawk / Signal RSSI (inspector detail card) */
        if (a->have_squawk) snprintf(k_v, sizeof(k_v), "%04o", a->squawk);
        else snprintf(k_v, sizeof(k_v), "----");
        if (a->have_rssi) {
            snprintf(k_s, sizeof(k_s), "%.1f dBm · %06lX",
                     (double)a->rssi_dbm_x2 * 0.5, (unsigned long)a->icao24);
        } else {
            snprintf(k_s, sizeof(k_s), "%06lX", (unsigned long)a->icao24);
        }
        pk_pfd_fill_round_rect(fb, x0 + gw + 8, gy1, x1, gy1 + gh, 9, th->surface2);
        draw_text_clip(fb, x0 + gw + 15, gy1 + 5, gw - 14,
                       is_zh() ? "应答机/信号" : "SQK / RSSI", th->muted, PK_AA_XS);
        draw_text_fit(fb, x0 + gw + 15, gy1 + 25, gw - 14, k_v, th->text, PK_AA_S);
        draw_text_clip(fb, x0 + gw + 15, gy1 + gh - PK_AA_XS_H - 4, gw - 14, k_s,
                       a->have_rssi ? th->accent : th->muted, PK_AA_XS);

        /* Bottom Action Buttons: Show on Map | Back to List */
        const int ay0 = CARD_Y1 - 48, ay1 = CARD_Y1 - 10;
        const int map_w = ((x1 - x0 - 8) * 58) / 100;
        draw_pill(fb, x0, ay0, x0 + map_w, ay1, 9, th->accent_bg, th->accent,
                  is_zh() ? "地图查看" : "MAP VIEW", th->accent, PK_AA_S);
        add_hit(x0, ay0, x0 + map_w, ay1, ACT_SHOW_ON_MAP, a->icao24);

        draw_pill(fb, x0 + map_w + 8, ay0, x1, ay1, 9, th->surface2, th->border,
                  is_zh() ? "列表" : "LIST", th->text, PK_AA_S);
        add_hit(x0 + map_w + 8, ay0, x1, ay1, ACT_DESELECT, 0u);
        return;
    }

    /* Mode A: Smart Traffic List */
    int ta_cnt = 0;
    for (int i = 0; i < nv; ++i) if (vis[i].cpa.is_ta) ta_cnt++;
    char hdr[32];
    if (ta_cnt > 0) snprintf(hdr, sizeof(hdr), "%d TA · %d TFC", ta_cnt, nv);
    else            snprintf(hdr, sizeof(hdr), "%d %s", nv, is_zh() ? "目标" : "TFC");
    draw_text_clip(fb, x0, CARD_Y0 + 11, (x1 - 86) - x0, hdr,
                   ta_cnt > 0 ? lerp_rgb565(th->red, pk_rgb565(255, 160, 160), breath) : th->muted,
                   PK_AA_XS);

    draw_pill(fb, x1 - 82, CARD_Y0 + 7, x1, CARD_Y0 + 31, 7, th->surface2, th->border,
              s_sort_threat ? (is_zh() ? "TA优先" : "THREAT") : (is_zh() ? "距离" : "DIST"),
              th->accent, PK_AA_XS);
    add_hit(x1 - 84, CARD_Y0 + 5, x1 + 2, CARD_Y0 + 33, ACT_TOGGLE_SORT, 0u);

    const int max_rows = 5;
    for (int i = 0; i < max_rows && i < nv; ++i) {
        const vis_t *v = &vis[i];
        const int ry0 = CARD_Y0 + 38 + i * 63;
        const int ry1 = ry0 + 56;
        const bool is_ta = v->cpa.is_ta;
        const bool near_alt = !v->ac->on_ground && v->rel.rel_alt_valid && abs(v->rel.rel_alt_ft) <= 1000;
        const uint16_t rbg = is_ta ? lerp_rgb565(th->red_bg, pk_rgb565(135, 22, 26), breath)
                                   : (near_alt ? th->deep : th->surface2);
        const uint16_t rbdr = is_ta ? th->red : (near_alt ? th->amber : th->border);
        const uint16_t bar_c = target_color(v, false, breath);

        /* Unified curved left accent arc card (hugs r=9 outer corners) */
        pk_gfx_draw_accent_card(fb, x0, ry0, x1, ry1, 9, 5, bar_c, rbg, rbdr);

        /* Row Line 1: Bearing Arrow + IATA Callsign | Rel Alt + V/S */
        int tx = x0 + 12;
        tx += pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, tx, ry0 + 5,
                         pk_bearing_arrow(v->rel.rel_bearing), th->accent, PK_AA_S) + 4;
        char ident[16];
        const pk_airline_t *al = NULL;
        format_ident(v->ac, ident, sizeof(ident), &al);

        char alt_s[16];
        if (v->ac->on_ground) snprintf(alt_s, sizeof(alt_s), "GND");
        else if (v->rel.rel_alt_valid) snprintf(alt_s, sizeof(alt_s), "%+d", v->rel.rel_alt_ft / 100);
        else snprintf(alt_s, sizeof(alt_s), "---");
        const char *ar = !v->rel.vs_valid ? "" : (v->rel.vs_fpm > 200 ? "\u2191" : (v->rel.vs_fpm < -200 ? "\u2193" : ""));
        const int aw = ar[0] ? PK_AA_S_CJK_W : 0;
        const int alt_w = pk_aa_text_width(alt_s, PK_AA_S);
        const int rx_alt = x1 - 8 - alt_w - aw;

        draw_text_clip(fb, tx, ry0 + 5, rx_alt - tx - 4, ident,
                       is_ta ? pk_rgb565(255, 255, 255) : th->text, PK_AA_S);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx_alt, ry0 + 5, alt_s,
                   is_ta ? pk_rgb565(255, 210, 210) : (near_alt ? th->amber : th->muted), PK_AA_S);
        if (ar[0]) {
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x1 - 8 - aw, ry0 + 5, ar,
                       v->rel.vs_fpm > 0 ? th->green : th->amber, PK_AA_S);
        }

        /* Row Line 2: Dist · GS | Type or CPA */
        char l2[28], r2[20];
        if (v->ac->have_ground_speed) snprintf(l2, sizeof(l2), "%.1fNM %dkt", (double)v->rel.dist_nm, v->ac->ground_speed_kt);
        else                          snprintf(l2, sizeof(l2), "%.1fNM", (double)v->rel.dist_nm);
        const char *tc = pk_aircraft_type_code(v->ac->icao24);
        if (is_ta) snprintf(r2, sizeof(r2), "CPA %.1f", (double)v->cpa.d_cpa_nm);
        else if (tc && tc[0]) snprintf(r2, sizeof(r2), "%s", tc);
        else r2[0] = '\0';

        int r2w = r2[0] ? pk_aa_text_width(r2, PK_AA_XS) : 0;
        draw_text_clip(fb, x0 + 12, ry0 + 32, (x1 - 8 - r2w) - (x0 + 16), l2, th->muted, PK_AA_XS);
        if (r2[0]) {
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x1 - 8 - r2w, ry0 + 32, r2,
                       is_ta ? pk_rgb565(255, 190, 190) : th->muted, PK_AA_XS);
        }
        add_hit(x0, ry0, x1, ry1, ACT_SELECT_AC, v->ac->icao24);
    }

    if (nv == 0) {
        const char *empty = pk_i18n_text(PK_TR_UIV2_LIST_NO_TARGET);
        int ew = pk_aa_text_width(empty, PK_AA_S);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, (SPLIT_SX0 + SPLIT_SX1 - ew) / 2, 220,
                   empty, th->muted, PK_AA_S);
    }

    /* Bottom CTA: Full ADS-B List */
    const int ly0 = CARD_Y1 - 48, ly1 = CARD_Y1 - 10;
    draw_pill(fb, x0, ly0, x1, ly1, 9, th->accent_bg, th->accent,
              pk_i18n_text(PK_TR_UIV2_TFC_OPEN_LIST), th->accent, PK_AA_S);
    add_hit(x0, ly0, x1, ly1, ACT_OPEN_LIST, 0u);
}

/* ── Main V5 Traffic Radar Render Entry ───────────────────────────── */
void pk_traffic_v5_render(uint16_t *fb)
{
    s_n_hits = 0;
    const int64_t now_us = esp_timer_get_time();
    const uint8_t breath = pk_traffic_breath_alpha(now_us);
    const pk_theme_t th = pk_ui_theme_current();

    const uint16_t COL_SCOPE = pk_rgb565(6, 11, 18);
    const uint16_t COL_RING  = pk_rgb565(92, 118, 150);
    const uint16_t COL_RING_OUT = pk_rgb565(132, 158, 190);
    const uint16_t COL_RINGL = pk_rgb565(168, 190, 214);
    const uint16_t COL_CARD  = pk_rgb565(220, 232, 245);
    const uint16_t COL_N     = pk_rgb565(56, 189, 248);

    pk_pfd_fill_rect(fb, 0, TFC_TOP, PK_DISPLAY_W, PK_DISPLAY_H, th.bg);

    /* Radar card bounds & circle geometry */
    const int rx0 = s_full_mode ? FULL_RX0 : SPLIT_RX0;
    const int rx1 = s_full_mode ? FULL_RX1 : SPLIT_RX1;
    const int cx  = s_full_mode ? 320 : ((rx0 + rx1) / 2);
    const int cy  = (CARD_Y0 + CARD_Y1) / 2 + 2;
    const int rmax = s_full_mode ? 190 : 186;
    s_last_cx = cx; s_last_cy = cy; s_last_rmax = rmax;
    s_last_rx0 = rx0; s_last_rx1 = rx1;

    pk_pfd_fill_round_rect(fb, rx0, CARD_Y0, rx1, CARD_Y1, 12, COL_SCOPE);
    pk_gfx_draw_round_rect_border(fb, rx0, CARD_Y0, rx1, CARD_Y1, 12, 1, th.border);

    /* Gather ownship, heading, altitude, and live traffic */
    pk_imu_sample_t imu = { 0 };
    const bool have_imu = pk_imu_sample_get(&imu);
    aircraft_t own = { 0 };
    pk_own_src_t own_src;
    const bool own_valid = pk_own_ship_resolve(
        now_us, (int64_t)CONFIG_PK_OWN_STALE_AGE_MS * 1000LL, &own, &own_src);

    float own_hdg = 0.0f, mag_var = 0.0f;
    bool hdg_valid = false;
    {
        pk_hdg_src_t hsrc;
        hdg_valid = pk_own_heading_resolve(own_valid, own_src, &own,
                                           have_imu, have_imu ? imu.yaw_deg : 0.0f,
                                           &own_hdg, &hsrc);
        if (hsrc == PK_HDG_SRC_IMU && own_valid)
            mag_var = pk_mag_var_lookup(own.lat, own.lon);
    }

    pk_baro_state_t baro = { 0 };
    const bool baro_ok = pk_baro_get(&baro);
    pk_gps_state_t gnss = { 0 };
    const bool gnss_ok = pk_gps_get(&gnss) && gnss.have_fix && gnss.have_altitude;
    const int own_palt = pk_traffic_own_press_alt(
        own_valid && own_src == PK_OWN_SRC_BOUND_ADSB,
        own.have_altitude, own.altitude_ft,
        baro_ok, baro.pressure_pa, baro.alt_ft,
        gnss_ok, gnss.altitude_ft);

    const bool own_vel_ok = (own_valid && own.have_ground_speed && own.have_heading)
                         || (gnss_ok && gnss.have_ground_speed && gnss.have_track);
    const float own_gs  = (own_valid && own.have_ground_speed) ? (float)own.ground_speed_kt
                        : (gnss_ok && gnss.have_ground_speed ? (float)gnss.ground_speed_kt : 0.0f);
    const float own_trk = (own_valid && own.have_heading) ? (float)own.heading_deg
                        : (gnss_ok && gnss.have_track ? (float)gnss.track_deg : own_hdg);

    const pk_map_orient_t orient = pk_radar_orient_get();
    const pk_map_orient_t orient_eff = hdg_valid ? orient : PK_MAP_NORTH_UP;
    const int r_idx = current_range_idx();
    const int range_nm = kRanges[r_idx];
    static const int kAltLim[3] = { 999999, 3000, 1500 };

    const uint16_t col_cone = blend_rgb565_swapped(COL_SCOPE, pk_rgb565(36, 72, 104), 68);
    if (own_valid) draw_hsi_cone(fb, cx, cy, rmax, rx0, rx1, orient_eff, own_hdg, hdg_valid, col_cone);
    draw_radar_sweep(fb, cx, cy, rmax, rx0, rx1, pk_traffic_sweep_angle_deg(now_us), COL_SCOPE, col_cone);

    size_t n_raw = aircraft_state_snapshot(
        s_scratch, AIRCRAFT_TABLE_CAPACITY, now_us, AIRCRAFT_STALE_AGE_US);
    observe_trails(s_scratch, n_raw, now_us);

    /* Filter, compute geometry & CPA, sort */
    int nv = 0, n_out_range = 0;
    if (own_valid) {
        for (size_t i = 0; i < n_raw; ++i) {
            aircraft_t *t = &s_scratch[i];
            if (own.icao24 != 0u && t->icao24 == own.icao24) continue;
            pk_traffic_rel_t rel = pk_traffic_rel_calc(
                true, own.lat, own.lon, own_hdg, mag_var, own_palt,
                t->have_position, t->lat, t->lon,
                t->have_altitude, t->altitude_ft,
                t->have_vertical_rate, t->vert_rate_fpm);
            if (!rel.valid) continue;
            if (rel.dist_nm > (float)range_nm) { n_out_range++; continue; }
            if (!t->on_ground && rel.rel_alt_valid && abs(rel.rel_alt_ft) > kAltLim[s_alt_filt])
                continue;

            vis_t *e = &s_vis[nv++];
            e->ac  = t;
            e->rel = rel;
            e->cpa = pk_traffic_calc_cpa(
                rel.dist_nm, rel.abs_bearing,
                own_vel_ok, own_trk, own_gs,
                t->have_ground_speed && t->have_heading, (float)t->heading_deg, (float)t->ground_speed_kt,
                rel.rel_alt_valid, rel.rel_alt_ft, t->on_ground);
            const float sc = (orient_eff == PK_MAP_HEADING_UP) ? rel.rel_bearing : rel.abs_bearing;
            polar_xy(cx, cy, sc, (rel.dist_nm / (float)range_nm) * (float)rmax, &e->tx, &e->ty);
        }
        for (int a = 0; a < nv; ++a) {
            for (int b = a + 1; b < nv; ++b) {
                bool swap = false;
                if (s_sort_threat) {
                    if (s_vis[b].cpa.is_ta != s_vis[a].cpa.is_ta) swap = s_vis[b].cpa.is_ta;
                    else swap = (s_vis[b].rel.dist_nm < s_vis[a].rel.dist_nm);
                } else {
                    swap = (s_vis[b].rel.dist_nm < s_vis[a].rel.dist_nm);
                }
                if (swap) { vis_t tmp = s_vis[a]; s_vis[a] = s_vis[b]; s_vis[b] = tmp; }
            }
        }
    }

    int sel_idx = -1;
    if (s_sel_icao != 0u) {
        for (int i = 0; i < nv; ++i) {
            if (s_vis[i].ac->icao24 == s_sel_icao) { sel_idx = i; break; }
        }
        if (sel_idx < 0) s_sel_icao = 0u;
    }

    /* Range rings (AA arcs + crisp AA numbers) */
    if (own_valid) {
        for (int k = 0; k < 3; ++k) {
            int nm = kRings[r_idx][k];
            if (nm <= 0 || nm > range_nm) continue;
            float r = (float)nm / (float)range_nm * (float)rmax;
            pk_pfd_draw_arc_aa(fb, cx, cy, r, 0.0f, 360.0f, 1.0f,
                               (nm == range_nm) ? COL_RING_OUT : COL_RING);
            char rb[16];
            snprintf(rb, sizeof(rb), "%d", nm);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, cx + 4, cy - (int)r + 2, rb, COL_RINGL, PK_AA_XS);
        }
    } else {
        pk_pfd_draw_arc_aa(fb, cx, cy, (float)rmax, 0.0f, 360.0f, 1.0f, COL_RING_OUT);
    }

    /* Compass 30-deg ticks & AA N/E/S/W + degree markings */
    for (int d = 0; d < 360; d += 30) {
        float sc = (orient_eff == PK_MAP_HEADING_UP) ? ((float)d - own_hdg) : (float)d;
        int x1, y1, x2, y2;
        polar_xy(cx, cy, sc, (float)rmax, &x1, &y1);
        polar_xy(cx, cy, sc, (float)(rmax - (d % 90 == 0 ? 9 : 5)), &x2, &y2);
        pk_pfd_draw_line(fb, x1, y1, x2, y2, (d % 90 == 0) ? COL_CARD : COL_RING);

        if (d % 90 == 0) {
            const char *c = (d == 0) ? "N" : (d == 90 ? "E" : (d == 180 ? "S" : "W"));
            int lx, ly;
            polar_xy(cx, cy, sc, (float)(rmax - 20), &lx, &ly);
            int lw = pk_aa_text_width(c, PK_AA_XS);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, lx - lw / 2, ly - PK_AA_XS_H / 2,
                       c, d == 0 ? COL_N : COL_CARD, PK_AA_XS);
        }
    }

    /* Draw aircraft trails, 60s vectors, fast-breathing TA rings, symbols & tags */
    if (!own_valid) {
        const char *m = pk_i18n_text(PK_TR_TFC_NO_OWN_POS);
        int mw = pk_aa_text_width(m, PK_AA_M);
        pk_pfd_darken_rect(fb, cx - mw / 2 - 14, cy - 22, cx + mw / 2 + 14, cy + 22, 185);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, cx - mw / 2, cy - PK_AA_M_H / 2,
                   m, th.amber, PK_AA_M);
    } else if (nv == 0) {
        const char *m = pk_i18n_text(n_out_range > 0 ? PK_TR_TFC_ALL_OUT_RANGE : PK_TR_LIST_NO_CONTACTS);
        int mw = pk_aa_text_width(m, PK_AA_S);
        pk_pfd_darken_rect(fb, cx - mw / 2 - 12, cy - 58, cx + mw / 2 + 12, cy - 24, 180);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, cx - mw / 2, cy - 41 - PK_AA_S_H / 2,
                   m, th.amber, PK_AA_S);
    } else {
        for (int pass = 0; pass < 2; ++pass) {
            for (int i = 0; i < nv; ++i) {
                const bool sel = (i == sel_idx);
                if ((pass == 0 && sel) || (pass == 1 && !sel)) continue;
                const vis_t *v = &s_vis[i];
                const uint16_t col = target_color(v, sel, breath);

                /* Selected ownship->target range/bearing dashed line */
                if (sel) {
                    draw_dashed_line(fb, cx, cy, v->tx, v->ty, 5, pk_rgb565(250, 204, 21));
                }

                /* History trail + 60-second forward velocity vector */
                if (s_show_vec || sel) {
                    const trail_slot_t *tr = find_trail(v->ac->icao24);
                    if (tr && tr->count > 1u) {
                        const uint8_t start = (tr->count < TRAIL_PTS) ? 0u : tr->head;
                        int px_p = 0, py_p = 0;
                        bool have_p = false;
                        for (uint8_t k = 0; k < tr->count; ++k) {
                            uint8_t idx = (uint8_t)((start + k) % TRAIL_PTS);
                            pk_traffic_rel_t pr = pk_traffic_rel_calc(
                                true, own.lat, own.lon, own_hdg, mag_var, own_palt,
                                true, (double)tr->lat[idx], (double)tr->lon[idx],
                                false, 0, false, 0);
                            if (!pr.valid || pr.dist_nm > (float)range_nm) { have_p = false; continue; }
                            float sc = (orient_eff == PK_MAP_HEADING_UP) ? pr.rel_bearing : pr.abs_bearing;
                            int px, py;
                            polar_xy(cx, cy, sc, (pr.dist_nm / (float)range_nm) * (float)rmax, &px, &py);
                            if (have_p) {
                                uint16_t tc = pk_pfd_scale_rgb565(col, sel ? 85 : 50);
                                pk_pfd_draw_line(fb, px_p, py_p, px, py, tc);
                            }
                            px_p = px; py_p = py; have_p = true;
                        }
                        if (have_p) pk_pfd_draw_line(fb, px_p, py_p, v->tx, v->ty,
                                                     pk_pfd_scale_rgb565(col, sel ? 90 : 55));
                    }

                    if (!v->ac->on_ground && v->ac->have_ground_speed && v->ac->have_heading && v->ac->ground_speed_kt > 25) {
                        const float rot = pk_traffic_symbol_rot_deg(
                            orient_eff == PK_MAP_HEADING_UP, (float)v->ac->heading_deg,
                            mag_var, own_hdg);
                        const float v_nm = (float)v->ac->ground_speed_kt / 60.0f; /* 60s forward */
                        float v_px = (v_nm / (float)range_nm) * (float)rmax;
                        if (v_px > 90.0f) v_px = 90.0f;
                        int vx, vy;
                        polar_xy(v->tx, v->ty, rot, v_px, &vx, &vy);
                        draw_dashed_line(fb, v->tx, v->ty, vx, vy, 4, col);
                        pk_pfd_fill_round_rect(fb, vx - 2, vy - 2, vx + 2, vy + 2, 2, col);
                    }
                }

                /* Fast-Breathing TA Warning Ring OR Selected Gold Ring */
                if (v->cpa.is_ta) {
                    const float br_r1 = 15.0f + ((float)breath / 255.0f) * 4.5f;
                    const float br_r2 = br_r1 + 5.0f;
                    const uint16_t c1 = lerp_rgb565(pk_rgb565(130, 20, 24), pk_rgb565(255, 64, 64), breath);
                    const uint16_t c2 = lerp_rgb565(pk_rgb565(70, 14, 18), pk_rgb565(255, 160, 160), breath);
                    pk_pfd_draw_arc_aa(fb, v->tx, v->ty, br_r1, 0.0f, 360.0f, 2.0f, c1);
                    pk_pfd_draw_arc_aa(fb, v->tx, v->ty, br_r2, 0.0f, 360.0f, 1.0f, c2);
                } else if (sel) {
                    pk_pfd_draw_arc_aa(fb, v->tx, v->ty, 16.0f, 0.0f, 360.0f, 1.5f, pk_rgb565(250, 204, 21));
                }

                /* Rotated Aircraft Silhouette */
                if (v->ac->have_heading) {
                    const float rot = pk_traffic_symbol_rot_deg(
                        orient_eff == PK_MAP_HEADING_UP, (float)v->ac->heading_deg,
                        mag_var, own_hdg);
                    const int sz = sel ? 14 : 11;
                    if (v->ac->on_ground) pk_pfd_draw_aircraft_outline(fb, v->tx, v->ty, rot, sz, col);
                    else                  pk_pfd_draw_aircraft(fb, v->tx, v->ty, rot, sz, col);
                } else {
                    const int sz = sel ? 6 : 5;
                    pk_pfd_draw_triangle(fb, v->tx, v->ty - sz, v->tx - sz, v->ty, v->tx + sz, v->ty, col);
                    pk_pfd_draw_triangle(fb, v->tx - sz, v->ty, v->tx + sz, v->ty, v->tx, v->ty + sz, col);
                }

                /* Compact Data Tag (Rel Alt + V/S; + IATA callsign if selected or TA) */
                char l1[16], cs[16] = "";
                if (v->ac->on_ground) snprintf(l1, sizeof(l1), "GND");
                else if (v->rel.rel_alt_valid) snprintf(l1, sizeof(l1), "%+d", v->rel.rel_alt_ft / 100);
                else snprintf(l1, sizeof(l1), "---");
                const char *ar = !v->rel.vs_valid ? "" : (v->rel.vs_fpm > 200 ? "\u2191" : (v->rel.vs_fpm < -200 ? "\u2193" : ""));
                const bool show_cs = sel || v->cpa.is_ta;
                if (show_cs) format_ident(v->ac, cs, sizeof(cs), NULL);

                int tw = pk_aa_text_width(l1, PK_AA_XS) + (ar[0] ? pk_aa_text_width(ar, PK_AA_XS) : 0);
                if (show_cs) {
                    int cw = pk_aa_text_width(cs, PK_AA_XS);
                    if (cw > tw) tw = cw;
                }
                int th_b = show_cs ? (PK_AA_XS_H * 2 + 2) : PK_AA_XS_H;
                int lx = v->tx + 12;
                if (lx + tw + 4 > rx1 - 4) lx = v->tx - 12 - tw;
                int ly = v->ty - PK_AA_XS_H / 2;
                if (ly < CARD_Y0 + 36) ly = CARD_Y0 + 36;
                if (ly + th_b > CARD_Y1 - 6) ly = CARD_Y1 - 6 - th_b;

                pk_pfd_darken_rect(fb, lx - 3, ly - 1, lx + tw + 3, ly + th_b + 1, 155);
                if (sel || v->cpa.is_ta) {
                    pk_gfx_draw_round_rect_border(fb, lx - 3, ly - 1, lx + tw + 3, ly + th_b + 1, 4, 1, col);
                }
                int w1 = pk_aa_text_width(l1, PK_AA_XS);
                pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, lx, ly, l1,
                           sel ? pk_rgb565(250, 204, 21) : (v->cpa.is_ta ? pk_rgb565(255, 200, 200) : pk_rgb565(218, 228, 240)),
                           PK_AA_XS);
                if (ar[0]) {
                    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, lx + w1, ly, ar,
                               v->rel.vs_fpm > 0 ? th.green : th.amber, PK_AA_XS);
                }
                if (show_cs) {
                    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, lx, ly + PK_AA_XS_H + 1, cs,
                               sel ? pk_rgb565(250, 204, 21) : pk_rgb565(255, 190, 190), PK_AA_XS);
                }

                /* Register 24 px tap hit target on this aircraft */
                add_hit(v->tx - 24, v->ty - 24, v->tx + 24, v->ty + 24, ACT_SELECT_AC, v->ac->icao24);
            }
        }
    }

    /* Ownship Center Symbol */
    if (own_valid) {
        const uint8_t *ac_ic = pk_icon_bitmap + (size_t)PK_ICON_OWNSHIP * (((size_t)PK_ICON_W * PK_ICON_H + 1) / 2);
        pk_aa_blit_4bpp_rot(fb, PK_DISPLAY_W, PK_DISPLAY_H, cx, cy,
                            ac_ic, PK_ICON_W, PK_ICON_H,
                            (orient_eff == PK_MAP_NORTH_UP && hdg_valid) ? own_hdg : 0.0f,
                            pk_rgb565(255, 255, 255));
    }

    /* Top-Left Floating HUD: Orient + Range | Altitude Filter | Fast-Breathing TA Pill */
    {
        const char *om = pk_i18n_text(orient_eff == PK_MAP_HEADING_UP
                                      ? PK_TR_MAP_ORIENT_HDG_UP : PK_TR_MAP_ORIENT_NORTH_UP);
        char hud[36];
        snprintf(hud, sizeof(hud), "%s · %dNM", om, range_nm);
        int hw = pk_aa_text_width(hud, PK_AA_XS) + 18;
        draw_pill(fb, rx0 + 10, CARD_Y0 + 8, rx0 + 10 + hw, CARD_Y0 + 36, 8,
                  pk_rgb565(18, 28, 42), pk_rgb565(56, 78, 108), hud, pk_rgb565(56, 189, 248), PK_AA_XS);
        add_hit(rx0 + 8, CARD_Y0 + 6, rx0 + 12 + hw, CARD_Y0 + 38, ACT_ORIENT, 0u);

        static const char *const kAfZh[3] = { "全部高", "+-3kft", "+-1.5k" };
        static const char *const kAfEn[3] = { "ALL", "+-3k", "+-1.5k" };
        const char *af = is_zh() ? kAfZh[s_alt_filt] : kAfEn[s_alt_filt];
        int afw = pk_aa_text_width(af, PK_AA_XS) + 16;
        int ax0 = rx0 + 16 + hw;
        draw_pill(fb, ax0, CARD_Y0 + 8, ax0 + afw, CARD_Y0 + 36, 8,
                  s_alt_filt ? th.accent_bg : pk_rgb565(18, 28, 42),
                  s_alt_filt ? th.accent : pk_rgb565(56, 78, 108),
                  af, s_alt_filt ? th.accent : pk_rgb565(210, 224, 240), PK_AA_XS);
        add_hit(ax0 - 2, CARD_Y0 + 6, ax0 + afw + 2, CARD_Y0 + 38, ACT_ALT_FILTER, 0u);

        int ta_cnt = 0;
        for (int i = 0; i < nv; ++i) if (s_vis[i].cpa.is_ta) ta_cnt++;
        if (ta_cnt > 0) {
            char tabuf[16];
            snprintf(tabuf, sizeof(tabuf), "TA %d!", ta_cnt);
            int tw = pk_aa_text_width(tabuf, PK_AA_XS) + 16;
            int tx0 = ax0 + afw + 6;
            if (tx0 + tw < rx1 - 86) {
                uint16_t tbg = lerp_rgb565(pk_rgb565(80, 16, 20), pk_rgb565(220, 38, 38), breath);
                uint16_t tbd = lerp_rgb565(pk_rgb565(200, 48, 48), pk_rgb565(255, 180, 180), breath);
                draw_pill(fb, tx0, CARD_Y0 + 8, tx0 + tw, CARD_Y0 + 36, 8,
                          tbg, tbd, tabuf, pk_rgb565(255, 255, 255), PK_AA_XS);
            }
        }
    }

    /* Top-Right Floating Controls: Vector/Trail Toggle + Expand/Collapse Button */
    {
        const int ex1 = rx1 - 10, ex0 = ex1 - 34;
        const int vx1 = ex0 - 6,  vx0 = vx1 - 38;
        draw_pill(fb, vx0, CARD_Y0 + 8, vx1, CARD_Y0 + 36, 7,
                  s_show_vec ? th.accent_bg : pk_rgb565(18, 28, 42),
                  s_show_vec ? th.accent : pk_rgb565(64, 88, 118),
                  "VEC", s_show_vec ? th.accent : pk_rgb565(190, 204, 220), PK_AA_XS);
        add_hit(vx0 - 2, CARD_Y0 + 6, vx1 + 2, CARD_Y0 + 38, ACT_TOGGLE_VEC, 0u);

        draw_expand_btn(fb, &th, ex0, CARD_Y0 + 8, ex1, CARD_Y0 + 36, s_full_mode);
        add_hit(ex0 - 2, CARD_Y0 + 6, ex1 + 2, CARD_Y0 + 38, ACT_TOGGLE_FULL, 0u);
    }

    /* Bottom-Left Compass Orient FAB */
    {
        const int ocx = rx0 + 34, ocy = CARD_Y1 - 34, r = 24;
        draw_circle_btn(fb, ocx, ocy, r, s_btn_down == 0);
        const pk_icon_id_t id = (orient == PK_MAP_HEADING_UP) ? PK_ICON_NAV_HDG : PK_ICON_NAV_NORTH;
        const uint8_t *ic = pk_icon_bitmap + (size_t)id * (((size_t)PK_ICON_W * PK_ICON_H + 1) / 2);
        pk_aa_blit_4bpp(fb, PK_DISPLAY_W, PK_DISPLAY_H, ocx - PK_ICON_W / 2, ocy - PK_ICON_H / 2,
                        ic, PK_ICON_W, PK_ICON_H, pk_rgb565(228, 238, 250));
        add_hit(ocx - 32, ocy - 32, ocx + 32, ocy + 32, ACT_ORIENT, 0u);
    }

    /* Bottom-Right Range +/- FABs */
    {
        const int zcx = rx1 - 34, zout_y = CARD_Y1 - 34, zin_y = zout_y - 58, r = 24;
        draw_circle_btn(fb, zcx, zin_y, r, s_btn_down == 1);
        draw_circle_btn(fb, zcx, zout_y, r, s_btn_down == 2);
        int cw = pk_aa_cell_w(PK_AA_L);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, zcx - cw / 2, zin_y - PK_AA_L_H / 2, "+", pk_rgb565(228, 238, 250), PK_AA_L);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, zcx - cw / 2, zout_y - PK_AA_L_H / 2, "-", pk_rgb565(228, 238, 250), PK_AA_L);
        add_hit(zcx - 30, zin_y - 28, zcx + 30, zin_y + 28, ACT_RANGE_IN, 0u);
        add_hit(zcx - 30, zout_y - 28, zcx + 30, zout_y + 28, ACT_RANGE_OUT, 0u);
    }

    /* Fullscreen Vertical Profile + Optional Bottom Selected Strip OR Right Split Panel */
    if (s_full_mode) {
        render_vertical_profile(fb, &th, s_vis, nv, range_nm, breath);
        if (sel_idx >= 0 && sel_idx < nv) {
            const vis_t *v = &s_vis[sel_idx];
            char ident[16], bar[72];
            const pk_airline_t *al = NULL;
            format_ident(v->ac, ident, sizeof(ident), &al);
            snprintf(bar, sizeof(bar), "%s  %.1fNM  %+dft  %dkt",
                     ident, (double)v->rel.dist_nm,
                     v->rel.rel_alt_valid ? v->rel.rel_alt_ft : 0,
                     v->ac->have_ground_speed ? v->ac->ground_speed_kt : 0);
            const int bx0 = 86, bx1 = 530, by0 = CARD_Y1 - 44, by1 = CARD_Y1 - 10;
            draw_pill(fb, bx0, by0, bx1, by1, 9,
                      v->cpa.is_ta ? lerp_rgb565(th.red_bg, pk_rgb565(210, 36, 36), breath) : pk_rgb565(18, 28, 42),
                      v->cpa.is_ta ? th.red : pk_rgb565(250, 204, 21),
                      bar, pk_rgb565(250, 204, 21), PK_AA_XS);
            draw_pill(fb, bx1 + 8, by0, bx1 + 88, by1, 9, th.accent_bg, th.accent,
                      is_zh() ? "地图" : "MAP", th.accent, PK_AA_XS);
            add_hit(bx1 + 6, by0 - 2, bx1 + 90, by1 + 2, ACT_SHOW_ON_MAP, v->ac->icao24);
        }
    } else {
        render_side_panel(fb, &th, s_vis, nv, sel_idx, breath);
    }
}

/* ── Touch Handler (Buttons -> Aircraft -> Tap Outside Ring to Zoom!) ─ */
bool pk_traffic_v5_touch(int x, int y)
{
    if (y < TFC_TOP) return false;

    /* Check top-most interactive hits first (buttons, aircraft, list rows) */
    for (int i = s_n_hits - 1; i >= 0; --i) {
        const hit_t *h = &s_hits[i];
        if (x < h->x0 || x >= h->x1 || y < h->y0 || y >= h->y1) continue;
        switch (h->act) {
        case ACT_ORIENT:
            s_btn_down = 0;
            pk_radar_orient_set(pk_radar_orient_get() == PK_MAP_HEADING_UP
                                ? PK_MAP_NORTH_UP : PK_MAP_HEADING_UP);
            return true;
        case ACT_RANGE_IN:
            s_btn_down = 1;
            step_range(-1);
            return true;
        case ACT_RANGE_OUT:
            s_btn_down = 2;
            step_range(+1);
            return true;
        case ACT_ALT_FILTER:
            s_alt_filt = (s_alt_filt + 1) % 3;
            return true;
        case ACT_TOGGLE_VEC:
            s_show_vec = !s_show_vec;
            return true;
        case ACT_TOGGLE_FULL:
            s_full_mode = !s_full_mode;
            return true;
        case ACT_TOGGLE_SORT:
            s_sort_threat = !s_sort_threat;
            return true;
        case ACT_SELECT_AC:
            s_sel_icao = (s_sel_icao == h->arg) ? 0u : h->arg;
            return true;
        case ACT_DESELECT:
            s_sel_icao = 0u;
            return true;
        case ACT_OPEN_LIST:
            pk_shell_navigate(PK_PAGE_ADSB_LIST);
            return true;
        case ACT_SHOW_ON_MAP: {
            for (int k = 0; k < AIRCRAFT_TABLE_CAPACITY; ++k) {
                if (s_scratch[k].icao24 == h->arg && s_scratch[k].have_position) {
                    pk_map_page_focus_with_sheet(s_scratch[k].lat, s_scratch[k].lon, 11, true);
                    break;
                }
            }
            pk_map_sheet_open_adsb(h->arg);
            pk_shell_navigate(PK_PAGE_MAP);
            return true;
        }
        default:
            break;
        }
    }

    /* Tap inside radar card but OUTSIDE the radar ring -> toggle fullscreen zoom! */
    if (x >= s_last_rx0 && x <= s_last_rx1 && y >= CARD_Y0 && y <= CARD_Y1) {
        if (pk_traffic_is_outside_ring(x, y, s_last_cx, s_last_cy, s_last_rmax)) {
            s_full_mode = !s_full_mode;
            return true;
        }
    }
    return true;
}

void pk_traffic_v5_touch_up(void) { s_btn_down = -1; }

bool pk_traffic_v5_handle_back(void)
{
    if (s_full_mode) {
        s_full_mode = false;
        return true;
    }
    return false;
}

#endif /* !PK_TRAFFIC_V5_HOST_TEST */
