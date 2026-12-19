/*
 * adsb_list.c — UI v2 Split-Wide ADS-B Aircraft List & Scrollable Detail Card.
 *
 * Left pane (12..514): Sortable rounded aircraft cards with country flags,
 *   airline livery badges, and kinetic+bounce scroll.
 * Right pane (524..788): Fixed aircraft identity header + independently
 *   scrollable 15-field detail list + fixed Own-Ship bind CTA.
 */

#include "adsb_list.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sdkconfig.h"

#include "esp_attr.h"
#include "esp_timer.h"

#include "adsb_drawer.h"
#include "aircraft_db.h"
#include "aircraft_state.h"
#include "airline_codes.h"
#include "baro.h"
#include "display.h"
#include "gps.h"
#include "i18n.h"
#include "icao_country.h"
#include "imu_task.h"
#include "mag_var.h"
#include "own_ship.h"
#include "pfd_aa_font.h"
#include "pfd_aa_text.h"
#include "pfd_draw.h"
#include "pfd_layout.h"
#include "pk_aviation_icons.h"
#include "pk_callsign.h"
#include "pk_scroll.h"
#include "pk_ui_nav.h"
#include "pk_ui_theme.h"
#include "traffic_geom.h"
#include "ui_state.h"

/* ── Split-Wide Geometry (800 x 480) ──────────────────────────────────── */
#define AL_CARD_Y0       58
#define AL_CARD_Y1       468
#define AL_LEFT_X0       12
#define AL_LEFT_X1       514
#define AL_RIGHT_X0      524
#define AL_RIGHT_X1      788

#define AL_HDR_Y0        66
#define AL_HDR_Y1        102
#define AL_SORT0_X0      310
#define AL_SORT0_X1      404
#define AL_SORT1_X0      410
#define AL_SORT1_X1      504

#define AL_LIST_Y0       110
#define AL_LIST_Y1       458
#define AL_LIST_VIEW_H   (AL_LIST_Y1 - AL_LIST_Y0)
#define AL_ROW_X0        22
#define AL_ROW_X1        500
#define AL_ROW_H         56
#define AL_ROW_STEP      62

/* Right pane scrollable detail viewport */
#define AL_DETAIL_Y0     132
#define AL_DETAIL_Y1     398
#define AL_DETAIL_VIEW_H (AL_DETAIL_Y1 - AL_DETAIL_Y0)
#define AL_DET_ROW_H     34
#define AL_DET_ROW_STEP  38
#define AL_DET_COUNT     16

#define AL_BIND_X0       536
#define AL_BIND_X1       776
#define AL_BIND_Y0       408
#define AL_BIND_Y1       456

#define AL_DRAG_SLOP     12

#define LST_PUTS(fb, x, y, s, col, sz) \
        pk_aa_puts((fb), PK_DISPLAY_W, PK_DISPLAY_H, (x), (y), (s), (col), (sz))

typedef struct {
    aircraft_t       *ac;
    pk_traffic_rel_t  rel;
    bool              is_own;
    int               age_s;
} row_t;

typedef struct {
    const char *key;
    char        val[56];
    uint16_t    vcol;
} detail_row_t;

static int  s_sort_mode;   /* 0=Dist, 1=Alt */
static bool s_sort_desc;
static uint32_t s_sel_icao;

static int         s_scroll_y;
static pk_scroll_t s_scroll_phy;
static int         s_total_rows;

static int         s_detail_scroll_y;
static pk_scroll_t s_detail_scroll_phy;

static EXT_RAM_BSS_ATTR uint32_t s_row_icaos[AIRCRAFT_TABLE_CAPACITY];
static int s_row_icao_cnt;

static int  s_press_x, s_press_y;
static int  s_drag_pane; /* 0=none, 1=left list, 2=right detail */
static bool s_press_valid, s_moved;

static int list_max_scroll(void)
{
    const int tot = s_total_rows * AL_ROW_STEP;
    return (tot > AL_LIST_VIEW_H) ? (tot - AL_LIST_VIEW_H) : 0;
}

static int detail_max_scroll(void)
{
    const int tot = AL_DET_COUNT * AL_DET_ROW_STEP - (AL_DET_ROW_STEP - AL_DET_ROW_H);
    return (tot > AL_DETAIL_VIEW_H) ? (tot - AL_DETAIL_VIEW_H) : 0;
}

static void callsign_of(const aircraft_t *a, char *out, size_t cap)
{
    pk_callsign_display(a->have_callsign, a->callsign,
                        pk_aircraft_registration(a->icao24), a->icao24,
                        out, cap);
}

static bool is_threat(const row_t *r)
{
    if (r->is_own || r->ac->on_ground) return false;
    return r->rel.valid && r->rel.dist_nm <= 3.0f &&
           r->rel.rel_alt_valid && r->rel.rel_alt_ft >= -1000 && r->rel.rel_alt_ft <= 1000;
}

static bool row_less(const row_t *a, const row_t *b)
{
    int cmp = 0;
    if (s_sort_mode == 0) {
        if (a->rel.valid != b->rel.valid) return a->rel.valid;
        if (a->rel.valid) {
            if (a->rel.dist_nm < b->rel.dist_nm) cmp = -1;
            else if (a->rel.dist_nm > b->rel.dist_nm) cmp = 1;
        }
    } else {
        if (a->ac->have_altitude != b->ac->have_altitude) return a->ac->have_altitude;
        if (a->ac->have_altitude) {
            cmp = (a->ac->altitude_ft < b->ac->altitude_ft) ? -1
                : (a->ac->altitude_ft > b->ac->altitude_ft) ? 1 : 0;
        }
    }
    if (cmp == 0) cmp = (a->ac->icao24 < b->ac->icao24) ? -1 : 1;
    return s_sort_desc ? (cmp > 0) : (cmp < 0);
}

