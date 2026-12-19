/*
 * diag_page.c — UI v2 Split-2 Diagnostics Screen (5 live tabs + rounded detail card).
 *
 * Each row is read fresh every frame via read-only getters.
 * Pure pixel pushing — no I/O, no blocking.
 */

#include "diag_page.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>

int pk_diag_card_index_for_cell(int row, int col)
{
    if (row < 0 || col < 0 || col >= PK_DIAG_CARD_COLS) return -1;
    const int idx = row * PK_DIAG_CARD_COLS + col;
    return idx < PK_DIAG_CARD_N ? idx : -1;
}

pk_diag_airband_action_t pk_diag_airband_action_at(int x, int content_y)
{
    const int right_x0 = PK_DIAG_AIRBAND_BTN_X0 + PK_DIAG_AIRBAND_BTN_W +
                         PK_DIAG_AIRBAND_BTN_GAP;
    const bool left = x >= PK_DIAG_AIRBAND_BTN_X0 &&
                      x < PK_DIAG_AIRBAND_BTN_X0 + PK_DIAG_AIRBAND_BTN_W;
    const bool right = x >= right_x0 &&
                       x < right_x0 + PK_DIAG_AIRBAND_BTN_W;
    if ((!left && !right) || content_y < 0 ||
        content_y % PK_DIAG_DETAIL_LINE_H >= 34) {
        return PK_DIAG_AIRBAND_ACT_NONE;
    }
    const int content_line = content_y / PK_DIAG_DETAIL_LINE_H;
    switch (content_line) {
    case 4:
        return left ? PK_DIAG_AIRBAND_ACT_FREQ_GUARD
                    : PK_DIAG_AIRBAND_ACT_FREQ_AIR_AIR;
    case 5:
        return left ? PK_DIAG_AIRBAND_ACT_SCAN_TOGGLE
                    : PK_DIAG_AIRBAND_ACT_SQUELCH_TOGGLE;
    case 6:
        return left ? PK_DIAG_AIRBAND_ACT_SQUELCH_DEC
                    : PK_DIAG_AIRBAND_ACT_SQUELCH_INC;
    case 7:
        return left ? PK_DIAG_AIRBAND_ACT_SPEAKER_TEST
                    : PK_DIAG_AIRBAND_ACT_NONE;
    default:
        return PK_DIAG_AIRBAND_ACT_NONE;
    }
}

bool pk_diag_airband_make_command(pk_diag_airband_action_t action,
                                  const pk_diag_airband_control_state_t *state,
                                  pk_diag_airband_command_t *out)
{
    if (state == NULL || out == NULL) return false;
    *out = (pk_diag_airband_command_t){0};
    switch (action) {
    case PK_DIAG_AIRBAND_ACT_FREQ_GUARD:
        out->kind = PK_DIAG_AIRBAND_CMD_SET_FREQUENCY;
        out->frequency_hz = 121500000u;
        return true;
    case PK_DIAG_AIRBAND_ACT_FREQ_AIR_AIR:
        out->kind = PK_DIAG_AIRBAND_CMD_SET_FREQUENCY;
        out->frequency_hz = 123450000u;
        return true;
    case PK_DIAG_AIRBAND_ACT_SCAN_TOGGLE:
        if (state->scanning) {
            out->kind = PK_DIAG_AIRBAND_CMD_STOP_SCAN;
        } else {
            out->kind = PK_DIAG_AIRBAND_CMD_START_SCAN;
            out->scan_start_hz = 118000000u;
            out->scan_end_hz = 137000000u;
            out->scan_step_hz = 25000u;
            out->scan_dwell_ms = 250u;
        }
        return true;
    case PK_DIAG_AIRBAND_ACT_SQUELCH_TOGGLE:
        out->kind = PK_DIAG_AIRBAND_CMD_SET_SQUELCH;
        out->squelch_enabled = !state->squelch_enabled;
        out->squelch_open_dbm_x2 = state->squelch_open_dbm_x2;
        return true;
    case PK_DIAG_AIRBAND_ACT_SQUELCH_DEC:
    case PK_DIAG_AIRBAND_ACT_SQUELCH_INC: {
        int threshold = state->squelch_open_dbm_x2;
        threshold += action == PK_DIAG_AIRBAND_ACT_SQUELCH_INC ? 4 : -4;
        if (threshold < -240) threshold = -240;
        if (threshold > -80) threshold = -80;
        out->kind = PK_DIAG_AIRBAND_CMD_SET_SQUELCH;
        out->squelch_enabled = state->squelch_enabled;
        out->squelch_open_dbm_x2 = (int16_t)threshold;
        return true;
    }
    case PK_DIAG_AIRBAND_ACT_SPEAKER_TEST:
        out->kind = PK_DIAG_AIRBAND_CMD_SPEAKER_TEST;
        return true;
    case PK_DIAG_AIRBAND_ACT_NONE:
    default:
        return false;
    }
}

#ifndef PK_DIAG_PAGE_HOST_TEST
#ifndef PK_SIM_BUILD
#include "esp_heap_caps.h"
#include "esp_log.h"
#endif
#include "esp_system.h"
#include "esp_timer.h"

