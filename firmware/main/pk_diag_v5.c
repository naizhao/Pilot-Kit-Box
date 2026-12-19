/*
 * pk_diag_v5.c — Pilot Kit Box V5 Visual Diagnostics UX V3.0.
 *
 * Pure pixel pushing — zero SD/flash I/O, zero blocking.
 * Reuses power_history for the full battery curve and maintains 3 tiny
 * 60-sample in-RAM rolling buffers (1090 msg/s, baro alt, SoC temp).
 */
#include "pk_diag_v5.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ── Pure Host-Testable Rolling Sparkline Ring Buffer ─────────────── */
void pk_diag_ring_reset(pk_diag_ring_t *r)
{
    if (!r) return;
    memset(r, 0, sizeof(*r));
}

void pk_diag_ring_push(pk_diag_ring_t *r, int32_t v)
{
    if (!r) return;
    r->vals[r->head] = v;
    r->head = (uint16_t)((r->head + 1u) % PK_DIAG_RING_CAP);
    if (r->count < PK_DIAG_RING_CAP) r->count++;
}

uint16_t pk_diag_ring_count(const pk_diag_ring_t *r)
{
    return r ? r->count : 0u;
}

int32_t pk_diag_ring_at(const pk_diag_ring_t *r, uint16_t idx)
{
    if (!r || r->count == 0u) return 0;
    if (idx >= r->count) idx = (uint16_t)(r->count - 1u);
    const uint16_t start = (r->count < PK_DIAG_RING_CAP) ? 0u : r->head;
    return r->vals[(start + idx) % PK_DIAG_RING_CAP];
}

void pk_diag_ring_minmax(const pk_diag_ring_t *r, int32_t min_span,
                         int32_t *out_min, int32_t *out_max)
{
    if (!r || r->count == 0u) {
        if (out_min) *out_min = 0;
        if (out_max) *out_max = min_span > 0 ? min_span : 10;
        return;
    }
    int32_t lo = pk_diag_ring_at(r, 0u), hi = lo;
    for (uint16_t i = 1u; i < r->count; ++i) {
        int32_t v = pk_diag_ring_at(r, i);
        if (v < lo) lo = v;
        if (v > hi) hi = v;
    }
    if (min_span > 0 && (hi - lo) < min_span) {
        const int32_t mid = (lo + hi) / 2;
        lo = mid - min_span / 2;
        hi = lo + min_span;
    }
    if (out_min) *out_min = lo;
    if (out_max) *out_max = hi;
}

/* ── Pure Host-Testable RF RSSI Guard & Format Helpers ────────────── */
#define PK_DIAG_1090_NO_SAMPLE_SENTINEL 0xFFFFFFFFu
#define PK_DIAG_1090_FLOOR_MV           50u
#define PK_DIAG_1090_SLOPE_MV_PER_DB    18u
#define PK_DIAG_1090_INTERCEPT_DBM      (-94)
#define PK_DIAG_UAT_RF_RSSI_VALID_BIT   0x04u

static int diag_1090_dbm_to_pct(int dbm, int gain_offset_db)
{
    /* Detector-input range: -95..0 dBm (gain_offset_db == 0).
     * Antenna-referred range: shifted down by gain_offset_db (still 95 dB span)
     * so V5 AMP (-90 dBm floor, -60 dBm peak) sits cleanly across 30%..65%. */
    const int min_dbm = -95 - gain_offset_db;
    int pct = ((dbm - min_dbm) * 100) / 95;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    return pct;
}

pk_diag_1090_rssi_kind_t pk_diag_1090_rssi_format_v5(uint32_t peak_mv,
                                                     uint32_t floor_mv,
                                                     uint32_t tl_permille,
                                                     int gain_offset_db,
                                                     char *out, size_t cap,
                                                     int *out_pct,
                                                     int *out_floor_pct)
{
    int pct = 0;
    int floor_pct = -1;
    pk_diag_1090_rssi_kind_t kind;

    if (peak_mv == PK_DIAG_1090_NO_SAMPLE_SENTINEL) {
        kind = PK_DIAG_1090_RSSI_NO_SAMPLE;
        if (out && cap > 0u) {
            snprintf(out, cap, "N/A · TL %lu", (unsigned long)tl_permille);
        }
    } else if (peak_mv > PK_DIAG_1090_RSSI_MAX_VALID_MV) {
        kind = PK_DIAG_1090_RSSI_FAULT;
        if (out && cap > 0u) {
            snprintf(out, cap, "ERR %lumV · TL %lu",
                     (unsigned long)peak_mv, (unsigned long)tl_permille);
        }
    } else {
        const uint32_t clamped_mv =
            peak_mv < PK_DIAG_1090_FLOOR_MV ? PK_DIAG_1090_FLOOR_MV : peak_mv;
        const int dbm = PK_DIAG_1090_INTERCEPT_DBM +
                        (int)(clamped_mv / PK_DIAG_1090_SLOPE_MV_PER_DB) -
                        gain_offset_db;
        pct = diag_1090_dbm_to_pct(dbm, gain_offset_db);

        int lift_db = 0;
        if (floor_mv != PK_DIAG_1090_NO_SAMPLE_SENTINEL &&
            floor_mv <= PK_DIAG_1090_RSSI_MAX_VALID_MV) {
            const uint32_t c_fl =
                floor_mv < PK_DIAG_1090_FLOOR_MV ? PK_DIAG_1090_FLOOR_MV : floor_mv;
            const int fl_dbm = PK_DIAG_1090_INTERCEPT_DBM +
                               (int)(c_fl / PK_DIAG_1090_SLOPE_MV_PER_DB) -
                               gain_offset_db;
            floor_pct = diag_1090_dbm_to_pct(fl_dbm, gain_offset_db);
            if (peak_mv > floor_mv) {
                lift_db = (int)((peak_mv - floor_mv + (PK_DIAG_1090_SLOPE_MV_PER_DB / 2u)) /
                                PK_DIAG_1090_SLOPE_MV_PER_DB);
            }
        }

        if (peak_mv < PK_DIAG_1090_FLOOR_MV) {
            kind = PK_DIAG_1090_RSSI_FLOOR;
            if (out && cap > 0u) {
                snprintf(out, cap, "<%d dBm · TL %lu",
                         dbm, (unsigned long)tl_permille);
            }
        } else {
            kind = PK_DIAG_1090_RSSI_OK;
            if (out && cap > 0u) {
                /* Note: pfd_aa_text maps ASCII '~' to '°', so avoid '~' here. */
                if (lift_db >= 1) {
                    snprintf(out, cap, "%d dBm (+%d) · TL %lu",
                             dbm, lift_db, (unsigned long)tl_permille);
                } else {
                    snprintf(out, cap, "%d dBm · TL %lu",
                             dbm, (unsigned long)tl_permille);
                }
            }
        }
    }

    if (out_pct) *out_pct = pct;
    if (out_floor_pct) *out_floor_pct = floor_pct;
    return kind;
}

pk_diag_1090_rssi_kind_t pk_diag_1090_rssi_format_ex(uint32_t peak_mv,
                                                     uint32_t floor_mv,
                                                     uint32_t tl_permille,
                                                     char *out, size_t cap,
                                                     int *out_pct,
                                                     int *out_floor_pct)
{
    return pk_diag_1090_rssi_format_v5(peak_mv, floor_mv, tl_permille, 0,
                                       out, cap, out_pct, out_floor_pct);
}

pk_diag_1090_rssi_kind_t pk_diag_1090_rssi_format(uint32_t rssi_mv,
                                                  uint32_t tl_permille,
                                                  char *out, size_t cap,
                                                  int *out_pct)
{
    return pk_diag_1090_rssi_format_ex(rssi_mv, PK_DIAG_1090_NO_SAMPLE_SENTINEL,
                                       tl_permille, out, cap, out_pct, NULL);
}

void pk_diag_uat_sub_format(int n_rp, uint32_t rf_flags,
                            uint32_t idle_rssi_u32,
                            char *out, size_t cap)
{
    if (!out || cap == 0u) return;
    if (n_rp >= 15 && (rf_flags & PK_DIAG_UAT_RF_RSSI_VALID_BIT) != 0u) {
        const int idle_dbm = (int)(int8_t)(uint8_t)(idle_rssi_u32 & 0xFFu);
        snprintf(out, cap, "NF %d dBm", idle_dbm);
    } else if (n_rp >= 14) {
        snprintf(out, cap, "RF 0x%lX", (unsigned long)rf_flags);
    } else {
        snprintf(out, cap, "---");
    }
}

#ifndef PK_DIAG_V5_HOST_TEST

#include <sys/time.h>
#include <time.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"

#include "adsb_link.h"
#include "adsb_link_task.h"

_Static_assert(PK_DIAG_1090_NO_SAMPLE_SENTINEL == ADSB_LINK_1090_RSSI_NO_SAMPLE,
               "1090 no-sample sentinel must match adsb_link.h");
_Static_assert(PK_DIAG_1090_FLOOR_MV == PK_AD8313_FLOOR_MV,
               "AD8313 floor mV must match adsb_link_task.h");
_Static_assert(PK_DIAG_1090_SLOPE_MV_PER_DB == PK_AD8313_SLOPE_MV_PER_DB,
               "AD8313 slope must match adsb_link_task.h");
_Static_assert(PK_DIAG_1090_INTERCEPT_DBM == PK_AD8313_INTERCEPT_DBM,
               "AD8313 intercept must match adsb_link_task.h");
_Static_assert(PK_DIAG_UAT_RF_RSSI_VALID_BIT == ADSB_LINK_UAT_RF_RSSI_VALID,
               "UAT idle RSSI valid flag must match adsb_link.h");
#include "airband.h"
#include "baro.h"
#include "ble_gatt.h"
#include "config_antenna.h"
#include "config_qnh.h"
#include "display.h"
#include "gps.h"
#include "gps_antenna_diag.h"
#include "i18n.h"
#include "imu_task.h"
#include "modes_ingest.h"
#include "pfd_aa_text.h"
#include "pfd_draw.h"
#include "pfd_layout.h"
#include "pk_aero_db.h"
#include "pk_clock.h"
#include "pk_sdcard.h"
#include "pk_ui_theme.h"
#include "pk_win.h"
#include "power_history.h"
#include "power_service.h"
#include "power_sy6970.h"
#include "record_sink.h"
#include "soc_temp.h"
#include "ui_state.h"

#define DIAG_TOP        PFD_BAR_BOT        /* 48 */
#define NAV_Y0          (DIAG_TOP + 5)     /* 53 */
#define NAV_Y1          (NAV_Y0 + 34)      /* 87 */
#define BODY_Y0         (NAV_Y1 + 7)       /* 94 */
#define BODY_Y1         (PK_DISPLAY_H - 10)/* 470 */
#define GPS_FRESH_US    5000000LL
#define MAX_HITS        24

typedef enum {
    DTAB_POWER = 0,
    DTAB_GNSS,
    DTAB_RF,
    DTAB_IMU,
    DTAB_SYS,
    DTAB_STOR,
    DTAB_COUNT
} diag_tab_t;

typedef enum {
    ZOOM_NONE = 0,
    ZOOM_PWR_CURVE,
    ZOOM_GNSS_SNR,
    ZOOM_RF_1090,
    ZOOM_RF_AIRBAND,
    ZOOM_IMU_HORIZON,
    ZOOM_BARO_TREND,
    ZOOM_SOC_TEMP,
} diag_zoom_t;

typedef enum {
    ACT_TAB = 1,
    ACT_ZOOM_OPEN,
    ACT_ZOOM_CLOSE,
    ACT_RF_CHAN,
} diag_act_t;

typedef struct {
    int x0, y0, x1, y1;
    int act;
    int arg;
} hit_t;

static int         s_tab = DTAB_POWER;
static int         s_rf_chan = 0; /* 0 = 1090ES, 1 = 978 UAT */
static diag_zoom_t s_zoom = ZOOM_NONE;

/* 1 Hz in-RAM rolling sparklines (zero flash/SD wear) */
#define PK_DIAG_DBM_INVALID (-999)
static pk_diag_ring_t s_ring_rf1090;
static pk_diag_ring_t s_ring_rf1090_peak_dbm;
static pk_diag_ring_t s_ring_rf1090_floor_dbm;
static pk_diag_ring_t s_ring_uat_frm;
static pk_diag_ring_t s_ring_uat_nf_dbm;
static pk_diag_ring_t s_ring_uat_pkt_dbm;
static pk_diag_ring_t s_ring_baro_alt;
static pk_diag_ring_t s_ring_soc_temp;
static int64_t        s_last_tick_us = 0;
static uint32_t       s_prev_modes_fed = 0;
static uint32_t       s_prev_uat_frames = 0;
static bool           s_have_prev_modes = false;

EXT_RAM_BSS_ATTR static power_history_sample_t s_batt_buf[POWER_HISTORY_CAP];
EXT_RAM_BSS_ATTR static hit_t                  s_hits[MAX_HITS];
static int s_n_hits = 0;

static bool is_zh(void) { return pk_i18n_get_lang() == PK_LANG_ZH; }

static void add_hit(int x0, int y0, int x1, int y1, int act, int arg)
{
    if (s_n_hits >= MAX_HITS) return;
    s_hits[s_n_hits++] = (hit_t){ x0, y0, x1, y1, act, arg };
}

static bool sy6970_live(sy6970_diag_t *out)
{
    if (!out || !sy6970_diag_get(out)) return false;
    return (esp_timer_get_time() - out->updated_us) < POWER_SERVICE_STALE_US;
}

/* ── 1 Hz Lightweight In-RAM Telemetry Sampler ────────────────────── */
void pk_diag_v5_tick(int64_t now_us)
{
    if (s_last_tick_us > 0 && (now_us - s_last_tick_us) < 950000LL) return;
    s_last_tick_us = now_us;

    pk_adsb_link_stats_t rps = { 0 };
    (void)pk_adsb_link_state_get(&rps);
    if (s_have_prev_modes) {
        uint32_t d = (rps.modes_fed >= s_prev_modes_fed) ? (rps.modes_fed - s_prev_modes_fed) : 0u;
        pk_diag_ring_push(&s_ring_rf1090, (int32_t)d);
        uint32_t du = (rps.uat_dl_frames >= s_prev_uat_frames) ? (rps.uat_dl_frames - s_prev_uat_frames) : 0u;
        pk_diag_ring_push(&s_ring_uat_frm, (int32_t)du);
    } else {
        s_have_prev_modes = true;
        pk_diag_ring_push(&s_ring_rf1090, 0);
        pk_diag_ring_push(&s_ring_uat_frm, 0);
    }
    s_prev_modes_fed = rps.modes_fed;
    s_prev_uat_frames = rps.uat_dl_frames;

    uint32_t rp_h[ADSB_LINK_HEALTH_FIELDS] = { 0 };
    const int n_rp = pk_adsb_rp_health(rp_h);
    pk_rf_v5_status_t rfv5 = { 0 };
    pk_adsb_rf_v5_status_get(&rfv5);
    const bool g_known = rfv5.supported && rfv5.state_known;
    const bool g1090_on = g_known && ((rfv5.state.gain_bits & 0x02u) != 0u);
    const bool g978_on  = g_known && ((rfv5.state.gain_bits & 0x04u) != 0u);

    int32_t peak_dbm = PK_DIAG_DBM_INVALID;
    int32_t floor_dbm = PK_DIAG_DBM_INVALID;
    if (n_rp >= 20 &&
        rp_h[ADSB_LINK_HEALTH_IDX_1090_RSSI_MV] != ADSB_LINK_1090_RSSI_NO_SAMPLE &&
        rp_h[ADSB_LINK_HEALTH_IDX_1090_RSSI_MV] <= PK_DIAG_1090_RSSI_MAX_VALID_MV) {
        peak_dbm = pk_adsb_1090_antenna_dbm(rp_h[ADSB_LINK_HEALTH_IDX_1090_RSSI_MV],
                                            rfv5.supported, g_known, g1090_on);
    }
    if (n_rp >= 21 &&
        rp_h[ADSB_LINK_HEALTH_IDX_1090_NOISE_MV] != ADSB_LINK_1090_RSSI_NO_SAMPLE &&
        rp_h[ADSB_LINK_HEALTH_IDX_1090_NOISE_MV] <= PK_DIAG_1090_RSSI_MAX_VALID_MV) {
        floor_dbm = pk_adsb_1090_antenna_dbm(rp_h[ADSB_LINK_HEALTH_IDX_1090_NOISE_MV],
                                             rfv5.supported, g_known, g1090_on);
    }
    pk_diag_ring_push(&s_ring_rf1090_peak_dbm, peak_dbm);
    pk_diag_ring_push(&s_ring_rf1090_floor_dbm, floor_dbm);

    /* 978 UAT antenna-referred idle noise floor + trailing packet RSSI */
    int32_t uat_nf_dbm = PK_DIAG_DBM_INVALID;
    if (n_rp >= 15 &&
        (rp_h[ADSB_LINK_HEALTH_IDX_UAT_RF_FLAGS] & ADSB_LINK_UAT_RF_RSSI_VALID) != 0u) {
        const int8_t chip_dbm = (int8_t)(uint8_t)(rp_h[ADSB_LINK_HEALTH_IDX_UAT_IDLE_RSSI] & 0xFFu);
        uat_nf_dbm = pk_adsb_978_antenna_dbm(chip_dbm, rfv5.supported, g_known, g978_on);
    }
    pk_diag_ring_push(&s_ring_uat_nf_dbm, uat_nf_dbm);

    int uat_pkt = 0;
    pk_diag_ring_push(&s_ring_uat_pkt_dbm,
                      pk_adsb_uat_pkt_rssi_dbm(&uat_pkt) ? (int32_t)uat_pkt : PK_DIAG_DBM_INVALID);

    pk_baro_state_t baro = { 0 };
    if (pk_baro_get(&baro) && baro.valid) {
        pk_diag_ring_push(&s_ring_baro_alt, (int32_t)baro.alt_ft);
    }

    int tc = 0;
    (void)pk_soc_temp_get(&tc);
    if (tc > -40 && tc < 150) {
        pk_diag_ring_push(&s_ring_soc_temp, (int32_t)tc);
    }
}