/* UTF-8 safe single-line truncation with ".." so text never overflows avail px. */
static void put_clipped(uint16_t *fb, int x, int y, int avail,
                        const char *s, uint16_t col, pk_aa_size_t sz, bool right_align)
{
    if (!s || !s[0] || avail <= 4) return;
    const int full_w = pk_aa_text_width(s, sz);
    if (full_w <= avail) {
        const int dx = right_align ? (x + avail - full_w) : x;
        LST_PUTS(fb, dx, y, s, col, sz);
        return;
    }

    const int dots_w = pk_aa_text_width("..", sz);
    char tmp[80];
    size_t out = 0;
    int w = 0;
    for (const char *p = s; *p && out + 4 + 3 <= sizeof(tmp); ) {
        int n = 1;
        const unsigned char c = (unsigned char)*p;
        if      ((c & 0xE0) == 0xC0) n = 2;
        else if ((c & 0xF0) == 0xE0) n = 3;
        else if ((c & 0xF8) == 0xF0) n = 4;
        char one[5];
        memcpy(one, p, (size_t)n);
        one[n] = '\0';
        const int cw = pk_aa_text_width(one, sz);
        if (w + cw + dots_w > avail) break;
        memcpy(tmp + out, one, (size_t)n);
        out += (size_t)n;
        w   += cw;
        p   += n;
    }
    if (out == 0) {
        const int dx = right_align ? (x + avail - dots_w) : x;
        LST_PUTS(fb, dx, y, "..", col, sz);
        return;
    }
    tmp[out++] = '.';
    tmp[out++] = '.';
    tmp[out]   = '\0';
    const int tw = pk_aa_text_width(tmp, sz);
    const int dx = right_align ? (x + avail - tw) : x;
    LST_PUTS(fb, dx, y, tmp, col, sz);
}

static void draw_detail_kv(uint16_t *fb, const pk_theme_t *th,
                           int y0, const char *k, const char *v, uint16_t vcol)
{
    const int x0 = AL_RIGHT_X0 + 12;
    const int x1 = AL_RIGHT_X1 - 12; /* leave room for right scrollbar */
    const int h  = AL_DET_ROW_H;
    pk_pfd_fill_round_rect(fb, x0, y0, x1, y0 + h, 8, th->surface2);

    const int kw = pk_aa_text_width(k, PK_AA_XS);
    LST_PUTS(fb, x0 + 10, y0 + (h - PK_AA_XS_H) / 2, k, th->muted, PK_AA_XS);

    const int vx = x0 + 10 + kw + 8;
    const int avail = (x1 - 10) - vx;
    if (avail <= 4) return;

    const pk_aa_size_t vsz = (pk_aa_text_width(v, PK_AA_S) <= avail) ? PK_AA_S : PK_AA_XS;
    const int vy = y0 + (h - pk_aa_cell_h(vsz)) / 2;
    put_clipped(fb, vx, vy, avail, v, vcol, vsz, true);
}