#include "display.h"
#include "imu_task.h"
#include "modes_ingest.h"
#include "adsb_link_task.h"
#include "adsb_link.h"
#include "gps.h"
#include "gps_antenna_diag.h"
#include "config_antenna.h"
#include "baro.h"
#include "config_qnh.h"
#include "config_storage.h"
#include "i18n.h"
#include "ui_state.h"
#include "ble_gatt.h"
#include "pk_clock.h"
#include "pk_sdcard.h"
#include "pk_aero_db.h"
#include "pk_win.h"
#include "airband.h"
#include "airband_record.h"
#include "record_sink.h"
#include "pk_rec_store.h"
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "pfd_aa_text.h"
#include "pfd_layout.h"
#include "pk_ui_nav.h"
#include "pk_scroll.h"
#include "pfd_draw.h"
#include "pk_ui_theme.h"
#include "power_service.h"
#include "power_history.h"
#include "power_sy6970.h"
#include "soc_temp.h"
#if defined(CONFIG_PK_BOARD_PROFILE_V5) && defined(ESP_PLATFORM)
#include "pk_diag_v5.h"
#endif

#define COL_BG               (pk_ui_theme_current().bg)
#define COL_HEADER           (pk_ui_theme_current().accent)
#define COL_KEY              (pk_ui_theme_current().muted)
#define COL_ONLINE           (pk_ui_theme_current().green)
#define COL_OFFLINE          (pk_ui_theme_current().muted)
#define COL_VAL              (pk_ui_theme_current().text)
#define COL_ALERT            (pk_ui_theme_current().red)
#define COL_WARN             (pk_ui_theme_current().amber)

#define GPS_FRESH_US         5000000LL

static void fill_rect(uint16_t *fb, int x0, int y0, int x1, int y1, uint16_t c)
{
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > PK_DISPLAY_W) x1 = PK_DISPLAY_W;
    if (y1 > PK_DISPLAY_H) y1 = PK_DISPLAY_H;
    for (int y = y0; y < y1; ++y) {
        uint16_t *row = fb + y * PK_DISPLAY_W;
        for (int x = x0; x < x1; ++x) row[x] = c;
    }
}

/* draw_snr_row — per-constellation SNR bar graph */
static void draw_snr_row(uint16_t *fb, int x0, int y_base,
                         const uint8_t *snr, const uint8_t *con, int n, int want)
{
    const int bar_w = 5, gap = 2, max_h = 22, snr_full = 50;
    int x = x0;
    for (int i = 0; i < n; ++i) {
        if (con[i] != want) continue;
        int s = snr[i];
        if (s > snr_full) s = snr_full;
        int h = s * max_h / snr_full;
        if (h < 1 && s > 0) h = 1;
        uint16_t col = (s >= 35) ? COL_ONLINE
                     : (s >= 25) ? COL_WARN
                     :             COL_ALERT;
        fill_rect(fb, x, y_base - h, x + bar_w, y_base, col);
        x += bar_w + gap;
        if (x + bar_w > PK_DISPLAY_W - 24) break;
    }
}

/* fmt_clock — system wall clock formatted as UTC + local (UTC+8) */
static void fmt_clock(char *buf, size_t bufsz)
{
    if (!pk_clock_is_synced()) { snprintf(buf, bufsz, "--"); return; }
    struct timeval tv;
    gettimeofday(&tv, NULL);
    time_t utc = tv.tv_sec, loc = tv.tv_sec + 8 * 3600;
    struct tm u, l;
    gmtime_r(&utc, &u);
    gmtime_r(&loc, &l);
    const char *src = pk_clock_source();
    const char *tag = !strcmp(src, "gps")        ? "GPS"
                    : !strcmp(src, "gps-coarse") ? "GPS~"
                    : !strcmp(src, "ble-write")  ? "BLE"
                    : !strcmp(src, "ios-cts")    ? "iOS" : src;
    snprintf(buf, bufsz, "%02d:%02d:%02dZ  %02d:%02d L (%s)",
             u.tm_hour, u.tm_min, u.tm_sec, l.tm_hour, l.tm_min, tag);
}

/* ═══════════════════════════════════════════════════════════════════════
 * UI v2 Split-2 Diagnostics Page (5 live tabs + rounded kv-row detail card)
 * ═════════════════════════════════════════════════════════════════════ */
#define DG_TAB_X0      12
#define DG_TAB_X1      212
#define DG_CARD_X0     224
#define DG_CARD_X1     788
#define DG_CARD_Y0     58
#define DG_CARD_Y1     468
#define DG_INSET_X0    236
#define DG_INSET_X1    776
#define DG_ROW_H       46
#define DG_ROW_STEP    52
#define DG_VIEW_H      (DG_CARD_Y1 - DG_CARD_Y0 - 16)
#define DG_DRAG_SLOP   12

typedef enum { ST_OK = 0, ST_WARN, ST_BAD, ST_IDLE } card_state_t;

static uint16_t state_color(card_state_t st)
{
    switch (st) {
    case ST_OK:   return COL_ONLINE;
    case ST_WARN: return COL_WARN;
    case ST_IDLE: return COL_OFFLINE;
    case ST_BAD:
    default:      return COL_ALERT;
    }
}