/* ── Drawing Primitives ───────────────────────────────────────────── */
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

/* Auto-fit text: step down font size (L -> M -> S -> XS) before ever truncating! */
static pk_aa_size_t fit_text_size(const char *s, int max_w, pk_aa_size_t want)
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
    const pk_aa_size_t sz = fit_text_size(s, max_w, want);
    draw_text_clip(fb, x, y, max_w, s, col, sz);
}

static void draw_pill(uint16_t *fb, int x0, int y0, int x1, int y1, int r,
                      uint16_t bg, uint16_t bdr, const char *txt,
                      uint16_t fg, pk_aa_size_t sz)
{
    pk_pfd_fill_round_rect(fb, x0, y0, x1, y1, r, bg);
    pk_gfx_draw_round_rect_border(fb, x0, y0, x1, y1, r, 1, bdr);
    if (txt && txt[0]) {
        const int avail = (x1 - x0) - 8;
        const pk_aa_size_t fsz = fit_text_size(txt, avail, sz);
        const int tw = pk_aa_text_width(txt, fsz);
        const int th = pk_aa_cell_h(fsz);
        int tx = x0 + ((x1 - x0) - (tw < avail ? tw : avail)) / 2;
        int ty = y0 + ((y1 - y0) - th) / 2;
        draw_text_clip(fb, tx, ty, avail, txt, fg, fsz);
    }
}

static void draw_zoom_badge(uint16_t *fb, const pk_theme_t *th,
                            int x0, int y0, int x1, int y1, diag_zoom_t zkey)
{
    const int bx1 = x1 - 7, by0 = y0 + 6;
    const int bx0 = bx1 - 22, by1 = by0 + 20;
    pk_pfd_fill_round_rect(fb, bx0, by0, bx1, by1, 5, th->surface2);
    pk_gfx_draw_round_rect_border(fb, bx0, by0, bx1, by1, 5, 1, th->border);
    const uint16_t c = th->accent;
    pk_pfd_fill_rect(fb, bx0 + 4, by0 + 4, bx0 + 9,  by0 + 6, c);
    pk_pfd_fill_rect(fb, bx0 + 4, by0 + 4, bx0 + 6,  by0 + 8, c);
    pk_pfd_fill_rect(fb, bx1 - 9, by0 + 4, bx1 - 4,  by0 + 6, c);
    pk_pfd_fill_rect(fb, bx1 - 6, by0 + 4, bx1 - 4,  by0 + 8, c);
    pk_pfd_fill_rect(fb, bx0 + 4, by1 - 6, bx0 + 9,  by1 - 4, c);
    pk_pfd_fill_rect(fb, bx0 + 4, by1 - 8, bx0 + 6,  by1 - 4, c);
    pk_pfd_fill_rect(fb, bx1 - 9, by1 - 6, bx1 - 4,  by1 - 4, c);
    pk_pfd_fill_rect(fb, bx1 - 6, by1 - 8, bx1 - 4,  by1 - 4, c);
    add_hit(x0, y0, x1, y1, ACT_ZOOM_OPEN, (int)zkey);
}

static void draw_dashed_h(uint16_t *fb, int x0, int x1, int y, uint16_t col)
{
    if (y < DIAG_TOP || y >= PK_DISPLAY_H) return;
    for (int x = x0; x < x1; x += 8) {
        int ex = (x + 4 < x1) ? (x + 4) : x1;
        pk_pfd_fill_rect(fb, x, y, ex, y + 1, col);
    }
}

static void draw_kpi(uint16_t *fb, int x0, int y0, int x1, int y1,
                     uint16_t bg, uint16_t bdr,
                     const char *k, const char *v, const char *sub,
                     uint16_t kcol, uint16_t vcol, uint16_t scol,
                     pk_aa_size_t vsz)
{
    pk_pfd_fill_round_rect(fb, x0, y0, x1, y1, 10, bg);
    pk_gfx_draw_round_rect_border(fb, x0, y0, x1, y1, 10, 1, bdr);
    const int avail = (x1 - x0) - 16;
    const int h = y1 - y0;
    const bool has_sub = (sub && sub[0] && h >= 62);

    /* Top key label (17 px tall) */
    draw_text_clip(fb, x0 + 8, y0 + 4, avail, k, kcol, PK_AA_XS);

    /* Main value: auto-downsize both vertically (for 3-line cards) and horizontally */
    pk_aa_size_t fsz = fit_text_size(v, avail, vsz);
    if (has_sub && fsz == PK_AA_M && h < 70) fsz = PK_AA_S;
    if (has_sub && fsz == PK_AA_L && h < 86) fsz = PK_AA_M;
    const int vh = pk_aa_cell_h(fsz);

    if (has_sub) {
        const int sub_y = y1 - PK_AA_XS_H - 3;
        const int v_top = y0 + 4 + PK_AA_XS_H;
        int vy = v_top + ((sub_y - v_top) - vh) / 2;
        if (vy < v_top) vy = v_top;
        draw_text_clip(fb, x0 + 8, vy, avail, v, vcol, fsz);
        draw_text_clip(fb, x0 + 8, sub_y, avail, sub, scol, PK_AA_XS);
    } else {
        const int v_top = y0 + 4 + PK_AA_XS_H;
        int vy = v_top + ((y1 - 4 - v_top) - vh) / 2;
        if (vy < v_top) vy = v_top;
        draw_text_clip(fb, x0 + 8, vy, avail, v, vcol, fsz);
    }
}

static void draw_hbar(uint16_t *fb, const pk_theme_t *th,
                      int x0, int y0, int x1, int h,
                      const char *lbl, const char *val,
                      int pct, uint16_t fill_col, uint16_t val_col,
                      int mark_pct, uint16_t mark_col)
{
    const int total_w = x1 - x0;
    const int raw_vw = pk_aa_text_width(val, PK_AA_XS);
    const int max_vw = (total_w * 60) / 100;
    const int vw = (raw_vw < max_vw) ? raw_vw : max_vw;
    int avail_l = total_w - vw - 8;
    if (avail_l < 36) avail_l = 36;
    draw_text_clip(fb, x0, y0, avail_l, lbl, th->muted, PK_AA_XS);
    draw_text_clip(fb, x1 - vw, y0, vw, val, val_col, PK_AA_XS);

    const int by0 = y0 + PK_AA_XS_H + 3;
    const int by1 = by0 + h;
    pk_pfd_fill_round_rect(fb, x0, by0, x1, by1, h / 2 > 6 ? 6 : h / 2, th->deep);
    pk_gfx_draw_round_rect_border(fb, x0, by0, x1, by1, h / 2 > 6 ? 6 : h / 2, 1, th->border);
    int p = pct < 0 ? 0 : (pct > 100 ? 100 : pct);
    int fw = ((x1 - x0 - 2) * p) / 100;
    if (fw > 3) {
        pk_pfd_fill_round_rect(fb, x0 + 1, by0 + 1, x0 + 1 + fw, by1 - 1,
                               (h - 2) / 2 > 5 ? 5 : (h - 2) / 2, fill_col);
    }
    if (mark_pct >= 0 && mark_pct <= 100) {
        int mx = x0 + ((x1 - x0) * mark_pct) / 100;
        pk_pfd_fill_rect(fb, mx - 1, by0 - 2, mx + 2, by1 + 2, mark_col);
    }
}

static void draw_sparkline(uint16_t *fb, const pk_theme_t *th,
                           const pk_diag_ring_t *ring,
                           int x0, int y0, int x1, int y1,
                           int32_t fixed_min, int32_t fixed_max, int32_t min_span,
                           uint16_t col, const char *unit,
                           int32_t warn_y, uint16_t warn_col,
                           int32_t crit_y, uint16_t crit_col)
{
    pk_pfd_fill_round_rect(fb, x0, y0, x1, y1, 8, th->deep);
    pk_gfx_draw_round_rect_border(fb, x0, y0, x1, y1, 8, 1, th->border);

    const int gx0 = x0 + 50, gx1 = x1 - 10;
    const int gy0 = y0 + 12, gy1 = y1 - 22;
    const int gw = gx1 - gx0, gh = gy1 - gy0;
    if (gw < 24 || gh < 24) return;

    int32_t vmin = fixed_min, vmax = fixed_max;
    if (fixed_max <= fixed_min) {
        pk_diag_ring_minmax(ring, min_span, &vmin, &vmax);
    }
    if (vmax <= vmin) vmax = vmin + 1;

    /* 3 horizontal gridlines + labels */
    for (int i = 0; i < 3; ++i) {
        int32_t lv = vmin + ((vmax - vmin) * i) / 2;
        int ly = gy1 - (gh * i) / 2;
        draw_dashed_h(fb, gx0, gx1, ly, th->surface2);
        char lb[16];
        snprintf(lb, sizeof(lb), "%ld", (long)lv);
        int lw = pk_aa_text_width(lb, PK_AA_XS);
        int lx = gx0 - 4 - lw;
        if (lx < x0 + 3) lx = x0 + 3;
        draw_text_clip(fb, lx, ly - PK_AA_XS_H / 2, gx0 - 3 - lx, lb, th->muted, PK_AA_XS);
    }

    /* Optional threshold reference lines */
    if (warn_y > vmin && warn_y < vmax) {
        int wy = gy1 - (int)(((int64_t)(warn_y - vmin) * gh) / (vmax - vmin));
        draw_dashed_h(fb, gx0, gx1, wy, warn_col);
    }
    if (crit_y > vmin && crit_y < vmax) {
        int cy = gy1 - (int)(((int64_t)(crit_y - vmin) * gh) / (vmax - vmin));
        draw_dashed_h(fb, gx0, gx1, cy, crit_col);
    }

    const uint16_t n = pk_diag_ring_count(ring);
    if (n == 0u) {
        const char *m = is_zh() ? "采样中..." : "SAMPLING...";
        int mw = pk_aa_text_width(m, PK_AA_XS);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, gx0 + (gw - mw) / 2,
                   gy0 + (gh - PK_AA_XS_H) / 2, m, th->muted, PK_AA_XS);
        return;
    }

    int px_prev = 0, py_prev = 0;
    for (uint16_t i = 0u; i < n; ++i) {
        int32_t v = pk_diag_ring_at(ring, i);
        if (v < vmin) v = vmin;
        if (v > vmax) v = vmax;
        int px = (n == 1u) ? gx1 : (gx0 + ((int)i * gw) / (int)(n - 1u));
        int py = gy1 - (int)(((int64_t)(v - vmin) * gh) / (vmax - vmin));
        if (i > 0u) {
            pk_pfd_draw_line(fb, px_prev, py_prev, px, py, col);
            pk_pfd_draw_line(fb, px_prev, py_prev - 1, px, py - 1, col);
        }
        px_prev = px;
        py_prev = py;
    }
    pk_pfd_fill_round_rect(fb, px_prev - 3, py_prev - 3, px_prev + 3, py_prev + 3, 3, col);

    char ax[28];
    snprintf(ax, sizeof(ax), "-%us  |  %ld %s", (unsigned)n,
             (long)pk_diag_ring_at(ring, (uint16_t)(n - 1u)), unit ? unit : "");
    int aw = pk_aa_text_width(ax, PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, gx1 - aw, gy1 + 3, ax, th->muted, PK_AA_XS);
}

/* Generalized Dual-Axis RF Chart:
 *   Left Y  = packet/frame rate (accent)
 *   Right Y = high/packet dBm (green) + baseline/floor dBm (amber)
 * Shared by both 1090ES (msg/s + Peak/Floor) and 978 UAT (frm/s + Pkt/NF). */