void pk_adsb_list_render(uint16_t *fb)
{
    const pk_theme_t th = pk_ui_theme_current();
    const int64_t now_us = esp_timer_get_time();

    pk_pfd_fill_rect(fb, 0, PFD_BAR_BOT, PK_DISPLAY_W, PK_DISPLAY_H, th.bg);

    /* Left & Right rounded surface panels */
    pk_pfd_fill_round_rect(fb, AL_LEFT_X0, AL_CARD_Y0, AL_LEFT_X1, AL_CARD_Y1, 12, th.surface);
    pk_gfx_draw_round_rect_border(fb, AL_LEFT_X0, AL_CARD_Y0, AL_LEFT_X1, AL_CARD_Y1, 12, 1, th.border);
    pk_pfd_fill_round_rect(fb, AL_RIGHT_X0, AL_CARD_Y0, AL_RIGHT_X1, AL_CARD_Y1, 12, th.surface);
    pk_gfx_draw_round_rect_border(fb, AL_RIGHT_X0, AL_CARD_Y0, AL_RIGHT_X1, AL_CARD_Y1, 12, 1, th.border);

    /* Snapshot aircraft & resolve own-ship */
    static EXT_RAM_BSS_ATTR aircraft_t s_scratch[AIRCRAFT_TABLE_CAPACITY];
    const size_t n = aircraft_state_snapshot(
        s_scratch, AIRCRAFT_TABLE_CAPACITY, now_us, AIRCRAFT_STALE_AGE_US);

    pk_imu_sample_t imu;
    const bool have_imu = pk_imu_sample_get(&imu);
    aircraft_t own = {0};
    pk_own_src_t src;
    const bool own_valid = pk_own_ship_resolve(
        now_us, (int64_t)CONFIG_PK_OWN_STALE_AGE_MS * 1000LL, &own, &src);

    float own_heading = 0.0f, mag_var = 0.0f;
    {
        pk_hdg_src_t hsrc;
        pk_own_heading_resolve(own_valid, src, &own, have_imu,
                               have_imu ? imu.yaw_deg : 0.0f, &own_heading, &hsrc);
        if (hsrc == PK_HDG_SRC_IMU && own_valid)
            mag_var = pk_mag_var_lookup(own.lat, own.lon);
    }

    pk_baro_state_t baro;
    const bool baro_ok = pk_baro_get(&baro);
    pk_gps_state_t gnss;
    const bool gnss_ok = pk_gps_get(&gnss) && gnss.have_fix && gnss.have_altitude;
    const int own_palt = pk_traffic_own_press_alt(
        own_valid && src == PK_OWN_SRC_BOUND_ADSB,
        own.have_altitude, own.altitude_ft,
        baro_ok, baro.pressure_pa, baro.alt_ft,
        gnss_ok, gnss.altitude_ft);

    static EXT_RAM_BSS_ATTR row_t s_rows[AIRCRAFT_TABLE_CAPACITY];
    int nr = 0;
    const uint32_t bound_own_icao = pk_ui_get_own_icao();

    for (size_t i = 0; i < n; ++i) {
        aircraft_t *t = &s_scratch[i];
        const bool is_own = (bound_own_icao != 0 && t->icao24 == bound_own_icao) ||
                            (own_valid && own.icao24 != 0 && t->icao24 == own.icao24);
        s_rows[nr].ac     = t;
        s_rows[nr].is_own = is_own;
        int a = (int)((now_us - t->last_seen_us) / 1000000);
        s_rows[nr].age_s  = a < 0 ? 0 : (a > 99 ? 99 : a);
        s_rows[nr].rel = pk_traffic_rel_calc(
            own_valid, own.lat, own.lon, own_heading, mag_var, own_palt,
            t->have_position, t->lat, t->lon,
            t->have_altitude, t->altitude_ft,
            t->have_vertical_rate, t->vert_rate_fpm);
        if (is_own) s_rows[nr].rel.valid = false;
        nr++;
    }

    for (int a = 0; a < nr; ++a) {
        for (int b = a + 1; b < nr; ++b) {
            if (row_less(&s_rows[b], &s_rows[a])) {
                row_t tmp = s_rows[a]; s_rows[a] = s_rows[b]; s_rows[b] = tmp;
            }
        }
    }

    s_total_rows = nr;
    s_row_icao_cnt = nr;
    for (int i = 0; i < nr; ++i) s_row_icaos[i] = s_rows[i].ac->icao24;

    /* Resolve persistent selection (keep current ICAO if still present, else first row) */
    int sel_idx = -1;
    for (int i = 0; i < nr; ++i) {
        if (s_rows[i].ac->icao24 == s_sel_icao) { sel_idx = i; break; }
    }
    if (sel_idx < 0 && nr > 0) {
        sel_idx = 0;
        if (s_sel_icao != s_rows[0].ac->icao24) {
            s_sel_icao = s_rows[0].ac->icao24;
            s_detail_scroll_y = 0;
            pk_scroll_reset(&s_detail_scroll_phy, 0.0f);
        }
    }

    /* Left card header: count + segmented sort pills */
    {
        char cntbuf[32];
        snprintf(cntbuf, sizeof(cntbuf), "%s  (%d)", pk_i18n_text(PK_TR_LIST_TITLE), nr);
        LST_PUTS(fb, AL_ROW_X0 + 4, AL_HDR_Y0 + (36 - PK_AA_S_H) / 2, cntbuf, th.text, PK_AA_S);

        const char *l0 = pk_i18n_text(PK_TR_UIV2_LIST_BY_DIST);
        const char *l1 = pk_i18n_text(PK_TR_UIV2_LIST_BY_ALT);
        const bool m0 = (s_sort_mode == 0);
        pk_pfd_fill_round_rect(fb, AL_SORT0_X0, AL_HDR_Y0, AL_SORT0_X1, AL_HDR_Y1, 8,
                               m0 ? th.accent_bg : th.surface2);
        pk_gfx_draw_round_rect_border(fb, AL_SORT0_X0, AL_HDR_Y0, AL_SORT0_X1, AL_HDR_Y1, 8, 1,
                                      m0 ? th.accent : th.border);
        LST_PUTS(fb, AL_SORT0_X0 + (AL_SORT0_X1 - AL_SORT0_X0 - pk_aa_text_width(l0, PK_AA_XS)) / 2,
                 AL_HDR_Y0 + (36 - PK_AA_XS_H) / 2, l0, m0 ? th.accent : th.muted, PK_AA_XS);

        pk_pfd_fill_round_rect(fb, AL_SORT1_X0, AL_HDR_Y0, AL_SORT1_X1, AL_HDR_Y1, 8,
                               !m0 ? th.accent_bg : th.surface2);
        pk_gfx_draw_round_rect_border(fb, AL_SORT1_X0, AL_HDR_Y0, AL_SORT1_X1, AL_HDR_Y1, 8, 1,
                                      !m0 ? th.accent : th.border);
        LST_PUTS(fb, AL_SORT1_X0 + (AL_SORT1_X1 - AL_SORT1_X0 - pk_aa_text_width(l1, PK_AA_XS)) / 2,
                 AL_HDR_Y0 + (36 - PK_AA_XS_H) / 2, l1, !m0 ? th.accent : th.muted, PK_AA_XS);
    }

#ifndef PK_SIM_BUILD
    pk_scroll_step(&s_scroll_phy, list_max_scroll(), now_us);
    s_scroll_y = pk_scroll_pos_int(&s_scroll_phy);
    pk_scroll_step(&s_detail_scroll_phy, detail_max_scroll(), now_us);
    s_detail_scroll_y = pk_scroll_pos_int(&s_detail_scroll_phy);
#endif

    if (nr == 0) {
        const char *msg = pk_i18n_text(PK_TR_UIV2_LIST_NO_TARGET);
        LST_PUTS(fb, (AL_LEFT_X0 + AL_LEFT_X1 - pk_aa_text_width(msg, PK_AA_M)) / 2,
                 250, msg, th.muted, PK_AA_M);
        const char *hint = pk_i18n_text(PK_TR_UIV2_LIST_SELECT_HINT);
        LST_PUTS(fb, (AL_RIGHT_X0 + AL_RIGHT_X1 - pk_aa_text_width(hint, PK_AA_S)) / 2,
                 250, hint, th.muted, PK_AA_S);
        return;
    }

    /* ── Render scrollable aircraft cards in left pane ── */
    for (int i = 0; i < nr; ++i) {
        const int y0 = AL_LIST_Y0 + i * AL_ROW_STEP - s_scroll_y;
        if (y0 < AL_LIST_Y0 - 4 || y0 + AL_ROW_H > AL_LIST_Y1 + 4) continue;

        const row_t *r = &s_rows[i];
        const bool sel = (i == sel_idx);
        const bool thr = is_threat(r);
        uint16_t stripe_col = th.accent;
        if (sel)                              stripe_col = pk_rgb565(250, 204, 21);
        else if (thr)                         stripe_col = th.red;
        else if (r->is_own)                   stripe_col = th.green;
        else if (r->ac->on_ground)            stripe_col = pk_rgb565(150, 190, 70);
        else if (r->rel.rel_alt_valid && abs(r->rel.rel_alt_ft) <= 1000)
                                              stripe_col = th.amber;
        else if (r->rel.rel_alt_valid && r->rel.rel_alt_ft < -1000)
                                              stripe_col = pk_rgb565(96, 150, 190);
        pk_gfx_draw_accent_card(fb, AL_ROW_X0, y0, AL_ROW_X1, y0 + AL_ROW_H, 10, 5,
                                stripe_col,
                                sel ? th.accent_bg : (thr ? th.red_bg : th.surface2),
                                sel ? th.accent : (thr ? th.red : th.border));

        /* Resolve country & airline for icons + subline */
        const pk_country_t *cn = pk_country_from_icao24(r->ac->icao24);
        const char *fnum = NULL;
        const pk_airline_t *al = r->ac->have_callsign
                               ? pk_airline_from_callsign(r->ac->callsign, &fnum) : NULL;

        /* Line 1 right: Altitude + VS arrow */
        const int ly1 = y0 + 7;
        char altbuf[24];
        const char *vs_ar = (!r->ac->have_vertical_rate) ? ""
                          : (r->ac->vert_rate_fpm > 200) ? "\u2191"
                          : (r->ac->vert_rate_fpm < -200) ? "\u2193" : "";
        if (r->ac->on_ground) {
            snprintf(altbuf, sizeof(altbuf), "GND");
        } else if (r->ac->have_altitude) {
            snprintf(altbuf, sizeof(altbuf), "%d ft %s", r->ac->altitude_ft, vs_ar);
        } else {
            snprintf(altbuf, sizeof(altbuf), "---");
        }
        const int aw = pk_aa_text_width(altbuf, PK_AA_S);
        const int alt_x = AL_ROW_X1 - 10 - aw;
        LST_PUTS(fb, alt_x, ly1, altbuf, thr ? th.amber : th.text, PK_AA_S);

        /* Line 1 left: Bearing + Flag + Airline Livery Badge + Callsign + OWN/EMG tag */
        int lx = AL_ROW_X0 + 13;
        const int l1_max_x = alt_x - 8;
        if (r->rel.valid) {
            lx += LST_PUTS(fb, lx, ly1, pk_bearing_arrow(r->rel.rel_bearing),
                           thr ? th.red : th.accent, PK_AA_S) + 5;
        }
        if (cn && lx + PK_FLAG_W < l1_max_x) {
            lx += pk_draw_country_flag(fb, lx, ly1 + (PK_AA_S_H - PK_FLAG_H) / 2,
                                       cn->iso2, th.border) + 5;
        }
        if (al && lx + PK_AIRLINE_BADGE_W < l1_max_x) {
            lx += pk_draw_airline_badge(fb, lx, ly1 + (PK_AA_S_H - PK_AIRLINE_BADGE_H) / 2,
                                        al, &th) + 6;
        }
        char cs[12];
        callsign_of(r->ac, cs, sizeof(cs));
        uint16_t cs_col = r->is_own ? th.green : (thr ? th.red : (sel ? th.accent : th.text));
        if (lx < l1_max_x) {
            const int csw = pk_aa_text_width(cs, PK_AA_S);
            put_clipped(fb, lx, ly1, l1_max_x - lx, cs, cs_col, PK_AA_S, false);
            lx += csw + 6;
        }

        const char *emg = pk_adsb_emergency_tag(r->ac);
        if (emg) {
            const int ew = pk_aa_text_width(emg, PK_AA_XS) + 10;
            if (lx + ew <= l1_max_x) {
                pk_pfd_fill_round_rect(fb, lx, ly1 - 1, lx + ew, ly1 + 17, 5, th.red);
                LST_PUTS(fb, lx + 5, ly1 + 1, emg, pk_rgb565(0xFF, 0xFF, 0xFF), PK_AA_XS);
                lx += ew + 5;
            }
        }
        if (r->is_own) {
            const char *ot = pk_i18n_text(PK_TR_UIV2_LIST_OWN_TAG);
            const int ow = pk_aa_text_width(ot, PK_AA_XS) + 10;
            if (lx + ow <= l1_max_x) {
                pk_pfd_fill_round_rect(fb, lx, ly1 - 1, lx + ow, ly1 + 17, 5, th.green);
                LST_PUTS(fb, lx + 5, ly1 + 1, ot, pk_rgb565(0x0B, 0x11, 0x1A), PK_AA_XS);
            }
        }

        /* Line 2: Dist · GS · Track · Type · Airline (right-aligned Age) */
        char agebuf[12];
        snprintf(agebuf, sizeof(agebuf), "%ds", r->age_s);
        const int age_w = pk_aa_text_width(agebuf, PK_AA_XS);
        const int age_x = AL_ROW_X1 - 10 - age_w;
        LST_PUTS(fb, age_x, y0 + 34, agebuf, th.muted, PK_AA_XS);

        char sub[96];
        const char *tcode = pk_aircraft_type_code(r->ac->icao24);
        int pos = 0;
        if (r->rel.valid)
            pos += snprintf(sub + pos, sizeof(sub) - (size_t)pos, "%.1f NM", (double)r->rel.dist_nm);
        else
            pos += snprintf(sub + pos, sizeof(sub) - (size_t)pos, "-- NM");
        if (r->ac->have_ground_speed && pos < (int)sizeof(sub) - 16)
            pos += snprintf(sub + pos, sizeof(sub) - (size_t)pos, " · %d kt", r->ac->ground_speed_kt);
        if (r->ac->have_heading && pos < (int)sizeof(sub) - 16)
            pos += snprintf(sub + pos, sizeof(sub) - (size_t)pos, " · %03d°", r->ac->heading_deg);
        if (tcode && tcode[0] && pos < (int)sizeof(sub) - 16)
            pos += snprintf(sub + pos, sizeof(sub) - (size_t)pos, " · %s", tcode);
        if (al && al->name && al->name[0] && pos < (int)sizeof(sub) - 16)
            pos += snprintf(sub + pos, sizeof(sub) - (size_t)pos, " · %s", al->name);
        else if (cn && cn->name && cn->name[0] && pos < (int)sizeof(sub) - 16)
            pos += snprintf(sub + pos, sizeof(sub) - (size_t)pos, " · %s", cn->name);

        const int sub_avail = (age_x - 8) - (AL_ROW_X0 + 12);
        put_clipped(fb, AL_ROW_X0 + 12, y0 + 34, sub_avail, sub, th.muted, PK_AA_XS, false);
    }

    /* Left pane right-edge scrollbar */
    const int max_s = list_max_scroll();
    if (max_s > 0) {
        const int tot_h = nr * AL_ROW_STEP;
        int bar_h = AL_LIST_VIEW_H * AL_LIST_VIEW_H / tot_h;
        if (bar_h < 22) bar_h = 22;
        const int cs = s_scroll_y < 0 ? 0 : (s_scroll_y > max_s ? max_s : s_scroll_y);
        const int bar_y = AL_LIST_Y0 + cs * (AL_LIST_VIEW_H - bar_h) / max_s;
        const int tx = AL_LEFT_X1 - 6;
        pk_pfd_fill_rect(fb, tx, AL_LIST_Y0, tx + 3, AL_LIST_Y1, th.surface2);
        pk_pfd_fill_rect(fb, tx, bar_y, tx + 3, bar_y + bar_h, th.muted);
    }

    /* ── Right Pane: Fixed Header + Scrollable 15-Field Detail List + Bind CTA ── */
    if (sel_idx >= 0 && sel_idx < nr) {
        const row_t *sr = &s_rows[sel_idx];
        const aircraft_t *ac = sr->ac;
        char cs[12];
        callsign_of(ac, cs, sizeof(cs));

        pk_aircraft_info_t info = {0};
        (void)pk_aircraft_lookup(ac->icao24, &info);
        const char *reg = info.reg[0] ? info.reg : pk_aircraft_registration(ac->icao24);
        const char *tcode = info.code[0] ? info.code : pk_aircraft_type_code(ac->icao24);
        const char *tmodel = info.model[0] ? info.model : pk_aircraft_type_model(ac->icao24);
        const char *fnum = NULL;
        const pk_airline_t *al = ac->have_callsign
                               ? pk_airline_from_callsign(ac->callsign, &fnum) : NULL;
        const pk_country_t *cn = pk_country_from_icao24(ac->icao24);
        const char *emg = pk_adsb_emergency_tag(ac);

        /* Header Row 1 (y=66): Callsign + Emergency badge */
        const int hdr_x0 = AL_RIGHT_X0 + 14;
        const int hdr_x1 = AL_RIGHT_X1 - 12;
        int emg_w = 0;
        if (emg) {
            emg_w = pk_aa_text_width(emg, PK_AA_XS) + 12;
            const int ex = hdr_x1 - emg_w;
            pk_pfd_fill_round_rect(fb, ex, AL_CARD_Y0 + 14, hdr_x1, AL_CARD_Y0 + 34, 6, th.red);
            LST_PUTS(fb, ex + 6, AL_CARD_Y0 + 17, emg, pk_rgb565(0xFF, 0xFF, 0xFF), PK_AA_XS);
        }
        const int cs_avail = (hdr_x1 - hdr_x0) - (emg_w > 0 ? emg_w + 6 : 0);
        const pk_aa_size_t cs_sz = (pk_aa_text_width(cs, PK_AA_L) <= cs_avail) ? PK_AA_L : PK_AA_M;
        put_clipped(fb, hdr_x0, AL_CARD_Y0 + 10 + (PK_AA_L_H - pk_aa_cell_h(cs_sz)) / 2,
                    cs_avail, cs, sr->is_own ? th.green : th.accent, cs_sz, false);

        /* Header Row 2 (y=102): Country Flag + Airline Badge + Type/Reg/ICAO */
        int hx = hdr_x0;
        if (cn) {
            hx += pk_draw_country_flag(fb, hx, AL_CARD_Y0 + 44, cn->iso2, th.border) + 5;
        }
        if (al) {
            hx += pk_draw_airline_badge(fb, hx, AL_CARD_Y0 + 43, al, &th) + 6;
        }
        char meta[48];
        if (tcode && tcode[0] && reg && reg[0])
            snprintf(meta, sizeof(meta), "%s · %s", tcode, reg);
        else if (tcode && tcode[0])
            snprintf(meta, sizeof(meta), "%s · %06lX", tcode, (unsigned long)ac->icao24);
        else if (reg && reg[0])
            snprintf(meta, sizeof(meta), "%s · %06lX", reg, (unsigned long)ac->icao24);
        else
            snprintf(meta, sizeof(meta), "ICAO %06lX", (unsigned long)ac->icao24);
        put_clipped(fb, hx, AL_CARD_Y0 + 45, hdr_x1 - hx, meta, th.muted, PK_AA_XS, false);

        /* Subtle header divider */
        pk_pfd_fill_rect(fb, AL_RIGHT_X0 + 12, AL_DETAIL_Y0 - 6,
                         AL_RIGHT_X1 - 12, AL_DETAIL_Y0 - 5, th.border);

        /* Build all 15 dedicated single-value detail rows (static: single-caller pfd_task, saves ~1 KB stack) */
        static detail_row_t d[AL_DET_COUNT];
        int di = 0;

        /* 1. Airline */
        d[di].key = pk_i18n_text(PK_TR_LIST_D_AIRLINE);
        snprintf(d[di].val, sizeof(d[di].val), "%s", (al && al->name) ? al->name : "---");
        d[di].vcol = al ? th.text : th.muted;
        di++;

        /* 2. Country */
        d[di].key = pk_i18n_text(PK_TR_LIST_D_COUNTRY);
        snprintf(d[di].val, sizeof(d[di].val), "%s", (cn && cn->name) ? cn->name : "---");
        d[di].vcol = cn ? th.text : th.muted;
        di++;

        /* 3. Registration */
        d[di].key = pk_i18n_text(PK_TR_LIST_D_REG);
        snprintf(d[di].val, sizeof(d[di].val), "%s", (reg && reg[0]) ? reg : "---");
        d[di].vcol = (reg && reg[0]) ? th.text : th.muted;
        di++;

        /* 4. Type code */
        d[di].key = pk_i18n_text(PK_TR_LIST_D_TYPE);
        snprintf(d[di].val, sizeof(d[di].val), "%s", (tcode && tcode[0]) ? tcode : "---");
        d[di].vcol = (tcode && tcode[0]) ? th.text : th.muted;
        di++;

        /* 5. Model name */
        d[di].key = pk_i18n_text(PK_TR_LIST_D_MODEL);
        snprintf(d[di].val, sizeof(d[di].val), "%s", (tmodel && tmodel[0]) ? tmodel : "---");
        d[di].vcol = (tmodel && tmodel[0]) ? th.text : th.muted;
        di++;

        /* 6. Signal RSSI (placed above the fold so it is immediately visible in Details) */
        d[di].key = (pk_i18n_get_lang() == PK_LANG_ZH) ? "信号 RSSI" : "RSSI";
        if (ac->have_rssi)
            snprintf(d[di].val, sizeof(d[di].val), "%.1f dBm", (double)ac->rssi_dbm_x2 * 0.5);
        else
            snprintf(d[di].val, sizeof(d[di].val), "---");
        d[di].vcol = ac->have_rssi ? th.accent : th.muted;
        di++;

        /* 7. Relative Altitude */
        d[di].key = pk_i18n_text(PK_TR_UIV2_LIST_REL_ALT);
        if (sr->rel.rel_alt_valid) snprintf(d[di].val, sizeof(d[di].val), "%+d ft", sr->rel.rel_alt_ft);
        else snprintf(d[di].val, sizeof(d[di].val), "---");
        d[di].vcol = is_threat(sr) ? th.amber : th.text;
        di++;

        /* 7. Baro Altitude */
        d[di].key = pk_i18n_text(PK_TR_UIV2_LIST_BARO_ALT);
        if (ac->on_ground) snprintf(d[di].val, sizeof(d[di].val), "GND");
        else if (ac->have_altitude) snprintf(d[di].val, sizeof(d[di].val), "%d ft", ac->altitude_ft);
        else snprintf(d[di].val, sizeof(d[di].val), "---");
        d[di].vcol = th.text;
        di++;

        /* 8. Ground Speed */
        d[di].key = pk_i18n_text(PK_TR_LIST_COL_GS);
        if (ac->have_ground_speed) snprintf(d[di].val, sizeof(d[di].val), "%d kt", ac->ground_speed_kt);
        else snprintf(d[di].val, sizeof(d[di].val), "---");
        d[di].vcol = th.text;
        di++;

        /* 9. Track */
        d[di].key = pk_i18n_text(PK_TR_LIST_COL_TRK);
        if (ac->have_heading) snprintf(d[di].val, sizeof(d[di].val), "%03d°", ac->heading_deg);
        else snprintf(d[di].val, sizeof(d[di].val), "---");
        d[di].vcol = th.text;
        di++;

        /* 10. Distance */
        d[di].key = pk_i18n_text(PK_TR_LIST_COL_DIST);
        if (sr->rel.valid) snprintf(d[di].val, sizeof(d[di].val), "%.1f NM", (double)sr->rel.dist_nm);
        else snprintf(d[di].val, sizeof(d[di].val), "---");
        d[di].vcol = th.text;
        di++;

        /* 11. Bearing */
        d[di].key = pk_i18n_text(PK_TR_LIST_COL_BRG);
        if (sr->rel.valid)
            snprintf(d[di].val, sizeof(d[di].val), "%03d°",
                     ((int)lroundf(sr->rel.abs_bearing) % 360 + 360) % 360);
        else
            snprintf(d[di].val, sizeof(d[di].val), "---");
        d[di].vcol = th.text;
        di++;

        /* 12. Vertical Speed */
        d[di].key = pk_i18n_text(PK_TR_LIST_COL_VS);
        if (ac->have_vertical_rate) snprintf(d[di].val, sizeof(d[di].val), "%+d fpm", ac->vert_rate_fpm);
        else snprintf(d[di].val, sizeof(d[di].val), "---");
        d[di].vcol = th.text;
        di++;

        /* 13. Squawk */
        d[di].key = pk_i18n_text(PK_TR_LIST_D_SQUAWK);
        if (ac->have_squawk) snprintf(d[di].val, sizeof(d[di].val), "%04d", ac->squawk);
        else snprintf(d[di].val, sizeof(d[di].val), "---");
        d[di].vcol = emg ? th.red : (ac->have_squawk ? th.text : th.muted);
        di++;

        /* 15. ICAO */
        d[di].key = pk_i18n_text(PK_TR_LIST_D_ICAO);
        snprintf(d[di].val, sizeof(d[di].val), "%06lX", (unsigned long)ac->icao24);
        d[di].vcol = th.muted;
        di++;

        /* 16. Last Seen */
        d[di].key = pk_i18n_text(PK_TR_LIST_D_LAST_SEEN);
        snprintf(d[di].val, sizeof(d[di].val), "%d %s", sr->age_s, pk_i18n_text(PK_TR_LIST_D_AGO));
        d[di].vcol = th.muted;
        di++;

        /* Render scrollable detail rows clipped cleanly to [AL_DETAIL_Y0..AL_DETAIL_Y1] */
        for (int i = 0; i < di; ++i) {
            const int ry = AL_DETAIL_Y0 + i * AL_DET_ROW_STEP - s_detail_scroll_y;
            if (ry < AL_DETAIL_Y0 - 2 || ry + AL_DET_ROW_H > AL_DETAIL_Y1 + 2) continue;
            draw_detail_kv(fb, &th, ry, d[i].key, d[i].val, d[i].vcol);
        }

        /* Right detail scrollbar indicator */
        const int dmax = detail_max_scroll();
        if (dmax > 0) {
            const int tot_h = AL_DET_COUNT * AL_DET_ROW_STEP;
            int bar_h = AL_DETAIL_VIEW_H * AL_DETAIL_VIEW_H / tot_h;
            if (bar_h < 22) bar_h = 22;
            const int cs_d = s_detail_scroll_y < 0 ? 0
                           : (s_detail_scroll_y > dmax ? dmax : s_detail_scroll_y);
            const int bar_y = AL_DETAIL_Y0 + cs_d * (AL_DETAIL_VIEW_H - bar_h) / dmax;
            const int tx = AL_RIGHT_X1 - 6;
            pk_pfd_fill_rect(fb, tx, AL_DETAIL_Y0, tx + 3, AL_DETAIL_Y1, th.surface2);
            pk_pfd_fill_rect(fb, tx, bar_y, tx + 3, bar_y + bar_h, th.muted);
        }

        /* Bottom CTA: Set / Clear Own Ship */
        const bool is_bound = (bound_own_icao != 0 && ac->icao24 == bound_own_icao);
        const char *blbl = pk_i18n_text(is_bound ? PK_TR_UIV2_LIST_OWN_CLR : PK_TR_UIV2_LIST_OWN_SET);
        pk_pfd_fill_round_rect(fb, AL_BIND_X0, AL_BIND_Y0, AL_BIND_X1, AL_BIND_Y1, 10,
                               is_bound ? th.red_bg : th.accent_bg);
        pk_gfx_draw_round_rect_border(fb, AL_BIND_X0, AL_BIND_Y0, AL_BIND_X1, AL_BIND_Y1, 10, 1,
                                      is_bound ? th.red : th.accent);
        const int bw = pk_aa_text_width(blbl, PK_AA_S);
        LST_PUTS(fb, AL_BIND_X0 + (AL_BIND_X1 - AL_BIND_X0 - bw) / 2,
                 AL_BIND_Y0 + (AL_BIND_Y1 - AL_BIND_Y0 - PK_AA_S_H) / 2,
                 blbl, is_bound ? th.red : th.accent, PK_AA_S);
    }
}