static int s_diag_tab; /* 0=GNSS, 1=1090/UAT, 2=Power/RAM, 3=IMU/Baro, 4=SD/Radio */
static int s_scroll_y;
static pk_scroll_t s_scroll_phy;
static int s_total_rows;
static int s_press_x, s_press_y;
static bool s_press_valid, s_moved;

void pk_diag_page_select_tab(int tab)
{
#if defined(CONFIG_PK_BOARD_PROFILE_V5) && defined(ESP_PLATFORM)
    pk_diag_v5_select_tab(tab);
    return;
#endif
    if (tab < 0 || tab >= 5) return;
    s_diag_tab = tab;
    s_scroll_y = 0;
    pk_scroll_reset(&s_scroll_phy, 0.0f);
}

static const pk_tr_id_t RESET_TR[] = {
    PK_TR_DIAG_RST_UNKNOWN,  PK_TR_DIAG_RST_POWERON, PK_TR_DIAG_RST_EXT,
    PK_TR_DIAG_RST_SW,       PK_TR_DIAG_RST_PANIC,   PK_TR_DIAG_RST_INT_WDT,
    PK_TR_DIAG_RST_TASK_WDT, PK_TR_DIAG_RST_WDT,     PK_TR_DIAG_RST_SLEEP,
    PK_TR_DIAG_RST_BROWNOUT, PK_TR_DIAG_RST_SDIO,    PK_TR_DIAG_RST_USB,
    PK_TR_DIAG_RST_JTAG,
};

static const char *reset_reason_text(esp_reset_reason_t rr)
{
    const int n = (int)(sizeof(RESET_TR) / sizeof(RESET_TR[0]));
    return pk_i18n_text(((int)rr >= 0 && (int)rr < n) ? RESET_TR[rr]
                                                      : PK_TR_DIAG_RST_UNKNOWN);
}

static const char *log_store_text(bool on_sd)
{
    return pk_i18n_text(on_sd ? PK_TR_DIAG_V_LOG_SD : PK_TR_DIAG_V_LOG_FLASH);
}

static bool sy6970_live(sy6970_diag_t *out)
{
    if (out == NULL || !sy6970_diag_get(out)) return false;
    return (esp_timer_get_time() - out->updated_us) < POWER_SERVICE_STALE_US;
}

static int diag_max_scroll(void)
{
    const int tot = s_total_rows * DG_ROW_STEP;
    return (tot > DG_VIEW_H) ? (tot - DG_VIEW_H) : 0;
}

static void dg_kv(uint16_t *fb, const pk_theme_t *th, int *row,
                  const char *k, const char *v, uint16_t vcol)
{
    const int idx = (*row)++;
    const int clip0 = DG_CARD_Y0 + 8;
    const int clip1 = DG_CARD_Y1 - 8;
    const int y0 = clip0 + idx * DG_ROW_STEP - s_scroll_y;
    if (y0 < clip0 - 4 || y0 + DG_ROW_H > clip1 + 4) return;

    pk_pfd_fill_round_rect(fb, DG_INSET_X0, y0, DG_INSET_X1, y0 + DG_ROW_H, 10, th->surface2);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, DG_INSET_X0 + 12,
               y0 + (DG_ROW_H - PK_AA_S_H) / 2, k, th->muted, PK_AA_S);
    const int kw = pk_aa_text_width(k, PK_AA_S);
    const int avail = (DG_INSET_X1 - 12) - (DG_INSET_X0 + 24 + kw);
    const pk_aa_size_t vsz = (pk_aa_text_width(v, PK_AA_S) <= avail) ? PK_AA_S : PK_AA_XS;
    const int vw = pk_aa_text_width(v, vsz);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, DG_INSET_X1 - 12 - vw,
               y0 + (DG_ROW_H - pk_aa_cell_h(vsz)) / 2, v, vcol, vsz);
}

static void dg_kv_tr(uint16_t *fb, const pk_theme_t *th, int *row,
                     pk_tr_id_t k, const char *v, uint16_t vcol)
{
    dg_kv(fb, th, row, pk_i18n_text(k), v, vcol);
}

static void dg_kv_tr2(uint16_t *fb, const pk_theme_t *th, int *row,
                      pk_tr_id_t k, pk_tr_id_t v, uint16_t vcol)
{
    dg_kv(fb, th, row, pk_i18n_text(k), pk_i18n_text(v), vcol);
}