static void draw_rf_dual_chart(uint16_t *fb, const pk_theme_t *th,
                               int x0, int y0, int x1, int y1,
                               bool rf_ok, bool fullscreen,
                               const pk_diag_ring_t *ring_rate,
                               const pk_diag_ring_t *ring_hi_dbm,
                               const pk_diag_ring_t *ring_lo_dbm,
                               const char *rate_lbl,
                               const char *hi_lbl,
                               const char *lo_lbl)
{
    pk_pfd_fill_round_rect(fb, x0, y0, x1, y1, 8, th->deep);
    pk_gfx_draw_round_rect_border(fb, x0, y0, x1, y1, 8, 1, th->border);

    const uint16_t msg_col = rf_ok ? th->accent : th->amber;
    const uint16_t pk_col  = th->green;
    const uint16_t fl_col  = th->amber;

    /* Compact top legend inside the chart */
    int lx = x0 + 8;
    const int ly_leg = y0 + 4;
    pk_pfd_fill_rect(fb, lx, ly_leg + 6, lx + 10, ly_leg + 9, msg_col);
    lx += 13;
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, lx, ly_leg, rate_lbl, msg_col, PK_AA_XS);
    lx += pk_aa_text_width(rate_lbl, PK_AA_XS) + 10;

    pk_pfd_fill_rect(fb, lx, ly_leg + 6, lx + 10, ly_leg + 9, pk_col);
    lx += 13;
    char hi_leg[20], lo_leg[20];
    snprintf(hi_leg, sizeof(hi_leg), "%s%s", hi_lbl, fullscreen ? " dBm" : "");
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, lx, ly_leg, hi_leg, pk_col, PK_AA_XS);
    lx += pk_aa_text_width(hi_leg, PK_AA_XS) + 10;

    pk_pfd_fill_rect(fb, lx, ly_leg + 7, lx + 10, ly_leg + 8, fl_col);
    lx += 13;
    snprintf(lo_leg, sizeof(lo_leg), "%s%s", lo_lbl, fullscreen ? " dBm" : "");
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, lx, ly_leg, lo_leg, fl_col, PK_AA_XS);

    const int gx0 = x0 + 38, gx1 = x1 - 40;
    const int gy0 = y0 + PK_AA_XS_H + 8;
    const int gy1 = y1 - 21;
    const int gw = gx1 - gx0, gh = gy1 - gy0;
    if (gw < 24 || gh < 20) return;

    /* Left Y range: rate (0 .. max, min span 10) */
    int32_t m_min = 0, m_max = 10;
    const uint16_t n = pk_diag_ring_count(ring_rate);
    for (uint16_t i = 0u; i < n; ++i) {
        int32_t v = pk_diag_ring_at(ring_rate, i);
        if (v > m_max) m_max = v;
    }

    /* Right Y range: tight auto-scale across valid hi & lo dBm (min span 12 dB) */
    bool have_dbm = false;
    int32_t d_lo = -110, d_hi = -30;
    const uint16_t npk = pk_diag_ring_count(ring_hi_dbm);
    const uint16_t nfl = pk_diag_ring_count(ring_lo_dbm);
    for (uint16_t i = 0u; i < npk; ++i) {
        int32_t v = pk_diag_ring_at(ring_hi_dbm, i);
        if (v == PK_DIAG_DBM_INVALID) continue;
        if (!have_dbm) { d_lo = d_hi = v; have_dbm = true; }
        else { if (v < d_lo) d_lo = v; if (v > d_hi) d_hi = v; }
    }
    for (uint16_t i = 0u; i < nfl; ++i) {
        int32_t v = pk_diag_ring_at(ring_lo_dbm, i);
        if (v == PK_DIAG_DBM_INVALID) continue;
        if (!have_dbm) { d_lo = d_hi = v; have_dbm = true; }
        else { if (v < d_lo) d_lo = v; if (v > d_hi) d_hi = v; }
    }
    if (have_dbm) {
        d_lo -= 2;
        d_hi += 2;
        if ((d_hi - d_lo) < 12) {
            int32_t mid = (d_lo + d_hi) / 2;
            d_lo = mid - 6;
            d_hi = d_lo + 12;
        }
    }

    /* 3 horizontal gridlines + dual Y-axis tick labels */
    for (int i = 0; i < 3; ++i) {
        int ly = gy1 - (gh * i) / 2;
        draw_dashed_h(fb, gx0, gx1, ly, th->surface2);

        char lb[14];
        int32_t mv = m_min + ((m_max - m_min) * i) / 2;
        snprintf(lb, sizeof(lb), "%ld", (long)mv);
        int lw = pk_aa_text_width(lb, PK_AA_XS);
        int tx = gx0 - 4 - lw;
        if (tx < x0 + 2) tx = x0 + 2;
        draw_text_clip(fb, tx, ly - PK_AA_XS_H / 2, gx0 - 3 - tx, lb, msg_col, PK_AA_XS);

        if (have_dbm) {
            int32_t dv = d_lo + ((d_hi - d_lo) * i) / 2;
            snprintf(lb, sizeof(lb), "%ld", (long)dv);
            draw_text_clip(fb, gx1 + 4, ly - PK_AA_XS_H / 2, x1 - gx1 - 6, lb, pk_col, PK_AA_XS);
        }
    }

    if (n == 0u) {
        const char *m = is_zh() ? "采样中..." : "SAMPLING...";
        int mw = pk_aa_text_width(m, PK_AA_XS);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, gx0 + (gw - mw) / 2,
                   gy0 + (gh - PK_AA_XS_H) / 2, m, th->muted, PK_AA_XS);
        return;
    }

    /* 1. Draw baseline/floor dBm curve (amber) */
    if (have_dbm && nfl > 0u) {
        bool have_prev = false;
        int px_p = 0, py_p = 0;
        for (uint16_t i = 0u; i < nfl; ++i) {
            int32_t v = pk_diag_ring_at(ring_lo_dbm, i);
            if (v == PK_DIAG_DBM_INVALID) { have_prev = false; continue; }
            if (v < d_lo) v = d_lo;
            if (v > d_hi) v = d_hi;
            int px = (nfl == 1u) ? gx1 : (gx0 + ((int)i * gw) / (int)(nfl - 1u));
            int py = gy1 - (int)(((int64_t)(v - d_lo) * gh) / (d_hi - d_lo));
            if (have_prev) {
                pk_pfd_draw_line(fb, px_p, py_p, px, py, fl_col);
                if (ring_hi_dbm == &s_ring_uat_pkt_dbm) {
                    pk_pfd_draw_line(fb, px_p, py_p - 1, px, py - 1, fl_col);
                }
            }
            px_p = px; py_p = py; have_prev = true;
        }
        if (have_prev && ring_hi_dbm == &s_ring_uat_pkt_dbm) {
            pk_pfd_fill_round_rect(fb, px_p - 2, py_p - 2, px_p + 2, py_p + 2, 2, fl_col);
        }
    }

    /* 2. Draw rate curve (accent solid 2px) */
    {
        int px_p = 0, py_p = 0;
        for (uint16_t i = 0u; i < n; ++i) {
            int32_t v = pk_diag_ring_at(ring_rate, i);
            if (v < m_min) v = m_min;
            if (v > m_max) v = m_max;
            int px = (n == 1u) ? gx1 : (gx0 + ((int)i * gw) / (int)(n - 1u));
            int py = gy1 - (int)(((int64_t)(v - m_min) * gh) / (m_max - m_min));
            if (i > 0u) {
                pk_pfd_draw_line(fb, px_p, py_p, px, py, msg_col);
                pk_pfd_draw_line(fb, px_p, py_p - 1, px, py - 1, msg_col);
            }
            px_p = px; py_p = py;
        }
        pk_pfd_fill_round_rect(fb, px_p - 2, py_p - 2, px_p + 2, py_p + 2, 2, msg_col);
    }

    /* 3. Draw peak/pkt dBm curve (green solid 2px on top) */
    if (have_dbm && npk > 0u) {
        bool have_prev = false;
        int px_p = 0, py_p = 0;
        for (uint16_t i = 0u; i < npk; ++i) {
            int32_t v = pk_diag_ring_at(ring_hi_dbm, i);
            if (v == PK_DIAG_DBM_INVALID) { have_prev = false; continue; }
            if (v < d_lo) v = d_lo;
            if (v > d_hi) v = d_hi;
            int px = (npk == 1u) ? gx1 : (gx0 + ((int)i * gw) / (int)(npk - 1u));
            int py = gy1 - (int)(((int64_t)(v - d_lo) * gh) / (d_hi - d_lo));
            if (have_prev) {
                pk_pfd_draw_line(fb, px_p, py_p, px, py, pk_col);
                pk_pfd_draw_line(fb, px_p, py_p - 1, px, py - 1, pk_col);
            }
            px_p = px; py_p = py; have_prev = true;
        }
        if (have_prev) {
            pk_pfd_fill_round_rect(fb, px_p - 3, py_p - 3, px_p + 3, py_p + 3, 3, pk_col);
        }
    }

    /* Bottom status axis line */
    char ax[56];
    const int32_t last_msg = pk_diag_ring_at(ring_rate, (uint16_t)(n - 1u));
    const int32_t last_pk  = npk ? pk_diag_ring_at(ring_hi_dbm, (uint16_t)(npk - 1u)) : PK_DIAG_DBM_INVALID;
    const int32_t last_fl  = nfl ? pk_diag_ring_at(ring_lo_dbm, (uint16_t)(nfl - 1u)) : PK_DIAG_DBM_INVALID;
    if (last_pk != PK_DIAG_DBM_INVALID && last_fl != PK_DIAG_DBM_INVALID) {
        snprintf(ax, sizeof(ax), "-%us | %ld %s | %ld/%ld dBm",
                 (unsigned)n, (long)last_msg, rate_lbl, (long)last_pk, (long)last_fl);
    } else if (last_pk != PK_DIAG_DBM_INVALID) {
        snprintf(ax, sizeof(ax), "-%us | %ld %s | %ld dBm",
                 (unsigned)n, (long)last_msg, rate_lbl, (long)last_pk);
    } else if (last_fl != PK_DIAG_DBM_INVALID) {
        snprintf(ax, sizeof(ax), "-%us | %ld %s | %s %ld dBm",
                 (unsigned)n, (long)last_msg, rate_lbl, lo_lbl, (long)last_fl);
    } else {
        snprintf(ax, sizeof(ax), "-%us | %ld %s", (unsigned)n, (long)last_msg, rate_lbl);
    }
    int aw = pk_aa_text_width(ax, PK_AA_XS);
    int ax_x = gx1 - aw;
    if (ax_x < x0 + 6) ax_x = x0 + 6;
    draw_text_clip(fb, ax_x, gy1 + 3, gx1 - ax_x + 34, ax, th->muted, PK_AA_XS);
}

static void fmt_span_short(uint32_t sec, char *out, size_t cap)
{
    if (sec < 60u) snprintf(out, cap, "%lus", (unsigned long)sec);
    else if (sec < 3600u) snprintf(out, cap, "%lum", (unsigned long)(sec / 60u));
    else snprintf(out, cap, "%luh%02lum", (unsigned long)(sec / 3600u),
                  (unsigned long)((sec % 3600u) / 60u));
}

static uint16_t batt_seg_col(const pk_theme_t *th, const power_history_sample_t *s)
{
    if ((s->flags & POWER_HIST_FLAG_CHARGING) != 0u) return th->accent;
    if ((s->flags & POWER_HIST_FLAG_VBUS) != 0u)     return th->amber;
    return (s->pct < 20u) ? th->red : th->green;
}

/* ── Shared Battery Dual-Axis Curve Renderer (Normal & Zoomed) ────── */
static void draw_battery_curve(uint16_t *fb, const pk_theme_t *th,
                               const power_history_sample_t *pts, size_t n,
                               const power_history_summary_t *sum,
                               int x0, int y0, int x1, int y1, bool large)
{
    pk_pfd_fill_round_rect(fb, x0, y0, x1, y1, 11, th->surface);
    pk_gfx_draw_round_rect_border(fb, x0, y0, x1, y1, 11, 1, th->border);

    /* Legend right (leaving space for zoom badge if !large) */
    int rx = x1 - (large ? 14 : 38);
    const int ly = y0 + 9;
    const char *l_chg = is_zh() ? "充电" : "CHG";
    const char *l_dis = is_zh() ? "放电" : "DIS";
    const char *l_hld = is_zh() ? "维持/V" : "HOLD/V";
    const struct { const char *t; uint16_t c; } lg[3] = {
        { l_hld, th->amber }, { l_dis, th->green }, { l_chg, th->accent }
    };
    for (int i = 0; i < 3; ++i) {
        int tw = pk_aa_text_width(lg[i].t, PK_AA_XS);
        rx -= tw;
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx, ly, lg[i].t, th->muted, PK_AA_XS);
        rx -= 11;
        pk_pfd_fill_round_rect(fb, rx, ly + 4, rx + 7, ly + 11, 2, lg[i].c);
        rx -= 10;
    }

    char hdr[64];
    if (n >= 2u) {
        snprintf(hdr, sizeof(hdr), "%s (%.2f->%.2fV)",
                 is_zh() ? "电量图表" : "BATTERY",
                 (double)sum->first_mv / 1000.0, (double)sum->last_mv / 1000.0);
    } else {
        snprintf(hdr, sizeof(hdr), "%s", is_zh() ? "电量图表" : "BATTERY CURVE");
    }
    draw_text_fit(fb, x0 + 12, y0 + 7, (rx - (x0 + 12) - 8), hdr, th->text, PK_AA_S);

    const int gx0 = x0 + 50, gx1 = x1 - 58;
    const int gy0 = y0 + 32, gy1 = y1 - 22;
    const int gw = gx1 - gx0, gh = gy1 - gy0;
    pk_pfd_fill_round_rect(fb, gx0, gy0, gx1, gy1, 7, th->deep);

    /* Horizontal 0/25/50/75/100% grid + right-side Voltage scale (3.30..4.25V) */
    for (int step = 0; step <= 4; ++step) {
        int p = step * 25;
        int py = gy1 - (gh * step) / 4;
        draw_dashed_h(fb, gx0 + 2, gx1 - 2, py, th->surface2);
        char pl[8], vl[12];
        snprintf(pl, sizeof(pl), "%d%%", p);
        int pw = pk_aa_text_width(pl, PK_AA_XS);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, gx0 - 5 - pw, py - PK_AA_XS_H / 2,
                   pl, th->muted, PK_AA_XS);
        double vv = 3.30 + 0.95 * ((double)step / 4.0);
        snprintf(vl, sizeof(vl), "%.2fV", vv);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, gx1 + 4, py - PK_AA_XS_H / 2,
                   vl, th->amber, PK_AA_XS);
    }

    if (n < 2u) {
        const char *m = is_zh() ? "正在采样充放电点 (30秒/点)" : "COLLECTING SAMPLES (~30s/pt)";
        int mw = pk_aa_text_width(m, PK_AA_S);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, gx0 + (gw - mw) / 2,
                   gy0 + (gh - PK_AA_S_H) / 2, m, th->muted, PK_AA_S);
        return;
    }

    const uint32_t t0 = pts[0].uptime_s;
    const uint32_t span = (pts[n - 1u].uptime_s > t0) ? (pts[n - 1u].uptime_s - t0) : 1u;

    /* Secondary Voltage polyline (3300..4250 mV) */
    int vx_p = 0, vy_p = 0;
    for (size_t i = 0; i < n; ++i) {
        int px = gx0 + (int)(((uint64_t)(pts[i].uptime_s - t0) * (uint64_t)gw) / span);
        int py = power_history_map_y((int)pts[i].batt_mv, 3300, 4250, gy0 + 4, gy1 - 4);
        if (i > 0u) pk_pfd_draw_line(fb, vx_p, vy_p, px, py, th->amber);
        vx_p = px; vy_p = py;
    }

    /* Primary SOC colored polyline (thick 3 px) */
    int sx_p = 0, sy_p = 0;
    for (size_t i = 0; i < n; ++i) {
        int px = gx0 + (int)(((uint64_t)(pts[i].uptime_s - t0) * (uint64_t)gw) / span);
        int py = power_history_map_y((int)pts[i].pct, 0, 100, gy0 + 4, gy1 - 4);
        uint16_t c = batt_seg_col(th, &pts[i]);
        if (i > 0u) {
            for (int k = -1; k <= 1; ++k) {
                pk_pfd_draw_line(fb, sx_p, sy_p + k, px, py + k, c);
            }
        }
        if (large && (i == 0u || i == n - 1u || (n <= 24u))) {
            pk_pfd_fill_round_rect(fb, px - 2, py - 2, px + 2, py + 2, 2, c);
        }
        sx_p = px; sy_p = py;
    }
    pk_pfd_fill_round_rect(fb, sx_p - 4, sy_p - 4, sx_p + 4, sy_p + 4, 4,
                           batt_seg_col(th, &pts[n - 1u]));

    /* X-axis span & points */
    char sp[16], tl[20], mid[40];
    fmt_span_short(sum->span_s, sp, sizeof(sp));
    snprintf(tl, sizeof(tl), "-%s", sp);
    snprintf(mid, sizeof(mid), "%u%% -> %u%%  (%u pts)",
             (unsigned)sum->first_pct, (unsigned)sum->last_pct, (unsigned)n);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, gx0, gy1 + 4, tl, th->muted, PK_AA_XS);
    int mw = pk_aa_text_width(mid, PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, gx0 + (gw - mw) / 2, gy1 + 4, mid, th->muted, PK_AA_XS);
    const char *now_s = is_zh() ? "实时" : "NOW";
    int nw = pk_aa_text_width(now_s, PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, gx1 - nw, gy1 + 4, now_s, th->muted, PK_AA_XS);
}

/* ── Shared GNSS Multi-Constellation SNR Spectrum Bar Chart ───────── */
static void draw_gnss_snr_chart(uint16_t *fb, const pk_theme_t *th,
                                const pk_gps_state_t *gps,
                                int x0, int y0, int x1, int y1, bool large)
{
    pk_pfd_fill_round_rect(fb, x0, y0, x1, y1, 11, th->surface);
    pk_gfx_draw_round_rect_border(fb, x0, y0, x1, y1, 11, 1, th->border);

    draw_text_fit(fb, x0 + 12, y0 + 7, (x1 - (large ? 14 : 40)) - (x0 + 12),
                  is_zh() ? "卫星信号 SNR (0-50 dB)" : "GNSS SNR SPECTRUM (0-50 dB)",
                  th->text, PK_AA_S);

    const int gx0 = x0 + 38, gx1 = x1 - 12;
    const int gy0 = y0 + 32, gy1 = y1 - 22;
    const int gw = gx1 - gx0, gh = gy1 - gy0;
    pk_pfd_fill_round_rect(fb, gx0, gy0, gx1, gy1, 7, th->deep);

    /* 0 / 25 / 35 / 50 dB horizontal reference lines */
    static const int kDb[4] = { 0, 25, 35, 50 };
    for (int i = 0; i < 4; ++i) {
        int py = gy1 - (gh * kDb[i]) / 50;
        uint16_t c = (kDb[i] == 35) ? th->green : (kDb[i] == 25 ? th->amber : th->surface2);
        draw_dashed_h(fb, gx0 + 2, gx1 - 2, py, c);
        char dl[8];
        snprintf(dl, sizeof(dl), "%d", kDb[i]);
        int dw = pk_aa_text_width(dl, PK_AA_XS);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, gx0 - 5 - dw, py - PK_AA_XS_H / 2,
                   dl, (kDb[i] == 35) ? th->green : (kDb[i] == 25 ? th->amber : th->muted), PK_AA_XS);
    }

    if (gps->snr_count <= 0) {
        const char *m = is_zh() ? "暂无可见卫星信号" : "NO SATELLITE SNR";
        int mw = pk_aa_text_width(m, PK_AA_S);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, gx0 + (gw - mw) / 2,
                   gy0 + (gh - PK_AA_S_H) / 2, m, th->muted, PK_AA_S);
        return;
    }

    /* Group satellites by constellation (GPS, BDS, GLO, GAL, QZS) */
    static const char *const kCon[PK_GNSS_COUNT] = { "GPS", "BDS", "GLO", "GAL", "QZS", "?" };
    const uint16_t con_cols[PK_GNSS_COUNT] = {
        th->accent, th->green, pk_rgb565(167, 139, 250), th->amber, th->muted, th->muted
    };
    uint8_t ord_snr[PK_GPS_SNR_MAX];
    uint8_t ord_con[PK_GPS_SNR_MAX];
    int total = 0;
    int grp_start[PK_GNSS_COUNT], grp_cnt[PK_GNSS_COUNT];
    for (int g = 0; g < PK_GNSS_COUNT; ++g) {
        grp_start[g] = total;
        grp_cnt[g] = 0;
        for (int i = 0; i < gps->snr_count && total < PK_GPS_SNR_MAX; ++i) {
            if (gps->snr_con[i] == g) {
                ord_snr[total] = gps->snr[i];
                ord_con[total] = (uint8_t)g;
                total++;
                grp_cnt[g]++;
            }
        }
    }
    if (total <= 0) return;

    const int max_bars = total > 36 ? 36 : total;
    const int step = (gw - 8) / max_bars;
    const int bw = step > 5 ? (step - 3) : (step > 2 ? step - 1 : 2);

    for (int i = 0; i < max_bars; ++i) {
        int s = ord_snr[i];
        if (s > 50) s = 50;
        int bh = (s * (gh - 6)) / 50;
        if (bh < 2 && s > 0) bh = 2;
        int bx0 = gx0 + 4 + i * step;
        uint16_t col = (s >= 35) ? th->green : (s >= 25 ? th->amber : th->red);
        pk_pfd_fill_round_rect(fb, bx0, gy1 - 2 - bh, bx0 + bw, gy1 - 2, 2, col);
        if (large && step >= 18) {
            char sb[6];
            snprintf(sb, sizeof(sb), "%d", s);
            int sw = pk_aa_text_width(sb, PK_AA_XS);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, bx0 + (bw - sw) / 2,
                       gy1 - 4 - bh - PK_AA_XS_H, sb, th->text, PK_AA_XS);
        }
        if (i > 0 && ord_con[i] != ord_con[i - 1]) {
            pk_pfd_fill_rect(fb, bx0 - 2, gy0 + 4, bx0 - 1, gy1 - 2, th->border);
        }
    }

    /* Non-overlapping group labels along bottom axis */
    int prev_right = gx0 - 6;
    for (int g = 0; g < PK_GNSS_COUNT; ++g) {
        if (grp_cnt[g] == 0 || grp_start[g] >= max_bars) continue;
        int end_i = grp_start[g] + grp_cnt[g];
        if (end_i > max_bars) end_i = max_bars;
        int cx = gx0 + 4 + ((grp_start[g] + end_i) * step) / 2;
        char gl[16];
        snprintf(gl, sizeof(gl), "%s(%d)", kCon[g], grp_cnt[g]);
        int glw = pk_aa_text_width(gl, PK_AA_XS);
        int lx = cx - glw / 2;
        if (lx < prev_right + 8) lx = prev_right + 8;
        if (lx + glw > gx1) continue;
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, lx, gy1 + 3, gl, con_cols[g], PK_AA_XS);
        prev_right = lx + glw;
    }
}