bool pk_adsb_list_touch(int x, int y)
{
    if (y < PFD_BAR_BOT) { s_press_valid = false; s_drag_pane = 0; return false; }
    s_press_valid = true;
    s_press_x = x;
    s_press_y = y;
    s_drag_pane = 0;
    bool was_moving = false;
    if (x >= AL_LEFT_X0 && x < AL_LEFT_X1 && y >= AL_LIST_Y0) {
        s_drag_pane = 1;
        was_moving = s_scroll_phy.animating;
        pk_scroll_begin(&s_scroll_phy, y, list_max_scroll(), esp_timer_get_time());
        s_scroll_y = pk_scroll_pos_int(&s_scroll_phy);
    } else if (x >= AL_RIGHT_X0 && x < AL_RIGHT_X1 && y >= AL_DETAIL_Y0 && y < AL_DETAIL_Y1) {
        s_drag_pane = 2;
        was_moving = s_detail_scroll_phy.animating;
        pk_scroll_begin(&s_detail_scroll_phy, y, detail_max_scroll(), esp_timer_get_time());
        s_detail_scroll_y = pk_scroll_pos_int(&s_detail_scroll_phy);
    }
    s_moved = was_moving;
    return true;
}

bool pk_adsb_list_drag(int x, int y)
{
    if (!s_press_valid) return false;
    (void)x;
    if (s_drag_pane == 0) return true;
    const int dy = y - s_press_y;
    if (!s_moved && (dy > AL_DRAG_SLOP || dy < -AL_DRAG_SLOP)) s_moved = true;
    if (!s_moved) return true;
    if (s_drag_pane == 1) {
        pk_scroll_drag(&s_scroll_phy, s_press_y, y, list_max_scroll(), esp_timer_get_time());
        s_scroll_y = pk_scroll_pos_int(&s_scroll_phy);
    } else if (s_drag_pane == 2) {
        pk_scroll_drag(&s_detail_scroll_phy, s_press_y, y, detail_max_scroll(), esp_timer_get_time());
        s_detail_scroll_y = pk_scroll_pos_int(&s_detail_scroll_phy);
    }
    return true;
}