void pk_diag_page_render(uint16_t *fb)
{
#if defined(CONFIG_PK_BOARD_PROFILE_V5) && defined(ESP_PLATFORM)
    pk_diag_v5_render(fb);
    return;
#endif
    const pk_theme_t th = pk_ui_theme_current();
    fill_rect(fb, 0, PFD_BAR_BOT, PK_DISPLAY_W, PK_DISPLAY_H, th.bg);

    /* Compute live tab health dots */
    pk_gps_state_t gps = {0};
    pk_gps_get(&gps);
    const int64_t now = esp_timer_get_time();
    const bool gps_fresh = gps.have_fix && (now - gps.updated_us) < GPS_FRESH_US;
    const card_state_t st_gnss = gps.last_nmea_us == 0 ? ST_BAD
                               : gps_fresh ? ST_OK : ST_WARN;

    pk_adsb_link_stats_t rps = {0};
    const pk_adsb_link_state_t rpl = pk_adsb_link_state_get(&rps);
    const card_state_t st_rf = (rpl == PK_ADSB_LINK_LINKED) ? ST_OK
                             : (rpl == PK_ADSB_LINK_NO_LINK) ? ST_BAD : ST_WARN;

    sy6970_diag_t sy;
    const bool sy_ok = sy6970_live(&sy);
    int temp_c = 0;
    const bool over_temp = pk_soc_temp_get(&temp_c);
    const card_state_t st_pwr = over_temp ? ST_BAD : (sy_ok ? ST_OK : ST_WARN);

    pk_imu_sample_t imu = {0};
    const bool imu_ok = pk_imu_sample_get(&imu) && imu.valid;
    pk_baro_state_t baro = {0};
    pk_baro_get(&baro);
    const card_state_t st_imu = (!imu_ok || !baro.valid) ? ST_BAD
                              : (imu.accuracy >= 2 && !pk_ui_cal_jammed()) ? ST_OK : ST_WARN;

    const card_state_t st_sys = pk_sdcard_is_mounted() ? ST_OK : ST_WARN;

    static const pk_tr_id_t kTabs[5] = {
        PK_TR_UIV2_DIAG_TAB_GNSS,
        PK_TR_UIV2_DIAG_TAB_RF,
        PK_TR_UIV2_DIAG_TAB_PWR,
        PK_TR_UIV2_DIAG_TAB_IMU,
        PK_TR_UIV2_DIAG_TAB_SYS,
    };
    const card_state_t tab_st[5] = { st_gnss, st_rf, st_pwr, st_imu, st_sys };

    /* Left sidebar: 5 rounded tabs with live status dots */
    for (int i = 0; i < 5; ++i) {
        const int ty0 = DG_CARD_Y0 + i * 64;
        const int ty1 = ty0 + 54;
        const bool on = (s_diag_tab == i);
        pk_pfd_fill_round_rect(fb, DG_TAB_X0, ty0, DG_TAB_X1, ty1, 11,
                               on ? th.accent_bg : th.surface);
        pk_gfx_draw_round_rect_border(fb, DG_TAB_X0, ty0, DG_TAB_X1, ty1, 11, 1,
                                      on ? th.accent : th.border);
        pk_pfd_fill_round_rect(fb, DG_TAB_X0 + 12, ty0 + 22, DG_TAB_X0 + 22, ty0 + 32, 5,
                               state_color(tab_st[i]));
        const char *tl = pk_i18n_text(kTabs[i]);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, DG_TAB_X0 + 32,
                   ty0 + (54 - PK_AA_S_H) / 2, tl, on ? th.accent : th.text, PK_AA_S);
    }

    /* Right rounded detail card */
    pk_pfd_fill_round_rect(fb, DG_CARD_X0, DG_CARD_Y0, DG_CARD_X1, DG_CARD_Y1, 12, th.surface);
    pk_gfx_draw_round_rect_border(fb, DG_CARD_X0, DG_CARD_Y0, DG_CARD_X1, DG_CARD_Y1, 12, 1, th.border);

#ifndef PK_SIM_BUILD
    pk_scroll_step(&s_scroll_phy, diag_max_scroll(), now);
    s_scroll_y = pk_scroll_pos_int(&s_scroll_phy);