/* ── Live Circular Mini Artificial Horizon (BNO085) ───────────────── */
static void draw_mini_horizon(uint16_t *fb, const pk_theme_t *th,
                              float roll_deg, float pitch_deg, float yaw_deg,
                              bool valid, int cx, int cy, int r)
{
    const uint16_t sky = pk_rgb565(24, 86, 138);
    const uint16_t gnd = pk_rgb565(98, 64, 30);
    const uint16_t hor = pk_rgb565(240, 246, 255);
    const uint16_t ac  = pk_rgb565(250, 204, 21);

    const float rr = -roll_deg * 0.0174532925f;
    const float cr = cosf(rr), sr = sinf(rr);
    float p_clamped = pitch_deg;
    if (p_clamped > 35.0f) p_clamped = 35.0f;
    if (p_clamped < -35.0f) p_clamped = -35.0f;
    const float py_off = p_clamped * ((float)r / 35.0f);
    const int r2 = r * r;

    for (int dy = -r; dy <= r; ++dy) {
        const int py = cy + dy;
        if (py < DIAG_TOP || py >= PK_DISPLAY_H) continue;
        const int dx_max = (int)sqrtf((float)(r2 - dy * dy));
        uint16_t *row = fb + py * PK_DISPLAY_W;
        for (int dx = -dx_max; dx <= dx_max; ++dx) {
            const int px = cx + dx;
            if (px < 0 || px >= PK_DISPLAY_W) continue;
            if (!valid) {
                row[px] = th->deep;
                continue;
            }
            /* Rotate point into horizon frame */
            const float ry = -(float)dx * sr + (float)dy * cr - py_off;
            if (fabsf(ry) < 1.3f) row[px] = hor;
            else                  row[px] = (ry < 0.0f) ? sky : gnd;
        }
    }

    /* Crisp circular bezel */
    for (int deg = 0; deg < 360; ++deg) {
        float a = (float)deg * 0.0174532925f;
        int x = cx + (int)lroundf(cosf(a) * (float)r);
        int y = cy + (int)lroundf(sinf(a) * (float)r);
        if (x >= 1 && x < PK_DISPLAY_W - 1 && y >= DIAG_TOP && y < PK_DISPLAY_H - 1) {
            fb[y * PK_DISPLAY_W + x] = valid ? th->accent : th->border;
            fb[y * PK_DISPLAY_W + x + 1] = valid ? th->accent : th->border;
        }
    }

    /* Fixed yellow aircraft reference wings */
    const int wing_w = (r * 45) / 100;
    const int gap_w  = (r * 16) / 100;
    pk_pfd_fill_rect(fb, cx - wing_w, cy - 1, cx - gap_w, cy + 2, ac);
    pk_pfd_fill_rect(fb, cx - gap_w - 2, cy - 1, cx - gap_w, cy + 7, ac);
    pk_pfd_fill_rect(fb, cx + gap_w, cy - 1, cx + wing_w, cy + 2, ac);
    pk_pfd_fill_rect(fb, cx + gap_w, cy - 1, cx + gap_w + 2, cy + 7, ac);
    pk_pfd_fill_round_rect(fb, cx - 3, cy - 3, cx + 3, cy + 3, 3, ac);

    char hdg[24];
    if (valid) snprintf(hdg, sizeof(hdg), "HDG %03d", ((int)lroundf(yaw_deg) % 360 + 360) % 360);
    else       snprintf(hdg, sizeof(hdg), "IMU OFFLINE");
    int hw = pk_aa_text_width(hdg, PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, cx - hw / 2, cy + r + 5,
               hdg, valid ? th->accent : th->red, PK_AA_XS);
}

/* ── Tab 0: Dedicated Power & Battery Diagnostics ─────────────────── */
static void render_tab_power(uint16_t *fb, const pk_theme_t *th)
{
    const power_snapshot_t pwr = power_service_snapshot();
    sy6970_diag_t sy = { 0 };
    const bool has_sy = sy6970_live(&sy);
    const bool ntc_stop = has_sy && (sy.st.ntc_fault == 5u || sy.st.ntc_fault == 6u);
    const size_t n = power_history_snapshot(s_batt_buf, POWER_HISTORY_CAP);
    const power_history_summary_t sum = power_history_summarize(s_batt_buf, n);

    /* Row 1: 4 Live KPI Cards (68 px tall for clean 3-line spacing) */
    const int ky0 = BODY_Y0, ky1 = ky0 + 68, kgap = 8;
    const int kw = (PK_DISPLAY_W - 20 - 3 * kgap) / 4;
    char v[36], s[36];

    /* Card 0: SOC */
    {
        uint16_t vc = th->muted, sc = th->muted, bg = th->surface, bd = th->border;
        if (!pwr.stale && pwr.pct_valid) {
            snprintf(v, sizeof(v), "%u%%", (unsigned)pwr.pct_est);
            if (pwr.charging) { vc = th->accent; bg = th->accent_bg; bd = th->accent; snprintf(s, sizeof(s), "%s", is_zh() ? "充电中" : "CHARGING"); sc = th->accent; }
            else if (ntc_stop && pwr.vbus_present) { vc = th->red; bg = th->red_bg; bd = th->red; snprintf(s, sizeof(s), "%s", is_zh() ? "NTC 停充" : "NTC STOP"); sc = th->red; }
            else if (has_sy && sy.st.term_done && pwr.vbus_present) { vc = th->green; bg = th->green_bg; bd = th->green; snprintf(s, sizeof(s), "%s", is_zh() ? "USB 维持" : "FULL HOLD"); sc = th->green; }
            else if (pwr.vbus_present) { vc = th->amber; snprintf(s, sizeof(s), "USB"); sc = th->amber; }
            else { vc = pwr.pct_est < 20 ? th->red : th->green; bg = pwr.pct_est < 20 ? th->red_bg : th->green_bg; bd = vc; snprintf(s, sizeof(s), "%s", is_zh() ? "电池放电" : "DISCHG"); sc = vc; }
        } else {
            snprintf(v, sizeof(v), "--%%"); snprintf(s, sizeof(s), "OFFLINE");
        }
        draw_kpi(fb, 10, ky0, 10 + kw, ky1, bg, bd, is_zh() ? "电池电量" : "BATTERY", v, s, th->muted, vc, sc, PK_AA_M);
    }

    /* Card 1: Voltage & Current */
    {
        int x0 = 10 + (kw + kgap);
        uint16_t vc = th->text, sc = th->muted;
        if (!pwr.stale && pwr.batt_mv >= 2500u) snprintf(v, sizeof(v), "%.2f V", (double)pwr.batt_mv / 1000.0);
        else { snprintf(v, sizeof(v), "-- V"); vc = th->muted; }
        if (has_sy && sy.st.charging) { snprintf(s, sizeof(s), "+%umA  %.1fV", (unsigned)sy.st.ichg_ma, (double)sy.st.vbus_mv / 1000.0); sc = th->accent; }
        else if (has_sy && sy.st.vbus_present) { snprintf(s, sizeof(s), "VBUS %.1fV", (double)sy.st.vbus_mv / 1000.0); sc = th->amber; }
        else if (has_sy) snprintf(s, sizeof(s), "SYS %.2fV", (double)sy.st.sys_mv / 1000.0);
        else snprintf(s, sizeof(s), "---");
        draw_kpi(fb, x0, ky0, x0 + kw, ky1, th->surface, th->border, is_zh() ? "电压 / 电流" : "VOLT / CURR", v, s, th->muted, vc, sc, PK_AA_M);
    }

    /* Card 2: SY6970 NTC */
    {
        int x0 = 10 + 2 * (kw + kgap);
        uint16_t vc = th->muted, sc = th->muted, bg = th->surface, bd = th->border;
        if (has_sy) {
            snprintf(v, sizeof(v), "%s %lu.%lu%%", power_history_ntc_label(sy.st.ntc_fault),
                     (unsigned long)(sy.st.ntc_pct_x1000 / 1000u),
                     (unsigned long)((sy.st.ntc_pct_x1000 % 1000u) / 100u));
            vc = ntc_stop ? th->red : (sy.st.ntc_fault != 0u ? th->amber : th->green);
            bd = vc;
            if (ntc_stop) bg = th->red_bg;
            snprintf(s, sizeof(s), "%s",
                     sy.st.ntc_fault == 6u ? (is_zh() ? "过热停充" : "HOT STOP")
                   : sy.st.ntc_fault == 5u ? (is_zh() ? "低温停充" : "COLD STOP")
                   : sy.st.ntc_fault != 0u ? (is_zh() ? "温度偏高" : "WARM")
                   : (is_zh() ? "温度正常" : "NORMAL"));
            sc = vc;
        } else {
            snprintf(v, sizeof(v), "---"); snprintf(s, sizeof(s), "SY6970 --");
        }
        draw_kpi(fb, x0, ky0, x0 + kw, ky1, bg, bd, is_zh() ? "电池温度 NTC" : "BATT NTC", v, s, th->muted, vc, sc, PK_AA_S);
    }

    /* Card 3: Rate */
    {
        int x0 = 10 + 3 * (kw + kgap);
        uint16_t vc = th->muted;
        if (n >= 2u && sum.rate_valid) {
            int32_t r = sum.pct_per_hour_x10;
            int32_t ar = r >= 0 ? r : -r;
            snprintf(v, sizeof(v), "%s%ld.%ld%%/h", r > 0 ? "+" : (r < 0 ? "-" : ""),
                     (long)(ar / 10), (long)(ar % 10));
            vc = (r > 5) ? th->accent : (r < -5 ? th->green : th->amber);
            char sp[16]; fmt_span_short(sum.span_s, sp, sizeof(sp));
            snprintf(s, sizeof(s), "%s · %u pts", sp, (unsigned)n);
        } else {
            snprintf(v, sizeof(v), "-- %%/h");
            snprintf(s, sizeof(s), "%u pts", (unsigned)n);
        }
        draw_kpi(fb, x0, ky0, PK_DISPLAY_W - 10, ky1, th->surface, th->border,
                 is_zh() ? "充放速率" : "RATE", v, s, th->muted, vc, th->muted, PK_AA_M);
    }

    /* Row 2: Full-width Dual-Axis Battery Curve (Tap-to-Zoom!) */
    const int cy0 = ky1 + 8, cy1 = BODY_Y1 - 58;
    draw_battery_curve(fb, th, s_batt_buf, n, &sum, 10, cy0, PK_DISPLAY_W - 10, cy1, false);
    draw_zoom_badge(fb, th, 10, cy0, PK_DISPLAY_W - 10, cy1, ZOOM_PWR_CURVE);

    /* Row 3: NTC Thermal Window Gauge Bar */
    const int ny0 = cy1 + 8, ny1 = BODY_Y1;
    pk_pfd_fill_round_rect(fb, 10, ny0, PK_DISPLAY_W - 10, ny1, 10, th->surface);
    pk_gfx_draw_round_rect_border(fb, 10, ny0, PK_DISPLAY_W - 10, ny1, 10, 1, th->border);
    int ntc_pos = 50;
    char ntc_v[32];
    if (has_sy) {
        /* SY6970 NTCPCT: 73% = COLD (left), 38% = HOT (right) */
        float pct_f = (float)sy.st.ntc_pct_x1000 / 1000.0f;
        ntc_pos = (int)lroundf((78.0f - pct_f) / 45.0f * 100.0f);
        if (ntc_pos < 2) ntc_pos = 2;
        if (ntc_pos > 98) ntc_pos = 98;
        snprintf(ntc_v, sizeof(ntc_v), "%s %.1f%%", power_history_ntc_label(sy.st.ntc_fault), (double)pct_f);
    } else {
        snprintf(ntc_v, sizeof(ntc_v), "SY6970 N/A");
    }
    const int nvw = pk_aa_text_width(ntc_v, PK_AA_XS);
    draw_text_clip(fb, 22, ny0 + 5, (PK_DISPLAY_W - 22 - nvw) - 30,
                   is_zh() ? "SY6970 NTC 温度 (COLD 73% <-> HOT 38%)" : "SY6970 NTC (COLD 73% <-> HOT 38%)",
                   th->muted, PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, PK_DISPLAY_W - 22 - nvw, ny0 + 5,
               ntc_v, ntc_stop ? th->red : th->green, PK_AA_XS);

    const int bx0 = 22, bx1 = PK_DISPLAY_W - 22, by0 = ny0 + 26, by1 = ny1 - 8;
    const int bw = bx1 - bx0;
    pk_pfd_fill_round_rect(fb, bx0, by0, bx0 + (bw * 22) / 100, by1, 5, pk_rgb565(37, 99, 235));
    pk_pfd_fill_rect(fb, bx0 + (bw * 22) / 100, by0, bx0 + (bw * 72) / 100, by1, th->green);
    pk_pfd_fill_rect(fb, bx0 + (bw * 72) / 100, by0, bx0 + (bw * 86) / 100, by1, th->amber);
    pk_pfd_fill_round_rect(fb, bx0 + (bw * 86) / 100, by0, bx1, by1, 5, th->red);
    if (has_sy) {
        int mx = bx0 + (bw * ntc_pos) / 100;
        pk_pfd_fill_round_rect(fb, mx - 3, by0 - 3, mx + 3, by1 + 3, 2, pk_rgb565(255, 255, 255));
    }
}