void pk_adsb_list_touch_cancel(void)
{
    s_press_valid = false;
    s_moved = false;
    s_drag_pane = 0;
}

void pk_adsb_list_touch_up(void)
{
    const bool was_valid = s_press_valid;
    const bool was_moved = s_moved;
    const int  pane = s_drag_pane;
    const bool click = was_valid && !was_moved;
    const int x = s_press_x, y = s_press_y;
    s_press_valid = false;
    s_moved = false;
    s_drag_pane = 0;

    if (was_valid && pane == 1 && (was_moved || s_scroll_phy.dragging)) {
        pk_scroll_release(&s_scroll_phy, list_max_scroll(), esp_timer_get_time());
    } else if (was_valid && pane == 2 && (was_moved || s_detail_scroll_phy.dragging)) {
        pk_scroll_release(&s_detail_scroll_phy, detail_max_scroll(), esp_timer_get_time());
    }
    if (!click) return;

    /* Sort segmented toggle */
    if (y >= AL_HDR_Y0 - 4 && y < AL_HDR_Y1 + 4) {
        if (x >= AL_SORT0_X0 && x < AL_SORT0_X1) {
            if (s_sort_mode == 0) s_sort_desc = !s_sort_desc;
            else { s_sort_mode = 0; s_sort_desc = false; }
            s_scroll_y = 0;
            pk_scroll_reset(&s_scroll_phy, 0.0f);
            return;
        }
        if (x >= AL_SORT1_X0 && x < AL_SORT1_X1) {
            if (s_sort_mode == 1) s_sort_desc = !s_sort_desc;
            else { s_sort_mode = 1; s_sort_desc = true; }
            s_scroll_y = 0;
            pk_scroll_reset(&s_scroll_phy, 0.0f);
            return;
        }
    }

    /* Right card Own-Ship Bind button */
    if (s_sel_icao != 0 &&
        x >= AL_BIND_X0 && x < AL_BIND_X1 && y >= AL_BIND_Y0 && y < AL_BIND_Y1) {
        pk_adsb_drawer_bind_activate(s_sel_icao);
        return;
    }

    /* Left list aircraft row selection */
    if (x >= AL_LEFT_X0 && x < AL_LEFT_X1 && y >= AL_LIST_Y0 && y < AL_LIST_Y1) {
        const int idx = (y - AL_LIST_Y0 + s_scroll_y) / AL_ROW_STEP;
        if (idx >= 0 && idx < s_row_icao_cnt) {
            if (s_sel_icao != s_row_icaos[idx]) {
                s_sel_icao = s_row_icaos[idx];
                s_detail_scroll_y = 0;
                pk_scroll_reset(&s_detail_scroll_phy, 0.0f);
            }
        }
    }
}