#endif

    char buf[72];
    int row = 0;

    if (s_diag_tab == 0) {
        /* ── Tab 0: GNSS Satellites & SNR ── */
        pk_ant_gnss_status_t ant_cfg = {0};
        pk_ant_gnss_status_get(&ant_cfg);

        dg_kv_tr2(fb, &th, &row, PK_TR_DIAG_K_STATUS,
                  gps.last_nmea_us == 0 ? PK_TR_DIAG_V_NO_MODULE
                  : gps_fresh           ? PK_TR_DIAG_V_FIX_3D
                                        : PK_TR_DIAG_V_NO_FIX,
                  gps_fresh ? COL_ONLINE : (gps.last_nmea_us == 0 ? COL_ALERT : COL_WARN));

        snprintf(buf, sizeof(buf), "%d %s / %d %s",
                 gps.sats, pk_i18n_text(PK_TR_DIAG_U_USED),
                 gps.sats_in_view, pk_i18n_text(PK_TR_DIAG_U_IN_VIEW));
        dg_kv_tr(fb, &th, &row, PK_TR_DIAG_K_SATELLITES, buf, COL_VAL);

        snprintf(buf, sizeof(buf), "%.1f", (double)gps.hdop);
        dg_kv_tr(fb, &th, &row, PK_TR_DIAG_K_HDOP, buf, COL_VAL);

        if (gps_fresh) snprintf(buf, sizeof(buf), "%.5f, %.5f", gps.lat, gps.lon);
        else snprintf(buf, sizeof(buf), "---");
        dg_kv_tr(fb, &th, &row, PK_TR_DIAG_K_POSITION, buf, gps_fresh ? COL_VAL : COL_OFFLINE);

        const pk_gps_ant_result_t result = ant_cfg.actual_known ?
            pk_gps_ant_assess(gps.ant_status, gps_fresh || gps.snr_count > 0) : PK_GPS_ANT_RESULT_UNKNOWN;
        pk_tr_id_t assess = PK_TR_DIAG_V_ANT_UNKNOWN;
        uint16_t acol = COL_WARN;
        switch (result) {
        case PK_GPS_ANT_RESULT_RF_RECEIVING:    assess = PK_TR_DIAG_ANT_RECEIVING; acol = COL_ONLINE; break;
        case PK_GPS_ANT_RESULT_ACTIVE_LOAD_OK:  assess = PK_TR_DIAG_ANT_LOAD;      acol = COL_ONLINE; break;
        case PK_GPS_ANT_RESULT_OPEN_OR_PASSIVE: assess = PK_TR_DIAG_ANT_PASSIVE;   break;
        case PK_GPS_ANT_RESULT_SHORT:           assess = PK_TR_DIAG_V_ANT_SHORT;   acol = COL_ALERT; break;
        default: break;
        }
        dg_kv_tr2(fb, &th, &row, PK_TR_DIAG_ANT_ASSESS, assess, acol);

        if (gps.rmc_epoch_ms == 0) {
            snprintf(buf, sizeof(buf), "---");
        } else {
            time_t t = (time_t)(gps.rmc_epoch_ms / 1000);
            struct tm u;
            gmtime_r(&t, &u);
            long age_s = (long)((now - gps.rmc_epoch_us) / 1000000);
            snprintf(buf, sizeof(buf), "%02d:%02d:%02dZ %c (%lds)",
                     u.tm_hour, u.tm_min, u.tm_sec,
                     gps.rmc_epoch_from_fix ? 'A' : 'V', age_s);
        }
        dg_kv(fb, &th, &row, "RMC UTC", buf, gps.rmc_epoch_ms ? COL_VAL : COL_OFFLINE);

        /* Per-constellation SNR vertical bars (reusing draw_snr_row) */
        static const char *const kCon[PK_GNSS_COUNT] = { "GPS", "BDS", "GLO", "GAL", "QZS", "?" };
        for (int gi = 0; gi < PK_GNSS_COUNT; ++gi) {
            int cnt = 0;
            for (int i = 0; i < gps.snr_count; ++i) if (gps.snr_con[i] == gi) cnt++;
            if (cnt == 0) continue;
            const int idx = row++;
            const int clip0 = DG_CARD_Y0 + 8, clip1 = DG_CARD_Y1 - 8;
            const int y0 = clip0 + idx * DG_ROW_STEP - s_scroll_y;
            if (y0 >= clip0 - 4 && y0 + DG_ROW_H <= clip1 + 4) {
                pk_pfd_fill_round_rect(fb, DG_INSET_X0, y0, DG_INSET_X1, y0 + DG_ROW_H, 10, th.surface2);
                pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, DG_INSET_X0 + 12,
                           y0 + (DG_ROW_H - PK_AA_S_H) / 2, kCon[gi], th.muted, PK_AA_S);
                draw_snr_row(fb, DG_INSET_X0 + 84, y0 + DG_ROW_H - 10,
                             gps.snr, gps.snr_con, gps.snr_count, gi);
            }
        }
        if (gps.snr_count == 0) {
            dg_kv_tr2(fb, &th, &row, PK_TR_DIAG_K_SNR, PK_TR_DIAG_V_NO_SATS, COL_OFFLINE);
        }
    } else if (s_diag_tab == 1) {
        /* ── Tab 1: 1090 / UAT & BLE ── */
        const pk_tr_id_t lstr = rpl == PK_ADSB_LINK_LINKED ? PK_TR_DIAG_V_LINK_LIVE
                              : rpl == PK_ADSB_LINK_STALLED ? PK_TR_DIAG_V_LINK_STALLED
                              : rpl == PK_ADSB_LINK_PROTO_MISMATCH ? PK_TR_DIAG_V_LINK_PROTO
                              : PK_TR_DIAG_V_LINK_NONE;
        dg_kv_tr2(fb, &th, &row, PK_TR_DIAG_CARD_SDR, lstr, state_color(st_rf));

        snprintf(buf, sizeof(buf), "%lu %s", (unsigned long)rps.modes_fed, pk_i18n_text(PK_TR_DIAG_U_MSGS));
        dg_kv(fb, &th, &row, "1090ES", buf, rps.modes_fed ? COL_ONLINE : COL_VAL);

        snprintf(buf, sizeof(buf), "%lu frames", (unsigned long)rps.uat_dl_frames);
        dg_kv(fb, &th, &row, "978 UAT", buf, rps.uat_dl_frames ? COL_ONLINE : COL_OFFLINE);

        snprintf(buf, sizeof(buf), "CRC %lu  |  Gap %lu",
                 (unsigned long)rps.rx_crc_errors, (unsigned long)rps.rx_seq_gaps);
        dg_kv(fb, &th, &row, "UART ERR", buf, (rps.rx_crc_errors || rps.rx_seq_gaps) ? COL_WARN : COL_VAL);

        const bool bconn = ble_gatt_is_connected();
        const bool badv  = ble_gatt_is_advertising();
        dg_kv_tr2(fb, &th, &row, PK_TR_DIAG_CARD_BLE,
                  bconn ? PK_TR_DIAG_V_BLE_CONN : badv ? PK_TR_DIAG_V_BLE_ADV : PK_TR_DIAG_V_BLE_IDLE,
                  bconn ? COL_ONLINE : badv ? COL_OFFLINE : COL_ALERT);
        dg_kv_tr(fb, &th, &row, PK_TR_UIV2_CONN_NAME, pk_ble_device_name(), th.accent);
    } else if (s_diag_tab == 2) {
        /* ── Tab 2: System & Memory (Battery curve lives on standalone PK_PAGE_BATTERY) ── */
        if (sy_ok) {
            const power_snapshot_t ps = power_service_snapshot();
            if (ps.backend == POWER_BACKEND_SY6970 && ps.pct_valid) {
                snprintf(buf, sizeof(buf), "%u%%  %.2fV  %s",
                         (unsigned)ps.pct_est, (double)ps.batt_mv / 1000.0,
                         sy.st.charging ? "CHG" : (sy.st.term_done ? "FULL"
                                                   : (sy.st.vbus_present ? "USB" : "BATT")));
            } else {
                snprintf(buf, sizeof(buf), "%.2fV  VBUS %.1fV",
                         (double)sy.st.batt_mv / 1000.0, (double)sy.st.vbus_mv / 1000.0);
            }
            dg_kv_tr(fb, &th, &row, PK_TR_DIAG_CARD_BATT, buf,
                     sy.st.charging ? th.accent : COL_ONLINE);

            const bool ntc_stop = (sy.st.ntc_fault == 5u || sy.st.ntc_fault == 6u);
            const char *ntc_lbl = power_history_ntc_label(sy.st.ntc_fault);
            snprintf(buf, sizeof(buf), "%s  %lu.%lu%%%s",
                     ntc_lbl,
                     (unsigned long)(sy.st.ntc_pct_x1000 / 1000u),
                     (unsigned long)((sy.st.ntc_pct_x1000 % 1000u) / 100u),
                     ntc_stop ? "  (STOP)" : "");
            dg_kv(fb, &th, &row, "SY6970 NTC", buf,
                  ntc_stop ? COL_ALERT : (sy.st.ntc_fault != 0u ? COL_WARN : COL_ONLINE));

            if (sy.st.vbus_present) {
                if (sy.st.charging) {
                    snprintf(buf, sizeof(buf), "%.2fV  |  ICHG %umA",
                             (double)sy.st.vbus_mv / 1000.0, (unsigned)sy.st.ichg_ma);
                } else {
                    snprintf(buf, sizeof(buf), "%.2fV  |  %s",
                             (double)sy.st.vbus_mv / 1000.0,
                             sy.st.term_done ? "DONE" : (ntc_stop ? "NTC STOP" : "HOLD"));
                }
                dg_kv(fb, &th, &row, "SY6970 VBUS", buf,
                      sy.st.charging ? th.accent : (ntc_stop ? COL_ALERT : COL_VAL));
            }
        } else {
            dg_kv_tr2(fb, &th, &row, PK_TR_DIAG_CARD_BATT, PK_TR_DIAG_V_NOT_DETECTED, COL_WARN);
        }

        snprintf(buf, sizeof(buf), "%d C", temp_c);
        dg_kv(fb, &th, &row, "ESP32-P4 SoC", buf,
              over_temp ? COL_ALERT : (temp_c >= 75 ? COL_WARN : COL_ONLINE));

        const esp_reset_reason_t rr = esp_reset_reason();
        dg_kv_tr(fb, &th, &row, PK_TR_DIAG_U_RST, reset_reason_text(rr),
                 (rr == ESP_RST_BROWNOUT || rr == ESP_RST_PANIC) ? COL_WARN : COL_VAL);

        const uint32_t sec = (uint32_t)(now / 1000000);
        if (sec < 3600) snprintf(buf, sizeof(buf), "%lum %lus", (unsigned long)(sec / 60), (unsigned long)(sec % 60));
        else snprintf(buf, sizeof(buf), "%luh %lum", (unsigned long)(sec / 3600), (unsigned long)((sec % 3600) / 60));
        dg_kv_tr(fb, &th, &row, PK_TR_DIAG_CARD_UPTIME, buf, COL_VAL);

        fmt_clock(buf, sizeof(buf));
        dg_kv_tr(fb, &th, &row, PK_TR_DIAG_CARD_CLK, buf, pk_clock_is_synced() ? COL_ONLINE : COL_WARN);

#ifndef PK_SIM_BUILD
        snprintf(buf, sizeof(buf), "%u KB free  (%u KB max)",
                 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) / 1024),
                 (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) / 1024));
        dg_kv(fb, &th, &row, "Internal DMA", buf, th.accent);

        snprintf(buf, sizeof(buf), "%u KB free",
                 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
        dg_kv(fb, &th, &row, "PSRAM", buf, COL_VAL);
#endif
    } else if (s_diag_tab == 3) {
        /* ── Tab 3: IMU & Barometer ── */
        dg_kv_tr2(fb, &th, &row, PK_TR_DIAG_CARD_IMU,
                  imu_ok ? PK_TR_DIAG_V_IMU_ONLINE : PK_TR_DIAG_V_IMU_OFFLINE,
                  imu_ok ? COL_ONLINE : COL_ALERT);
        if (imu_ok) {
            snprintf(buf, sizeof(buf), "%u / 3", imu.accuracy);
            dg_kv_tr(fb, &th, &row, PK_TR_DIAG_K_CALIBRATION, buf,
                     imu.accuracy >= 2 ? COL_ONLINE : COL_WARN);
            snprintf(buf, sizeof(buf), "R %+.1f  P %+.1f  Y %.0f",
                     (double)imu.roll_deg, (double)imu.pitch_deg, (double)imu.yaw_deg);
            dg_kv(fb, &th, &row, "AHRS R/P/Y", buf, COL_VAL);
            if (pk_ui_cal_jammed()) {
                dg_kv_tr2(fb, &th, &row, PK_TR_DIAG_U_CAL, PK_TR_DIAG_V_MAG_JAM_S, COL_WARN);
            }
        }
        dg_kv_tr2(fb, &th, &row, PK_TR_DIAG_CARD_BARO,
                  baro.valid ? PK_TR_DIAG_V_IMU_ONLINE : PK_TR_DIAG_V_BARO_OFFLINE,
                  baro.valid ? COL_ONLINE : COL_ALERT);
        if (baro.valid) {
            snprintf(buf, sizeof(buf), "%d ft  (%.1f hPa)", baro.alt_ft, (double)baro.pressure_pa / 100.0);
            dg_kv(fb, &th, &row, "BMP388 ALT", buf, COL_VAL);
            snprintf(buf, sizeof(buf), "%+d fpm  |  %.1f C", (int)baro.vs_fpm, (double)baro.temp_c);
            dg_kv(fb, &th, &row, "V/S & TEMP", buf, COL_VAL);
        }
        snprintf(buf, sizeof(buf), "%.2f hPa", (double)pk_qnh_get());
        dg_kv_tr(fb, &th, &row, PK_TR_DIAG_CARD_QNH, buf, th.accent);
    } else {
        /* ── Tab 4: Storage, Aero DB & Airband Radio ── */
        uint64_t total = 0, free_b = 0;
        if (pk_sdcard_is_mounted() && pk_sdcard_info(&total, &free_b)) {
            snprintf(buf, sizeof(buf), "%.1f / %.1f GB %s",
                     (double)(total - free_b) / (1024.0 * 1024.0 * 1024.0),
                     (double)total / (1024.0 * 1024.0 * 1024.0),
                     pk_i18n_text(PK_TR_DIAG_U_USED));
            dg_kv_tr(fb, &th, &row, PK_TR_DIAG_CARD_SD, buf,
                     (total && free_b * 10 < total) ? COL_WARN : COL_ONLINE);
        } else {
            dg_kv_tr2(fb, &th, &row, PK_TR_DIAG_CARD_SD, PK_TR_DIAG_V_SD_NO_CARD, COL_ALERT);
        }

        uint32_t written = 0, dropped = 0;
        uint32_t uart_w = 0, uart_d = 0;
        bool has_uart = record_sink_uart_stats(&uart_w, &uart_d, NULL);
        if (record_sink_file_stats(&written, &dropped)) {
            if (has_uart && uart_d > 0) {
                snprintf(buf, sizeof(buf), "%s %s %lu drop %lu (U %lu)",
                         log_store_text(record_sink_file_uses_sd()),
                         pk_i18n_text(PK_TR_DIAG_U_W), (unsigned long)written,
                         (unsigned long)dropped, (unsigned long)uart_d);
            } else {
                snprintf(buf, sizeof(buf), "%s  %s %lu  drop %lu",
                         log_store_text(record_sink_file_uses_sd()),
                         pk_i18n_text(PK_TR_DIAG_U_W), (unsigned long)written, (unsigned long)dropped);
            }
            dg_kv_tr(fb, &th, &row, PK_TR_DIAG_CARD_LOG, buf,
                     (dropped || (has_uart && uart_d)) ? COL_WARN : COL_VAL);
        }

        pk_aero_db_status_t adb;
        pk_aero_db_status_get(&adb);
        if (adb.state == PK_AERO_DB_READY) {
            snprintf(buf, sizeof(buf), "%s v%u · %lu apt", adb.cycle, (unsigned)adb.version, (unsigned long)adb.n_airports);
            dg_kv(fb, &th, &row, "AERO DB", buf, COL_ONLINE);
        } else {
            dg_kv(fb, &th, &row, "AERO DB", pk_i18n_text(PK_TR_UIV2_ABT_DB_MISS), COL_OFFLINE);
        }

        pk_win_status_t w;
        pk_win_status_get(&w);
        if (w.enabled && w.open && w.n_ready > 0) {
            snprintf(buf, sizeof(buf), "%u %s · %lu KB",
                     (unsigned)w.n_ready, pk_i18n_text(PK_TR_DIAG_U_CELLS), (unsigned long)(w.bytes / 1024));
            dg_kv(fb, &th, &row, "AERO WIN", buf, COL_ONLINE);
        }

        pk_airband_state_t ab = {0};
        if (pk_airband_get(&ab)) {
            snprintf(buf, sizeof(buf), "R%u N%u G%u A%luk",
                     (unsigned)ab.rf.rssi_raw, (unsigned)ab.rf.noise_raw,
                     (unsigned)ab.rf.glitch_raw, (unsigned long)(ab.audio_frames / 1000u));
            dg_kv_tr(fb, &th, &row, PK_TR_APTD_AIRBAND, buf,
                     ab.health == PK_AIRBAND_HEALTH_READY ? COL_ONLINE : COL_WARN);
        } else {
            dg_kv_tr(fb, &th, &row, PK_TR_APTD_AIRBAND, "offline", COL_ALERT);
        }
    }

    s_total_rows = row;

    /* Right-edge scrollbar inside the rounded card when active tab scrolls */
    const int max_s = diag_max_scroll();
    if (max_s > 0) {
        const int clip0 = DG_CARD_Y0 + 8, clip1 = DG_CARD_Y1 - 8;
        const int tot_h = s_total_rows * DG_ROW_STEP;
        const int bar_h = DG_VIEW_H * DG_VIEW_H / tot_h;
        const int cs = s_scroll_y < 0 ? 0 : (s_scroll_y > max_s ? max_s : s_scroll_y);
        const int bar_y = clip0 + cs * (DG_VIEW_H - bar_h) / max_s;
        const int tx = DG_CARD_X1 - 7;
        pk_pfd_fill_rect(fb, tx, clip0, tx + 3, clip1, th.surface2);
        pk_pfd_fill_rect(fb, tx, bar_y, tx + 3, bar_y + bar_h, th.muted);
    }
}