/* ── Tab 1: Dedicated GNSS & SNR Spectrum Diagnostics ─────────────── */
static void render_tab_gnss(uint16_t *fb, const pk_theme_t *th)
{
    pk_gps_state_t gps = { 0 };
    pk_gps_get(&gps);
    const int64_t now = esp_timer_get_time();
    const bool fresh = gps.have_fix && (now - gps.updated_us) < GPS_FRESH_US;
    pk_ant_gnss_status_t ant_cfg = { 0 };
    pk_ant_gnss_status_get(&ant_cfg);

    const int ky0 = BODY_Y0, ky1 = ky0 + 68, kgap = 8;
    const int kw = (PK_DISPLAY_W - 20 - 3 * kgap) / 4;
    char v[40], s[40];

    /* Card 0: Fix & PPS */
    draw_kpi(fb, 10, ky0, 10 + kw, ky1,
             fresh ? th->green_bg : (gps.last_nmea_us == 0 ? th->red_bg : th->deep),
             fresh ? th->green : (gps.last_nmea_us == 0 ? th->red : th->amber),
             is_zh() ? "定位状态" : "GNSS FIX",
             gps.last_nmea_us == 0 ? "NO MOD" : (fresh ? "3D FIX" : "NO FIX"),
             gps.time_locked ? "PPS LOCKED" : "PPS WAIT",
             th->muted, fresh ? th->green : (gps.last_nmea_us == 0 ? th->red : th->amber),
             gps.time_locked ? th->green : th->muted, PK_AA_M);

    /* Card 1: Satellites */
    snprintf(v, sizeof(v), "%d / %d", gps.sats, gps.sats_in_view);
    snprintf(s, sizeof(s), "MAX SNR %d dB", gps.snr_max);
    draw_kpi(fb, 10 + (kw + kgap), ky0, 10 + 2 * kw + kgap, ky1,
             th->surface, th->border, is_zh() ? "卫星 (用/见)" : "SATELLITES",
             v, s, th->muted, th->accent, th->muted, PK_AA_M);

    /* Card 2: HDOP */
    uint16_t hcol = (gps.hdop > 0.0f && gps.hdop <= 1.5f) ? th->green
                  : (gps.hdop <= 3.5f ? th->amber : th->red);
    snprintf(v, sizeof(v), "%.1f", (double)gps.hdop);
    snprintf(s, sizeof(s), "%s", (gps.hdop <= 1.5f) ? "IDEAL" : (gps.hdop <= 3.5f ? "GOOD" : "POOR"));
    draw_kpi(fb, 10 + 2 * (kw + kgap), ky0, 10 + 3 * kw + 2 * kgap, ky1,
             th->surface, th->border, "HDOP", v, s, th->muted, hcol, hcol, PK_AA_M);

    /* Card 3: Antenna */
    const pk_gps_ant_result_t res = ant_cfg.actual_known
        ? pk_gps_ant_assess(gps.ant_status, fresh || gps.snr_count > 0)
        : PK_GPS_ANT_RESULT_UNKNOWN;
    const char *atxt = "UNKNOWN";
    uint16_t acol = th->amber;
    switch (res) {
    case PK_GPS_ANT_RESULT_RF_RECEIVING:    atxt = is_zh() ? "接收正常" : "RF OK";    acol = th->green; break;
    case PK_GPS_ANT_RESULT_ACTIVE_LOAD_OK:  atxt = is_zh() ? "有源正常" : "LOAD OK";  acol = th->green; break;
    case PK_GPS_ANT_RESULT_OPEN_OR_PASSIVE: atxt = is_zh() ? "开路/无源" : "PASSIVE"; acol = th->amber; break;
    case PK_GPS_ANT_RESULT_SHORT:           atxt = is_zh() ? "天线短路" : "SHORT!";   acol = th->red;   break;
    default: break;
    }
    draw_kpi(fb, 10 + 3 * (kw + kgap), ky0, PK_DISPLAY_W - 10, ky1,
             res == PK_GPS_ANT_RESULT_SHORT ? th->red_bg : th->surface, acol,
             is_zh() ? "GNSS 天线" : "ANTENNA", atxt, "ATGM336H", th->muted, acol, th->muted, PK_AA_S);

    /* Row 2: Full-width Multi-Constellation SNR Spectrum (Tap-to-Zoom!) */
    const int cy0 = ky1 + 8, cy1 = BODY_Y1 - 58;
    draw_gnss_snr_chart(fb, th, &gps, 10, cy0, PK_DISPLAY_W - 10, cy1, false);
    draw_zoom_badge(fb, th, 10, cy0, PK_DISPLAY_W - 10, cy1, ZOOM_GNSS_SNR);

    /* Row 3: 3 Bottom Cards (Position | Alt/GS | RMC UTC) */
    const int by0 = cy1 + 8, by1 = BODY_Y1;
    const int bw3 = (PK_DISPLAY_W - 20 - 16) / 3;
    if (fresh) snprintf(v, sizeof(v), "%.5f, %.5f", gps.lat, gps.lon);
    else       snprintf(v, sizeof(v), "---");
    draw_kpi(fb, 10, by0, 10 + bw3, by1, th->surface, th->border,
             is_zh() ? "位置" : "POSITION", v, "", th->muted, fresh ? th->text : th->muted, th->muted, PK_AA_S);

    if (gps.have_altitude) snprintf(v, sizeof(v), "%d ft  ·  %d kt", gps.altitude_ft, gps.have_ground_speed ? gps.ground_speed_kt : 0);
    else                   snprintf(v, sizeof(v), "---");
    draw_kpi(fb, 10 + bw3 + 8, by0, 10 + 2 * bw3 + 8, by1, th->surface, th->border,
             is_zh() ? "高度 / 速度" : "ALT / GS", v, "", th->muted, th->text, th->muted, PK_AA_S);

    if (gps.rmc_epoch_ms == 0) {
        snprintf(v, sizeof(v), "---");
    } else {
        time_t t = (time_t)(gps.rmc_epoch_ms / 1000);
        struct tm u; gmtime_r(&t, &u);
        long age = (long)((now - gps.rmc_epoch_us) / 1000000LL);
        snprintf(v, sizeof(v), "%02d:%02d:%02dZ %c (%lds)", u.tm_hour, u.tm_min, u.tm_sec,
                 gps.rmc_epoch_from_fix ? 'A' : 'V', age);
    }
    draw_kpi(fb, 10 + 2 * bw3 + 16, by0, PK_DISPLAY_W - 10, by1, th->surface, th->border,
             "RMC UTC", v, "", th->muted, gps.rmc_epoch_ms ? th->green : th->muted, th->muted, PK_AA_S);
}

/* ── Tab 2: Dedicated RF Links (1090ES / 978 UAT + Airband VHF) ───── */
static void render_tab_rf(uint16_t *fb, const pk_theme_t *th)
{
    pk_adsb_link_stats_t rps = { 0 };
    const pk_adsb_link_state_t rpl = pk_adsb_link_state_get(&rps);
    pk_dsp_stats_t ds = { 0 };
    pk_dsp_get_stats(&ds);
    uint32_t rp_h[ADSB_LINK_HEALTH_FIELDS] = { 0 };
    const int n_rp = pk_adsb_rp_health(rp_h);

    /* Left Card: 1090ES / 978 UAT (RP2040) */
    const int lx0 = 10, lx1 = 394, ry0 = BODY_Y0, ry1 = BODY_Y1;
    pk_pfd_fill_round_rect(fb, lx0, ry0, lx1, ry1, 11, th->surface);
    pk_gfx_draw_round_rect_border(fb, lx0, ry0, lx1, ry1, 11, 1, th->border);
    draw_zoom_badge(fb, th, lx0, ry0, lx1, ry1, ZOOM_RF_1090);

    const bool rf_ok = (rpl == PK_ADSB_LINK_LINKED);
    pk_rf_v5_status_t rfv5 = { 0 };
    pk_adsb_rf_v5_status_get(&rfv5);
    const bool v5_g_known = rfv5.supported && rfv5.state_known;
    const bool g1090_gain_on = v5_g_known && ((rfv5.state.gain_bits & 0x02u) != 0u);
    const bool uat_gain_on = v5_g_known && ((rfv5.state.gain_bits & 0x04u) != 0u);
    const int  fe1090_gain_db = v5_g_known
        ? (g1090_gain_on ? PK_V5_1090_FE_GAIN_AMP_DB : PK_V5_1090_FE_GAIN_BYPASS_DB) : 0;
    const char *ant1090_s = (n_rp >= 13 && rp_h[12] == 1u) ? "EXT-J6" : "IFA";
    const char *ant978_s  = (v5_g_known && (rfv5.state.source_bits & 0x04u)) ? "EXT-J5" : "IFA";
    char lhdr[36];
    if (s_rf_chan == 0) {
        snprintf(lhdr, sizeof(lhdr), "1090 · %s", rf_ok ? ant1090_s : "OFF");
    } else {
        snprintf(lhdr, sizeof(lhdr), "978 · %s", rf_ok ? ant978_s : "OFF");
    }
    /* Segmented 1090 / 978 toggle in card header (left of zoom badge) */
    const int sw_x1 = lx1 - 36;
    const int sw_x0 = sw_x1 - 106;
    const int sw_mid = (sw_x0 + sw_x1) / 2;
    draw_text_fit(fb, lx0 + 12, ry0 + 8, (sw_x0 - 6) - (lx0 + 12), lhdr,
                  rf_ok ? th->green : th->amber, PK_AA_S);
    draw_pill(fb, sw_x0, ry0 + 6, sw_mid - 1, ry0 + 28, 6,
              s_rf_chan == 0 ? th->accent_bg : th->deep,
              s_rf_chan == 0 ? th->accent : th->border,
              "1090", s_rf_chan == 0 ? th->accent : th->muted, PK_AA_XS);
    add_hit(sw_x0 - 2, ry0 + 4, sw_mid, ry0 + 30, ACT_RF_CHAN, 0);
    draw_pill(fb, sw_mid + 1, ry0 + 6, sw_x1, ry0 + 28, 6,
              s_rf_chan == 1 ? th->accent_bg : th->deep,
              s_rf_chan == 1 ? th->accent : th->border,
              "978", s_rf_chan == 1 ? th->accent : th->muted, PK_AA_XS);
    add_hit(sw_mid, ry0 + 4, sw_x1 + 2, ry0 + 30, ACT_RF_CHAN, 1);

    char v1[44], v2[44];
    if (s_rf_chan == 0) {
        /* 60s Dual-Axis 1090 Chart: msg/s + Peak/Floor RSSI */
        draw_rf_dual_chart(fb, th, lx0 + 10, ry0 + 34, lx1 - 10, ry0 + 174,
                           rf_ok, false,
                           &s_ring_rf1090, &s_ring_rf1090_peak_dbm, &s_ring_rf1090_floor_dbm,
                           "msg/s", "Peak", "Floor");

        /* AD8313 1090 RSSI / Floor / Threshold Meter Bar */
        int rssi_pct = 0;
        int floor_pct = -1;
        uint16_t rssi_fill = th->accent;
        uint16_t rssi_vcol = th->accent;
        if (n_rp >= 20) {
            const uint32_t peak_mv = rp_h[ADSB_LINK_HEALTH_IDX_1090_RSSI_MV];
            const uint32_t floor_mv = (n_rp >= 21)
                                          ? rp_h[ADSB_LINK_HEALTH_IDX_1090_NOISE_MV]
                                          : ADSB_LINK_1090_RSSI_NO_SAMPLE;
            const pk_diag_1090_rssi_kind_t rk =
                pk_diag_1090_rssi_format_v5(peak_mv, floor_mv,
                                            rp_h[ADSB_LINK_HEALTH_IDX_THRESHOLD],
                                            fe1090_gain_db,
                                            v1, sizeof(v1), &rssi_pct, &floor_pct);
            if (rk == PK_DIAG_1090_RSSI_FAULT) {
                rssi_fill = th->red;
                rssi_vcol = th->amber;
            } else if (rk == PK_DIAG_1090_RSSI_NO_SAMPLE) {
                rssi_fill = th->muted;
                rssi_vcol = th->muted;
            } else if (rk == PK_DIAG_1090_RSSI_FLOOR) {
                rssi_vcol = th->muted;
            } else if (floor_pct >= 0 && rssi_pct > floor_pct + 2) {
                rssi_fill = th->green;
                rssi_vcol = th->green;
            }
        } else if (n_rp >= 12) {
            rssi_pct = (int)(rp_h[ADSB_LINK_HEALTH_IDX_THRESHOLD] / 10u);
            snprintf(v1, sizeof(v1), "TL %lu", (unsigned long)rp_h[ADSB_LINK_HEALTH_IDX_THRESHOLD]);
        } else {
            snprintf(v1, sizeof(v1), "---");
            rssi_vcol = th->muted;
        }
        draw_hbar(fb, th, lx0 + 12, ry0 + 184, lx1 - 12, 13, "1090 RF", v1,
                  rssi_pct, rssi_fill, rssi_vcol, floor_pct, th->amber);

        /* UART Link Health Bar */
        uint32_t errs = rps.rx_crc_errors + rps.rx_seq_gaps;
        int err_pct = errs == 0 ? 100 : (errs < 20 ? 60 : 20);
        snprintf(v2, sizeof(v2), "CRC %lu · Gap %lu", (unsigned long)rps.rx_crc_errors, (unsigned long)rps.rx_seq_gaps);
        draw_hbar(fb, th, lx0 + 12, ry0 + 228, lx1 - 12, 13, "UART", v2,
                  err_pct, errs ? th->amber : th->green, errs ? th->amber : th->green, -1, 0);
    } else {
        /* 60s Dual-Axis 978 UAT Chart: frm/s + Pkt/NF dBm */
        const bool uat_active = n_rp >= 14 &&
                                ((rp_h[ADSB_LINK_HEALTH_IDX_UAT_RF_FLAGS] & ADSB_LINK_UAT_RF_ACTIVE) != 0u);
        draw_rf_dual_chart(fb, th, lx0 + 10, ry0 + 34, lx1 - 10, ry0 + 174,
                           rf_ok && uat_active, false,
                           &s_ring_uat_frm, &s_ring_uat_pkt_dbm, &s_ring_uat_nf_dbm,
                           "frm/s", "Pkt", "NF");

        /* 978 UAT Antenna-Referred Idle Noise Floor + Packet RSSI Bar */
        int nf_pct = 0;
        int pkt_pct = -1;
        uint16_t u_fill = th->amber;
        uint16_t u_vcol = th->muted;
        const bool nf_ok = n_rp >= 15 &&
                           ((rp_h[ADSB_LINK_HEALTH_IDX_UAT_RF_FLAGS] & ADSB_LINK_UAT_RF_RSSI_VALID) != 0u);
        int pkt_dbm = 0;
        const bool have_pkt = pk_adsb_uat_pkt_rssi_dbm(&pkt_dbm);
        if (nf_ok) {
            const int8_t chip_dbm = (int8_t)(uint8_t)(rp_h[ADSB_LINK_HEALTH_IDX_UAT_IDLE_RSSI] & 0xFFu);
            const int ant_nf = pk_adsb_978_antenna_dbm(chip_dbm, rfv5.supported, v5_g_known, uat_gain_on);
            nf_pct = ((ant_nf + 130) * 100) / 90;
            if (have_pkt) {
                pkt_pct = ((pkt_dbm + 130) * 100) / 90;
                if (pkt_pct < 0) pkt_pct = 0;
                if (pkt_pct > 100) pkt_pct = 100;
                snprintf(v1, sizeof(v1), "NF %d · Pkt %d dBm", ant_nf, pkt_dbm);
                u_fill = th->green;
                u_vcol = th->green;
            } else {
                snprintf(v1, sizeof(v1), "NF %d dBm · %s", ant_nf,
                         v5_g_known ? (uat_gain_on ? "AMP" : "BYP") : "RF");
                u_fill = th->accent;
                u_vcol = th->accent;
            }
        } else {
            snprintf(v1, sizeof(v1), uat_active ? "NF N/A" : "OFFLINE");
        }
        draw_hbar(fb, th, lx0 + 12, ry0 + 184, lx1 - 12, 13, "978 RF", v1,
                  nf_pct, u_fill, u_vcol, pkt_pct, th->green);

        /* CC1312R Probe & Recovery Health Bar */
        if (n_rp >= 19) {
            const uint32_t pok  = rp_h[ADSB_LINK_HEALTH_IDX_UAT_PROBE_OK];
            const uint32_t perr = rp_h[ADSB_LINK_HEALTH_IDX_UAT_PROBE_ERRORS];
            const uint32_t rini = rp_h[ADSB_LINK_HEALTH_IDX_UAT_RF_REINITS];
            int p_pct = (pok == 0u && perr == 0u) ? 0 : (perr == 0u ? 100 : (int)((pok * 100u) / (pok + perr)));
            snprintf(v2, sizeof(v2), "OK %lu · Err %lu · Re %lu",
                     (unsigned long)pok, (unsigned long)perr, (unsigned long)rini);
            draw_hbar(fb, th, lx0 + 12, ry0 + 228, lx1 - 12, 13, "CC1312R", v2,
                      p_pct, (uat_active && perr == 0u) ? th->green : th->amber,
                      (uat_active && perr == 0u) ? th->green : th->amber, -1, 0);
        } else {
            snprintf(v2, sizeof(v2), "---");
            draw_hbar(fb, th, lx0 + 12, ry0 + 228, lx1 - 12, 13, "CC1312R", v2,
                      0, th->muted, th->muted, -1, 0);
        }
    }

    /* Bottom 2 Mini KPIs (tapping either card switches active RF channel!) */
    const int mkw = (lx1 - lx0 - 30) / 2;
    char k1[32], k2[32];
    snprintf(k1, sizeof(k1), "%lu msgs", (unsigned long)rps.modes_fed);
    snprintf(k2, sizeof(k2), "%lu ac", (unsigned long)ds.icao_unique);
    draw_kpi(fb, lx0 + 10, ry1 - 74, lx0 + 10 + mkw, ry1 - 10,
             s_rf_chan == 0 ? th->accent_bg : th->surface2,
             s_rf_chan == 0 ? th->accent : th->border,
             "1090ES", k1, k2, th->muted, th->green, th->muted, PK_AA_S);
    add_hit(lx0 + 10, ry1 - 74, lx0 + 10 + mkw, ry1 - 10, ACT_RF_CHAN, 0);

    snprintf(k1, sizeof(k1), "%lu frm", (unsigned long)rps.uat_dl_frames);
    uint32_t uat_idle_u32 = n_rp >= 15 ? rp_h[ADSB_LINK_HEALTH_IDX_UAT_IDLE_RSSI] : 0u;
    if (n_rp >= 15 && (rp_h[ADSB_LINK_HEALTH_IDX_UAT_RF_FLAGS] & ADSB_LINK_UAT_RF_RSSI_VALID) != 0u) {
        const int8_t chip_dbm = (int8_t)(uint8_t)(uat_idle_u32 & 0xFFu);
        const int ant_dbm = pk_adsb_978_antenna_dbm(chip_dbm, rfv5.supported, v5_g_known, uat_gain_on);
        uat_idle_u32 = (uint32_t)(int32_t)(int8_t)(ant_dbm < -128 ? -128 : (ant_dbm > 127 ? 127 : ant_dbm));
    }
    pk_diag_uat_sub_format(n_rp,
                           n_rp >= 14 ? rp_h[ADSB_LINK_HEALTH_IDX_UAT_RF_FLAGS] : 0u,
                           uat_idle_u32,
                           k2, sizeof(k2));
    draw_kpi(fb, lx0 + 20 + mkw, ry1 - 74, lx1 - 10, ry1 - 10,
             s_rf_chan == 1 ? th->accent_bg : th->surface2,
             s_rf_chan == 1 ? th->accent : th->border,
             "978 UAT", k1, k2, th->muted, rps.uat_dl_frames ? th->green : th->text, th->muted, PK_AA_S);
    add_hit(lx0 + 20 + mkw, ry1 - 74, lx1 - 10, ry1 - 10, ACT_RF_CHAN, 1);

    /* Right Card: Airband VHF (BK4819 + PCM1808) */
    const int rx0 = 404, rx1 = PK_DISPLAY_W - 10;
    pk_pfd_fill_round_rect(fb, rx0, ry0, rx1, ry1, 11, th->surface);
    pk_gfx_draw_round_rect_border(fb, rx0, ry0, rx1, ry1, 11, 1, th->border);
    draw_zoom_badge(fb, th, rx0, ry0, rx1, ry1, ZOOM_RF_AIRBAND);

    pk_airband_state_t ab = { 0 };
    const bool ab_ok = pk_airband_get(&ab) && ab.online;
    char rhdr[40];
    if (ab_ok) snprintf(rhdr, sizeof(rhdr), "AIRBAND %.3f MHz", (double)ab.frequency_hz / 1e6);
    else       snprintf(rhdr, sizeof(rhdr), "AIRBAND OFFLINE");
    draw_text_fit(fb, rx0 + 12, ry0 + 8, (rx1 - 36) - (rx0 + 12), rhdr,
                  ab_ok ? th->accent : th->red, PK_AA_S);

    if (ab_ok) {
        const float rssi_dbm = (float)ab.reference_rssi_dbm_x2 * 0.5f;
        const float sq_dbm   = (float)ab.squelch_open_dbm_x2 * 0.5f;
        int r_pct  = (int)lroundf((rssi_dbm + 140.0f) / 80.0f * 100.0f);
        int sq_pct = (int)lroundf((sq_dbm + 140.0f) / 80.0f * 100.0f);
        snprintf(v1, sizeof(v1), "%.1f dBm (R%u)", (double)rssi_dbm, (unsigned)ab.rf.rssi_raw);
        draw_hbar(fb, th, rx0 + 12, ry0 + 44, rx1 - 12, 18,
                  is_zh() ? "RSSI 信号" : "RSSI SIGNAL", v1,
                  r_pct, ab.squelch_open ? th->green : th->accent,
                  ab.squelch_open ? th->green : th->text,
                  ab.squelch_enabled ? sq_pct : -1, th->amber);

        snprintf(v1, sizeof(v1), "%u / 127", (unsigned)ab.rf.noise_raw);
        draw_hbar(fb, th, rx0 + 12, ry0 + 98, rx1 - 12, 14,
                  is_zh() ? "底噪 Noise" : "NOISE FLOOR", v1,
                  (int)((ab.rf.noise_raw * 100u) / 127u), th->amber, th->amber, -1, 0);

        snprintf(v1, sizeof(v1), "%u / 255", (unsigned)ab.rf.glitch_raw);
        draw_hbar(fb, th, rx0 + 12, ry0 + 146, rx1 - 12, 14,
                  is_zh() ? "干扰 Glitch" : "GLITCH", v1,
                  (int)((ab.rf.glitch_raw * 100u) / 255u), pk_rgb565(167, 139, 250), th->muted, -1, 0);

        int vu_pct = (int)lroundf(fminf(100.0f, (float)ab.audio_rms / 25000.0f));
        snprintf(v1, sizeof(v1), "AGC %+d dB", (int)ab.gain_db);
        draw_hbar(fb, th, rx0 + 12, ry0 + 194, rx1 - 12, 14,
                  is_zh() ? "音频电平 VU" : "AUDIO VU", v1,
                  vu_pct, th->accent, th->accent, -1, 0);

        const int rkw = (rx1 - rx0 - 30) / 2;
        snprintf(k1, sizeof(k1), "%s %.0f", ab.squelch_enabled ? (ab.squelch_open ? "OPEN" : "SQ") : "OFF", (double)sq_dbm);
        draw_kpi(fb, rx0 + 10, ry1 - 74, rx0 + 10 + rkw, ry1 - 10, th->surface2, th->border,
                 is_zh() ? "静噪" : "SQUELCH", k1, ab.scanning ? "SCANNING" : "FIXED",
                 th->muted, ab.squelch_open ? th->green : th->text, th->muted, PK_AA_S);

        snprintf(k1, sizeof(k1), "%u%% %s", (unsigned)ab.speaker_volume, ab.speaker_muted ? "MUTE" : "");
        snprintf(k2, sizeof(k2), "drop %lu", (unsigned long)ab.speaker_queue_drops);
        draw_kpi(fb, rx0 + 20 + rkw, ry1 - 74, rx1 - 10, ry1 - 10, th->surface2, th->border,
                 "SPK / I2S", k1, k2, th->muted, th->green, th->muted, PK_AA_S);
    } else {
        const char *m = is_zh() ? "BK4819 未就绪" : "BK4819 OFFLINE";
        int mw = pk_aa_text_width(m, PK_AA_S);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, (rx0 + rx1 - mw) / 2, (ry0 + ry1) / 2,
                   m, th->muted, PK_AA_S);
    }
}

/* ── Tab 3: Dedicated IMU & Barometer Diagnostics ─────────────────── */
static void render_tab_imu(uint16_t *fb, const pk_theme_t *th)
{
    pk_imu_sample_t imu = { 0 };
    const bool imu_ok = pk_imu_sample_get(&imu) && imu.valid;
    pk_baro_state_t baro = { 0 };
    pk_baro_get(&baro);

    /* Left Card: Live BNO085 Mini Horizon + Cal + Vib */
    const int lx0 = 10, lx1 = 336, ry0 = BODY_Y0, ry1 = BODY_Y1;
    pk_pfd_fill_round_rect(fb, lx0, ry0, lx1, ry1, 11, th->surface);
    pk_gfx_draw_round_rect_border(fb, lx0, ry0, lx1, ry1, 11, 1, th->border);
    draw_zoom_badge(fb, th, lx0, ry0, lx1, ry1, ZOOM_IMU_HORIZON);

    char hdr[32];
    snprintf(hdr, sizeof(hdr), "BNO085 · %s", imu_ok ? (pk_ui_cal_jammed() ? "JAM!" : "OK") : "OFF");
    draw_text_fit(fb, lx0 + 12, ry0 + 8, (lx1 - 36) - (lx0 + 12), hdr,
                  !imu_ok ? th->red : (pk_ui_cal_jammed() ? th->amber : th->green), PK_AA_S);

    draw_mini_horizon(fb, th, imu.roll_deg, imu.pitch_deg, imu.yaw_deg, imu_ok,
                      (lx0 + lx1) / 2, ry0 + 112, 70);

    char rpy[40];
    if (imu_ok) snprintf(rpy, sizeof(rpy), "R %+.1f   P %+.1f", (double)imu.roll_deg, (double)imu.pitch_deg);
    else        snprintf(rpy, sizeof(rpy), "---");
    int rw = pk_aa_text_width(rpy, PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, (lx0 + lx1 - rw) / 2, ry0 + 209, rpy, th->text, PK_AA_XS);

    /* 3-Segment Calibration Accuracy Meter */
    const int cal_y = ry0 + 236;
    char cv[16]; snprintf(cv, sizeof(cv), "%u / 3", imu_ok ? (unsigned)imu.accuracy : 0u);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, lx0 + 12, cal_y, is_zh() ? "校准等级" : "MAG CAL", th->muted, PK_AA_XS);
    int cvw = pk_aa_text_width(cv, PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, lx1 - 12 - cvw, cal_y, cv,
               (imu_ok && imu.accuracy >= 2) ? th->green : th->amber, PK_AA_XS);
    const int sw = (lx1 - lx0 - 24 - 12) / 3;
    for (int i = 0; i < 3; ++i) {
        int sx0 = lx0 + 12 + i * (sw + 6);
        bool lit = imu_ok && ((int)imu.accuracy > i);
        pk_pfd_fill_round_rect(fb, sx0, cal_y + 20, sx0 + sw, cal_y + 32, 4,
                               lit ? (imu.accuracy >= 2 ? th->green : th->amber) : th->deep);
    }

    /* Vibration Intensity Bar */
    char vv[20];
    int vp = imu_ok ? (int)((imu.vib_level * 100u) / 255u) : 0;
    snprintf(vv, sizeof(vv), "%u / 255", imu_ok ? (unsigned)imu.vib_level : 0u);
    draw_hbar(fb, th, lx0 + 12, ry1 - 54, lx1 - 12, 13, "VIB RMS", vv,
              vp, vp > 65 ? th->red : (vp > 35 ? th->amber : th->green), th->text, -1, 0);

    /* Right Card: BMP388 Altitude Trend + Bidirectional V/S + QNH/Temp */
    const int rx0 = 346, rx1 = PK_DISPLAY_W - 10;
    pk_pfd_fill_round_rect(fb, rx0, ry0, rx1, ry1, 11, th->surface);
    pk_gfx_draw_round_rect_border(fb, rx0, ry0, rx1, ry1, 11, 1, th->border);
    draw_zoom_badge(fb, th, rx0, ry0, rx1, ry1, ZOOM_BARO_TREND);

    char bhdr[40];
    if (baro.valid) snprintf(bhdr, sizeof(bhdr), "BMP388 · %.1f hPa", (double)baro.pressure_pa / 100.0);
    else            snprintf(bhdr, sizeof(bhdr), "BMP388 OFFLINE");
    draw_text_fit(fb, rx0 + 12, ry0 + 8, (rx1 - 36) - (rx0 + 12), bhdr,
                  baro.valid ? th->green : th->red, PK_AA_S);

    draw_sparkline(fb, th, &s_ring_baro_alt, rx0 + 10, ry0 + 34, rx1 - 10, ry0 + 214,
                   0, 0, 40, th->green, "ft", -1, 0, -1, 0);

    /* Center-Zero Bidirectional Vertical Speed Bar (-1500..+1500 fpm) */
    const int vs_y = ry0 + 224;
    char vs_s[24];
    snprintf(vs_s, sizeof(vs_s), "%+d fpm", baro.valid ? baro.vs_fpm : 0);
    int vsw = pk_aa_text_width(vs_s, PK_AA_XS);
    draw_text_clip(fb, rx0 + 12, vs_y, (rx1 - 12 - vsw) - (rx0 + 18),
                   is_zh() ? "升降率 V/S" : "VERT SPEED", th->muted, PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx1 - 12 - vsw, vs_y, vs_s, th->accent, PK_AA_XS);

    const int vx0 = rx0 + 12, vx1 = rx1 - 12, vy0 = vs_y + PK_AA_XS_H + 3, vy1 = vy0 + 14;
    const int vmid = (vx0 + vx1) / 2;
    pk_pfd_fill_round_rect(fb, vx0, vy0, vx1, vy1, 6, th->deep);
    pk_gfx_draw_round_rect_border(fb, vx0, vy0, vx1, vy1, 6, 1, th->border);
    if (baro.valid && baro.vs_fpm != 0) {
        int c_vs = baro.vs_fpm > 1500 ? 1500 : (baro.vs_fpm < -1500 ? -1500 : baro.vs_fpm);
        int span_px = (c_vs * ((vx1 - vx0) / 2 - 2)) / 1500;
        if (span_px > 0) pk_pfd_fill_round_rect(fb, vmid, vy0 + 1, vmid + span_px, vy1 - 1, 3, th->green);
        else             pk_pfd_fill_round_rect(fb, vmid + span_px, vy0 + 1, vmid, vy1 - 1, 3, th->amber);
    }
    pk_pfd_fill_rect(fb, vmid - 1, vy0 - 2, vmid + 1, vy1 + 2, th->muted);

    /* Bottom 3 Mini KPIs: ALT | QNH | TEMP */
    const int bkw = (rx1 - rx0 - 36) / 3;
    char b1[20], b2[20], b3[20];
    snprintf(b1, sizeof(b1), baro.valid ? "%d ft" : "---", baro.alt_ft);
    snprintf(b2, sizeof(b2), "%.1f", (double)pk_qnh_get());
    snprintf(b3, sizeof(b3), baro.valid ? "%.1f C" : "---", (double)baro.temp_c);
    draw_kpi(fb, rx0 + 10, ry1 - 74, rx0 + 10 + bkw, ry1 - 10, th->surface2, th->border,
             is_zh() ? "气压高" : "ALT", b1, "", th->muted, th->text, th->muted, PK_AA_S);
    draw_kpi(fb, rx0 + 18 + bkw, ry1 - 74, rx0 + 18 + 2 * bkw, ry1 - 10, th->surface2, th->border,
             "QNH hPa", b2, "", th->muted, th->accent, th->muted, PK_AA_S);
    draw_kpi(fb, rx0 + 26 + 2 * bkw, ry1 - 74, rx1 - 10, ry1 - 10, th->surface2, th->border,
             is_zh() ? "板温" : "TEMP", b3, "", th->muted, th->text, th->muted, PK_AA_S);
}

/* ── Tab 4: Dedicated System, Memory & SoC Thermal (No Battery!) ──── */
static void fmt_clock_short(char *buf, size_t cap)
{
    if (!pk_clock_is_synced()) { snprintf(buf, cap, "--"); return; }
    struct timeval tv;
    gettimeofday(&tv, NULL);
    time_t utc = tv.tv_sec, loc = tv.tv_sec + 8 * 3600;
    struct tm u, l;
    gmtime_r(&utc, &u);
    gmtime_r(&loc, &l);
    snprintf(buf, cap, "%02d:%02dZ · %02d:%02dL", u.tm_hour, u.tm_min, l.tm_hour, l.tm_min);
}