bool pk_diag_page_touch(int x, int y)
{
#if defined(CONFIG_PK_BOARD_PROFILE_V5) && defined(ESP_PLATFORM)
    return pk_diag_v5_touch(x, y);
#endif
    if (y < PFD_BAR_BOT) { s_press_valid = false; return false; }
    s_press_valid = true;
    s_press_x = x;
    s_press_y = y;
    const bool was_moving = s_scroll_phy.animating;
    if (x >= DG_CARD_X0) {
        pk_scroll_begin(&s_scroll_phy, y, diag_max_scroll(), esp_timer_get_time());
        s_scroll_y = pk_scroll_pos_int(&s_scroll_phy);
    }
    s_moved = was_moving;
    return true;
}

bool pk_diag_page_drag(int x, int y)
{
    if (!s_press_valid) return false;
    if (s_press_x < DG_CARD_X0) return true;
    (void)x;
    const int dy = y - s_press_y;
    if (!s_moved && (dy > DG_DRAG_SLOP || dy < -DG_DRAG_SLOP)) s_moved = true;
    if (!s_moved) return true;
    pk_scroll_drag(&s_scroll_phy, s_press_y, y, diag_max_scroll(), esp_timer_get_time());
    s_scroll_y = pk_scroll_pos_int(&s_scroll_phy);
    return true;
}