static void render_tab_sys(uint16_t *fb, const pk_theme_t *th)
{
    const int64_t now = esp_timer_get_time();

    /* Left Card: Internal DMA RAM + PSRAM + Uptime/Reset/BLE/Clock */
    const int lx0 = 10, lx1 = 446, ry0 = BODY_Y0, ry1 = BODY_Y1;
    pk_pfd_fill_round_rect(fb, lx0, ry0, lx1, ry1, 11, th->surface);
    pk_gfx_draw_round_rect_border(fb, lx0, ry0, lx1, ry1, 11, 1, th->border);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, lx0 + 12, ry0 + 9,
               is_zh() ? "内存与系统 (ESP32-P4)" : "MEMORY & SYSTEM (ESP32-P4)", th->text, PK_AA_S);

    const size_t int_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    const size_t int_tot  = heap_caps_get_total_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    const size_t int_max  = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    const int int_used_pct = int_tot ? (int)(((int_tot - int_free) * 100u) / int_tot) : 0;
    const int int_blk_pct  = int_free ? (int)((int_max * 100u) / int_free) : 0;

    char v[48];
    snprintf(v, sizeof(v), "%uK free (max %uK)", (unsigned)(int_free / 1024u), (unsigned)(int_max / 1024u));
    uint16_t icol = (int_free < 50u * 1024u) ? th->red : (int_free < 90u * 1024u ? th->amber : th->accent);
    draw_hbar(fb, th, lx0 + 12, ry0 + 38, lx1 - 12, 16, "DMA RAM", v,
              int_used_pct, icol, icol, -1, 0);
    snprintf(v, sizeof(v), "%d%% %s  |  %u KB total", int_blk_pct,
             is_zh() ? "连续块" : "contig", (unsigned)(int_tot / 1024u));
    draw_text_clip(fb, lx0 + 12, ry0 + 78, lx1 - lx0 - 24, v, th->muted, PK_AA_XS);

    const size_t ps_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    const size_t ps_tot  = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
    const size_t ps_max  = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
    const int ps_used_pct = ps_tot ? (int)(((ps_tot - ps_free) * 100u) / ps_tot) : 0;
    snprintf(v, sizeof(v), "%.1f / %.0f MB free", (double)ps_free / (1024.0 * 1024.0),
             (double)ps_tot / (1024.0 * 1024.0));
    draw_hbar(fb, th, lx0 + 12, ry0 + 104, lx1 - 12, 16, "PSRAM", v,
              ps_used_pct, th->green, th->green, -1, 0);
    snprintf(v, sizeof(v), "max %.1f MB  |  %d%% used",
             (double)ps_max / (1024.0 * 1024.0), ps_used_pct);
    draw_text_clip(fb, lx0 + 12, ry0 + 144, lx1 - lx0 - 24, v, th->muted, PK_AA_XS);

    /* Bottom 2x2 System KPI Grid */
    const int gw2 = (lx1 - lx0 - 30) / 2;
    const int gy0 = ry0 + 174, gh2 = 88;

    const uint32_t sec = (uint32_t)(now / 1000000LL);
    char up[24];
    if (sec < 3600u) snprintf(up, sizeof(up), "%lum %lus", (unsigned long)(sec / 60u), (unsigned long)(sec % 60u));
    else             snprintf(up, sizeof(up), "%luh %lum", (unsigned long)(sec / 3600u), (unsigned long)((sec % 3600u) / 60u));
    const esp_reset_reason_t rr = esp_reset_reason();
    const bool bad_rst = (rr == ESP_RST_PANIC || rr == ESP_RST_BROWNOUT || rr == ESP_RST_WDT || rr == ESP_RST_TASK_WDT);
    draw_kpi(fb, lx0 + 10, gy0, lx0 + 10 + gw2, gy0 + gh2, th->surface2,
             bad_rst ? th->amber : th->border,
             is_zh() ? "运行时间 / 复位" : "UPTIME / RESET", up,
             rr == ESP_RST_POWERON ? "POWER-ON" : (rr == ESP_RST_SW ? "SW RESET" : "CHECK RST"),
             th->muted, th->text, bad_rst ? th->amber : th->green, PK_AA_M);

    const bool bconn = ble_gatt_is_connected();
    const bool badv  = ble_gatt_is_advertising();
    draw_kpi(fb, lx0 + 20 + gw2, gy0, lx1 - 10, gy0 + gh2, th->surface2,
             bconn ? th->green : th->border,
             "BLE GATT", bconn ? "CONNECTED" : (badv ? "ADV" : "IDLE"),
             pk_ble_device_name(), th->muted,
             bconn ? th->green : (badv ? th->accent : th->red), th->muted, PK_AA_S);

    char clk[32];
    fmt_clock_short(clk, sizeof(clk));
    draw_kpi(fb, lx0 + 10, gy0 + gh2 + 10, lx1 - 10, ry1 - 10, th->surface2, th->border,
             is_zh() ? "系统时钟" : "SYSTEM CLOCK", clk, pk_clock_source(),
             th->muted, pk_clock_is_synced() ? th->green : th->amber, th->muted, PK_AA_S);

    /* Right Card: ESP32-P4 SoC Thermal Curve + Gauge (Tap-to-Zoom!) */
    const int rx0 = 456, rx1 = PK_DISPLAY_W - 10;
    pk_pfd_fill_round_rect(fb, rx0, ry0, rx1, ry1, 11, th->surface);
    pk_gfx_draw_round_rect_border(fb, rx0, ry0, rx1, ry1, 11, 1, th->border);
    draw_zoom_badge(fb, th, rx0, ry0, rx1, ry1, ZOOM_SOC_TEMP);

    int tc = 0;
    const bool over = pk_soc_temp_get(&tc);
    const uint16_t tcol = (over || tc >= 85) ? th->red : (tc >= 75 ? th->amber : th->green);
    char thdr[32];
    snprintf(thdr, sizeof(thdr), "SoC %d C", tc);
    draw_text_fit(fb, rx0 + 12, ry0 + 8, (rx1 - 36) - (rx0 + 12),
                  is_zh() ? "芯片温度" : "SoC THERMAL", th->text, PK_AA_S);
    draw_text_fit(fb, rx0 + 12, ry0 + 34, (rx1 - 12) - (rx0 + 12), thdr, tcol, PK_AA_L);

    draw_sparkline(fb, th, &s_ring_soc_temp, rx0 + 10, ry0 + 76, rx1 - 10, ry1 - 66,
                   30, 100, 70, tcol, "C", 75, th->amber, 85, th->red);

    char zlbl[24];
    snprintf(zlbl, sizeof(zlbl), "%d / 100 C", tc);
    draw_hbar(fb, th, rx0 + 12, ry1 - 54, rx1 - 12, 14,
              "75C / 85C LIMIT", zlbl, tc, tcol, tcol, 85, th->red);
}

/* ── Tab 5: Dedicated Storage, Aero DB & Window Grid ──────────────── */
static void render_tab_stor(uint16_t *fb, const pk_theme_t *th)
{
    /* Top Card: MicroSD Capacity Bar */
    const int ty0 = BODY_Y0, ty1 = ty0 + 66;
    pk_pfd_fill_round_rect(fb, 10, ty0, PK_DISPLAY_W - 10, ty1, 11, th->surface);
    pk_gfx_draw_round_rect_border(fb, 10, ty0, PK_DISPLAY_W - 10, ty1, 11, 1, th->border);

    uint64_t tot = 0, free_b = 0;
    if (pk_sdcard_is_mounted() && pk_sdcard_info(&tot, &free_b) && tot > 0) {
        double used_gb = (double)(tot - free_b) / (1024.0 * 1024.0 * 1024.0);
        double tot_gb  = (double)tot / (1024.0 * 1024.0 * 1024.0);
        int pct = (int)(((tot - free_b) * 100u) / tot);
        char sv[48];
        snprintf(sv, sizeof(sv), "%.1f / %.1f GB (%d%%)", used_gb, tot_gb, pct);
        uint16_t sc = (pct >= 90) ? th->red : (pct >= 75 ? th->amber : th->green);
        draw_hbar(fb, th, 22, ty0 + 10, PK_DISPLAY_W - 22, 18,
                  is_zh() ? "MicroSD 存储容量" : "MicroSD STORAGE", sv, pct, sc, sc, 90, th->red);
    } else {
        draw_hbar(fb, th, 22, ty0 + 10, PK_DISPLAY_W - 22, 18,
                  "MicroSD", is_zh() ? "未插卡" : "NO CARD", 0, th->red, th->red, -1, 0);
    }

    /* Bottom Left: Aero DB Visual Breakdown Bars */
    const int by0 = ty1 + 10, by1 = BODY_Y1;
    const int lx0 = 10, lx1 = 394;
    pk_pfd_fill_round_rect(fb, lx0, by0, lx1, by1, 11, th->surface);
    pk_gfx_draw_round_rect_border(fb, lx0, by0, lx1, by1, 11, 1, th->border);

    pk_aero_db_status_t adb = { 0 };
    pk_aero_db_status_get(&adb);
    char ahdr[44];
    if (adb.state == PK_AERO_DB_READY) snprintf(ahdr, sizeof(ahdr), "AERO DB · %s v%u", adb.cycle, (unsigned)adb.version);
    else                               snprintf(ahdr, sizeof(ahdr), "AERO DB OFFLINE");
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, lx0 + 12, by0 + 10, ahdr,
               adb.state == PK_AERO_DB_READY ? th->green : th->amber, PK_AA_S);

    const uint32_t max_cnt = fmaxf(1.0f, fmaxf((float)adb.n_fixes, fmaxf((float)adb.n_airports, 10000.0f)));
    const struct { const char *l; uint32_t n; uint16_t c; } rows[5] = {
        { is_zh() ? "机场 Airports" : "Airports", adb.n_airports,  th->accent },
        { is_zh() ? "导航台 Navaids" : "Navaids", adb.n_navaids,   th->green },
        { is_zh() ? "航路点 Fixes" : "Fixes",     adb.n_fixes,     pk_rgb565(167, 139, 250) },
        { "Airspaces",                            adb.n_airspaces, th->amber },
        { "Airways",                              adb.n_airways,   th->muted },
    };
    for (int i = 0; i < 5; ++i) {
        char nv[16];
        snprintf(nv, sizeof(nv), "%lu", (unsigned long)rows[i].n);
        int p = (int)lroundf(fminf(100.0f, (float)rows[i].n / (float)max_cnt * 100.0f));
        if (rows[i].n > 0 && p < 6) p = 6;
        draw_hbar(fb, th, lx0 + 12, by0 + 44 + i * 48, lx1 - 12, 12,
                  rows[i].l, nv, p, rows[i].c, rows[i].c, -1, 0);
    }

    /* Bottom Right: Streaming Aero Window 8-Cell Grid + Flight Recorder */
    const int rx0 = 404, rx1 = PK_DISPLAY_W - 10;
    pk_pfd_fill_round_rect(fb, rx0, by0, rx1, by1, 11, th->surface);
    pk_gfx_draw_round_rect_border(fb, rx0, by0, rx1, by1, 11, 1, th->border);

    pk_win_status_t w = { 0 };
    pk_win_status_get(&w);
    char whdr[40];
    snprintf(whdr, sizeof(whdr), "%s · %u/%u", is_zh() ? "航图缓存" : "AERO WIN",
             (unsigned)w.n_ready, (unsigned)(w.win_cells ? w.win_cells : 8u));
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx0 + 12, by0 + 10, whdr,
               (w.open && w.n_ready > 0) ? th->green : th->muted, PK_AA_S);

    /* 8-Cell Visual Status Grid */
    const int cells = (w.win_cells > 0 && w.win_cells <= 8) ? (int)w.win_cells : 8;
    const int cgap = 5;
    const int cw = ((rx1 - rx0 - 24) - (cells - 1) * cgap) / cells;
    for (int i = 0; i < cells; ++i) {
        int cx0 = rx0 + 12 + i * (cw + cgap);
        bool ready = (w.open && i < (int)w.n_ready);
        char cl[8]; snprintf(cl, sizeof(cl), "C%d", i + 1);
        draw_pill(fb, cx0, by0 + 42, cx0 + cw, by0 + 72, 6,
                  ready ? th->green_bg : th->deep,
                  ready ? th->green : th->border,
                  cl, ready ? th->green : th->muted, PK_AA_XS);
    }

    /* Window Memory & Load Time Cards */
    const int wkw = (rx1 - rx0 - 30) / 2;
    char w1[28], w2[28];
    snprintf(w1, sizeof(w1), "%lu KB", (unsigned long)(w.bytes / 1024u));
    snprintf(w2, sizeof(w2), "%lu apt / %lu nav", (unsigned long)w.n_apt, (unsigned long)w.n_nav);
    draw_kpi(fb, rx0 + 10, by0 + 80, rx0 + 10 + wkw, by0 + 162, th->surface2, th->border,
             is_zh() ? "缓存容量" : "WIN RAM", w1, w2, th->muted, th->accent, th->muted, PK_AA_M);

    snprintf(w1, sizeof(w1), "%.1f ms", (double)w.last_load_us / 1000.0);
    snprintf(w2, sizeof(w2), "ev %lu · fail %lu", (unsigned long)w.evicts, (unsigned long)w.load_fail);
    draw_kpi(fb, rx0 + 20 + wkw, by0 + 80, rx1 - 10, by0 + 162, th->surface2, th->border,
             is_zh() ? "加载耗时" : "LOAD TIME", w1, w2, th->muted,
             w.load_fail ? th->red : th->green, th->muted, PK_AA_M);

    /* Flight Recorder Sink Health Bar */
    uint32_t wr = 0, dr = 0;
    const bool has_rec = record_sink_file_stats(&wr, &dr);
    const char *tgt = record_sink_file_uses_sd() ? "SD" : "FLASH";
    char rv[40];
    if (has_rec) snprintf(rv, sizeof(rv), "%s · wr %lu · drop %lu", tgt, (unsigned long)wr, (unsigned long)dr);
    else         snprintf(rv, sizeof(rv), "IDLE");
    int r_ok_pct = !has_rec ? 0 : (dr == 0 ? 100 : (wr ? (int)((wr * 100u) / (wr + dr)) : 0));
    draw_hbar(fb, th, rx0 + 12, by1 - 58, rx1 - 12, 16,
              is_zh() ? "飞行日志" : "FLIGHT LOG", rv, r_ok_pct,
              dr ? th->amber : th->green, dr ? th->amber : th->green, -1, 0);
}

/* ── Universal Fullscreen Tap-to-Zoom Overlay (Tap Anywhere to Close) */
static void render_zoom_modal(uint16_t *fb, const pk_theme_t *th)
{
    const int mx0 = 10, my0 = DIAG_TOP + 6, mx1 = PK_DISPLAY_W - 10, my1 = PK_DISPLAY_H - 10;
    pk_pfd_fill_round_rect(fb, mx0, my0, mx1, my1, 14, th->surface);
    pk_gfx_draw_round_rect_border(fb, mx0, my0, mx1, my1, 14, 2, th->accent);

    /* Tap anywhere below topbar to dismiss */
    add_hit(0, DIAG_TOP, PK_DISPLAY_W, PK_DISPLAY_H, ACT_ZOOM_CLOSE, 0);

    const char *title = "DIAGNOSTICS";
    switch (s_zoom) {
    case ZOOM_PWR_CURVE:   title = is_zh() ? "电池充放电图表 · 全屏放大" : "BATTERY CURVE · FULLSCREEN"; break;
    case ZOOM_GNSS_SNR:    title = is_zh() ? "卫星信号 SNR · 全屏放大" : "GNSS SNR SPECTRUM · FULLSCREEN"; break;
    case ZOOM_RF_1090:
        if (s_rf_chan == 0) title = is_zh() ? "1090ES 收包与信号 · 全屏放大" : "1090ES RX & SIGNAL · FULLSCREEN";
        else                title = is_zh() ? "978 UAT 收包与信号 · 全屏放大" : "978 UAT RX & SIGNAL · FULLSCREEN";
        break;
    case ZOOM_RF_AIRBAND:  title = is_zh() ? "航空频段信号 · 全屏放大" : "AIRBAND SIGNAL · FULLSCREEN"; break;
    case ZOOM_IMU_HORIZON: title = is_zh() ? "BNO085 姿态 · 全屏放大" : "BNO085 ATTITUDE · FULLSCREEN"; break;
    case ZOOM_BARO_TREND:  title = is_zh() ? "BMP388 气压高 · 全屏放大" : "BMP388 BARO TREND · FULLSCREEN"; break;
    case ZOOM_SOC_TEMP:    title = is_zh() ? "ESP32-P4 温度 · 全屏放大" : "ESP32-P4 THERMAL · FULLSCREEN"; break;
    default: break;
    }
    int title_max_x = mx1 - 134;
    if (s_zoom == ZOOM_RF_1090) {
        const int sw_x1 = mx1 - 136;
        const int sw_x0 = sw_x1 - 116;
        const int sw_mid = (sw_x0 + sw_x1) / 2;
        title_max_x = sw_x0 - 10;
        draw_pill(fb, sw_x0, my0 + 8, sw_mid - 2, my0 + 38, 8,
                  s_rf_chan == 0 ? th->accent_bg : th->deep,
                  s_rf_chan == 0 ? th->accent : th->border,
                  "1090", s_rf_chan == 0 ? th->accent : th->muted, PK_AA_S);
        add_hit(sw_x0 - 2, my0 + 6, sw_mid, my0 + 40, ACT_RF_CHAN, 0);
        draw_pill(fb, sw_mid + 2, my0 + 8, sw_x1, my0 + 38, 8,
                  s_rf_chan == 1 ? th->accent_bg : th->deep,
                  s_rf_chan == 1 ? th->accent : th->border,
                  "978", s_rf_chan == 1 ? th->accent : th->muted, PK_AA_S);
        add_hit(sw_mid, my0 + 6, sw_x1 + 2, my0 + 40, ACT_RF_CHAN, 1);
    }
    draw_text_fit(fb, mx0 + 16, my0 + 11, title_max_x - (mx0 + 16), title, th->text, PK_AA_M);
    draw_pill(fb, mx1 - 126, my0 + 8, mx1 - 12, my0 + 38, 9,
              th->surface2, th->border, is_zh() ? "点击关闭" : "TAP CLOSE", th->accent, PK_AA_S);

    const int cx0 = mx0 + 12, cy0 = my0 + 46, cx1 = mx1 - 12, cy1 = my1 - 12;

    if (s_zoom == ZOOM_PWR_CURVE) {
        const size_t n = power_history_snapshot(s_batt_buf, POWER_HISTORY_CAP);
        const power_history_summary_t sum = power_history_summarize(s_batt_buf, n);
        draw_battery_curve(fb, th, s_batt_buf, n, &sum, cx0, cy0, cx1, cy1, true);
    } else if (s_zoom == ZOOM_GNSS_SNR) {
        pk_gps_state_t gps = { 0 };
        pk_gps_get(&gps);
        draw_gnss_snr_chart(fb, th, &gps, cx0, cy0, cx1, cy1, true);
    } else if (s_zoom == ZOOM_RF_1090) {
        pk_adsb_link_stats_t rps = { 0 };
        const bool rf_ok = (pk_adsb_link_state_get(&rps) == PK_ADSB_LINK_LINKED);
        uint32_t rp_h[ADSB_LINK_HEALTH_FIELDS] = { 0 };
        const int n_rp = pk_adsb_rp_health(rp_h);
        const int chart_y1 = cy1 - 44;

        /* Bottom raw telemetry bar for bench/RF inspection */
        pk_pfd_fill_round_rect(fb, cx0, chart_y1 + 6, cx1, cy1, 8, th->surface2);
        pk_gfx_draw_round_rect_border(fb, cx0, chart_y1 + 6, cx1, cy1, 8, 1, th->border);
        char info[144];
        if (s_rf_chan == 0) {
            draw_rf_dual_chart(fb, th, cx0, cy0, cx1, chart_y1, rf_ok, true,
                               &s_ring_rf1090, &s_ring_rf1090_peak_dbm, &s_ring_rf1090_floor_dbm,
                               "msg/s", "Peak", "Floor");
            pk_rf_v5_status_t rfv5 = { 0 };
            pk_adsb_rf_v5_status_get(&rfv5);
            const bool v5_gk = rfv5.supported && rfv5.state_known;
            const bool g1090_on = v5_gk && ((rfv5.state.gain_bits & 0x02u) != 0u);
            const char *g_tag = v5_gk ? (g1090_on ? "AMP" : "BYP") : "DET";
            const int pkt_mv = pk_adsb_1090_pkt_rssi_mv();
            if (n_rp >= 21 &&
                rp_h[ADSB_LINK_HEALTH_IDX_1090_RSSI_MV] != ADSB_LINK_1090_RSSI_NO_SAMPLE &&
                rp_h[ADSB_LINK_HEALTH_IDX_1090_NOISE_MV] != ADSB_LINK_1090_RSSI_NO_SAMPLE) {
                const uint32_t pk_mv = rp_h[ADSB_LINK_HEALTH_IDX_1090_RSSI_MV];
                const uint32_t fl_mv = rp_h[ADSB_LINK_HEALTH_IDX_1090_NOISE_MV];
                const int pk_dbm = pk_adsb_1090_antenna_dbm(pk_mv, rfv5.supported, v5_gk, g1090_on);
                const int fl_dbm = pk_adsb_1090_antenna_dbm(fl_mv, rfv5.supported, v5_gk, g1090_on);
                const int lift_mv = (pk_mv >= fl_mv) ? (int)(pk_mv - fl_mv) : 0;
                if (pkt_mv >= 0) {
                    const int pkt_dbm = pk_adsb_1090_antenna_dbm((uint32_t)pkt_mv, rfv5.supported, v5_gk, g1090_on);
                    snprintf(info, sizeof(info),
                             "Pk %ddBm (%lumV) · Fl %ddBm (%lumV) · +%ddB · Pkt %ddBm · %s · TL %lu",
                             pk_dbm, (unsigned long)pk_mv,
                             fl_dbm, (unsigned long)fl_mv,
                             (lift_mv + 9) / 18, pkt_dbm, g_tag,
                             (unsigned long)rp_h[ADSB_LINK_HEALTH_IDX_THRESHOLD]);
                } else {
                    snprintf(info, sizeof(info),
                             "Pk %ddBm (%lumV) · Fl %ddBm (%lumV) · +%ddB · %s · TL %lu",
                             pk_dbm, (unsigned long)pk_mv,
                             fl_dbm, (unsigned long)fl_mv,
                             (lift_mv + 9) / 18, g_tag,
                             (unsigned long)rp_h[ADSB_LINK_HEALTH_IDX_THRESHOLD]);
                }
            } else if (n_rp >= 20 && rp_h[ADSB_LINK_HEALTH_IDX_1090_RSSI_MV] != ADSB_LINK_1090_RSSI_NO_SAMPLE) {
                const uint32_t pk_mv = rp_h[ADSB_LINK_HEALTH_IDX_1090_RSSI_MV];
                const int pk_dbm = pk_adsb_1090_antenna_dbm(pk_mv, rfv5.supported, v5_gk, g1090_on);
                snprintf(info, sizeof(info), "Peak %ddBm (%lumV) · Floor N/A · %s · TL %lu",
                         pk_dbm, (unsigned long)pk_mv, g_tag,
                         (unsigned long)rp_h[ADSB_LINK_HEALTH_IDX_THRESHOLD]);
            } else {
                snprintf(info, sizeof(info), "1090 RF telemetry unavailable");
            }
        } else {
            const bool uat_active = n_rp >= 14 &&
                                    ((rp_h[ADSB_LINK_HEALTH_IDX_UAT_RF_FLAGS] & ADSB_LINK_UAT_RF_ACTIVE) != 0u);
            draw_rf_dual_chart(fb, th, cx0, cy0, cx1, chart_y1, rf_ok && uat_active, true,
                               &s_ring_uat_frm, &s_ring_uat_pkt_dbm, &s_ring_uat_nf_dbm,
                               "frm/s", "Pkt", "NF");
            pk_rf_v5_status_t rfv5 = { 0 };
            pk_adsb_rf_v5_status_get(&rfv5);
            const bool v5_g_known = rfv5.supported && rfv5.state_known;
            const bool uat_gain_on = v5_g_known && ((rfv5.state.gain_bits & 0x04u) != 0u);
            const bool nf_ok = n_rp >= 15 &&
                               ((rp_h[ADSB_LINK_HEALTH_IDX_UAT_RF_FLAGS] & ADSB_LINK_UAT_RF_RSSI_VALID) != 0u);
            int pkt_dbm = 0;
            const bool have_pkt = pk_adsb_uat_pkt_rssi_dbm(&pkt_dbm);
            if (nf_ok) {
                const int8_t chip_dbm = (int8_t)(uint8_t)(rp_h[ADSB_LINK_HEALTH_IDX_UAT_IDLE_RSSI] & 0xFFu);
                const int ant_nf = pk_adsb_978_antenna_dbm(chip_dbm, rfv5.supported, v5_g_known, uat_gain_on);
                char pkt_s[20];
                if (have_pkt) snprintf(pkt_s, sizeof(pkt_s), "%ddBm", pkt_dbm);
                else          snprintf(pkt_s, sizeof(pkt_s), "---");
                const uint32_t pok  = n_rp >= 19 ? rp_h[ADSB_LINK_HEALTH_IDX_UAT_PROBE_OK] : 0u;
                const uint32_t perr = n_rp >= 19 ? rp_h[ADSB_LINK_HEALTH_IDX_UAT_PROBE_ERRORS] : 0u;
                const uint32_t rini = n_rp >= 19 ? rp_h[ADSB_LINK_HEALTH_IDX_UAT_RF_REINITS] : 0u;
                snprintf(info, sizeof(info),
                         "NF %ddBm (chip %d) · Pkt %s · %s · Probe %lu/%lu · Re %lu · 0x%lx",
                         ant_nf, (int)chip_dbm, pkt_s,
                         v5_g_known ? (uat_gain_on ? "AMP" : "BYP") : "RF",
                         (unsigned long)pok, (unsigned long)perr, (unsigned long)rini,
                         (unsigned long)rp_h[ADSB_LINK_HEALTH_IDX_UAT_RF_FLAGS]);
            } else {
                snprintf(info, sizeof(info), "978 UAT RF telemetry %s (flags 0x%lx)",
                         uat_active ? "warming up" : "offline",
                         (unsigned long)(n_rp >= 14 ? rp_h[ADSB_LINK_HEALTH_IDX_UAT_RF_FLAGS] : 0u));
            }
        }
        draw_text_fit(fb, cx0 + 10, chart_y1 + 14, (cx1 - cx0) - 20, info, th->text, PK_AA_S);
    } else if (s_zoom == ZOOM_RF_AIRBAND) {
        pk_airband_state_t ab = { 0 };
        if (pk_airband_get(&ab) && ab.online) {
            char v[40];
            const float rssi_dbm = (float)ab.reference_rssi_dbm_x2 * 0.5f;
            const float sq_dbm   = (float)ab.squelch_open_dbm_x2 * 0.5f;
            int r_pct  = (int)lroundf((rssi_dbm + 140.0f) / 80.0f * 100.0f);
            int sq_pct = (int)lroundf((sq_dbm + 140.0f) / 80.0f * 100.0f);
            snprintf(v, sizeof(v), "%.3f MHz  |  %.1f dBm (SQ %.0f)",
                     (double)ab.frequency_hz / 1e6, (double)rssi_dbm, (double)sq_dbm);
            draw_hbar(fb, th, cx0 + 10, cy0 + 14, cx1 - 10, 32, "RSSI SIGNAL", v,
                      r_pct, ab.squelch_open ? th->green : th->accent, th->text,
                      ab.squelch_enabled ? sq_pct : -1, th->amber);
            snprintf(v, sizeof(v), "%u / 127", (unsigned)ab.rf.noise_raw);
            draw_hbar(fb, th, cx0 + 10, cy0 + 96, cx1 - 10, 32, "NOISE FLOOR", v,
                      (int)((ab.rf.noise_raw * 100u) / 127u), th->amber, th->amber, -1, 0);
            snprintf(v, sizeof(v), "%u / 255", (unsigned)ab.rf.glitch_raw);
            draw_hbar(fb, th, cx0 + 10, cy0 + 178, cx1 - 10, 32, "GLITCH", v,
                      (int)((ab.rf.glitch_raw * 100u) / 255u), pk_rgb565(167, 139, 250), th->text, -1, 0);
            int vu_pct = (int)lroundf(fminf(100.0f, (float)ab.audio_rms / 25000.0f));
            snprintf(v, sizeof(v), "RMS %lu  |  AGC %+d dB", (unsigned long)ab.audio_rms, (int)ab.gain_db);
            draw_hbar(fb, th, cx0 + 10, cy0 + 260, cx1 - 10, 32, "PCM16 AUDIO VU", v,
                      vu_pct, th->accent, th->accent, -1, 0);
        }
    } else if (s_zoom == ZOOM_IMU_HORIZON) {
        pk_imu_sample_t imu = { 0 };
        const bool ok = pk_imu_sample_get(&imu) && imu.valid;
        draw_mini_horizon(fb, th, imu.roll_deg, imu.pitch_deg, imu.yaw_deg, ok,
                          cx0 + 210, (cy0 + cy1) / 2 - 6, 138);
        const int rx0 = cx0 + 420;
        char b1[24], b2[24], b3[24];
        snprintf(b1, sizeof(b1), ok ? "%+.1f deg" : "---", (double)imu.roll_deg);
        snprintf(b2, sizeof(b2), ok ? "%+.1f deg" : "---", (double)imu.pitch_deg);
        snprintf(b3, sizeof(b3), ok ? "%03d deg" : "---", ((int)lroundf(imu.yaw_deg) % 360 + 360) % 360);
        draw_kpi(fb, rx0, cy0 + 8,   cx1, cy0 + 96,  th->surface2, th->border, "ROLL",  b1, "", th->muted, th->accent, th->muted, PK_AA_L);
        draw_kpi(fb, rx0, cy0 + 108, cx1, cy0 + 196, th->surface2, th->border, "PITCH", b2, "", th->muted, th->green,  th->muted, PK_AA_L);
        draw_kpi(fb, rx0, cy0 + 208, cx1, cy0 + 296, th->surface2, th->border, "YAW / CAL", b3,
                 ok ? (imu.accuracy >= 2 ? "CAL OK" : "CAL LOW") : "OFFLINE",
                 th->muted, th->text, (ok && imu.accuracy >= 2) ? th->green : th->amber, PK_AA_L);
    } else if (s_zoom == ZOOM_BARO_TREND) {
        draw_sparkline(fb, th, &s_ring_baro_alt, cx0, cy0, cx1, cy1,
                       0, 0, 40, th->green, "ft", -1, 0, -1, 0);
    } else if (s_zoom == ZOOM_SOC_TEMP) {
        int tc = 0;
        const bool over = pk_soc_temp_get(&tc);
        uint16_t tcol = (over || tc >= 85) ? th->red : (tc >= 75 ? th->amber : th->green);
        draw_sparkline(fb, th, &s_ring_soc_temp, cx0, cy0, cx1, cy1,
                       30, 100, 70, tcol, "C", 75, th->amber, 85, th->red);
    }
}

/* ── Main V5 Diagnostics Render Entry ─────────────────────────────── */
void pk_diag_v5_render(uint16_t *fb)
{
    s_n_hits = 0;
    const int64_t now = esp_timer_get_time();
    pk_diag_v5_tick(now);

    const pk_theme_t th = pk_ui_theme_current();
    pk_pfd_fill_rect(fb, 0, DIAG_TOP, PK_DISPLAY_W, PK_DISPLAY_H, th.bg);

    if (s_zoom != ZOOM_NONE) {
        render_zoom_modal(fb, &th);
        return;
    }

    /* Live health status dot for each of the 6 independent subsystems */
    sy6970_diag_t sy = { 0 };
    const bool sy_ok = sy6970_live(&sy);
    const bool ntc_bad = sy_ok && (sy.st.ntc_fault == 5u || sy.st.ntc_fault == 6u);
    const uint16_t dot_pwr = (!sy_ok || ntc_bad) ? th.red : (sy.st.ntc_fault ? th.amber : th.green);

    pk_gps_state_t gps = { 0 };
    pk_gps_get(&gps);
    const bool gps_fresh = gps.have_fix && (now - gps.updated_us) < GPS_FRESH_US;
    const uint16_t dot_gnss = (gps.last_nmea_us == 0) ? th.red : (gps_fresh ? th.green : th.amber);

    pk_adsb_link_stats_t rps = { 0 };
    const pk_adsb_link_state_t rpl = pk_adsb_link_state_get(&rps);
    const uint16_t dot_rf = (rpl == PK_ADSB_LINK_LINKED) ? th.green
                          : (rpl == PK_ADSB_LINK_NO_LINK ? th.red : th.amber);

    pk_imu_sample_t imu = { 0 };
    const bool imu_ok = pk_imu_sample_get(&imu) && imu.valid;
    pk_baro_state_t baro = { 0 };
    pk_baro_get(&baro);
    const uint16_t dot_imu = (!imu_ok || !baro.valid) ? th.red
                           : (imu.accuracy >= 2 && !pk_ui_cal_jammed() ? th.green : th.amber);

    int tc = 0;
    const bool over_t = pk_soc_temp_get(&tc);
    const size_t int_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    const uint16_t dot_sys = (over_t || tc >= 85 || int_free < 50u * 1024u) ? th.red
                           : (tc >= 75 ? th.amber : th.green);

    const uint16_t dot_stor = pk_sdcard_is_mounted() ? th.green : th.amber;

    const uint16_t dots[DTAB_COUNT] = { dot_pwr, dot_gnss, dot_rf, dot_imu, dot_sys, dot_stor };
    static const char *const kZh[DTAB_COUNT] = { "电源", "GNSS", "射频", "姿态气压", "系统内存", "存储航图" };
    static const char *const kEn[DTAB_COUNT] = { "POWER", "GNSS", "RF", "IMU", "SYS", "STOR" };

    /* Top 6-Capsule Navigation Strip */
    const int gap = 6;
    const int tw = ((PK_DISPLAY_W - 20) - (DTAB_COUNT - 1) * gap) / DTAB_COUNT;
    for (int i = 0; i < DTAB_COUNT; ++i) {
        int tx0 = 10 + i * (tw + gap);
        int tx1 = (i == DTAB_COUNT - 1) ? (PK_DISPLAY_W - 10) : (tx0 + tw);
        bool on = (s_tab == i);
        pk_pfd_fill_round_rect(fb, tx0, NAV_Y0, tx1, NAV_Y1, 9, on ? th.accent_bg : th.surface);
        pk_gfx_draw_round_rect_border(fb, tx0, NAV_Y0, tx1, NAV_Y1, 9, 1, on ? th.accent : th.border);
        /* Status dot + centered label */
        const char *lbl = is_zh() ? kZh[i] : kEn[i];
        const int lw = pk_aa_text_width(lbl, PK_AA_S);
        const int tot_w = 13 + lw;
        const int sx = tx0 + ((tx1 - tx0) - tot_w) / 2;
        pk_pfd_fill_round_rect(fb, sx, NAV_Y0 + 13, sx + 8, NAV_Y0 + 21, 4, dots[i]);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, sx + 13,
                   NAV_Y0 + (NAV_Y1 - NAV_Y0 - PK_AA_S_H) / 2,
                   lbl, on ? th.accent : th.text, PK_AA_S);
        add_hit(tx0, NAV_Y0 - 2, tx1, NAV_Y1 + 2, ACT_TAB, i);
    }

    switch (s_tab) {
    case DTAB_POWER: render_tab_power(fb, &th); break;
    case DTAB_GNSS:  render_tab_gnss(fb, &th);  break;
    case DTAB_RF:    render_tab_rf(fb, &th);    break;
    case DTAB_IMU:   render_tab_imu(fb, &th);   break;
    case DTAB_SYS:   render_tab_sys(fb, &th);   break;
    default:         render_tab_stor(fb, &th);  break;
    }
}

bool pk_diag_v5_touch(int x, int y)
{
    if (y < DIAG_TOP) return false;
    for (int i = s_n_hits - 1; i >= 0; --i) {
        const hit_t *h = &s_hits[i];
        if (x < h->x0 || x >= h->x1 || y < h->y0 || y >= h->y1) continue;
        switch (h->act) {
        case ACT_TAB:
            s_tab = h->arg;
            s_zoom = ZOOM_NONE;
            return true;
        case ACT_ZOOM_OPEN:
            s_zoom = (diag_zoom_t)h->arg;
            return true;
        case ACT_ZOOM_CLOSE:
            s_zoom = ZOOM_NONE;
            return true;
        case ACT_RF_CHAN:
            s_rf_chan = h->arg;
            return true;
        default:
            break;
        }
    }
    return true;
}

void pk_diag_v5_select_tab(int tab)
{
    if (tab < 0 || tab >= DTAB_COUNT) return;
    s_tab = tab;
    s_zoom = ZOOM_NONE;
}

bool pk_diag_v5_in_detail(void) { return s_zoom != ZOOM_NONE; }
void pk_diag_v5_leave_detail(void) { s_zoom = ZOOM_NONE; }

#endif /* !PK_DIAG_V5_HOST_TEST */