void pk_diag_page_touch_up(void)
{
    const bool was_valid = s_press_valid;
    const bool was_moved = s_moved;
    const bool click = was_valid && !was_moved;
    const int x = s_press_x, y = s_press_y;
    s_press_valid = false;
    s_moved = false;
    if (was_valid && (was_moved || s_scroll_phy.dragging)) {
        pk_scroll_release(&s_scroll_phy, diag_max_scroll(), esp_timer_get_time());
    }
    if (!click) return;
    if (x >= DG_TAB_X0 && x < DG_TAB_X1) {
        for (int i = 0; i < 5; ++i) {
            const int ty0 = DG_CARD_Y0 + i * 64;
            if (y >= ty0 && y < ty0 + 54) {
                s_diag_tab = i;
                s_scroll_y = 0;
                pk_scroll_reset(&s_scroll_phy, 0.0f);
                return;
            }
        }
    }
}

void pk_diag_page_touch_cancel(void)
{
    s_press_valid = false;
    s_moved = false;
}

void pk_diag_page_leave_detail(void)
{
#if defined(CONFIG_PK_BOARD_PROFILE_V5) && defined(ESP_PLATFORM)
    pk_diag_v5_leave_detail();
    return;
#endif
    s_scroll_y = 0;
    pk_scroll_reset(&s_scroll_phy, 0.0f);
}

bool pk_diag_page_in_detail(void)
{
#if defined(CONFIG_PK_BOARD_PROFILE_V5) && defined(ESP_PLATFORM)
    return pk_diag_v5_in_detail();
#else
    return false;
#endif
}

#endif /* !PK_DIAG_PAGE_HOST_TEST */
