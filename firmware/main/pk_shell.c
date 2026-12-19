/*
 * pk_shell.c — Zero-LVGL UI v2 Shell & Garmin 2-Page 16-Tile Home Checkerboard.
 *
 * Boots directly into Home Page 1 (In-Flight 4x2 tiles) with explicit bottom
 * page tabs ("1/2" / "2/2") — ZERO horizontal swipe conflicts. Includes:
 *   - Unified 48 px Top Avionics Bar with clickable App/BLE status pill
 *   - Standalone Connect App page (BLE / Owner Pairing / Wi-Fi / GDL90)
 *   - Live E6B Quick Flight Tools (Crosswind, Density Alt, TOD, Units, Timer)
 *   - Recorded Flight Tracks browser (/sdcard/rec/)
 *   - Storage & Logs, About & Firmware, Power Management Modal
 *   - Self-drawn Toast & Demo Mode Banner
 */
#include "pk_shell.h"

#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_chip_info.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs.h"

#include "airband.h"
#include "airband_page.h"
#include "airband_record.h"
#include "airband_recordings_page.h"
#include "aircraft_state.h"
#include "apt_detail_page.h"
#include "ble_gatt.h"
#include "config_ble.h"
#include "config_demo.h"
#include "config_diaglog.h"
#include "diag_page.h"
#include "display.h"
#include "firmware_maintenance_page.h"
#include "gdl90_wifi.h"
#include "gps.h"
#include "i18n.h"
#include "i18n_catalog.h"
#include "imu_task.h"
#include "keyboard_page.h"
#include "logo_blob.h"
#include "map_page.h"
#include "pk_fpl_store.h"
#include "pk_fpl_ui.h"
#include "nav_icon_font.h"
#include "pfd_aa_text.h"
#include "pfd_draw.h"
#include "pk_aero_db.h"
#include "pk_board.h"
#include "pk_conn_clients.h"
#include "pk_fw_identity.h"
#include "pk_level_hold.h"
#include "pk_rec_format.h"
#include "pk_rec_store.h"
#include "pk_sdcard.h"
#include "pk_tile_loader.h"
#if defined(CONFIG_PK_BOARD_PROFILE_V5) && defined(ESP_PLATFORM)
#include "pk_tools_page.h"
#include "pk_tracks_v5.h"
#include "pk_traffic_v5.h"
#endif
#include "pk_ui_theme.h"
#include "power_history.h"
#include "power_service.h"
#include "power_sy6970.h"
#include "record_sink.h"
#include "search_page.h"
#include "settings_page.h"
#include "ui_state.h"
#include "wifi_sta.h"

static const char *TAG = "pk_shell";

/* ── Palette (Day / Night — shared single source of truth) ────────────── */
typedef pk_theme_t shell_theme_t;
static inline shell_theme_t current_theme(bool day)
{
    return pk_ui_theme_get(day);
}

/* ── Geometry (single source of truth for render + hit-test) ──────────── */
#define BAR_H          48
#define FOOT_Y         430
#define FOOT_H         50
#define GRID_PAD_X     12
#define GRID_PAD_Y     10
#define GRID_GAP       10
#define TILE_W         ((PK_DISPLAY_W - 2 * GRID_PAD_X - 3 * GRID_GAP) / 4) /* 186 */
#define TILE_H         ((FOOT_Y - BAR_H - 2 * GRID_PAD_Y - GRID_GAP) / 2)   /* 176 */

/* Unified Global Header (y=0..48) hit boxes — identical across ALL pages.
 * Far-left is Back (< 返回) when can_back is true, followed by Home (主页),
 * so thumb-tapping the left edge backs out of subpages without hitting Home. */
#define BTN_LEFT_X0    6
#define BTN_LEFT_X1    74
#define BTN_RIGHT_X0   80
#define BTN_RIGHT_X1   148
#define BTN_TOP_Y0     6
#define BTN_TOP_Y1     42
#define PILL_APP_X0    344
#define PILL_APP_X1    422
#define PILL_TFC_X0    428
#define PILL_TFC_X1    504
#define PILL_GNSS_X0   510
#define PILL_GNSS_X1   616
#define PILL_AHRS_X0   622
#define PILL_AHRS_X1   690
#define PILL_BATT_X0   696
#define PILL_BATT_X1   794
#define PILL_TOP_Y0    7
#define PILL_TOP_Y1    41

/* Bottom footer hit boxes (Home only — compact tabs without 1/2, 2/2 clutter) */
#define TAB0_X0        12
#define TAB0_X1        124
#define TAB1_X0        132
#define TAB1_X1        244
#define BR0_X0         360
#define BR0_X1         434
#define BR1_X0         442
#define BR1_X1         516
#define BR2_X0         524
#define BR2_X1         602
#define THM_X0         612
#define THM_X1         696
#define TARE_X0        704
#define TARE_X1        788
#define FOOT_BTN_Y0    436
#define FOOT_BTN_Y1    474

/* Split-2 layout for Connect / Tools / Tracks / About-FW */
#define SPLIT_LEFT_X0  12
#define SPLIT_LEFT_X1  236
#define SPLIT_RIGHT_X0 248
#define SPLIT_RIGHT_X1 788
#define SPLIT_Y0       58
#define SPLIT_Y1       468

static inline bool in_rect(int x, int y, int x0, int y0, int x1, int y1)
{
    return x >= x0 && x < x1 && y >= y0 && y < y1;
}

/* ── Shell State ──────────────────────────────────────────────────────── */
static pk_router_t s_router;
static char s_toast_text[96];
static bool s_toast_err;
static bool s_demo_on;
static bool s_subpage_on;
static char s_subpage_title[48];
static pk_level_hold_t s_home_level_hold;

static void shell_commit_level(void)
{
    esp_err_t e = pk_imu_tare_persist();
    pk_ui_toast_show(e == ESP_OK ? PK_TR_TOAST_TARE_SAVED : PK_TR_TOAST_TARE_SAVE_FAIL,
                     e != ESP_OK);
}

/* Sub-page UI state */
static int s_conn_tab;   /* 0=All/Overview, 1=BLE, 2=Hotspot AP, 3=LAN STA */
static int s_conn_sta_view; /* 0=LAN Devices, 1=Scan Wi-Fi */
static int s_tool_tab;   /* 0=X-Wind, 1=WCA, 2=DA/TAS, 3=TOD, 4=Fuel, 5=Turn, 6=Units, 7=Timer */
static int s_about_tab;  /* 0=Brand About, 1=Hardware & FW, 2=Firmware OTA */
#define CONN_AP_PAGE_SZ  3
#define CONN_CLI_PAGE_SZ 3
#define CONN_ALL_PAGE_SZ 4
static EXT_RAM_BSS_ATTR pk_wifi_scan_network_t s_conn_aps[CONN_AP_PAGE_SZ];
static size_t s_conn_ap_off;
static size_t s_conn_ap_cnt;
static size_t s_conn_ap_total;
static EXT_RAM_BSS_ATTR pk_wifi_scan_network_t s_conn_ap_sel;
static EXT_RAM_BSS_ATTR pk_conn_net_peer_t s_conn_net_peers[PK_CONN_NET_PEER_MAX];
static size_t s_conn_net_total;
static size_t s_conn_net_active;
static size_t s_conn_cli_off;
static size_t s_conn_all_off;
static char s_conn_manual_ssid[PK_WIFI_STA_SSID_MAX + 1];
static bool s_conn_manual_mode;

static void conn_wifi_pw_commit(const char *pw)
{
    if (s_conn_manual_mode) {
        s_conn_manual_mode = false;
        if (s_conn_manual_ssid[0]) {
            (void)pk_wifi_sta_join(s_conn_manual_ssid, pw ? pw : "");
        }
        return;
    }
    if (pw && pw[0]) {
        (void)pk_wifi_sta_join_network(&s_conn_ap_sel, pw);
    }
}

static void conn_wifi_ssid_commit(const char *ssid)
{
    if (!ssid || !ssid[0]) return;
    snprintf(s_conn_manual_ssid, sizeof(s_conn_manual_ssid), "%s", ssid);
    s_conn_manual_mode = true;
    pk_keyboard_page_open_wifi(pk_i18n_text(PK_TR_WIFI_STA_PASSWORD),
                               NULL, PK_WIFI_STA_PASSWORD_MAX,
                               true, conn_wifi_pw_commit, NULL);
}

/* E6B Calculator live values (ported from Pilot-Kit App E6BCalculatorService & UnitConverter) */
static int s_calc_rwy     = 20;
static int s_calc_wdir    = 80;
static int s_calc_wspd    = 18;
static int s_calc_tc      = 120;
static int s_calc_tas     = 110;
static int s_calc_pa      = 2000;
static int s_calc_oat     = 28;
static int s_calc_ias     = 105;
static int s_calc_cur_alt = 8500;
static int s_calc_tgt_alt = 1500;
static int s_calc_gs      = 120;
static int s_calc_dist    = 150;
static int s_calc_fuel_g  = 40;
static int s_calc_flow_g  = 10;
static int s_calc_turn_tas = 110;
static int s_unit_cat     = 0;     /* 0=Speed 1=Dist 2=Alt 3=Press 4=Temp 5=Fuel */
static int s_unit_val[6]  = { 110, 50, 5000, 1013, 20, 30 };

/* High-precision microsecond stopwatch + multi-lap + 2-step reset confirmation */
#define MAX_SW_LAPS 8
static bool    s_sw_running;
static int64_t s_sw_start_us;
static int64_t s_sw_acc_us;
static int64_t s_sw_laps_us[MAX_SW_LAPS];
static int     s_sw_lap_cnt;
static int     s_sw_lap_seq;
static int64_t s_sw_reset_armed_ms;
static int     s_sw_tank_min;      /* 0=off, 15 or 30 min tank switch alert */

/* Inline Tools Numeric Input Modal (quick presets + custom keypad) */
typedef struct {
    bool        open;
    int        *target;
    const char *title;
    const char *unit;
    int         min_v;
    int         max_v;
    bool        allow_neg;
    bool        wrap_360;
    int         presets[5];
    int         n_presets;
    char        buf[12];
    bool        pristine;
} tool_numpad_t;
static tool_numpad_t s_numpad;

#if !(defined(CONFIG_PK_BOARD_PROFILE_V5) && defined(ESP_PLATFORM))
/* Recorded tracks cache (/sdcard/rec/NNNN) + 2D replay state (PSRAM-backed) */
#define MAX_TRACK_LIST 8
#define MAX_TRACK_PTS  256
typedef struct {
    int32_t  lat_e7;
    int32_t  lon_e7;
    int32_t  alt_ft;
    uint16_t gs_kt;
    uint32_t rel_s;
} trk_pt_t;

static EXT_RAM_BSS_ATTR trk_pt_t s_trk_pts[MAX_TRACK_PTS];
static char s_track_names[MAX_TRACK_LIST][16];
static int  s_track_count;
static int  s_track_sel;
static bool s_tracks_scanned;
static int  s_trk_loaded_idx = -2; /* -2=none, -1=demo, >=0=session index */
static int  s_trk_pt_count;
static int  s_trk_cursor;
static bool s_trk_playing;
static int  s_trk_speed = 1;       /* 1, 4, 16 */
static int64_t s_trk_last_step_ms;
static int32_t s_trk_min_lat, s_trk_max_lat, s_trk_min_lon, s_trk_max_lon;
#endif

/* ── Tile Catalog (2 pages x 8 tiles = 16, 100% i18n catalog) ─────────── */
typedef struct {
    pk_page_id_t target;     /* PK_PAGE_COUNT = Power Modal */
    uint8_t      icon;       /* pk_navicon_id_t */
    pk_tr_id_t   label_id;   /* i18n ID */
    pk_tr_id_t   sub_id;     /* i18n subtitle ID */
    bool         primary;
    bool         danger;
} home_tile_t;

static const home_tile_t s_tiles[2][8] = {
    { /* Page 1: In-Flight */
        { PK_PAGE_PFD,       PK_NAVICON_PFD,    PK_TR_NAV_PFD,           PK_TR_UIV2_SUB_PFD,        true,  false },
        { PK_PAGE_MAP,       PK_NAVICON_MAP,    PK_TR_NAV_MAP,           PK_TR_UIV2_SUB_MAP,        true,  false },
        { PK_PAGE_TRAFFIC,   PK_NAVICON_TRF,    PK_TR_NAV_TRAFFIC,       PK_TR_UIV2_SUB_TRAFFIC,    false, false },
        { PK_PAGE_ADSB_LIST, PK_NAVICON_LIST,   PK_TR_NAV_LIST,          PK_TR_UIV2_SUB_LIST,       false, false },
        { PK_PAGE_AIRBAND,   PK_NAVICON_RADIO,  PK_TR_APTD_AIRBAND,      PK_TR_UIV2_SUB_RADIO,      false, false },
        { PK_PAGE_NEARBY,    PK_NAVICON_SEARCH, PK_TR_NAV_SEARCH,        PK_TR_UIV2_SUB_SEARCH,     false, false },
        { PK_PAGE_TRACKS,    PK_NAVICON_MAP,    PK_TR_UIV2_TILE_TRACKS,  PK_TR_UIV2_SUB_TRACKS,     false, false },
        { PK_PAGE_TOOLS,     PK_NAVICON_TOOL,   PK_TR_NAV_TOOLS,         PK_TR_UIV2_SUB_TOOLS,      false, false },
    },
    { /* Page 2: Connect & System */
        { PK_PAGE_CONNECT,    PK_NAVICON_RADIO, PK_TR_UIV2_TILE_CONNECT, PK_TR_UIV2_SUB_CONNECT,    true,  false },
        { PK_PAGE_RECORDINGS, PK_NAVICON_REC,   PK_TR_RECORDINGS_TITLE,  PK_TR_UIV2_SUB_RECORDINGS, false, false },
        { PK_PAGE_DIAG,       PK_NAVICON_DIAG,  PK_TR_NAV_DIAG,          PK_TR_UIV2_SUB_DIAG,       false, false },
        { PK_PAGE_CAL,        PK_NAVICON_LEVEL, PK_TR_DIAG_K_CALIBRATION,PK_TR_UIV2_SUB_CAL,        false, false },
        { PK_PAGE_SETTINGS,   PK_NAVICON_SET,   PK_TR_NAV_SETTINGS,      PK_TR_UIV2_SUB_SETTINGS,   false, false },
        { PK_PAGE_STORAGE,    PK_NAVICON_LIST,  PK_TR_UIV2_TILE_STORAGE, PK_TR_UIV2_SUB_STORAGE,    false, false },
        { PK_PAGE_ABOUT_FW,   PK_NAVICON_ABOUT, PK_TR_UIV2_TILE_ABOUT,   PK_TR_UIV2_SUB_ABOUT,      false, false },
        { PK_PAGE_BATTERY,    PK_NAVICON_POWER, PK_TR_NAV_POWER,         PK_TR_UIV2_SUB_POWER,      false, true  },
    }
};

static uint16_t tile_icon_color(int pg, int idx)
{
    if (pg == 0) {
        switch (idx) {
        case 0: return pk_rgb565(0x38, 0xBD, 0xF8);
        case 1: return pk_rgb565(0x22, 0xC5, 0x5E);
        case 2: return pk_rgb565(0xC0, 0x84, 0xFC);
        case 3: return pk_rgb565(0x81, 0x8C, 0xF8);
        case 4: return pk_rgb565(0xF5, 0x9E, 0x0B);
        case 5: return pk_rgb565(0x60, 0xA5, 0xFA);
        case 6: return pk_rgb565(0x34, 0xD3, 0x99);
        default: return pk_rgb565(0xF4, 0x72, 0xB6);
        }
    }
    switch (idx) {
    case 0: return pk_rgb565(0x38, 0xBD, 0xF8);
    case 1: return pk_rgb565(0xF8, 0x71, 0x71);
    case 2: return pk_rgb565(0x2D, 0xD4, 0xBF);
    case 3: return pk_rgb565(0xFB, 0x92, 0x3C);
    case 4: return pk_rgb565(0x94, 0xA3, 0xB8);
    case 5: return pk_rgb565(0x38, 0xBD, 0xF8);
    case 6: return pk_rgb565(0xC0, 0x84, 0xFC);
    default: return pk_rgb565(0xEF, 0x44, 0x44);
    }
}

/* ── Helpers ──────────────────────────────────────────────────────────── */
static void draw_centered_text(uint16_t *fb, int cx, int y, const char *s,
                               uint16_t col, pk_aa_size_t sz)
{
    if (!s || !*s) return;
    int w = pk_aa_text_width(s, sz);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, cx - w / 2, y, s, col, sz);
}

static pk_aa_size_t fit_aa_size(const char *s, int max_w, pk_aa_size_t pref)
{
    if (!s || !*s) return pref;
    pk_aa_size_t sz = pref;
    while (sz > PK_AA_XS && pk_aa_text_width(s, sz) > max_w) {
        sz = (pk_aa_size_t)(sz - 1);
    }
    return sz;
}

static void draw_btn(uint16_t *fb, int x0, int y0, int x1, int y1, int r,
                     uint16_t bg, uint16_t border, const char *label,
                     uint16_t text_col, pk_aa_size_t sz)
{
    pk_pfd_fill_round_rect(fb, x0, y0, x1, y1, r, bg);
    pk_gfx_draw_round_rect_border(fb, x0, y0, x1, y1, r, 1, border);
    pk_aa_size_t fsz = fit_aa_size(label, (x1 - x0) - 10, sz);
    int cy = (y0 + y1 - pk_aa_cell_h(fsz)) / 2;
    draw_centered_text(fb, (x0 + x1) / 2, cy, label, text_col, fsz);
}

static void draw_kv_row(uint16_t *fb, const shell_theme_t *th,
                        int x0, int y0, int x1, int h,
                        const char *k, const char *v, uint16_t vcol)
{
    pk_pfd_fill_round_rect(fb, x0, y0, x1, y0 + h, 10, th->surface2);
    const int inner_w = (x1 - x0) - 28;
    pk_aa_size_t ksz = fit_aa_size(k, inner_w * 45 / 100, PK_AA_M);
    int kw = pk_aa_text_width(k, ksz);
    int avail_v = inner_w - kw - 12;
    if (avail_v < 80) avail_v = 80;
    pk_aa_size_t vsz = fit_aa_size(v, avail_v, PK_AA_M);
    int ky = y0 + (h - pk_aa_cell_h(ksz)) / 2;
    int vy = y0 + (h - pk_aa_cell_h(vsz)) / 2;
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + 14, ky, k, th->text, ksz);
    int vw = pk_aa_text_width(v, vsz);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x1 - 14 - vw, vy, v, vcol, vsz);
}

#if !(defined(CONFIG_PK_BOARD_PROFILE_V5) && defined(ESP_PLATFORM))
static void compute_track_bounds(void)
{
    if (s_trk_pt_count <= 0) return;
    s_trk_min_lat = s_trk_max_lat = s_trk_pts[0].lat_e7;
    s_trk_min_lon = s_trk_max_lon = s_trk_pts[0].lon_e7;
    for (int i = 1; i < s_trk_pt_count; ++i) {
        if (s_trk_pts[i].lat_e7 < s_trk_min_lat) s_trk_min_lat = s_trk_pts[i].lat_e7;
        if (s_trk_pts[i].lat_e7 > s_trk_max_lat) s_trk_max_lat = s_trk_pts[i].lat_e7;
        if (s_trk_pts[i].lon_e7 < s_trk_min_lon) s_trk_min_lon = s_trk_pts[i].lon_e7;
        if (s_trk_pts[i].lon_e7 > s_trk_max_lon) s_trk_max_lon = s_trk_pts[i].lon_e7;
    }
    if (s_trk_max_lat - s_trk_min_lat < 1000) { s_trk_min_lat -= 500; s_trk_max_lat += 500; }
    if (s_trk_max_lon - s_trk_min_lon < 1000) { s_trk_min_lon -= 500; s_trk_max_lon += 500; }
}

static void load_demo_track(void)
{
    /* Realistic 64-point left-hand traffic pattern for offline bench/demo preview */
    s_trk_pt_count = 64;
    s_trk_loaded_idx = -1;
    s_trk_cursor = 0;
    s_trk_playing = true;
    s_trk_last_step_ms = esp_timer_get_time() / 1000;
    for (int i = 0; i < 64; ++i) {
        float t = (float)i / 63.0f;
        float ang = t * 2.0f * (float)M_PI;
        float x = 0.018f * cosf(ang) + 0.004f * sinf(2.0f * ang);
        float y = 0.011f * sinf(ang);
        s_trk_pts[i].lat_e7 = 233920000 + (int32_t)(y * 1e7f);
        s_trk_pts[i].lon_e7 = 1132990000 + (int32_t)(x * 1e7f);
        float climb = (t < 0.25f) ? (t * 4.0f) : (t > 0.75f ? (1.0f - t) * 4.0f : 1.0f);
        s_trk_pts[i].alt_ft = 120 + (int32_t)(climb * 1500.0f);
        s_trk_pts[i].gs_kt  = (uint16_t)(72 + (int)(climb * 38.0f));
        s_trk_pts[i].rel_s  = (uint32_t)(i * 15);
    }
    compute_track_bounds();
}

static void load_selected_track(int idx)
{
    s_trk_pt_count = 0;
    s_trk_cursor = 0;
    s_trk_playing = false;
    s_trk_loaded_idx = idx;
    if (idx < 0 || idx >= s_track_count) return;
    if (!pk_sdcard_is_mounted() || !pk_sdcard_io_acquire()) return;

    char path[64];
    snprintf(path, sizeof(path), "/sdcard/rec/%.15s/own.trk", s_track_names[idx]);
    FILE *f = fopen(path, "rb");
    if (f) {
        uint8_t hbuf[PK_REC_HEADER_LEN];
        pk_rec_header_t hdr;
        if (fread(hbuf, 1, sizeof(hbuf), f) == sizeof(hbuf) &&
            pk_rec_header_decode(hbuf, &hdr)) {
            if (fseek(f, 0, SEEK_END) == 0) {
                long fsz = ftell(f);
                long nrec = (fsz > (long)PK_REC_HEADER_LEN)
                                ? (fsz - (long)PK_REC_HEADER_LEN) / (long)PK_OWN_RECORD_LEN
                                : 0;
                long stride = (nrec > MAX_TRACK_PTS) ? (nrec / MAX_TRACK_PTS) : 1;
                if (stride < 1) stride = 1;
                (void)fseek(f, (long)PK_REC_HEADER_LEN, SEEK_SET);

                uint8_t rbuf[PK_OWN_RECORD_LEN];
                uint64_t t0 = 0;
                long seen = 0;
                while (s_trk_pt_count < MAX_TRACK_PTS &&
                       fread(rbuf, 1, sizeof(rbuf), f) == sizeof(rbuf)) {
                    if ((seen++ % stride) != 0) continue;
                    if (pk_own_rec_type_peek(rbuf) != PK_OWN_REC_SAMPLE) continue;
                    pk_own_sample_t smp;
                    pk_own_sample_decode(rbuf, &smp);
                    if ((smp.flags & PK_OWN_FLAG_GPS_FIX) == 0) continue;
                    if (t0 == 0) t0 = smp.ts_ms;
                    trk_pt_t *dst = &s_trk_pts[s_trk_pt_count++];
                    dst->lat_e7 = smp.lat_e7;
                    dst->lon_e7 = smp.lon_e7;
                    dst->alt_ft = (smp.flags & PK_OWN_FLAG_BARO_VALID)
                                      ? smp.alt_baro_ft : smp.alt_gnss_msl_ft;
                    dst->gs_kt  = (smp.gs_kt == PK_REC_GS_INVALID) ? 0 : smp.gs_kt;
                    dst->rel_s  = (smp.ts_ms >= t0) ? (uint32_t)((smp.ts_ms - t0) / 1000u) : 0u;
                }
            }
        }
        fclose(f);
    }
    pk_sdcard_io_release();
    compute_track_bounds();
}

static void scan_tracks_once(void)
{
    if (s_tracks_scanned) return;
    s_tracks_scanned = true;
    s_track_count = 0;
    s_trk_loaded_idx = -2;
    s_trk_pt_count = 0;
    s_trk_playing = false;
    if (!pk_sdcard_is_mounted() || !pk_sdcard_io_acquire()) return;
    DIR *d = opendir("/sdcard/rec");
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL && s_track_count < MAX_TRACK_LIST) {
            if (ent->d_name[0] == '.') continue;
            snprintf(s_track_names[s_track_count], sizeof(s_track_names[0]),
                     "%.15s", ent->d_name);
            s_track_count++;
        }
        closedir(d);
    }
    pk_sdcard_io_release();
    /* Sort descending (newest session first) */
    for (int i = 0; i < s_track_count; ++i) {
        for (int j = i + 1; j < s_track_count; ++j) {
            if (strcmp(s_track_names[j], s_track_names[i]) > 0) {
                char tmp[16];
                memcpy(tmp, s_track_names[i], sizeof(tmp));
                memcpy(s_track_names[i], s_track_names[j], sizeof(tmp));
                memcpy(s_track_names[j], tmp, sizeof(tmp));
            }
        }
    }
    if (s_track_count > 0) {
        s_track_sel = 0;
        load_selected_track(0);
    }
}
#endif

/* ── Legacy mode bridge ───────────────────────────────────────────────── */
static pk_ui_mode_t page_to_legacy_mode(pk_page_id_t p)
{
    switch (p) {
    case PK_PAGE_PFD:        return PK_UI_MODE_PFD;
    case PK_PAGE_MAP:        return PK_UI_MODE_MAP;
    case PK_PAGE_TRAFFIC:    return PK_UI_MODE_TRAFFIC;
    case PK_PAGE_ADSB_LIST:  return PK_UI_MODE_ADSB_LIST;
    case PK_PAGE_AIRBAND:    return PK_UI_MODE_AIRBAND;
    case PK_PAGE_RECORDINGS: return PK_UI_MODE_AIRBAND_RECORDINGS;
    case PK_PAGE_DIAG:       return PK_UI_MODE_DIAG;
    case PK_PAGE_CAL:        return PK_UI_MODE_CAL_WIZARD;
    case PK_PAGE_SETTINGS:   return PK_UI_MODE_SETTINGS;
    case PK_PAGE_ANT_ADV:    return PK_UI_MODE_ANT_ADV;
    case PK_PAGE_FW_MAINT:   return PK_UI_MODE_FIRMWARE_MAINTENANCE;
    default:                 return PK_UI_MODE_PFD;
    }
}

static pk_page_id_t legacy_mode_to_page(pk_ui_mode_t m)
{
    switch (m) {
    case PK_UI_MODE_PFD:                  return PK_PAGE_PFD;
    case PK_UI_MODE_MAP:                  return PK_PAGE_MAP;
    case PK_UI_MODE_TRAFFIC:              return PK_PAGE_TRAFFIC;
    case PK_UI_MODE_ADSB_LIST:            return PK_PAGE_ADSB_LIST;
    case PK_UI_MODE_AIRBAND:              return PK_PAGE_AIRBAND;
    case PK_UI_MODE_AIRBAND_RECORDINGS:   return PK_PAGE_RECORDINGS;
    case PK_UI_MODE_DIAG:                 return PK_PAGE_DIAG;
    case PK_UI_MODE_CAL_WIZARD:           return PK_PAGE_CAL;
    case PK_UI_MODE_SETTINGS:             return PK_PAGE_SETTINGS;
    case PK_UI_MODE_ABOUT:                return PK_PAGE_ABOUT_FW;
    case PK_UI_MODE_ANT_ADV:              return PK_PAGE_ANT_ADV;
    case PK_UI_MODE_FIRMWARE_MAINTENANCE: return PK_PAGE_FW_MAINT;
    default:                              return PK_PAGE_PFD;
    }
}

static pk_ui_mode_t s_last_synced_mode = PK_UI_MODE_PFD;

static bool s_tb_fb_valid;

static void sync_vector_map_theme(bool day)
{
#if PK_MAP_STORE_VECTOR
    pk_tile_loader_set_night(!day);
#else
    (void)day;
#endif
}

void pk_shell_set_day_theme(bool day)
{
    s_router.day_theme = day;
    s_tb_fb_valid = false;
    sync_vector_map_theme(day);
    nvs_handle_t h;
    if (nvs_open("pk_ui", NVS_READWRITE, &h) == ESP_OK) {
        (void)nvs_set_u8(h, "day_theme", day ? 1u : 0u);
        (void)nvs_commit(h);
        nvs_close(h);
    }
    ESP_LOGI(TAG, "theme set: %s", day ? "DAY" : "NIGHT");
}

void pk_shell_init(void)
{
    pk_router_init(&s_router);
    uint8_t saved_day = 0;
    nvs_handle_t h;
    if (nvs_open("pk_ui", NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_u8(h, "day_theme", &saved_day) == ESP_OK) {
            s_router.day_theme = (saved_day != 0);
        }
        nvs_close(h);
    }
    sync_vector_map_theme(s_router.day_theme);
    s_last_synced_mode = pk_ui_get_mode();
    s_toast_text[0] = '\0';
#if !(defined(CONFIG_PK_BOARD_PROFILE_V5) && defined(ESP_PLATFORM))
    s_tracks_scanned = false;
#endif
    ESP_LOGI(TAG, "UI v2 shell initialized (default: Home 1/2, theme=%s)",
             s_router.day_theme ? "DAY" : "NIGHT");
}

pk_router_t *pk_shell_router(void) { return &s_router; }
pk_page_id_t pk_shell_current_page(void) { return pk_router_current(&s_router); }

static void apply_page_entry(pk_page_id_t page)
{
    if (page == PK_PAGE_NEARBY) {
        pk_search_page_open();
        return;
    }
    if (pk_search_page_active()) pk_search_page_close();

    if (!pk_shell_owns_current_page()) {
        if (page == PK_PAGE_CAL) {
            /* User explicitly opened Calibration: go through pk_ui_cal_wizard_enter()
             * so advisor sets user_opened=true and never auto-exits back to PFD
             * when IMU accuracy is already converged (acc >= 2). */
            pk_ui_cal_wizard_enter();
        } else {
            pk_ui_mode_t lm = page_to_legacy_mode(page);
            pk_ui_set_mode(lm);
        }
        s_last_synced_mode = pk_ui_get_mode();
    }

    if (page == PK_PAGE_AIRBAND) {
        pk_airband_page_open();
    } else if (page == PK_PAGE_RECORDINGS) {
        pk_airband_recordings_page_open();
    } else if (page == PK_PAGE_FW_MAINT) {
        pk_firmware_maintenance_page_open();
    } else if (page == PK_PAGE_TRACKS) {
#if defined(CONFIG_PK_BOARD_PROFILE_V5) && defined(ESP_PLATFORM)
        pk_tracks_v5_on_enter();
#else
        s_tracks_scanned = false;
        scan_tracks_once();
#endif
    }
    s_last_synced_mode = pk_ui_get_mode();
    ESP_LOGI(TAG, "enter page=%d legacy_mode=%d owns=%d",
             (int)page, (int)s_last_synced_mode, (int)pk_shell_owns_current_page());
}

void pk_shell_navigate(pk_page_id_t page)
{
    if (page == PK_PAGE_COUNT) {
        pk_router_set_power_modal(&s_router, true);
        return;
    }
    if (pk_router_current(&s_router) == PK_PAGE_CAL && page != PK_PAGE_CAL) {
        pk_ui_cal_wizard_dismiss();
    }
    pk_router_push(&s_router, page);
    apply_page_entry(page);
}

void pk_shell_go_back(void)
{
    if (s_router.power_modal) {
        pk_router_set_power_modal(&s_router, false);
        return;
    }
    if (s_numpad.open) {
        s_numpad.open = false;
        return;
    }
    if (pk_keyboard_page_active()) {
        pk_keyboard_page_close();
        return;
    }
    if (pk_apt_detail_page_active()) {
        pk_apt_detail_page_close();
        return;
    }
    if (pk_search_page_active()) {
        pk_search_page_close();
        if (pk_router_current(&s_router) == PK_PAGE_NEARBY) {
            pk_router_pop(&s_router);
        }
        return;
    }
    if (pk_router_current(&s_router) == PK_PAGE_AIRBAND && pk_airband_page_keypad_active()) {
        pk_airband_page_keypad_close();
        return;
    }
    if (pk_router_current(&s_router) == PK_PAGE_AIRBAND) {
        pk_airband_waterfall_leave();
    }
    if (pk_router_current(&s_router) == PK_PAGE_DIAG && pk_diag_page_in_detail()) {
        pk_diag_page_leave_detail();
        return;
    }
#if defined(CONFIG_PK_BOARD_PROFILE_V5) && defined(ESP_PLATFORM)
    if (pk_router_current(&s_router) == PK_PAGE_TRACKS && pk_tracks_v5_handle_back()) {
        return;
    }
    if (pk_router_current(&s_router) == PK_PAGE_TOOLS && pk_tools_page_handle_back()) {
        return;
    }
    if (pk_router_current(&s_router) == PK_PAGE_TRAFFIC && pk_traffic_v5_handle_back()) {
        return;
    }
#endif
    if (pk_router_current(&s_router) == PK_PAGE_CAL) {
        pk_ui_cal_wizard_dismiss();
    }
    pk_router_pop(&s_router);
    pk_page_id_t cur = pk_router_current(&s_router);
    if (!pk_shell_owns_current_page()) {
        pk_ui_mode_t lm = page_to_legacy_mode(cur);
        pk_ui_set_mode(lm);
    }
    /* Sync cached legacy mode even when returning to a shell-owned page (e.g. Home)
     * so pk_shell_sync_from_legacy_mode() never hijacks back to legacy PFD. */
    s_last_synced_mode = pk_ui_get_mode();
}

void pk_shell_go_home(void)
{
    s_numpad.open = false;
    if (pk_keyboard_page_active()) pk_keyboard_page_close();
    if (pk_apt_detail_page_active()) pk_apt_detail_page_close();
    if (pk_search_page_active()) pk_search_page_close();
    if (pk_diag_page_in_detail()) pk_diag_page_leave_detail();
    if (pk_router_current(&s_router) == PK_PAGE_AIRBAND) pk_airband_waterfall_leave();
    if (pk_router_current(&s_router) == PK_PAGE_CAL) pk_ui_cal_wizard_dismiss();
    pk_router_home(&s_router);
    s_last_synced_mode = pk_ui_get_mode();
}

void pk_shell_sync_from_legacy_mode(void)
{
    /* If Nearby search modal was dismissed via its own Cancel button, pop PK_PAGE_NEARBY
     * so we return cleanly to Home instead of falling through to legacy PFD. */
    if (pk_router_current(&s_router) == PK_PAGE_NEARBY &&
        !pk_search_page_active() &&
        !pk_apt_detail_page_active() &&
        !pk_keyboard_page_active()) {
        pk_router_pop(&s_router);
    }

    pk_ui_mode_t m = pk_ui_get_mode();
    if (m != s_last_synced_mode) {
        s_last_synced_mode = m;
        pk_page_id_t target = legacy_mode_to_page(m);
        if (pk_router_current(&s_router) != target) {
            if (s_router.depth >= 2 && s_router.stack[s_router.depth - 2] == target) {
                pk_router_pop(&s_router);
            } else {
                pk_router_push(&s_router, target);
            }
        }
    }
}

void pk_shell_set_toast(const char *msg, bool is_error)
{
    if (msg && *msg) {
        snprintf(s_toast_text, sizeof(s_toast_text), "%s", msg);
        s_toast_err = is_error;
    } else {
        s_toast_text[0] = '\0';
    }
}

void pk_shell_set_demo(bool on) { s_demo_on = on; }

void pk_shell_set_subpage(bool on, const char *parent_title)
{
    s_subpage_on = on;
    if (on && parent_title) {
        snprintf(s_subpage_title, sizeof(s_subpage_title), "%s", parent_title);
    } else {
        s_subpage_title[0] = '\0';
    }
}

bool pk_shell_owns_current_page(void)
{
    switch (pk_router_current(&s_router)) {
    case PK_PAGE_HOME:
    case PK_PAGE_CONNECT:
    case PK_PAGE_TRACKS:
    case PK_PAGE_TOOLS:
    case PK_PAGE_STORAGE:
    case PK_PAGE_ABOUT_FW:
    case PK_PAGE_BATTERY:
        return true;
    default:
        return false;
    }
}

bool pk_shell_needs_animation(void)
{
    const pk_page_id_t cur = pk_router_current(&s_router);
    const int64_t now_ms = esp_timer_get_time() / 1000LL;
    if (cur == PK_PAGE_HOME && pk_level_hold_animating(&s_home_level_hold, now_ms)) {
        return true;
    }
#if defined(CONFIG_PK_BOARD_PROFILE_V5) && defined(ESP_PLATFORM)
    if (cur == PK_PAGE_TRACKS && pk_tracks_v5_is_animating()) return true;
    if (cur == PK_PAGE_TOOLS && pk_tools_page_needs_animation(now_ms)) return true;
    bool tank_alert = false;
    if (pk_tools_get_tank_badge(NULL, 0, &tank_alert, now_ms) && tank_alert) return true;
#else
    if (cur == PK_PAGE_TRACKS && s_trk_playing && s_trk_pt_count > 1) return true;
    if (cur == PK_PAGE_TOOLS && s_tool_tab == 7 && (s_sw_running || s_sw_reset_armed_ms > 0)) return true;
#endif
    return false;
}

bool pk_shell_modal_active(void)
{
    return s_router.power_modal || s_numpad.open || pk_fpl_incoming_modal_visible();
}

bool pk_shell_is_day_theme(void)
{
    return s_router.day_theme;
}

/* ── Top Bar Rendering ────────────────────────────────────────────────── */
typedef struct {
    int64_t            refreshed_us;
    pk_wifi_sta_status_t wst;
    bool               ble_conn;
    pk_gps_state_t     gps;
    bool               gps_ok;
    bool               imu_ok;
    power_snapshot_t   pwr;
    uint16_t           tfc_count;
} topbar_cache_t;

static topbar_cache_t s_tb_cache;
static EXT_RAM_BSS_ATTR aircraft_t s_tb_ac[AIRCRAFT_TABLE_CAPACITY];

static void refresh_topbar_cache(void)
{
    const int64_t now_us = esp_timer_get_time();
    if (s_tb_cache.refreshed_us != 0 && (now_us - s_tb_cache.refreshed_us) < 250000LL) {
        return;
    }
    s_tb_cache.refreshed_us = now_us;
    s_tb_cache.wst          = pk_wifi_sta_status();
    s_tb_cache.ble_conn     = ble_gatt_is_connected();
    memset(&s_tb_cache.gps, 0, sizeof(s_tb_cache.gps));
    s_tb_cache.gps_ok       = pk_gps_get(&s_tb_cache.gps);
    pk_imu_sample_t imu = {0};
    s_tb_cache.imu_ok       = pk_imu_sample_get(&imu);
    s_tb_cache.pwr          = power_service_snapshot();
    size_t n = aircraft_state_snapshot(s_tb_ac, AIRCRAFT_TABLE_CAPACITY,
                                       now_us, AIRCRAFT_STALE_AGE_US);
    /* Exclude bound own-ship from neighbor traffic count */
    uint32_t own_icao = pk_ui_get_own_icao();
    uint16_t neighbors = 0;
    for (size_t i = 0; i < n; ++i) {
        if (own_icao != 0 && s_tb_ac[i].icao24 == own_icao) continue;
        neighbors++;
    }
    s_tb_cache.tfc_count = neighbors;
}

static EXT_RAM_BSS_ATTR uint16_t s_topbar_fb[PK_DISPLAY_W * BAR_H];
static int64_t  s_tb_fb_cache_us;
static bool     s_tb_fb_show_nav;
static bool     s_tb_fb_can_back;
static bool     s_tb_fb_day;
static pk_lang_t s_tb_fb_lang;
static char     s_tb_fb_title[48];
static char     s_tb_fb_crumb[48];

static void render_topbar_impl(uint16_t *fb, const shell_theme_t *th,
                               const char *title, const char *crumb, bool show_nav)
{
    const bool zh = (pk_i18n_get_lang() == PK_LANG_ZH);

    pk_pfd_fill_rect(fb, 0, 0, PK_DISPLAY_W, BAR_H, th->topbar);
    pk_pfd_fill_rect(fb, 0, BAR_H - 1, PK_DISPLAY_W, BAR_H, th->border);

    int tx = 14;
    const bool can_back = pk_router_can_back(&s_router) || pk_search_page_active();
    if (show_nav) {
        if (can_back) {
            draw_btn(fb, BTN_LEFT_X0, BTN_TOP_Y0, BTN_LEFT_X1, BTN_TOP_Y1, 8,
                     th->surface2, th->border, pk_i18n_text(PK_TR_ANT_ADV_BACK),
                     th->text, PK_AA_S);
            draw_btn(fb, BTN_RIGHT_X0, BTN_TOP_Y0, BTN_RIGHT_X1, BTN_TOP_Y1, 8,
                     th->accent_bg, th->border, pk_i18n_text(PK_TR_UIV2_HOME),
                     th->accent, PK_AA_S);
            tx = BTN_RIGHT_X1 + 10;
        } else {
            draw_btn(fb, BTN_LEFT_X0, BTN_TOP_Y0, BTN_LEFT_X1, BTN_TOP_Y1, 8,
                     th->accent_bg, th->border, pk_i18n_text(PK_TR_UIV2_HOME),
                     th->accent, PK_AA_S);
            tx = BTN_LEFT_X1 + 10;
        }
    }

    int avail = PILL_APP_X0 - 10 - tx;
    pk_aa_size_t tsz = (pk_aa_text_width(title, PK_AA_M) <= avail) ? PK_AA_M : PK_AA_S;
    int ty = (BAR_H - pk_aa_cell_h(tsz)) / 2;
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, tx, ty, title, th->text, tsz);
    if (crumb && *crumb) {
        int tw = pk_aa_text_width(title, tsz);
        int cw = pk_aa_text_width(crumb, PK_AA_XS);
        if (tx + tw + 8 + cw <= PILL_APP_X0 - 6) {
            int cy = (BAR_H - pk_aa_cell_h(PK_AA_XS)) / 2;
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, tx + tw + 8, cy, crumb, th->muted, PK_AA_XS);
        }
    }

    /* 1. APP / BLE / Wi-Fi pill — unified 1 px subtle border */
    const bool wifi_up = (s_tb_cache.wst.state == PK_WIFI_STA_CONNECTED);
    const char *app_lbl = wifi_up ? "Wi-Fi" : (s_tb_cache.ble_conn ? "BLE*" : "APP");
    uint16_t app_dot = (s_tb_cache.ble_conn || wifi_up) ? th->green : th->accent;
    pk_pfd_fill_round_rect(fb, PILL_APP_X0, PILL_TOP_Y0, PILL_APP_X1, PILL_TOP_Y1, 7, th->surface);
    pk_gfx_draw_round_rect_border(fb, PILL_APP_X0, PILL_TOP_Y0, PILL_APP_X1, PILL_TOP_Y1, 7, 1, th->border);
    pk_pfd_fill_round_rect(fb, PILL_APP_X0 + 8, 20, PILL_APP_X0 + 16, 28, 4, app_dot);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, PILL_APP_X0 + 22,
               (BAR_H - pk_aa_cell_h(PK_AA_XS)) / 2, app_lbl, th->text, PK_AA_XS);

    /* 2. Traffic (邻机) pill — live neighbor count */
    char tfc_buf[16];
    if (zh) snprintf(tfc_buf, sizeof(tfc_buf), "交通 %u", (unsigned)s_tb_cache.tfc_count);
    else    snprintf(tfc_buf, sizeof(tfc_buf), "TFC %u",  (unsigned)s_tb_cache.tfc_count);
    uint16_t tfc_dot = (s_tb_cache.tfc_count > 0) ? th->green : th->muted;
    pk_pfd_fill_round_rect(fb, PILL_TFC_X0, PILL_TOP_Y0, PILL_TFC_X1, PILL_TOP_Y1, 7, th->surface);
    pk_gfx_draw_round_rect_border(fb, PILL_TFC_X0, PILL_TOP_Y0, PILL_TFC_X1, PILL_TOP_Y1, 7, 1, th->border);
    pk_pfd_fill_round_rect(fb, PILL_TFC_X0 + 7, 20, PILL_TFC_X0 + 15, 28, 4, tfc_dot);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, PILL_TFC_X0 + 20,
               (BAR_H - pk_aa_cell_h(PK_AA_XS)) / 2, tfc_buf,
               s_tb_cache.tfc_count > 0 ? th->text : th->muted, PK_AA_XS);

    /* 3. GNSS Signal Bars + Satellite Count pill */
    pk_pfd_fill_round_rect(fb, PILL_GNSS_X0, PILL_TOP_Y0, PILL_GNSS_X1, PILL_TOP_Y1, 7, th->surface);
    pk_gfx_draw_round_rect_border(fb, PILL_GNSS_X0, PILL_TOP_Y0, PILL_GNSS_X1, PILL_TOP_Y1, 7, 1, th->border);
    const pk_gps_state_t *g = &s_tb_cache.gps;
    int bars = 0;
    uint16_t bar_col = th->border;
    if (s_tb_cache.gps_ok && g->have_fix) {
        bars = (g->snr_max >= 35 || g->sats >= 10) ? 3
             : (g->snr_max >= 25 || g->sats >= 6)  ? 2 : 1;
        bar_col = th->green;
    } else if (g->sats_in_view > 0 || g->snr_max > 0) {
        bars = 1;
        bar_col = th->amber;
    }
    const int bh[3] = { 6, 11, 16 };
    for (int b = 0; b < 3; ++b) {
        int bx = PILL_GNSS_X0 + 8 + b * 6;
        int by1 = 33;
        int by0 = by1 - bh[b];
        pk_pfd_fill_rect(fb, bx, by0, bx + 4, by1, (b < bars) ? bar_col : th->border);
    }
    char gps_buf[24];
    int s_use  = g->sats < 0 ? 0 : (g->sats > 99 ? 99 : g->sats);
    int s_view = g->sats_in_view < 0 ? 0 : (g->sats_in_view > 99 ? 99 : g->sats_in_view);
    if (s_tb_cache.gps_ok && g->have_fix) {
        snprintf(gps_buf, sizeof(gps_buf), "GPS %d", s_use);
    } else if (s_view > 0) {
        snprintf(gps_buf, sizeof(gps_buf), "GPS 0/%d", s_view);
    } else {
        snprintf(gps_buf, sizeof(gps_buf), "GPS 0");
    }
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, PILL_GNSS_X0 + 30,
               (BAR_H - pk_aa_cell_h(PK_AA_XS)) / 2, gps_buf,
               (s_tb_cache.gps_ok && g->have_fix) ? th->text : th->amber, PK_AA_XS);

    /* 4. AHRS pill */
    pk_pfd_fill_round_rect(fb, PILL_AHRS_X0, PILL_TOP_Y0, PILL_AHRS_X1, PILL_TOP_Y1, 7, th->surface);
    pk_gfx_draw_round_rect_border(fb, PILL_AHRS_X0, PILL_TOP_Y0, PILL_AHRS_X1, PILL_TOP_Y1, 7, 1, th->border);
    pk_pfd_fill_round_rect(fb, PILL_AHRS_X0 + 7, 20, PILL_AHRS_X0 + 15, 28, 4,
                           s_tb_cache.imu_ok ? th->green : th->amber);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, PILL_AHRS_X0 + 20,
               (BAR_H - pk_aa_cell_h(PK_AA_XS)) / 2, "AHRS", th->text, PK_AA_XS);

    /* 5. Graphical Battery Gauge + %/V/USB pill (always recognizable at a glance) */
    const power_snapshot_t *pwr = &s_tb_cache.pwr;
    pk_pfd_fill_round_rect(fb, PILL_BATT_X0, PILL_TOP_Y0, PILL_BATT_X1, PILL_TOP_Y1, 7, th->surface);
    pk_gfx_draw_round_rect_border(fb, PILL_BATT_X0, PILL_TOP_Y0, PILL_BATT_X1, PILL_TOP_Y1, 7, 1, th->border);

    /* Battery icon outline (24x13 px + 2x5 px positive terminal nub) */
    const int bx0 = PILL_BATT_X0 + 8, by0 = 18, bx1 = bx0 + 24, by1 = by0 + 13;
    pk_gfx_draw_round_rect_border(fb, bx0, by0, bx1, by1, 2, 1, th->muted);
    pk_pfd_fill_rect(fb, bx1, by0 + 4, bx1 + 2, by1 - 4, th->muted);

    int fill_pct = -1;
    uint16_t batt_col = th->muted;
    char batt_buf[16];
    const bool pwr_live = !pwr->stale;
    if (pwr_live && pwr->pct_valid) {
        fill_pct = (pwr->pct_est > 100) ? 100 : (int)pwr->pct_est;
        batt_col = pwr->charging ? th->accent
                 : (fill_pct < 20) ? th->red
                 : (fill_pct < 40) ? th->amber : th->green;
        snprintf(batt_buf, sizeof(batt_buf), pwr->charging ? "%d%%+" : "%d%%", fill_pct);
    } else if (pwr_live && pwr->batt_mv >= 2500) {
        int mv = (int)pwr->batt_mv;
        fill_pct = (mv <= 3300) ? 5 : (mv >= 4150 ? 100 : (mv - 3300) * 100 / 850);
        batt_col = pwr->charging ? th->accent : (fill_pct < 20 ? th->red : th->green);
        snprintf(batt_buf, sizeof(batt_buf), "%u.%uV",
                 (unsigned)(pwr->batt_mv / 1000u), (unsigned)((pwr->batt_mv % 1000u) / 100u));
    } else if (pwr_live && pwr->vbus_present) {
        fill_pct = 100;
        batt_col = th->accent;
        snprintf(batt_buf, sizeof(batt_buf), "USB");
    } else {
        fill_pct = 0;
        batt_col = th->muted;
        snprintf(batt_buf, sizeof(batt_buf), "--%%");
    }
    if (fill_pct > 0) {
        const int inner_w = (bx1 - bx0 - 4);
        int fw = (inner_w * fill_pct + 50) / 100;
        if (fw < 2) fw = 2;
        if (fw > inner_w) fw = inner_w;
        pk_pfd_fill_rect(fb, bx0 + 2, by0 + 2, bx0 + 2 + fw, by1 - 2, batt_col);
    }
    const int tx_b = bx1 + 6;
    const int tw_b = pk_aa_text_width(batt_buf, PK_AA_XS);
    const int rem_b = (PILL_BATT_X1 - 4) - tx_b;
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
               tx_b + (rem_b > tw_b ? (rem_b - tw_b) / 2 : 0),
               (BAR_H - pk_aa_cell_h(PK_AA_XS)) / 2,
               batt_buf, (pwr_live && pwr->pct_valid && fill_pct < 20) ? th->red : th->text, PK_AA_XS);
}

static void render_topbar(uint16_t *fb, const shell_theme_t *th,
                          const char *title, const char *crumb, bool show_nav)
{
    refresh_topbar_cache();
    const bool can_back = pk_router_can_back(&s_router) || pk_search_page_active();
    const pk_lang_t lang = pk_i18n_get_lang();
    const char *t = title ? title : "";
    const char *c = crumb ? crumb : "";
    if (!s_tb_fb_valid ||
        s_tb_fb_cache_us != s_tb_cache.refreshed_us ||
        s_tb_fb_show_nav != show_nav ||
        s_tb_fb_can_back != can_back ||
        s_tb_fb_day      != s_router.day_theme ||
        s_tb_fb_lang     != lang ||
        strcmp(s_tb_fb_title, t) != 0 ||
        strcmp(s_tb_fb_crumb, c) != 0) {
        render_topbar_impl(s_topbar_fb, th, t, c, show_nav);
        s_tb_fb_valid    = true;
        s_tb_fb_cache_us = s_tb_cache.refreshed_us;
        s_tb_fb_show_nav = show_nav;
        s_tb_fb_can_back = can_back;
        s_tb_fb_day      = s_router.day_theme;
        s_tb_fb_lang     = lang;
        snprintf(s_tb_fb_title, sizeof(s_tb_fb_title), "%s", t);
        snprintf(s_tb_fb_crumb, sizeof(s_tb_fb_crumb), "%s", c);
    }
    memcpy(fb, s_topbar_fb, sizeof(s_topbar_fb));
#if defined(CONFIG_PK_BOARD_PROFILE_V5) && defined(ESP_PLATFORM)
    {
        char tbuf[16];
        bool talert = false;
        const int64_t now_ms = esp_timer_get_time() / 1000LL;
        if (pk_tools_get_tank_badge(tbuf, sizeof(tbuf), &talert, now_ms)) {
            const bool blink_on = !talert || (((now_ms / 450) & 1) == 0);
            const uint16_t bg  = talert ? (blink_on ? th->red : th->red_bg) : th->surface;
            const uint16_t bdr = talert ? th->red : th->amber;
            const uint16_t fg  = talert ? (blink_on ? pk_rgb565(255, 255, 255) : th->red) : th->amber;
            draw_btn(fb, 248, PILL_TOP_Y0, 338, PILL_TOP_Y1, 7, bg, bdr, tbuf, fg, PK_AA_XS);
        }
    }
#endif
}

static void fill_home_gutters(uint16_t *fb, uint16_t bg)
{
    const int r0_y0 = BAR_H + GRID_PAD_Y;
    const int r0_y1 = r0_y0 + TILE_H;
    const int r1_y0 = r0_y1 + GRID_GAP;
    const int r1_y1 = r1_y0 + TILE_H;

    /* 3 horizontal strips (top, middle gap, bottom) */
    pk_pfd_fill_rect(fb, 0, BAR_H, PK_DISPLAY_W, r0_y0, bg);
    pk_pfd_fill_rect(fb, 0, r0_y1, PK_DISPLAY_W, r1_y0, bg);
    pk_pfd_fill_rect(fb, 0, r1_y1, PK_DISPLAY_W, FOOT_Y, bg);

    /* 5 vertical strips across the two tile rows */
    pk_pfd_fill_rect(fb, 0, r0_y0, GRID_PAD_X, r1_y1, bg);
    for (int col = 0; col < 3; ++col) {
        int gx0 = GRID_PAD_X + (col + 1) * TILE_W + col * GRID_GAP;
        pk_pfd_fill_rect(fb, gx0, r0_y0, gx0 + GRID_GAP, r1_y1, bg);
    }
    int rx0 = GRID_PAD_X + 4 * TILE_W + 3 * GRID_GAP;
    pk_pfd_fill_rect(fb, rx0, r0_y0, PK_DISPLAY_W, r1_y1, bg);
}

static const char *tracks_page_title(void)
{
    return pk_i18n_text(PK_TR_UIV2_TILE_TRACKS);
}

static const char *page_global_title(pk_page_id_t pg)
{
    switch (pg) {
    case PK_PAGE_PFD:        return pk_i18n_text(PK_TR_NAV_PFD);
    case PK_PAGE_MAP:        return pk_i18n_text(PK_TR_MAP_TITLE);
    case PK_PAGE_TRAFFIC:    return pk_i18n_text(PK_TR_TFC_TITLE);
    case PK_PAGE_ADSB_LIST:  return pk_i18n_text(PK_TR_LIST_TITLE);
    case PK_PAGE_AIRBAND:    return pk_i18n_text(PK_TR_APTD_AIRBAND);
    case PK_PAGE_NEARBY:     return pk_i18n_text(PK_TR_SEARCH_TITLE);
    case PK_PAGE_RECORDINGS: return pk_i18n_text(PK_TR_RECORDINGS_SD_TITLE);
    case PK_PAGE_TRACKS:     return pk_i18n_text(PK_TR_UIV2_TILE_TRACKS);
    case PK_PAGE_TOOLS:      return pk_i18n_text(PK_TR_NAV_TOOLS);
    case PK_PAGE_CONNECT:    return pk_i18n_text(PK_TR_UIV2_CONN_TITLE);
    case PK_PAGE_DIAG:       return pk_i18n_text(PK_TR_DIAG_TITLE);
    case PK_PAGE_CAL:        return pk_i18n_text(PK_TR_DIAG_K_CALIBRATION);
    case PK_PAGE_SETTINGS:   return pk_i18n_text(PK_TR_SETTINGS_TITLE);
    case PK_PAGE_STORAGE:    return pk_i18n_text(PK_TR_UIV2_TILE_STORAGE);
    case PK_PAGE_ABOUT_FW:   return pk_i18n_text(PK_TR_UIV2_TILE_ABOUT);
    case PK_PAGE_BATTERY:    return pk_i18n_text(PK_TR_UIV2_PWR_TITLE);
    case PK_PAGE_FW_MAINT:   return pk_i18n_text(PK_TR_FWM_TITLE);
    case PK_PAGE_ANT_ADV:    return pk_i18n_text(PK_TR_ANT_ADV_TITLE);
    default:                 return "Pilot Kit Box";
    }
}

/* ── Page Renderers ───────────────────────────────────────────────────── */
static void render_home(uint16_t *fb, const shell_theme_t *th, uint32_t fps_est)
{
    const int pg = s_router.home_page;
    render_topbar(fb, th, "Pilot Kit Box", NULL, false);
    fill_home_gutters(fb, th->bg);

    for (int i = 0; i < 8; ++i) {
        const home_tile_t *t = &s_tiles[pg][i];
        const int col = i % 4;
        const int row = i / 4;
        const int x0 = GRID_PAD_X + col * (TILE_W + GRID_GAP);
        const int y0 = BAR_H + GRID_PAD_Y + row * (TILE_H + GRID_GAP);
        const int x1 = x0 + TILE_W;
        const int y1 = y0 + TILE_H;

        /* Only clear the 4 small 14x14 corner patches behind rounded edges */
        pk_pfd_fill_rect(fb, x0,      y0,      x0 + 14, y0 + 14, th->bg);
        pk_pfd_fill_rect(fb, x1 - 14, y0,      x1,      y0 + 14, th->bg);
        pk_pfd_fill_rect(fb, x0,      y1 - 14, x0 + 14, y1,      th->bg);
        pk_pfd_fill_rect(fb, x1 - 14, y1 - 14, x1,      y1,      th->bg);

        pk_pfd_fill_round_rect(fb, x0, y0, x1, y1, 14, th->surface);
        pk_gfx_draw_round_rect_border(fb, x0, y0, x1, y1, 14, 1,
                                      t->danger ? th->red : th->border);

        /* Icon */
        const uint8_t *bmp = pk_navicon_bitmap + (size_t)t->icon * (PK_NAVICON_W * PK_NAVICON_H / 2);
        pk_aa_blit_4bpp(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                        x0 + (TILE_W - PK_NAVICON_W) / 2, y0 + 22,
                        bmp, PK_NAVICON_W, PK_NAVICON_H, tile_icon_color(pg, i));

        /* Title (100% i18n catalog) */
        const char *lbl = pk_i18n_text(t->label_id);
        pk_aa_size_t lsz = (pk_aa_text_width(lbl, PK_AA_M) <= TILE_W - 16) ? PK_AA_M : PK_AA_S;
        draw_centered_text(fb, (x0 + x1) / 2, y0 + 106, lbl,
                           t->danger ? th->red : th->text, lsz);

        /* Subtitle (100% i18n catalog) */
        draw_centered_text(fb, (x0 + x1) / 2, y0 + 140,
                           pk_i18n_text(t->sub_id), th->muted, PK_AA_XS);

        /* Top-right live badge on key tiles */
        (void)fps_est;
        char badge[20] = {0};
        if (pg == 0 && i == 4) {
            uint32_t ch_khz = 0, hz = 0;
            if (pk_airband_get_confirmed_channel(&ch_khz, &hz) && ch_khz > 0) {
                snprintf(badge, sizeof(badge), "%u.%03u", (unsigned)(ch_khz / 1000), (unsigned)(ch_khz % 1000));
            }
        } else if (pg == 1 && i == 0) {
            pk_wifi_sta_status_t wst = pk_wifi_sta_status();
            snprintf(badge, sizeof(badge), "%s",
                     wst.state == PK_WIFI_STA_CONNECTED ? "Wi-Fi" :
                     ble_gatt_is_connected() ? "BLE*" : "BLE");
        }
        if (badge[0]) {
            int bw = pk_aa_text_width(badge, PK_AA_XS) + 12;
            pk_pfd_fill_round_rect(fb, x1 - bw - 8, y0 + 8, x1 - 8, y0 + 28, 7, th->surface2);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x1 - bw - 2, y0 + 11, badge, th->accent, PK_AA_XS);
        }
    }

    /* Footer: Clean Page Tabs + Quick Controls */
    pk_pfd_fill_rect(fb, 0, FOOT_Y, PK_DISPLAY_W, PK_DISPLAY_H, th->topbar);
    pk_pfd_fill_rect(fb, 0, FOOT_Y, PK_DISPLAY_W, FOOT_Y + 1, th->border);

    draw_btn(fb, TAB0_X0, FOOT_BTN_Y0, TAB0_X1, FOOT_BTN_Y1, 9,
             pg == 0 ? th->accent_bg : th->surface2,
             pg == 0 ? th->accent    : th->border,
             pk_i18n_text(PK_TR_UIV2_TAB_FLIGHT),
             pg == 0 ? th->accent    : th->text, PK_AA_S);
    draw_btn(fb, TAB1_X0, FOOT_BTN_Y0, TAB1_X1, FOOT_BTN_Y1, 9,
             pg == 1 ? th->accent_bg : th->surface2,
             pg == 1 ? th->accent    : th->border,
             pk_i18n_text(PK_TR_UIV2_TAB_SYSTEM),
             pg == 1 ? th->accent    : th->text, PK_AA_S);

    const uint8_t bstep = pk_backlight_step_get();
    const int brx[3][2] = { {BR0_X0, BR0_X1}, {BR1_X0, BR1_X1}, {BR2_X0, BR2_X1} };
    const char *brl[3] = { "30%", "70%", "100%" };
    for (int i = 0; i < 3; ++i) {
        const bool on = (bstep == i);
        draw_btn(fb, brx[i][0], FOOT_BTN_Y0, brx[i][1], FOOT_BTN_Y1, 8,
                 on ? th->accent_bg : th->surface2, on ? th->accent : th->border,
                 brl[i], on ? th->accent : th->text, PK_AA_S);
    }

    draw_btn(fb, THM_X0, FOOT_BTN_Y0, THM_X1, FOOT_BTN_Y1, 8,
             th->surface2, th->border,
             pk_i18n_text(s_router.day_theme ? PK_TR_THEME_NIGHT : PK_TR_THEME_DAY),
             th->text, PK_AA_S);
    /* Bottom-right Level button: requires 1 s press-and-hold with live progress bar. */
    {
        const int64_t now_ms = esp_timer_get_time() / 1000LL;
        if (s_home_level_hold.holding) {
            if (pk_level_hold_tick(&s_home_level_hold, now_ms, true) == PK_LEVEL_HOLD_COMMIT) {
                shell_commit_level();
            }
        }
        const bool  flashing = pk_level_hold_flashing(&s_home_level_hold, now_ms);
        const float prog     = pk_level_hold_progress(&s_home_level_hold, now_ms);
        pk_pfd_fill_round_rect(fb, TARE_X0, FOOT_BTN_Y0, TARE_X1, FOOT_BTN_Y1, 8,
                               flashing ? th->green : th->surface2);
        if (!flashing && prog >= 0.0f) {
            const int inner_w = (TARE_X1 - TARE_X0) - 4;
            int fw = (int)((float)inner_w * prog + 0.5f);
            if (fw < 6) fw = 6;
            if (fw > inner_w) fw = inner_w;
            pk_pfd_fill_round_rect(fb, TARE_X0 + 2, FOOT_BTN_Y0 + 2,
                                   TARE_X0 + 2 + fw, FOOT_BTN_Y1 - 2,
                                   6, th->amber);
        }
        pk_gfx_draw_round_rect_border(fb, TARE_X0, FOOT_BTN_Y0, TARE_X1, FOOT_BTN_Y1,
                                      8, 1, flashing ? th->green : th->amber);
        const char *lbl = pk_i18n_text(PK_TR_ACT_LEVEL);
        const uint16_t fg = (flashing || prog >= 0.5f) ? th->bg : th->amber;
        draw_centered_text(fb, (TARE_X0 + TARE_X1) / 2,
                           (FOOT_BTN_Y0 + FOOT_BTN_Y1 - pk_aa_cell_h(PK_AA_S)) / 2,
                           lbl, fg, PK_AA_S);
    }
}

static void conn_trunc_fit(const char *src, char *dst, size_t cap,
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

static int conn_draw_tag(uint16_t *fb, int x, int y, const char *txt,
                         uint16_t bg, uint16_t border, uint16_t fg)
{
    const int tw = pk_aa_text_width(txt, PK_AA_XS);
    const int w = tw + 14;
    const int h = 24;
    pk_pfd_fill_round_rect(fb, x, y, x + w, y + h, 12, bg);
    pk_gfx_draw_round_rect_border(fb, x, y, x + w, y + h, 12, 1, border);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x + 7,
               y + (h - PK_AA_XS_H) / 2, txt, fg, PK_AA_XS);
    return w;
}

static void conn_refresh_wifi_peers(const pk_wifi_sta_status_t *wst)
{
    pk_wifi_ap_client_t raw_ap[PK_WIFI_AP_MAX_CLIENTS];
    pk_conn_ap_in_t ap_in[PK_WIFI_AP_MAX_CLIENTS];
    size_t n_ap = 0;
    if (wst->hotspot) {
        size_t got = pk_wifi_ap_clients(raw_ap, PK_WIFI_AP_MAX_CLIENTS);
        if (got > PK_WIFI_AP_MAX_CLIENTS) got = PK_WIFI_AP_MAX_CLIENTS;
        for (size_t i = 0; i < got; ++i) {
            memcpy(ap_in[i].mac, raw_ap[i].mac, 6);
            ap_in[i].ipv4_be     = raw_ap[i].ipv4_be;
            ap_in[i].rssi        = raw_ap[i].rssi;
            ap_in[i].rssi_valid  = raw_ap[i].rssi_valid;
            ap_in[i].connected_s = raw_ap[i].connected_s;
            memcpy(ap_in[i].hostname, raw_ap[i].hostname, sizeof(ap_in[i].hostname));
        }
        n_ap = got;
    }

    pk_gdl90_wifi_endpoint_t raw_gdl[PK_CONN_NET_PEER_MAX];
    pk_conn_gdl90_in_t gdl_in[PK_CONN_NET_PEER_MAX];
    size_t n_gdl = 0;
    bool sta_ready = false;
    if (wst->state == PK_WIFI_STA_CONNECTED || wst->hotspot) {
        size_t got = pk_gdl90_wifi_endpoints(0, raw_gdl, PK_CONN_NET_PEER_MAX, &sta_ready);
        if (got > PK_CONN_NET_PEER_MAX) got = PK_CONN_NET_PEER_MAX;
        for (size_t i = 0; i < got; ++i) {
            gdl_in[i].ipv4_be = raw_gdl[i].target.ipv4_be;
            gdl_in[i].port    = raw_gdl[i].target.port;
            gdl_in[i].allowed = raw_gdl[i].allowed;
        }
        n_gdl = got;
    }

    pk_wifi_http_peer_t raw_http[PK_WIFI_HTTP_MAX_PEERS];
    pk_conn_http_in_t http_in[PK_WIFI_HTTP_MAX_PEERS];
    size_t n_http = 0;
    if (wst->state == PK_WIFI_STA_CONNECTED || wst->hotspot) {
        size_t got = pk_wifi_http_peers(raw_http, PK_WIFI_HTTP_MAX_PEERS);
        if (got > PK_WIFI_HTTP_MAX_PEERS) got = PK_WIFI_HTTP_MAX_PEERS;
        for (size_t i = 0; i < got; ++i) {
            http_in[i].ipv4_be     = raw_http[i].ipv4_be;
            http_in[i].live_audio  = raw_http[i].live_audio;
            http_in[i].http_recent = raw_http[i].http_recent;
            http_in[i].last_seen_s = raw_http[i].last_seen_s;
        }
        n_http = got;
    }

    uint32_t deny_ips[PK_CONN_NET_PEER_MAX];
    size_t n_deny = 0;
    if (!wst->hotspot && wst->state == PK_WIFI_STA_CONNECTED && !pk_gdl90_wifi_whitelist_mode()) {
        size_t got = pk_gdl90_wifi_rules(false, 0, deny_ips, PK_CONN_NET_PEER_MAX);
        if (got > PK_CONN_NET_PEER_MAX) got = PK_CONN_NET_PEER_MAX;
        n_deny = got;
    }

    s_conn_net_total = pk_conn_merge_wifi_peers(
        wst->hotspot,
        ap_in, n_ap,
        gdl_in, n_gdl,
        http_in, n_http,
        deny_ips, n_deny,
        s_conn_net_peers, PK_CONN_NET_PEER_MAX,
        &s_conn_net_active);
    if (s_conn_cli_off >= s_conn_net_total && s_conn_net_total > 0) {
        s_conn_cli_off = 0;
    }
}

static void conn_draw_net_peer_row(uint16_t *fb, const shell_theme_t *th,
                                   int rx0, int rx1, int ry0, int ry1,
                                   bool show_transport_pill, bool hotspot,
                                   const pk_conn_net_peer_t *p, bool zh)
{
    const uint16_t accent = p->blocked ? th->red
                          : p->is_ap_l2 ? (p->rssi_valid && p->rssi <= -80 ? th->amber : th->green)
                          : th->accent;
    pk_gfx_draw_accent_card(fb, rx0, ry0, rx1, ry1, 10, 5,
                            accent, th->surface2, p->blocked ? th->red : th->border);

    int tx = rx0 + 14;
    if (show_transport_pill) {
        const char *pl = hotspot ? "AP" : "LAN";
        const uint16_t pbg = p->blocked ? th->red_bg : (hotspot ? th->green_bg : th->accent_bg);
        const uint16_t pfg = p->blocked ? th->red : (hotspot ? th->green : th->accent);
        const int pw = 42, ph = 24;
        const int py = ry0 + ((ry1 - ry0) - ph) / 2;
        pk_pfd_fill_round_rect(fb, tx, py, tx + pw, py + ph, 12, pbg);
        pk_gfx_draw_round_rect_border(fb, tx, py, tx + pw, py + ph, 12, 1, pfg);
        const int tw = pk_aa_text_width(pl, PK_AA_XS);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, tx + (pw - tw) / 2,
                   py + (ph - PK_AA_XS_H) / 2, pl, pfg, PK_AA_XS);
        tx += pw + 10;
    }

    char ip_s[20], mac_s[24], elap[16];
    pk_conn_format_ipv4(ip_s, sizeof(ip_s), p->ipv4_be);
    pk_conn_format_mac(mac_s, sizeof(mac_s), p->mac);
    pk_conn_format_elapsed(elap, sizeof(elap), p->elapsed_s);

    const int btn_x0 = rx1 - 96;
    const int avail = (btn_x0 - 8) - tx;

    char l1[64], l1_fit[64];
    if (p->hostname[0] && p->ipv4_be != 0) {
        snprintf(l1, sizeof(l1), "%s · %s", p->hostname, ip_s);
    } else if (p->ipv4_be != 0 && p->has_gdl90 && p->gdl90_port != 0 && !p->is_ap_l2) {
        snprintf(l1, sizeof(l1), "%s:%u", ip_s, (unsigned)p->gdl90_port);
    } else if (p->ipv4_be != 0) {
        snprintf(l1, sizeof(l1), "%s", ip_s);
    } else if (p->hostname[0]) {
        snprintf(l1, sizeof(l1), "%s · %s", p->hostname, zh ? "分配中..." : "DHCP...");
    } else {
        snprintf(l1, sizeof(l1), "%s", zh ? "IP 分配中..." : "DHCP...");
    }
    conn_trunc_fit(l1, l1_fit, sizeof(l1_fit), PK_AA_S, avail);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, tx, ry0 + 7,
               l1_fit, p->blocked ? th->muted : th->text, PK_AA_S);

    /* Line 2: MAC/RSSI/elapsed + service tags */
    char svc[40];
    svc[0] = '\0';
    if (p->blocked) {
        snprintf(svc, sizeof(svc), "%s", zh ? "已停" : "BLOCKED");
    } else {
        size_t pos = 0;
        if (p->has_gdl90 && pos + 8 < sizeof(svc))
            pos += (size_t)snprintf(svc + pos, sizeof(svc) - pos, "%sGDL90", pos ? "·" : "");
        if (p->has_audio && pos + 10 < sizeof(svc))
            pos += (size_t)snprintf(svc + pos, sizeof(svc) - pos, "%s%s", pos ? "·" : "", zh ? "音频" : "AUD");
        if (p->has_http && !p->has_audio && pos + 8 < sizeof(svc))
            pos += (size_t)snprintf(svc + pos, sizeof(svc) - pos, "%sHTTP", pos ? "·" : "");
    }

    char l2[80], l2_fit[80];
    char mac_disp[24];
    if (show_transport_pill) {
        snprintf(mac_disp, sizeof(mac_disp), "%02X:%02X:%02X",
                 (unsigned)p->mac[3], (unsigned)p->mac[4], (unsigned)p->mac[5]);
    } else {
        snprintf(mac_disp, sizeof(mac_disp), "%s", mac_s);
    }
    if (p->has_mac && p->rssi_valid) {
        if (svc[0]) snprintf(l2, sizeof(l2), "%s · %ddBm · %s", mac_disp, (int)p->rssi, svc);
        else        snprintf(l2, sizeof(l2), "%s · %ddBm · %s", mac_disp, (int)p->rssi, elap);
    } else if (p->has_mac) {
        if (svc[0]) snprintf(l2, sizeof(l2), "%s · %s", mac_disp, svc);
        else        snprintf(l2, sizeof(l2), "%s · %s", mac_disp, elap);
    } else if (svc[0]) {
        snprintf(l2, sizeof(l2), "%s · %s", svc, p->blocked ? (zh ? "已断开" : "Denied") : elap);
    } else {
        snprintf(l2, sizeof(l2), "%s", elap);
    }
    conn_trunc_fit(l2, l2_fit, sizeof(l2_fit), PK_AA_XS, avail);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, tx, ry0 + 33,
               l2_fit, p->blocked ? th->red : th->muted, PK_AA_XS);

    /* Right action button: Kick (red) or Restore/Allow (green when blocked) */
    if (p->blocked) {
        draw_btn(fb, btn_x0, ry0 + 9, rx1 - 8, ry1 - 9, 8,
                 th->green_bg, th->green, zh ? "恢复" : "ALLOW", th->green, PK_AA_XS);
    } else {
        draw_btn(fb, btn_x0, ry0 + 9, rx1 - 8, ry1 - 9, 8,
                 th->red_bg, th->red, zh ? "断开" : "KICK", th->red, PK_AA_XS);
    }
}

static void conn_kick_net_peer(const pk_conn_net_peer_t *p, bool hotspot)
{
    if (!p) return;
    if (p->blocked) {
        if (p->ipv4_be != 0) (void)pk_gdl90_wifi_set_stopped(p->ipv4_be, false);
        return;
    }
    if (hotspot && p->has_mac) {
        (void)pk_wifi_ap_kick_client(p->mac);
    } else if (p->ipv4_be != 0) {
        (void)pk_gdl90_wifi_set_stopped(p->ipv4_be, true);
    }
}

static void render_connect_page(uint16_t *fb, const shell_theme_t *th)
{
    const bool zh = (pk_i18n_get_lang() == PK_LANG_ZH);
    render_topbar(fb, th, pk_i18n_text(PK_TR_UIV2_CONN_TITLE), "BLE · AP · LAN", true);
    pk_pfd_fill_rect(fb, 0, BAR_H, PK_DISPLAY_W, PK_DISPLAY_H, th->bg);

    pk_ble_peer_info_t bpeer;
    const bool ble_conn = ble_gatt_peer_info(&bpeer);
    const pk_wifi_sta_status_t wst = pk_wifi_sta_status();
    conn_refresh_wifi_peers(&wst);

    const size_t n_ble = ble_conn ? 1u : 0u;
    const size_t n_ap  = wst.hotspot ? s_conn_net_active : 0u;
    const size_t n_lan = (!wst.hotspot && wst.state == PK_WIFI_STA_CONNECTED) ? s_conn_net_active : 0u;
    const size_t n_tot = n_ble + n_ap + n_lan;

    /* ── Left 4 Navigation Tabs (y=58..306) ──────────────────────────── */
    const char *tab_lbls[4] = {
        zh ? "总览"       : "ALL",
        zh ? "蓝牙"       : "BLE",
        zh ? "热点台站"   : "HOTSPOT",
        zh ? "局域网台站" : "LAN",
    };
    for (int i = 0; i < 4; ++i) {
        const int y0 = SPLIT_Y0 + i * 62;
        const int y1 = y0 + 54;
        const bool on = (s_conn_tab == i);
        pk_pfd_fill_round_rect(fb, SPLIT_LEFT_X0, y0, SPLIT_LEFT_X1, y1, 11,
                               on ? th->accent_bg : th->surface);
        pk_gfx_draw_round_rect_border(fb, SPLIT_LEFT_X0, y0, SPLIT_LEFT_X1, y1, 11, 1,
                                      on ? th->accent : th->border);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, SPLIT_LEFT_X0 + 12,
                   y0 + (54 - PK_AA_S_H) / 2, tab_lbls[i], on ? th->accent : th->text, PK_AA_S);

        char badge[12];
        uint16_t bcol = th->muted;
        if (i == 0) {
            snprintf(badge, sizeof(badge), "%u", (unsigned)n_tot);
            bcol = n_tot > 0 ? th->green : th->muted;
        } else if (i == 1) {
            snprintf(badge, sizeof(badge), "%u", (unsigned)n_ble);
            bcol = ble_conn ? th->green : th->muted;
        } else if (i == 2) {
            if (wst.hotspot) {
                snprintf(badge, sizeof(badge), "%u", (unsigned)n_ap);
                bcol = n_ap > 0 ? th->green : th->accent;
            } else {
                snprintf(badge, sizeof(badge), "OFF");
            }
        } else {
            if (!wst.hotspot && wst.state == PK_WIFI_STA_CONNECTED) {
                snprintf(badge, sizeof(badge), "%u", (unsigned)n_lan);
                bcol = n_lan > 0 ? th->green : th->accent;
            } else if (!wst.hotspot && wst.state == PK_WIFI_STA_CONNECTING) {
                snprintf(badge, sizeof(badge), "...");
                bcol = th->amber;
            } else {
                snprintf(badge, sizeof(badge), "OFF");
            }
        }
        const int bw = pk_aa_text_width(badge, PK_AA_XS) + 12;
        const int bx0 = SPLIT_LEFT_X1 - 10 - bw;
        const int by0 = y0 + (54 - 24) / 2;
        pk_pfd_fill_round_rect(fb, bx0, by0, bx0 + bw, by0 + 24, 12,
                               on ? th->surface : th->surface2);
        pk_gfx_draw_round_rect_border(fb, bx0, by0, bx0 + bw, by0 + 24, 12, 1, bcol);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, bx0 + 6,
                   by0 + (24 - PK_AA_XS_H) / 2, badge, bcol, PK_AA_XS);
    }

    /* ── Left Bottom Live Channel Summary Card (y=312..468) ──────────── */
    {
        const int sy0 = SPLIT_Y0 + 4 * 62 + 4;
        pk_pfd_fill_round_rect(fb, SPLIT_LEFT_X0, sy0, SPLIT_LEFT_X1, SPLIT_Y1, 12, th->surface);
        pk_gfx_draw_round_rect_border(fb, SPLIT_LEFT_X0, sy0, SPLIT_LEFT_X1, SPLIT_Y1, 12, 1, th->border);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, SPLIT_LEFT_X0 + 12, sy0 + 10,
                   zh ? "实时接入" : "CHANNELS", th->muted, PK_AA_XS);

        pk_ble_airband_status_t abs = {0};
        ble_gatt_airband_status(&abs);

        char row1[28], row2[28], row3[28];
        snprintf(row1, sizeof(row1), "%s",
                 ble_conn ? (zh ? "1 已连" : "1 ON")
                          : (pk_ble_enabled_get() ? (zh ? "广播中" : "ADV") : (zh ? "已关" : "OFF")));
        snprintf(row2, sizeof(row2), wst.hotspot ? (zh ? "%u 接入" : "%u CLI") : (zh ? "未开启" : "OFF"),
                 (unsigned)n_ap);
        snprintf(row3, sizeof(row3),
                 (!wst.hotspot && wst.state == PK_WIFI_STA_CONNECTED)
                     ? (zh ? "%u 接入" : "%u PEER") : (zh ? "未开启" : "OFF"),
                 (unsigned)n_lan);

        const int ry_base = sy0 + 34;
        const char *k_lbl[3] = {
            zh ? "蓝牙"   : "BLE",
            zh ? "热点"   : "AP",
            zh ? "局域网" : "LAN",
        };
        const char *v_lbl[3] = { row1, row2, row3 };
        const uint16_t v_col[3] = {
            ble_conn ? th->green : th->amber,
            wst.hotspot ? (n_ap > 0 ? th->green : th->accent) : th->muted,
            (!wst.hotspot && wst.state == PK_WIFI_STA_CONNECTED)
                ? (n_lan > 0 ? th->green : th->accent) : th->muted,
        };
        for (int r = 0; r < 3; ++r) {
            const int r0 = ry_base + r * 30;
            pk_pfd_fill_round_rect(fb, SPLIT_LEFT_X0 + 10, r0, SPLIT_LEFT_X1 - 10, r0 + 25, 7, th->surface2);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, SPLIT_LEFT_X0 + 18, r0 + 4,
                       k_lbl[r], th->muted, PK_AA_XS);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                       SPLIT_LEFT_X1 - 18 - pk_aa_text_width(v_lbl[r], PK_AA_XS), r0 + 4,
                       v_lbl[r], v_col[r], PK_AA_XS);
        }
        char efbs[36];
        snprintf(efbs, sizeof(efbs), "USB %s · %s",
                 zh ? "在线" : "ON",
                 (ble_conn || pk_gdl90_wifi_ready() || abs.subscribed)
                     ? "GDL90" : (zh ? "待机" : "IDLE"));
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, SPLIT_LEFT_X0 + 12, SPLIT_Y1 - 24,
                   efbs, th->muted, PK_AA_XS);
    }

    /* ── Right Main Panel ────────────────────────────────────────────── */
    pk_pfd_fill_round_rect(fb, SPLIT_RIGHT_X0, SPLIT_Y0, SPLIT_RIGHT_X1, SPLIT_Y1, 12, th->surface);
    pk_gfx_draw_round_rect_border(fb, SPLIT_RIGHT_X0, SPLIT_Y0, SPLIT_RIGHT_X1, SPLIT_Y1, 12, 1, th->border);

    const int rx0 = SPLIT_RIGHT_X0 + 14, rx1 = SPLIT_RIGHT_X1 - 14, y = SPLIT_Y0 + 14;

    if (s_conn_tab == 0) {
        /* ── TAB 0: OVERVIEW / ALL CONNECTED DEVICES ── */
        const int cw = (rx1 - rx0 - 16) / 3;
        const int ky0 = y, ky1 = y + 60;
        for (int k = 0; k < 3; ++k) {
            const int kx0 = rx0 + k * (cw + 8);
            const int kx1 = (k == 2) ? rx1 : (kx0 + cw);
            pk_pfd_fill_round_rect(fb, kx0, ky0, kx1, ky1, 10, th->surface2);
            pk_gfx_draw_round_rect_border(fb, kx0, ky0, kx1, ky1, 10, 1, th->border);
            char val[24], sub[28];
            const char *lbl = "";
            uint16_t vc = th->muted;
            if (k == 0) {
                lbl = zh ? "总接入设备" : "TOTAL";
                snprintf(val, sizeof(val), "%u", (unsigned)n_tot);
                snprintf(sub, sizeof(sub), "%s %u · %s %u",
                         zh ? "蓝牙" : "BLE", (unsigned)n_ble,
                         wst.hotspot ? (zh ? "热点" : "AP") : (zh ? "局域网" : "LAN"),
                         (unsigned)(n_ap + n_lan));
                vc = n_tot > 0 ? th->green : th->muted;
            } else if (k == 1) {
                lbl = zh ? "蓝牙 BLE" : "BLE";
                snprintf(val, sizeof(val), "%u", (unsigned)n_ble);
                snprintf(sub, sizeof(sub), "%s",
                         ble_conn ? (bpeer.encrypted ? (zh ? "已加密" : "ENC") : (zh ? "已连接" : "LINK"))
                                  : (pk_ble_enabled_get() ? (zh ? "广播中" : "ADV") : (zh ? "已关闭" : "OFF")));
                vc = ble_conn ? th->green : th->amber;
            } else {
                lbl = wst.hotspot ? (zh ? "热点台站" : "HOTSPOT")
                                  : (zh ? "局域网台站" : "LAN");
                snprintf(val, sizeof(val), "%u", (unsigned)(wst.hotspot ? n_ap : n_lan));
                if (wst.hotspot) {
                    snprintf(sub, sizeof(sub), "192.168.4.1");
                    vc = n_ap > 0 ? th->green : th->accent;
                } else if (wst.state == PK_WIFI_STA_CONNECTED) {
                    pk_conn_format_ipv4(sub, sizeof(sub), wst.ipv4_be);
                    vc = n_lan > 0 ? th->green : th->accent;
                } else {
                    snprintf(sub, sizeof(sub), "%s", zh ? "未连接" : "OFFLINE");
                }
            }
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, kx0 + 10, ky0 + 6, lbl, th->muted, PK_AA_XS);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, kx1 - 12 - pk_aa_text_width(val, PK_AA_M),
                       ky0 + 4, val, vc, PK_AA_M);
            char sfit[28];
            conn_trunc_fit(sub, sfit, sizeof(sfit), PK_AA_XS, (kx1 - kx0) - 20);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, kx0 + 10, ky1 - 22, sfit, th->muted, PK_AA_XS);
        }

        /* Unified device rows: BLE peer (if connected) + all Wi-Fi peers (AP or LAN) */
        const size_t total_rows = n_ble + s_conn_net_total;
        if (s_conn_all_off >= total_rows && total_rows > 0) s_conn_all_off = 0;

        char shdr[48];
        snprintf(shdr, sizeof(shdr), zh ? "当前设备列表 (%u)" : "ACTIVE & BLOCKED (%u)",
                 (unsigned)total_rows);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx0 + 2, y + 72, shdr, th->text, PK_AA_S);
        if (total_rows > CONN_ALL_PAGE_SZ) {
            const size_t cur_pg = s_conn_all_off / CONN_ALL_PAGE_SZ + 1;
            const size_t tot_pg = (total_rows + CONN_ALL_PAGE_SZ - 1) / CONN_ALL_PAGE_SZ;
            char pinfo[24];
            snprintf(pinfo, sizeof(pinfo), "%u/%u", (unsigned)cur_pg, (unsigned)tot_pg);
            if (s_conn_all_off > 0) {
                draw_btn(fb, rx1 - 178, y + 66, rx1 - 114, y + 96, 7,
                         th->surface2, th->border, "<", th->text, PK_AA_S);
            }
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                       rx1 - 106 + (40 - pk_aa_text_width(pinfo, PK_AA_XS)) / 2,
                       y + 73, pinfo, th->muted, PK_AA_XS);
            if (s_conn_all_off + CONN_ALL_PAGE_SZ < total_rows) {
                draw_btn(fb, rx1 - 64, y + 66, rx1, y + 96, 7,
                         th->surface2, th->border, ">", th->text, PK_AA_S);
            }
        }

        if (total_rows == 0) {
            const int ey0 = y + 106, ey1 = y + 272;
            pk_pfd_fill_round_rect(fb, rx0, ey0, rx1, ey1, 11, th->surface2);
            pk_gfx_draw_round_rect_border(fb, rx0, ey0, rx1, ey1, 11, 1, th->border);
            draw_centered_text(fb, (rx0 + rx1) / 2, ey0 + 52,
                               zh ? "当前暂无设备接入" : "No devices connected",
                               th->muted, PK_AA_S);
            char hsub[64];
            snprintf(hsub, sizeof(hsub), "BLE: %s", pk_ble_device_name());
            draw_centered_text(fb, (rx0 + rx1) / 2, ey0 + 92, hsub, th->accent, PK_AA_XS);
            draw_centered_text(fb, (rx0 + rx1) / 2, ey0 + 118,
                               zh ? "可在左侧切换 热点台站 或 局域网台站 进行管理"
                                  : "Use Hotspot or LAN tabs on the left to manage Wi-Fi",
                               th->muted, PK_AA_XS);
        } else {
            size_t show = total_rows - s_conn_all_off;
            if (show > CONN_ALL_PAGE_SZ) show = CONN_ALL_PAGE_SZ;
            for (size_t i = 0; i < show; ++i) {
                const size_t gi = s_conn_all_off + i;
                const int ry0 = y + 104 + (int)i * 66;
                const int ry1 = ry0 + 60;
                if (ble_conn && gi == 0) {
                    pk_gfx_draw_accent_card(fb, rx0, ry0, rx1, ry1, 10, 5,
                                            th->green, th->surface2, th->border);
                    const int px = rx0 + 14, py = ry0 + (60 - 24) / 2;
                    pk_pfd_fill_round_rect(fb, px, py, px + 42, py + 24, 12, th->accent_bg);
                    pk_gfx_draw_round_rect_border(fb, px, py, px + 42, py + 24, 12, 1, th->accent);
                    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                               px + (42 - pk_aa_text_width("BLE", PK_AA_XS)) / 2,
                               py + (24 - PK_AA_XS_H) / 2, "BLE", th->accent, PK_AA_XS);

                    const int tx = px + 52;
                    const int avail = (rx1 - 104) - tx;
                    char mac_s[24], elap[16], tfit[36], mline[72], mfit[72];
                    pk_conn_format_mac(mac_s, sizeof(mac_s), bpeer.addr);
                    pk_conn_format_elapsed(elap, sizeof(elap), bpeer.connected_s);
                    conn_trunc_fit(bpeer.name[0] ? bpeer.name : mac_s, tfit, sizeof(tfit), PK_AA_S, avail);
                    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, tx, ry0 + 7, tfit, th->text, PK_AA_S);

                    char mac_short[16];
                    snprintf(mac_short, sizeof(mac_short), "%02X:%02X:%02X",
                             (unsigned)bpeer.addr[3], (unsigned)bpeer.addr[4], (unsigned)bpeer.addr[5]);
                    if (bpeer.rssi_valid) {
                        snprintf(mline, sizeof(mline), "%s%s%ddBm · %s%s",
                                 bpeer.name[0] ? mac_short : "", bpeer.name[0] ? " · " : "",
                                 (int)bpeer.rssi, elap,
                                 bpeer.is_owner ? (zh ? " · 主控" : " · OWN") : "");
                    } else {
                        snprintf(mline, sizeof(mline), "%s%sMTU %u · %s",
                                 bpeer.name[0] ? mac_short : "", bpeer.name[0] ? " · " : "",
                                 (unsigned)bpeer.mtu, elap);
                    }
                    conn_trunc_fit(mline, mfit, sizeof(mfit), PK_AA_XS, avail);
                    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, tx, ry0 + 34, mfit, th->muted, PK_AA_XS);
                    draw_btn(fb, rx1 - 96, ry0 + 10, rx1 - 8, ry1 - 10, 8,
                             th->red_bg, th->red, zh ? "断开" : "KICK", th->red, PK_AA_XS);
                } else {
                    const size_t wi = gi - n_ble;
                    if (wi < s_conn_net_total) {
                        conn_draw_net_peer_row(fb, th, rx0, rx1, ry0, ry1,
                                               true, wst.hotspot, &s_conn_net_peers[wi], zh);
                    }
                }
            }
        }
    } else if (s_conn_tab == 1) {
        /* ── TAB 1: DEDICATED BLE MANAGEMENT ── */
        const bool ble_en = pk_ble_enabled_get();
        const uint32_t pair_rem = ble_gatt_airband_owner_window_remaining_s();

        pk_pfd_fill_round_rect(fb, rx0, y, rx1, y + 48, 10, th->surface2);
        pk_gfx_draw_round_rect_border(fb, rx0, y, rx1, y + 48, 10, 1, th->border);
        {
            char name_fit[40];
            conn_trunc_fit(pk_ble_device_name(), name_fit, sizeof(name_fit), PK_AA_S, 310);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx0 + 14,
                       y + (48 - PK_AA_S_H) / 2, name_fit, th->accent, PK_AA_S);

            char st_lbl[32];
            uint16_t scol = ble_en ? th->green : th->muted;
            if (pair_rem > 0) {
                snprintf(st_lbl, sizeof(st_lbl), "%s %lus",
                         zh ? "配对中" : "PAIR", (unsigned long)pair_rem);
                scol = th->amber;
            } else {
                snprintf(st_lbl, sizeof(st_lbl), "%s",
                         pk_i18n_text(ble_en ? PK_TR_SWITCH_ON : PK_TR_SWITCH_OFF));
            }
            const int sw = pk_aa_text_width(st_lbl, PK_AA_XS) + 16;
            const int sx = rx1 - 10 - sw;
            pk_pfd_fill_round_rect(fb, sx, y + 11, sx + sw, y + 37, 13, th->surface);
            pk_gfx_draw_round_rect_border(fb, sx, y + 11, sx + sw, y + 37, 13, 1, scol);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, sx + 8,
                       y + (48 - PK_AA_XS_H) / 2, st_lbl, scol, PK_AA_XS);
        }

        {
            char shdr[40];
            snprintf(shdr, sizeof(shdr), zh ? "蓝牙已连接设备 (%u)" : "BLE PEER (%u)",
                     (unsigned)n_ble);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx0 + 2, y + 62,
                       shdr, th->muted, PK_AA_XS);
        }

        const int cy0 = y + 86, cy1 = y + 234;
        if (ble_conn) {
            pk_gfx_draw_accent_card(fb, rx0, cy0, rx1, cy1, 11, 5,
                                    th->green, th->surface2, th->border);
            char mac_str[24];
            pk_conn_format_mac(mac_str, sizeof(mac_str), bpeer.addr);
            const bool has_name = (bpeer.name[0] != '\0');
            char title_fit[36];
            conn_trunc_fit(has_name ? bpeer.name : mac_str, title_fit, sizeof(title_fit),
                           PK_AA_M, (rx1 - 122) - (rx0 + 18));
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx0 + 18, cy0 + 14,
                       title_fit, th->text, PK_AA_M);

            draw_btn(fb, rx1 - 110, cy0 + 12, rx1 - 12, cy0 + 50, 9,
                     th->red_bg, th->red, zh ? "断开" : "KICK", th->red, PK_AA_S);

            char elap[16], meta[80], mfit[80];
            pk_conn_format_elapsed(elap, sizeof(elap), bpeer.connected_s);
            if (has_name && bpeer.rssi_valid) {
                snprintf(meta, sizeof(meta), "%s · %ddBm · MTU %u · %s",
                         mac_str, (int)bpeer.rssi, (unsigned)bpeer.mtu, elap);
            } else if (has_name) {
                snprintf(meta, sizeof(meta), "%s · MTU %u · %s",
                         mac_str, (unsigned)bpeer.mtu, elap);
            } else if (bpeer.rssi_valid) {
                snprintf(meta, sizeof(meta), "%ddBm · MTU %u · %s",
                         (int)bpeer.rssi, (unsigned)bpeer.mtu, elap);
            } else {
                snprintf(meta, sizeof(meta), "MTU %u · %s", (unsigned)bpeer.mtu, elap);
            }
            conn_trunc_fit(meta, mfit, sizeof(mfit), PK_AA_XS, (rx1 - 16) - (rx0 + 18));
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx0 + 18, cy0 + 62,
                       mfit, th->muted, PK_AA_XS);

            int tx = rx0 + 18;
            const int ty = cy0 + 98;
            tx += conn_draw_tag(fb, tx, ty,
                                bpeer.encrypted ? (zh ? "加密" : "ENC") : (zh ? "未加密" : "OPEN"),
                                bpeer.encrypted ? th->green_bg : th->surface,
                                bpeer.encrypted ? th->green : th->border,
                                bpeer.encrypted ? th->green : th->muted) + 8;
            if (bpeer.is_owner) {
                tx += conn_draw_tag(fb, tx, ty, zh ? "主控" : "OWNER",
                                    th->accent_bg, th->accent, th->accent) + 8;
            }
            if (bpeer.sub_traffic) {
                tx += conn_draw_tag(fb, tx, ty, "GDL90",
                                    th->green_bg, th->green, th->green) + 8;
            }
            if (bpeer.sub_audio) {
                (void)conn_draw_tag(fb, tx, ty, zh ? "音频" : "AUDIO",
                                    th->green_bg, th->green, th->green);
            }
        } else {
            pk_pfd_fill_round_rect(fb, rx0, cy0, rx1, cy1, 11, th->surface2);
            pk_gfx_draw_round_rect_border(fb, rx0, cy0, rx1, cy1, 11, 1, th->border);
            draw_centered_text(fb, (rx0 + rx1) / 2, cy0 + 46,
                               zh ? "暂无已连接蓝牙设备" : "No BLE device connected",
                               th->muted, PK_AA_S);
            draw_centered_text(fb, (rx0 + rx1) / 2, cy0 + 84,
                               ble_en ? (zh ? "正在广播，等待设备接入" : "Advertising — waiting for peer")
                                      : (zh ? "蓝牙已关闭" : "BLE is disabled"),
                               th->muted, PK_AA_XS);
        }

        const int by0 = SPLIT_Y1 - 64, by1 = SPLIT_Y1 - 12;
        const int mid = rx0 + (rx1 - rx0) / 2;
        draw_btn(fb, rx0, by0, mid - 6, by1, 10,
                 th->accent_bg, th->accent,
                 pk_i18n_text(pair_rem > 0 ? PK_TR_UIV2_CONN_STOP_PAIR : PK_TR_AIRBAND_PAIR),
                 th->accent, PK_AA_S);
        draw_btn(fb, mid + 6, by0, rx1, by1, 10,
                 th->surface2, th->border,
                 pk_i18n_text(ble_en ? PK_TR_UIV2_CONN_BLE_OFF_REBOOT : PK_TR_UIV2_CONN_BLE_ON_REBOOT),
                 th->text, PK_AA_S);
    } else if (s_conn_tab == 2) {
        /* ── TAB 2: DEDICATED HOTSPOT AP MODE ── */
        pk_pfd_fill_round_rect(fb, rx0, y, rx1, y + 46, 10, th->surface2);
        pk_gfx_draw_round_rect_border(fb, rx0, y, rx1, y + 46, 10, 1, th->border);
        {
            char ip_s[20], tl[64], tr[64], tr_fit[64];
            pk_conn_format_ipv4(ip_s, sizeof(ip_s), wst.ipv4_be);
            if (wst.hotspot) {
                snprintf(tl, sizeof(tl), "%s %s", zh ? "热点台站运行中" : "HOTSPOT ACTIVE",
                         wst.ipv4_be ? ip_s : "192.168.4.1");
            } else {
                snprintf(tl, sizeof(tl), "%s", zh ? "热点台站未开启" : "HOTSPOT OFF");
            }
            snprintf(tr, sizeof(tr), "%s / pilotkit",
                     wst.hotspot && wst.ssid[0] ? wst.ssid : pk_ble_device_name());
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx0 + 12,
                       y + (46 - PK_AA_S_H) / 2, tl, wst.hotspot ? th->green : th->muted, PK_AA_S);
            const int tl_w = pk_aa_text_width(tl, PK_AA_S);
            const int tr_avail = (rx1 - 12) - (rx0 + 12 + tl_w + 10);
            if (tr_avail > 40) {
                conn_trunc_fit(tr, tr_fit, sizeof(tr_fit), PK_AA_XS, tr_avail);
                const int tw = pk_aa_text_width(tr_fit, PK_AA_XS);
                pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx1 - 12 - tw,
                           y + (46 - PK_AA_XS_H) / 2, tr_fit, th->accent, PK_AA_XS);
            }
        }

        if (wst.hotspot) {
            char chdr[40];
            snprintf(chdr, sizeof(chdr), zh ? "热点已连设备 (%u)" : "AP CLIENTS (%u)",
                     (unsigned)s_conn_net_total);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx0 + 2, y + 60,
                       chdr, th->text, PK_AA_S);
            if (s_conn_net_total > 0) {
                draw_btn(fb, rx1 - 116, y + 54, rx1, y + 86, 8,
                         th->red_bg, th->red, zh ? "全部断开" : "KICK ALL",
                         th->red, PK_AA_XS);
            }

            if (s_conn_net_total > 0) {
                size_t show = s_conn_net_total - s_conn_cli_off;
                if (show > CONN_CLI_PAGE_SZ) show = CONN_CLI_PAGE_SZ;
                for (size_t i = 0; i < show; ++i) {
                    const int ry0 = y + 94 + (int)i * 62;
                    conn_draw_net_peer_row(fb, th, rx0, rx1, ry0, ry0 + 56,
                                           false, true, &s_conn_net_peers[s_conn_cli_off + i], zh);
                }
                if (s_conn_net_total > CONN_CLI_PAGE_SZ) {
                    const int py0 = y + 284, py1 = y + 316;
                    const size_t cur_pg = s_conn_cli_off / CONN_CLI_PAGE_SZ + 1;
                    const size_t tot_pg = (s_conn_net_total + CONN_CLI_PAGE_SZ - 1) / CONN_CLI_PAGE_SZ;
                    char pinfo[24];
                    snprintf(pinfo, sizeof(pinfo), "%u / %u", (unsigned)cur_pg, (unsigned)tot_pg);
                    if (s_conn_cli_off > 0) {
                        draw_btn(fb, rx0, py0, rx0 + 116, py1, 8, th->surface2, th->border,
                                 pk_i18n_text(PK_TR_UIV2_CONN_PREV), th->text, PK_AA_XS);
                    }
                    draw_centered_text(fb, (rx0 + rx1) / 2, py0 + (32 - PK_AA_XS_H) / 2,
                                       pinfo, th->muted, PK_AA_XS);
                    if (s_conn_cli_off + CONN_CLI_PAGE_SZ < s_conn_net_total) {
                        draw_btn(fb, rx1 - 116, py0, rx1, py1, 8, th->surface2, th->border,
                                 pk_i18n_text(PK_TR_UIV2_CONN_NEXT), th->text, PK_AA_XS);
                    }
                }
            } else {
                const int ey0 = y + 94, ey1 = y + 244;
                pk_pfd_fill_round_rect(fb, rx0, ey0, rx1, ey1, 11, th->surface2);
                pk_gfx_draw_round_rect_border(fb, rx0, ey0, rx1, ey1, 11, 1, th->border);
                draw_centered_text(fb, (rx0 + rx1) / 2, ey0 + 48,
                                   zh ? "暂无设备接入热点" : "No devices connected to hotspot",
                                   th->muted, PK_AA_S);
                char hcred[80];
                snprintf(hcred, sizeof(hcred), "SSID: %s   PASS: pilotkit",
                         wst.ssid[0] ? wst.ssid : pk_ble_device_name());
                draw_centered_text(fb, (rx0 + rx1) / 2, ey0 + 88, hcred, th->accent, PK_AA_XS);
            }
        } else {
            const int ey0 = y + 66, ey1 = y + 250;
            pk_pfd_fill_round_rect(fb, rx0, ey0, rx1, ey1, 11, th->surface2);
            pk_gfx_draw_round_rect_border(fb, rx0, ey0, rx1, ey1, 11, 1, th->border);
            draw_centered_text(fb, (rx0 + rx1) / 2, ey0 + 44,
                               zh ? "热点台站未开启" : "Hotspot station is off",
                               th->text, PK_AA_S);
            draw_centered_text(fb, (rx0 + rx1) / 2, ey0 + 84,
                               (!wst.hotspot && wst.state != PK_WIFI_STA_DISCONNECTED)
                                   ? (zh ? "当前正在局域网台站模式，请先关闭再开启热点"
                                         : "Disconnect LAN station first before starting Hotspot")
                                   : (zh ? "开启后设备可直连本机热点，可单台断开"
                                         : "Devices join this box directly with per-client kick"),
                               th->muted, PK_AA_XS);
            char hcred[80];
            snprintf(hcred, sizeof(hcred), "SSID: %s   PASS: pilotkit", pk_ble_device_name());
            draw_centered_text(fb, (rx0 + rx1) / 2, ey0 + 122, hcred, th->accent, PK_AA_XS);
        }

        const int by0 = SPLIT_Y1 - 64, by1 = SPLIT_Y1 - 12;
        if (wst.hotspot) {
            draw_btn(fb, rx0, by0, rx1, by1, 10,
                     th->red_bg, th->red, zh ? "关闭热点台站" : "STOP HOTSPOT", th->red, PK_AA_S);
        } else if (wst.state != PK_WIFI_STA_DISCONNECTED) {
            draw_btn(fb, rx0, by0, rx1, by1, 10,
                     th->red_bg, th->red, zh ? "先断开局域网台站" : "DISCONNECT LAN FIRST",
                     th->red, PK_AA_S);
        } else {
            draw_btn(fb, rx0, by0, rx1, by1, 10,
                     th->accent_bg, th->accent, zh ? "开启热点台站" : "START HOTSPOT",
                     th->accent, PK_AA_S);
        }
    } else {
        /* ── TAB 3: DEDICATED LAN / STA MODE + LAN TERMINALS & KICK/RESTORE ── */
        pk_wifi_scan_status_t scan = pk_wifi_sta_scan_results(s_conn_ap_off, s_conn_aps, CONN_AP_PAGE_SZ);
        if (scan.state == PK_WIFI_SCAN_READY) {
            if (s_conn_ap_off >= scan.count && scan.count > 0) {
                s_conn_ap_off = 0;
                scan = pk_wifi_sta_scan_results(0, s_conn_aps, CONN_AP_PAGE_SZ);
            }
            s_conn_ap_total = scan.count;
            size_t rem = (scan.count > s_conn_ap_off) ? (scan.count - s_conn_ap_off) : 0;
            s_conn_ap_cnt = rem > CONN_AP_PAGE_SZ ? CONN_AP_PAGE_SZ : rem;
        } else {
            s_conn_ap_total = 0;
            s_conn_ap_cnt = 0;
        }

        /* Top STA network status strip */
        pk_pfd_fill_round_rect(fb, rx0, y, rx1, y + 46, 10, th->surface2);
        pk_gfx_draw_round_rect_border(fb, rx0, y, rx1, y + 46, 10, 1, th->border);
        if (wst.hotspot) {
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx0 + 12,
                       y + (46 - PK_AA_XS_H) / 2,
                       zh ? "当前为热点台站模式，先关闭热点即可接入局域网"
                          : "Hotspot active — stop Hotspot first to join LAN Wi-Fi",
                       th->amber, PK_AA_XS);
        } else if (wst.state == PK_WIFI_STA_CONNECTED && wst.ipv4_be != 0) {
            char ip_s[20], tl[96], tl_fit[96];
            pk_conn_format_ipv4(ip_s, sizeof(ip_s), wst.ipv4_be);
            if (wst.ssid[0] && wst.rssi != 0) {
                snprintf(tl, sizeof(tl), "%s · %s · %ddBm", wst.ssid, ip_s, (int)wst.rssi);
            } else if (wst.ssid[0]) {
                snprintf(tl, sizeof(tl), "%s · %s", wst.ssid, ip_s);
            } else {
                snprintf(tl, sizeof(tl), "STA %s", ip_s);
            }
            conn_trunc_fit(tl, tl_fit, sizeof(tl_fit), PK_AA_XS, (rx1 - 104) - (rx0 + 12));
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx0 + 12,
                       y + (46 - PK_AA_XS_H) / 2, tl_fit, th->green, PK_AA_XS);
            draw_btn(fb, rx1 - 92, y + 7, rx1 - 8, y + 39, 7,
                     th->red_bg, th->red, zh ? "断开" : "LEAVE", th->red, PK_AA_XS);
        } else if (wst.state == PK_WIFI_STA_CONNECTING) {
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx0 + 12,
                       y + (46 - PK_AA_S_H) / 2, pk_i18n_text(PK_TR_UIV2_CONN_CONNECTING),
                       th->amber, PK_AA_S);
        } else if (wst.state == PK_WIFI_STA_FAILED) {
            char fb_s[48];
            snprintf(fb_s, sizeof(fb_s), "%s (%u)", pk_i18n_text(PK_TR_WIFI_STA_FAILED),
                     (unsigned)wst.disconnect_reason);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx0 + 12,
                       y + (46 - PK_AA_S_H) / 2, fb_s, th->red, PK_AA_S);
        } else {
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx0 + 12,
                       y + (46 - PK_AA_S_H) / 2,
                       zh ? "局域网台站未连接" : "LAN Station Offline", th->muted, PK_AA_S);
        }

        const bool sta_online = (!wst.hotspot && wst.state == PK_WIFI_STA_CONNECTED);
        const bool show_lan_devices = sta_online && (s_conn_sta_view == 0);

        /* Sub-view toggle strip when STA is connected: [接入设备(N)] [扫描网络] */
        int list_top = y + 54;
        if (sta_online) {
            const int sw = (rx1 - rx0 - 8) / 2;
            char sv0[32], sv1[32];
            if (s_conn_net_active != s_conn_net_total) {
                snprintf(sv0, sizeof(sv0), zh ? "接入设备 (%u/%u)" : "DEVICES (%u/%u)",
                         (unsigned)s_conn_net_active, (unsigned)s_conn_net_total);
            } else {
                snprintf(sv0, sizeof(sv0), zh ? "接入设备 (%u)" : "DEVICES (%u)",
                         (unsigned)s_conn_net_active);
            }
            snprintf(sv1, sizeof(sv1), "%s", zh ? "扫描切换网络" : "SCAN NETWORKS");
            draw_btn(fb, rx0, y + 54, rx0 + sw, y + 88, 8,
                     s_conn_sta_view == 0 ? th->accent_bg : th->surface2,
                     s_conn_sta_view == 0 ? th->accent : th->border,
                     sv0, s_conn_sta_view == 0 ? th->accent : th->muted, PK_AA_XS);
            draw_btn(fb, rx0 + sw + 8, y + 54, rx1, y + 88, 8,
                     s_conn_sta_view == 1 ? th->accent_bg : th->surface2,
                     s_conn_sta_view == 1 ? th->accent : th->border,
                     sv1, s_conn_sta_view == 1 ? th->accent : th->muted, PK_AA_XS);
            list_top = y + 96;
        }

        if (show_lan_devices) {
            if (s_conn_net_total > 0) {
                size_t show = s_conn_net_total - s_conn_cli_off;
                if (show > CONN_CLI_PAGE_SZ) show = CONN_CLI_PAGE_SZ;
                for (size_t i = 0; i < show; ++i) {
                    const int ry0 = list_top + (int)i * 62;
                    conn_draw_net_peer_row(fb, th, rx0, rx1, ry0, ry0 + 56,
                                           false, false, &s_conn_net_peers[s_conn_cli_off + i], zh);
                }
                if (s_conn_net_total > CONN_CLI_PAGE_SZ) {
                    const int py0 = list_top + 188, py1 = list_top + 220;
                    const size_t cur_pg = s_conn_cli_off / CONN_CLI_PAGE_SZ + 1;
                    const size_t tot_pg = (s_conn_net_total + CONN_CLI_PAGE_SZ - 1) / CONN_CLI_PAGE_SZ;
                    char pinfo[24];
                    snprintf(pinfo, sizeof(pinfo), "%u / %u", (unsigned)cur_pg, (unsigned)tot_pg);
                    if (s_conn_cli_off > 0) {
                        draw_btn(fb, rx0, py0, rx0 + 116, py1, 8, th->surface2, th->border,
                                 pk_i18n_text(PK_TR_UIV2_CONN_PREV), th->text, PK_AA_XS);
                    }
                    draw_centered_text(fb, (rx0 + rx1) / 2, py0 + (32 - PK_AA_XS_H) / 2,
                                       pinfo, th->muted, PK_AA_XS);
                    if (s_conn_cli_off + CONN_CLI_PAGE_SZ < s_conn_net_total) {
                        draw_btn(fb, rx1 - 116, py0, rx1, py1, 8, th->surface2, th->border,
                                 pk_i18n_text(PK_TR_UIV2_CONN_NEXT), th->text, PK_AA_XS);
                    }
                }
            } else {
                const int ey0 = list_top, ey1 = list_top + 148;
                pk_pfd_fill_round_rect(fb, rx0, ey0, rx1, ey1, 11, th->surface2);
                pk_gfx_draw_round_rect_border(fb, rx0, ey0, rx1, ey1, 11, 1, th->border);
                draw_centered_text(fb, (rx0 + rx1) / 2, ey0 + 44,
                                   zh ? "暂无外部设备接入" : "No active LAN devices",
                                   th->muted, PK_AA_S);
                char ip_s[20], sub[64];
                pk_conn_format_ipv4(ip_s, sizeof(ip_s), wst.ipv4_be);
                snprintf(sub, sizeof(sub), "GDL90 / HTTP: %s", ip_s);
                draw_centered_text(fb, (rx0 + rx1) / 2, ey0 + 84, sub, th->accent, PK_AA_XS);
            }
        } else if (!wst.hotspot && s_conn_ap_cnt > 0) {
            for (size_t i = 0; i < s_conn_ap_cnt; ++i) {
                const pk_wifi_scan_network_t *ap = &s_conn_aps[i];
                const int ry0 = list_top + (int)i * 58;
                const int ry1 = ry0 + 50;
                const uint16_t rssi_col = ap->rssi > -65 ? th->green
                                        : (ap->rssi > -80 ? th->accent : th->amber);
                pk_gfx_draw_accent_card(fb, rx0, ry0, rx1, ry1, 10, 5,
                                        rssi_col, th->surface2, th->border);
                pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx0 + 16,
                           ry0 + (50 - PK_AA_S_H) / 2, ap->ssid, th->text, PK_AA_S);
                char rbuf[40];
                snprintf(rbuf, sizeof(rbuf), "%s  %ddBm",
                         pk_i18n_text(ap->open ? PK_TR_UIV2_CONN_OPEN : PK_TR_UIV2_CONN_WPA),
                         (int)ap->rssi);
                int rw = pk_aa_text_width(rbuf, PK_AA_XS);
                pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx1 - 14 - rw,
                           ry0 + (50 - PK_AA_XS_H) / 2, rbuf, rssi_col, PK_AA_XS);
            }
            if (s_conn_ap_total > CONN_AP_PAGE_SZ) {
                const int py0 = list_top + 178, py1 = list_top + 214;
                const size_t cur_pg = s_conn_ap_off / CONN_AP_PAGE_SZ + 1;
                const size_t tot_pg = (s_conn_ap_total + CONN_AP_PAGE_SZ - 1) / CONN_AP_PAGE_SZ;
                char pinfo[48];
                snprintf(pinfo, sizeof(pinfo), "%u/%u (%u AP)",
                         (unsigned)cur_pg, (unsigned)tot_pg, (unsigned)s_conn_ap_total);
                if (s_conn_ap_off > 0) {
                    draw_btn(fb, rx0, py0, rx0 + 120, py1, 8, th->surface2, th->border,
                             pk_i18n_text(PK_TR_UIV2_CONN_PREV), th->text, PK_AA_XS);
                }
                draw_centered_text(fb, (rx0 + rx1) / 2, py0 + (36 - PK_AA_XS_H) / 2,
                                   pinfo, th->muted, PK_AA_XS);
                if (s_conn_ap_off + CONN_AP_PAGE_SZ < s_conn_ap_total) {
                    draw_btn(fb, rx1 - 120, py0, rx1, py1, 8, th->surface2, th->border,
                             pk_i18n_text(PK_TR_UIV2_CONN_NEXT), th->text, PK_AA_XS);
                }
            }
        } else {
            const char *msg = (scan.state == PK_WIFI_SCAN_RUNNING)
                                  ? pk_i18n_text(PK_TR_UIV2_CONN_SCANNING)
                                  : pk_i18n_text(PK_TR_UIV2_CONN_TAP_SCAN);
            const int ey0 = list_top + 8, ey1 = list_top + 146;
            pk_pfd_fill_round_rect(fb, rx0, ey0, rx1, ey1, 11, th->surface2);
            pk_gfx_draw_round_rect_border(fb, rx0, ey0, rx1, ey1, 11, 1, th->border);
            draw_centered_text(fb, (rx0 + rx1) / 2, ey0 + 56, msg,
                               scan.state == PK_WIFI_SCAN_RUNNING ? th->amber : th->muted, PK_AA_S);
        }

        const int by0 = SPLIT_Y1 - 64, by1 = SPLIT_Y1 - 12;
        const int bw = (rx1 - rx0 - 16) / 3;
        draw_btn(fb, rx0, by0, rx0 + bw, by1, 9,
                 th->accent_bg, th->accent, pk_i18n_text(PK_TR_UIV2_CONN_SCAN_WIFI), th->accent, PK_AA_S);
        draw_btn(fb, rx0 + bw + 8, by0, rx0 + 2 * bw + 8, by1, 9,
                 th->surface2, th->border, pk_i18n_text(PK_TR_UIV2_CONN_MANUAL_WIFI), th->text, PK_AA_S);
        draw_btn(fb, rx0 + 2 * bw + 16, by0, rx1, by1, 9,
                 th->red_bg, th->red, zh ? "关闭 Wi-Fi" : "STOP WI-FI", th->red, PK_AA_S);
    }
}

/* Helper: compact stepper box for E6B tools (label + tappable value + [-][+]) */
static void draw_tool_stepper(uint16_t *fb, const shell_theme_t *th,
                              int x0, int y0, int x1, int h,
                              const char *label, const char *val)
{
    pk_pfd_fill_round_rect(fb, x0, y0, x1, y0 + h, 10, th->surface2);
    const int bw = 54, vw = 136;
    const int bx_plus = x1 - 8 - bw;
    const int vx0 = bx_plus - vw - 6;
    const int bx_minus = vx0 - bw - 6;
    const int label_max = (bx_minus - x0) - 18;
    pk_aa_size_t lsz = fit_aa_size(label, label_max > 60 ? label_max : 60, PK_AA_S);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + 12,
               y0 + (h - pk_aa_cell_h(lsz)) / 2, label, th->muted, lsz);
    /* [-] [tappable value pill] [+] right aligned */
    draw_btn(fb, bx_minus, y0 + 5, bx_minus + bw, y0 + h - 5, 8,
             th->surface, th->border, "-", th->text, PK_AA_M);
    draw_btn(fb, vx0, y0 + 5, vx0 + vw, y0 + h - 5, 8,
             th->surface, th->accent, val, th->accent, PK_AA_S);
    draw_btn(fb, bx_plus, y0 + 5, bx_plus + bw, y0 + h - 5, 8,
             th->surface, th->border, "+", th->text, PK_AA_M);
}

/* Returns -1 for minus, +1 for plus, 2 for center value tap, 0 for miss */
static int hit_tool_stepper(int x, int y, int x0, int y0, int x1, int h)
{
    if (y < y0 || y >= y0 + h) return 0;
    const int bw = 54, vw = 136;
    const int bx_plus = x1 - 8 - bw;
    const int vx0 = bx_plus - vw - 6;
    const int bx_minus = vx0 - bw - 6;
    if (x >= bx_minus - 4 && x < bx_minus + bw + 3) return -1;
    if (x >= vx0 + 3      && x < vx0 + vw - 3)      return 2;
    if (x >= bx_plus - 3  && x < bx_plus + bw + 4)  return +1;
    return 0;
}

static void open_tool_numpad(int *target, const char *title, const char *unit,
                             int min_v, int max_v, bool allow_neg, bool wrap_360,
                             const int *presets, int n_presets)
{
    memset(&s_numpad, 0, sizeof(s_numpad));
    s_numpad.open      = true;
    s_numpad.target    = target;
    s_numpad.title     = title ? title : "";
    s_numpad.unit      = unit ? unit : "";
    s_numpad.min_v     = min_v;
    s_numpad.max_v     = max_v;
    s_numpad.allow_neg = allow_neg;
    s_numpad.wrap_360  = wrap_360;
    s_numpad.n_presets = (n_presets > 5) ? 5 : n_presets;
    for (int i = 0; i < s_numpad.n_presets; ++i) s_numpad.presets[i] = presets[i];
    snprintf(s_numpad.buf, sizeof(s_numpad.buf), "%d", target ? *target : 0);
    s_numpad.pristine  = true;
}

static void format_sw_us(int64_t us, char *buf, size_t sz)
{
    if (us < 0) us = 0;
    int64_t tot_s = us / 1000000LL;
    int64_t rem_us = us % 1000000LL;
    int mins = (int)(tot_s / 60LL);
    int secs = (int)(tot_s % 60LL);
    snprintf(buf, sz, "%02d:%02d.%06lld", mins, secs, (long long)rem_us);
}

static void render_tools_page(uint16_t *fb, const shell_theme_t *th, int64_t now_ms)
{
    render_topbar(fb, th, pk_i18n_text(PK_TR_NAV_TOOLS), "E6B · Pilot-Kit", true);
#if defined(CONFIG_PK_BOARD_PROFILE_V5) && defined(ESP_PLATFORM)
    pk_tools_page_render(fb, now_ms);
    return;
#endif
    pk_pfd_fill_rect(fb, 0, BAR_H, PK_DISPLAY_W, PK_DISPLAY_H, th->bg);

    static const pk_tr_id_t tab_ids[8] = {
        PK_TR_UIV2_TOOL_XWIND, PK_TR_UIV2_TOOL_WCA,  PK_TR_UIV2_TOOL_DA,
        PK_TR_UIV2_TOOL_TOD,   PK_TR_UIV2_TOOL_FUEL, PK_TR_UIV2_TOOL_TURN,
        PK_TR_UIV2_TOOL_UNIT,  PK_TR_UIV2_TOOL_TIMER
    };
    for (int i = 0; i < 8; ++i) {
        int y0 = SPLIT_Y0 + i * 51;
        bool on = (s_tool_tab == i);
        draw_btn(fb, SPLIT_LEFT_X0, y0, SPLIT_LEFT_X1, y0 + 45, 9,
                 on ? th->accent_bg : th->surface, on ? th->accent : th->border,
                 pk_i18n_text(tab_ids[i]), on ? th->accent : th->text, PK_AA_S);
    }

    pk_pfd_fill_round_rect(fb, SPLIT_RIGHT_X0, SPLIT_Y0, SPLIT_RIGHT_X1, SPLIT_Y1, 12, th->surface);
    pk_gfx_draw_round_rect_border(fb, SPLIT_RIGHT_X0, SPLIT_Y0, SPLIT_RIGHT_X1, SPLIT_Y1, 12, 1, th->border);

    const int rx0 = SPLIT_RIGHT_X0 + 14, rx1 = SPLIT_RIGHT_X1 - 14, y = SPLIT_Y0 + 14;
    char v1[32], v2[32], v3[32], v4[32], out1[64], out2[64];

    if (s_tool_tab == 0) {
        /* 1. Crosswind & Headwind (Pilot-Kit App calculateCrosswindAndHeadwind) */
        float rad = (float)(s_calc_wdir - s_calc_rwy) * 0.0174532925f;
        int hw = (int)lroundf((float)s_calc_wspd * cosf(rad));
        int xw = (int)lroundf((float)s_calc_wspd * sinf(rad));
        snprintf(v1, sizeof(v1), "RWY %03d", s_calc_rwy);
        snprintf(v2, sizeof(v2), "%03d deg", s_calc_wdir);
        snprintf(v3, sizeof(v3), "%d kt", s_calc_wspd);
        draw_tool_stepper(fb, th, rx0, y,       rx1, 52, pk_i18n_text(PK_TR_UIV2_TOOL_RWY), v1);
        draw_tool_stepper(fb, th, rx0, y + 60,  rx1, 52, pk_i18n_text(PK_TR_UIV2_TOOL_WDIR), v2);
        draw_tool_stepper(fb, th, rx0, y + 120, rx1, 52, pk_i18n_text(PK_TR_UIV2_TOOL_WSPD), v3);

        snprintf(out1, sizeof(out1), "%s  %d kt",
                 pk_i18n_text(hw >= 0 ? PK_TR_UIV2_TOOL_HEADWIND : PK_TR_UIV2_TOOL_TAILWIND), abs(hw));
        snprintf(out2, sizeof(out2), "%s  %d kt",
                 pk_i18n_text(xw >= 0 ? PK_TR_UIV2_TOOL_RIGHT_XW : PK_TR_UIV2_TOOL_LEFT_XW), abs(xw));
        const bool warn = abs(xw) >= 15;
        pk_pfd_fill_round_rect(fb, rx0, y + 196, rx1, y + 354, 12, warn ? th->red_bg : th->accent_bg);
        pk_gfx_draw_round_rect_border(fb, rx0, y + 196, rx1, y + 354, 12, 2, warn ? th->red : th->accent);
        draw_centered_text(fb, (rx0 + rx1) / 2, y + 224, out1, th->text, PK_AA_L);
        draw_centered_text(fb, (rx0 + rx1) / 2, y + 286, out2, warn ? th->red : th->accent, PK_AA_L);
    } else if (s_tool_tab == 1) {
        /* 2. Wind Correction Angle, True Heading & Ground Speed (App E6B) */
        float tc_r = (float)s_calc_tc * 0.0174532925f;
        float wd_r = (float)s_calc_wdir * 0.0174532925f;
        float tas = (float)(s_calc_tas > 30 ? s_calc_tas : 30);
        float swc = ((float)s_calc_wspd / tas) * sinf(wd_r - tc_r);
        if (swc > 0.99f) swc = 0.99f;
        if (swc < -0.99f) swc = -0.99f;
        float wca_r = asinf(swc);
        int wca_d = (int)lroundf(wca_r * 57.2957795f);
        int th_d = ((s_calc_tc + wca_d) % 360 + 360) % 360;
        int gs = (int)lroundf(tas * cosf(wca_r) - (float)s_calc_wspd * cosf(wd_r - tc_r));
        if (gs < 0) gs = 0;

        snprintf(v1, sizeof(v1), "%03d deg", s_calc_tc);
        snprintf(v2, sizeof(v2), "%d kt", s_calc_tas);
        snprintf(v3, sizeof(v3), "%03d deg", s_calc_wdir);
        snprintf(v4, sizeof(v4), "%d kt", s_calc_wspd);
        draw_tool_stepper(fb, th, rx0, y,       rx1, 50, pk_i18n_text(PK_TR_UIV2_TOOL_COURSE), v1);
        draw_tool_stepper(fb, th, rx0, y + 56,  rx1, 50, pk_i18n_text(PK_TR_UIV2_TOOL_TAS), v2);
        draw_tool_stepper(fb, th, rx0, y + 112, rx1, 50, pk_i18n_text(PK_TR_UIV2_TOOL_WDIR), v3);
        draw_tool_stepper(fb, th, rx0, y + 168, rx1, 50, pk_i18n_text(PK_TR_UIV2_TOOL_WSPD), v4);

        snprintf(out1, sizeof(out1), "WCA %+d deg  |  TH %03d", wca_d, th_d);
        snprintf(out2, sizeof(out2), "GS  %d kt", gs);
        pk_pfd_fill_round_rect(fb, rx0, y + 232, rx1, y + 368, 12, th->accent_bg);
        pk_gfx_draw_round_rect_border(fb, rx0, y + 232, rx1, y + 368, 12, 2, th->accent);
        draw_centered_text(fb, (rx0 + rx1) / 2, y + 256, out1, th->text, PK_AA_M);
        draw_centered_text(fb, (rx0 + rx1) / 2, y + 306, out2, th->accent, PK_AA_L);
    } else if (s_tool_tab == 2) {
        /* 3. Density Altitude & TAS (App calculateDensityAltitude + calculateTrueAirspeed) */
        float isa = 15.0f - 0.00198f * (float)s_calc_pa;
        int da = (int)lroundf((float)s_calc_pa + 118.8f * ((float)s_calc_oat - isa));
        /* TAS = IAS * sqrt(rho0 / rho), rho/rho0 approx (1 - 6.875e-6*DA)^4.256 */
        float d_ratio = powf(fmaxf(0.1f, 1.0f - 6.87535e-6f * (float)da), 4.25588f);
        int tas_est = (int)lroundf((float)s_calc_ias / sqrtf(d_ratio));

        snprintf(v1, sizeof(v1), "%d ft", s_calc_pa);
        snprintf(v2, sizeof(v2), "%d C", s_calc_oat);
        snprintf(v3, sizeof(v3), "%d kt", s_calc_ias);
        draw_tool_stepper(fb, th, rx0, y,       rx1, 52, pk_i18n_text(PK_TR_UIV2_TOOL_PA), v1);
        draw_tool_stepper(fb, th, rx0, y + 60,  rx1, 52, pk_i18n_text(PK_TR_UIV2_TOOL_OAT), v2);
        draw_tool_stepper(fb, th, rx0, y + 120, rx1, 52, pk_i18n_text(PK_TR_UIV2_TOOL_IAS), v3);

        snprintf(out1, sizeof(out1), "DA %d ft  (ISA %+.1f C)", da, (float)s_calc_oat - isa);
        snprintf(out2, sizeof(out2), "TAS  %d kt", tas_est);
        pk_pfd_fill_round_rect(fb, rx0, y + 196, rx1, y + 354, 12, th->accent_bg);
        pk_gfx_draw_round_rect_border(fb, rx0, y + 196, rx1, y + 354, 12, 2, th->accent);
        draw_centered_text(fb, (rx0 + rx1) / 2, y + 228, out1, th->text, PK_AA_M);
        draw_centered_text(fb, (rx0 + rx1) / 2, y + 286, out2, th->accent, PK_AA_L);
    } else if (s_tool_tab == 3) {
        /* 4. 3 deg Top of Descent & VSI (App calculateTopofDescent) */
        int diff = s_calc_cur_alt > s_calc_tgt_alt ? (s_calc_cur_alt - s_calc_tgt_alt) : 0;
        float tod_nm = (float)diff / 1000.0f * 3.0f;
        int vs_fpm = (int)lroundf((float)s_calc_gs * 5.31f); /* tan(3 deg) * 6076 / 60 = 5.31 */
        float time_min = (vs_fpm > 0) ? ((float)diff / (float)vs_fpm) : 0.0f;

        snprintf(v1, sizeof(v1), "%d ft", s_calc_cur_alt);
        snprintf(v2, sizeof(v2), "%d ft", s_calc_tgt_alt);
        snprintf(v3, sizeof(v3), "%d kt", s_calc_gs);
        draw_tool_stepper(fb, th, rx0, y,       rx1, 52, pk_i18n_text(PK_TR_UIV2_TOOL_CUR_ALT), v1);
        draw_tool_stepper(fb, th, rx0, y + 60,  rx1, 52, pk_i18n_text(PK_TR_UIV2_TOOL_TGT_ALT), v2);
        draw_tool_stepper(fb, th, rx0, y + 120, rx1, 52, pk_i18n_text(PK_TR_UIV2_TOOL_GS), v3);

        snprintf(out1, sizeof(out1), "TOD  %.1f NM   (%.1f min)", tod_nm, time_min);
        snprintf(out2, sizeof(out2), "%s  -%d fpm", pk_i18n_text(PK_TR_UIV2_TOOL_VSI), vs_fpm);
        pk_pfd_fill_round_rect(fb, rx0, y + 196, rx1, y + 354, 12, th->accent_bg);
        pk_gfx_draw_round_rect_border(fb, rx0, y + 196, rx1, y + 354, 12, 2, th->accent);
        draw_centered_text(fb, (rx0 + rx1) / 2, y + 226, out1, th->accent, PK_AA_M);
        draw_centered_text(fb, (rx0 + rx1) / 2, y + 286, out2, th->text, PK_AA_M);
    } else if (s_tool_tab == 4) {
        /* 5. Time-Speed-Distance & Fuel Endurance (App E6B) */
        float ete_hr = (s_calc_gs > 0) ? ((float)s_calc_dist / (float)s_calc_gs) : 0.0f;
        int ete_m = (int)lroundf(ete_hr * 60.0f);
        float endur_hr = (s_calc_flow_g > 0) ? ((float)s_calc_fuel_g / (float)s_calc_flow_g) : 0.0f;
        int end_m = (int)lroundf(endur_hr * 60.0f);
        float fuel_req = ete_hr * (float)s_calc_flow_g;
        const bool low_fuel = fuel_req > (float)s_calc_fuel_g * 0.8f;

        snprintf(v1, sizeof(v1), "%d NM", s_calc_dist);
        snprintf(v2, sizeof(v2), "%d kt", s_calc_gs);
        snprintf(v3, sizeof(v3), "%d gal", s_calc_fuel_g);
        snprintf(v4, sizeof(v4), "%d gph", s_calc_flow_g);
        draw_tool_stepper(fb, th, rx0, y,       rx1, 50, pk_i18n_text(PK_TR_UIV2_TOOL_DIST), v1);
        draw_tool_stepper(fb, th, rx0, y + 56,  rx1, 50, pk_i18n_text(PK_TR_UIV2_TOOL_GS), v2);
        draw_tool_stepper(fb, th, rx0, y + 112, rx1, 50, pk_i18n_text(PK_TR_UIV2_TOOL_FUEL_QTY), v3);
        draw_tool_stepper(fb, th, rx0, y + 168, rx1, 50, pk_i18n_text(PK_TR_UIV2_TOOL_FUEL_FLOW), v4);

        snprintf(out1, sizeof(out1), "%s %dh%02dm   |   %s %dh%02dm",
                 pk_i18n_text(PK_TR_UIV2_TOOL_ETE), ete_m / 60, ete_m % 60,
                 pk_i18n_text(PK_TR_UIV2_TOOL_ENDUR), end_m / 60, end_m % 60);
        snprintf(out2, sizeof(out2), "%s %.1f gal / %d gal",
                 pk_i18n_text(PK_TR_UIV2_TOOL_FUEL_REQ), fuel_req, s_calc_fuel_g);
        pk_pfd_fill_round_rect(fb, rx0, y + 232, rx1, y + 368, 12, low_fuel ? th->red_bg : th->accent_bg);
        pk_gfx_draw_round_rect_border(fb, rx0, y + 232, rx1, y + 368, 12, 2, low_fuel ? th->red : th->accent);
        draw_centered_text(fb, (rx0 + rx1) / 2, y + 258, out1, th->text, PK_AA_S);
        draw_centered_text(fb, (rx0 + rx1) / 2, y + 308, out2, low_fuel ? th->red : th->accent, PK_AA_M);
    } else if (s_tool_tab == 5) {
        /* 6. Standard Rate Turn (3 deg/s) Bank Angle & Turn Radius (App E6B) */
        float bank_deg = atanf((float)s_calc_turn_tas / 364.0f) * 57.2957795f;
        float radius_nm = (float)s_calc_turn_tas / (60.0f * (float)M_PI);
        snprintf(v1, sizeof(v1), "%d kt", s_calc_turn_tas);
        draw_tool_stepper(fb, th, rx0, y, rx1, 56, pk_i18n_text(PK_TR_UIV2_TOOL_TAS), v1);

        snprintf(out1, sizeof(out1), "%.1f deg", bank_deg);
        snprintf(out2, sizeof(out2), "%.2f NM", radius_nm);
        draw_kv_row(fb, th, rx0, y + 76,  rx1, 56, pk_i18n_text(PK_TR_UIV2_TOOL_BANK), out1, th->accent);
        draw_kv_row(fb, th, rx0, y + 144, rx1, 56, pk_i18n_text(PK_TR_UIV2_TOOL_RADIUS), out2, th->green);
        draw_kv_row(fb, th, rx0, y + 212, rx1, 52, "360 deg (3 deg/s)", "120 s (2 min)", th->muted);
    } else if (s_tool_tab == 6) {
        /* 7. Aviation Unit Converter (6 categories ported from Pilot-Kit App UnitConverter) */
        static const pk_tr_id_t cats[6] = {
            PK_TR_UIV2_TOOL_SPEED, PK_TR_UIV2_TOOL_DIST_U, PK_TR_UIV2_TOOL_ALTITUDE,
            PK_TR_UIV2_TOOL_PRESSURE, PK_TR_UIV2_TOOL_TEMP, PK_TR_UIV2_TOOL_FUEL_U
        };
        const int cw = (rx1 - rx0 - 25) / 6;
        for (int c = 0; c < 6; ++c) {
            int cx0 = rx0 + c * (cw + 5);
            bool on = (s_unit_cat == c);
            draw_btn(fb, cx0, y, cx0 + cw, y + 40, 8,
                     on ? th->accent_bg : th->surface2, on ? th->accent : th->border,
                     pk_i18n_text(cats[c]), on ? th->accent : th->text, PK_AA_XS);
        }
        int val = s_unit_val[s_unit_cat];
        char r1[40], r2[40], r3[40];
        const char *k1 = "", *k2 = "", *k3 = "";
        switch (s_unit_cat) {
        case 0: /* Speed */
            k1 = "kt"; k2 = "km/h"; k3 = "mph / m/s";
            snprintf(r1, sizeof(r1), "%d kt", val);
            snprintf(r2, sizeof(r2), "%.1f km/h", (float)val * 1.852f);
            snprintf(r3, sizeof(r3), "%.1f mph  |  %.1f m/s", (float)val * 1.15078f, (float)val * 0.514444f);
            break;
        case 1: /* Distance */
            k1 = "NM"; k2 = "km"; k3 = "SM";
            snprintf(r1, sizeof(r1), "%d NM", val);
            snprintf(r2, sizeof(r2), "%.1f km", (float)val * 1.852f);
            snprintf(r3, sizeof(r3), "%.1f SM", (float)val * 1.15078f);
            break;
        case 2: /* Altitude */
            k1 = "ft"; k2 = "m"; k3 = "FL";
            snprintf(r1, sizeof(r1), "%d ft", val);
            snprintf(r2, sizeof(r2), "%.0f m", (float)val * 0.3048f);
            snprintf(r3, sizeof(r3), "FL%03d", val / 100);
            break;
        case 3: /* Pressure */
            k1 = "hPa"; k2 = "inHg"; k3 = "mmHg";
            snprintf(r1, sizeof(r1), "%d hPa", val);
            snprintf(r2, sizeof(r2), "%.2f inHg", (float)val * 0.02953f);
            snprintf(r3, sizeof(r3), "%.1f mmHg", (float)val * 0.750062f);
            break;
        case 4: /* Temp */
            k1 = "C"; k2 = "F"; k3 = "K";
            snprintf(r1, sizeof(r1), "%d C", val);
            snprintf(r2, sizeof(r2), "%.1f F", (float)val * 1.8f + 32.0f);
            snprintf(r3, sizeof(r3), "%.1f K", (float)val + 273.15f);
            break;
        default: /* Fuel 100LL */
            k1 = "US gal"; k2 = "L"; k3 = "lb / kg (100LL)";
            snprintf(r1, sizeof(r1), "%d gal", val);
            snprintf(r2, sizeof(r2), "%.1f L", (float)val * 3.78541f);
            snprintf(r3, sizeof(r3), "%.0f lb  |  %.1f kg", (float)val * 6.0f, (float)val * 2.72155f);
            break;
        }
        draw_kv_row(fb, th, rx0, y + 54,  rx1, 52, k1, r1, th->accent);
        pk_gfx_draw_round_rect_border(fb, rx0, y + 54, rx1, y + 106, 10, 2, th->accent);
        draw_kv_row(fb, th, rx0, y + 116, rx1, 52, k2, r2, th->text);
        draw_kv_row(fb, th, rx0, y + 178, rx1, 52, k3, r3, th->text);
        draw_centered_text(fb, (rx0 + rx1) / 2, y + 236,
                           pk_i18n_text(PK_TR_UIV2_TOOL_TAP_EDIT), th->muted, PK_AA_XS);
        draw_btn(fb, rx0, y + 260, rx0 + 240, y + 320, 10, th->surface2, th->border, "-", th->text, PK_AA_L);
        draw_btn(fb, rx0 + 256, y + 260, rx1, y + 320, 10, th->surface2, th->border, "+", th->text, PK_AA_L);
    } else {
        /* 8. Microsecond Stopwatch, Multi-Lap & Fuel Tank Timer */
        if (s_sw_reset_armed_ms > 0 && now_ms > s_sw_reset_armed_ms) {
            s_sw_reset_armed_ms = 0;
        }
        const int64_t now_us = esp_timer_get_time();
        const int64_t tot_us = s_sw_acc_us + (s_sw_running ? (now_us - s_sw_start_us) : 0);
        const int sec = (int)(tot_us / 1000000LL);
        const bool alert = (s_sw_tank_min > 0 && sec >= s_sw_tank_min * 60);
        format_sw_us(tot_us, out1, sizeof(out1));

        /* Live microsecond readout banner (y+4 .. y+104) */
        pk_pfd_fill_round_rect(fb, rx0, y + 4, rx1, y + 104, 14, alert ? th->red_bg : th->accent_bg);
        pk_gfx_draw_round_rect_border(fb, rx0, y + 4, rx1, y + 104, 14, 2, alert ? th->red : th->accent);
        pk_aa_size_t swsz = fit_aa_size(out1, (rx1 - rx0) - 20, PK_AA_XL);
        draw_centered_text(fb, (rx0 + rx1) / 2,
                           y + 4 + (alert ? 8 : (100 - pk_aa_cell_h(swsz)) / 2),
                           out1, alert ? th->red : th->accent, swsz);
        if (alert) {
            draw_centered_text(fb, (rx0 + rx1) / 2, y + 78,
                               pk_i18n_text(PK_TR_UIV2_TOOL_TANK_ALERT), th->red, PK_AA_S);
        }

        /* 3 primary controls: Start/Pause | Lap | Reset (with 2-step warning) */
        const int bw3 = (rx1 - rx0 - 16) / 3;
        const int bx0 = rx0;
        const int bx1 = bx0 + bw3 + 8;
        const int bx2 = bx1 + bw3 + 8;
        const bool armed = (s_sw_reset_armed_ms > 0);
        draw_btn(fb, bx0, y + 112, bx0 + bw3, y + 164, 10,
                 th->accent_bg, th->accent,
                 pk_i18n_text(s_sw_running ? PK_TR_UIV2_TOOL_PAUSE : PK_TR_UIV2_TOOL_START),
                 th->accent, PK_AA_M);
        draw_btn(fb, bx1, y + 112, bx1 + bw3, y + 164, 10,
                 th->surface2, th->accent,
                 pk_i18n_text(PK_TR_UIV2_TOOL_LAP), th->text, PK_AA_M);
        draw_btn(fb, bx2, y + 112, rx1, y + 164, 10,
                 armed ? th->red : th->surface2,
                 armed ? th->red : th->border,
                 pk_i18n_text(armed ? PK_TR_UIV2_TOOL_RESET_CONFIRM : PK_TR_UIV2_TOOL_RESET),
                 armed ? pk_rgb565(0xFF, 0xFF, 0xFF) : th->text, PK_AA_S);

        /* Recorded Multi-Lap Timestamps Card (y+174 .. y+324, latest 4 visible) */
        pk_pfd_fill_round_rect(fb, rx0, y + 174, rx1, y + 324, 10, th->surface2);
        pk_gfx_draw_round_rect_border(fb, rx0, y + 174, rx1, y + 324, 10, 1, th->border);
        if (s_sw_lap_cnt == 0) {
            draw_centered_text(fb, (rx0 + rx1) / 2, y + 238,
                               pk_i18n_text(PK_TR_UIV2_TOOL_NO_LAPS), th->muted, PK_AA_S);
        } else {
            const int show = s_sw_lap_cnt > 4 ? 4 : s_sw_lap_cnt;
            for (int i = 0; i < show; ++i) {
                const int idx = s_sw_lap_cnt - 1 - i;
                const int lap_no = s_sw_lap_seq - i;
                const int64_t lap_us = s_sw_laps_us[idx];
                const int64_t prev_us = (idx > 0) ? s_sw_laps_us[idx - 1] : 0;
                const int64_t delta_us = lap_us - prev_us;
                char t_abs[24], t_del[24], line[72];
                format_sw_us(lap_us, t_abs, sizeof(t_abs));
                format_sw_us(delta_us, t_del, sizeof(t_del));
                snprintf(line, sizeof(line), "#%-2d  %s   (+%s)", lap_no, t_abs, t_del);
                const int ly = y + 182 + i * 34;
                pk_aa_size_t lsz = fit_aa_size(line, (rx1 - rx0) - 24, PK_AA_S);
                pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx0 + 14, ly,
                           line, (i == 0) ? th->accent : th->text, lsz);
            }
        }

        /* Fuel Tank Switch Reminders (y+332 .. y+378) */
        draw_btn(fb, rx0, y + 332, rx0 + 244, y + 378, 10,
                 s_sw_tank_min == 15 ? th->accent_bg : th->surface2,
                 s_sw_tank_min == 15 ? th->accent : th->border,
                 pk_i18n_text(PK_TR_UIV2_TOOL_TANK_15),
                 s_sw_tank_min == 15 ? th->accent : th->text, PK_AA_S);
        draw_btn(fb, rx0 + 258, y + 332, rx1, y + 378, 10,
                 s_sw_tank_min == 30 ? th->accent_bg : th->surface2,
                 s_sw_tank_min == 30 ? th->accent : th->border,
                 pk_i18n_text(PK_TR_UIV2_TOOL_TANK_30),
                 s_sw_tank_min == 30 ? th->accent : th->text, PK_AA_S);
    }
}

static void render_tracks_page(uint16_t *fb, const shell_theme_t *th, int64_t now_ms)
{
    render_topbar(fb, th, tracks_page_title(), "/sdcard/rec", true);
#if defined(CONFIG_PK_BOARD_PROFILE_V5) && defined(ESP_PLATFORM)
    pk_tracks_v5_render(fb, now_ms);
    return;
#else
    pk_pfd_fill_rect(fb, 0, BAR_H, PK_DISPLAY_W, PK_DISPLAY_H, th->bg);

    /* Advance replay cursor if playing */
    if (s_trk_playing && s_trk_pt_count > 1) {
        int64_t step_ms = (s_trk_speed == 16) ? 35 : (s_trk_speed == 4 ? 100 : 300);
        if (now_ms - s_trk_last_step_ms >= step_ms) {
            s_trk_last_step_ms = now_ms;
            s_trk_cursor++;
            if (s_trk_cursor >= s_trk_pt_count) {
                s_trk_cursor = s_trk_pt_count - 1;
                s_trk_playing = false;
            }
        }
    }

    pk_pfd_fill_round_rect(fb, SPLIT_LEFT_X0, SPLIT_Y0, SPLIT_LEFT_X1, SPLIT_Y1, 12, th->surface);
    pk_gfx_draw_round_rect_border(fb, SPLIT_LEFT_X0, SPLIT_Y0, SPLIT_LEFT_X1, SPLIT_Y1, 12, 1, th->border);

    if (s_track_count == 0) {
        draw_centered_text(fb, (SPLIT_LEFT_X0 + SPLIT_LEFT_X1) / 2, SPLIT_Y0 + 110,
                           pk_i18n_text(pk_sdcard_is_mounted() ? PK_TR_UIV2_TRK_NO_SESS : PK_TR_UIV2_TRK_NO_SD),
                           th->muted, PK_AA_S);
        draw_btn(fb, SPLIT_LEFT_X0 + 12, SPLIT_Y0 + 156, SPLIT_LEFT_X1 - 12, SPLIT_Y0 + 210, 9,
                 s_trk_loaded_idx == -1 ? th->accent_bg : th->surface2,
                 s_trk_loaded_idx == -1 ? th->accent : th->border,
                 pk_i18n_text(PK_TR_UIV2_TRK_DEMO), s_trk_loaded_idx == -1 ? th->accent : th->text, PK_AA_S);
        draw_btn(fb, SPLIT_LEFT_X0 + 12, SPLIT_Y0 + 224, SPLIT_LEFT_X1 - 12, SPLIT_Y0 + 278, 9,
                 th->surface2, th->border, pk_i18n_text(PK_TR_UIV2_TRK_RESCAN), th->text, PK_AA_S);
    } else {
        for (int i = 0; i < s_track_count && i < 5; ++i) {
            int y0 = SPLIT_Y0 + 10 + i * 62;
            bool sel = (i == s_track_sel && s_trk_loaded_idx == i);
            char lbl[32];
            snprintf(lbl, sizeof(lbl), "#%s", s_track_names[i]);
            draw_btn(fb, SPLIT_LEFT_X0 + 8, y0, SPLIT_LEFT_X1 - 8, y0 + 52, 9,
                     sel ? th->accent_bg : th->surface2, sel ? th->accent : th->border,
                     lbl, sel ? th->accent : th->text, PK_AA_S);
        }
        draw_btn(fb, SPLIT_LEFT_X0 + 8, SPLIT_Y1 - 56, SPLIT_LEFT_X1 - 8, SPLIT_Y1 - 8, 9,
                 th->surface2, th->border, pk_i18n_text(PK_TR_UIV2_TRK_RESCAN), th->text, PK_AA_S);
    }

    /* Right pane: 2D Track Plot + Altitude Profile Sparkline + Scrubbable Controls */
    pk_pfd_fill_round_rect(fb, SPLIT_RIGHT_X0, SPLIT_Y0, SPLIT_RIGHT_X1, SPLIT_Y1, 12, th->surface);
    pk_gfx_draw_round_rect_border(fb, SPLIT_RIGHT_X0, SPLIT_Y0, SPLIT_RIGHT_X1, SPLIT_Y1, 12, 1, th->border);

    const int rx0 = SPLIT_RIGHT_X0 + 14;
    const int rx1 = SPLIT_RIGHT_X1 - 14;
    const int px0 = rx0, py0 = SPLIT_Y0 + 12, px1 = rx1, py1 = SPLIT_Y0 + 168;
    pk_pfd_fill_round_rect(fb, px0, py0, px1, py1, 10, th->bg);
    pk_gfx_draw_round_rect_border(fb, px0, py0, px1, py1, 10, 1, th->border);

    /* Subtle reference grid */
    for (int g = 1; g <= 3; ++g) {
        int gx = px0 + (px1 - px0) * g / 4;
        int gy = py0 + (py1 - py0) * g / 4;
        pk_pfd_fill_rect(fb, gx, py0 + 2, gx + 1, py1 - 2, th->surface);
        pk_pfd_fill_rect(fb, px0 + 2, gy, px1 - 2, gy + 1, th->surface);
    }

    if (s_trk_pt_count > 1) {
        const int pad = 14;
        const float gw = (float)((px1 - px0) - 2 * pad);
        const float gh = (float)((py1 - py0) - 2 * pad);
        const float dlon = (float)(s_trk_max_lon - s_trk_min_lon);
        const float dlat = (float)(s_trk_max_lat - s_trk_min_lat);

        /* Full track path + flown segment highlight */
        int prev_x = 0, prev_y = 0;
        for (int i = 0; i < s_trk_pt_count; ++i) {
            int sx = px0 + pad + (int)(((float)(s_trk_pts[i].lon_e7 - s_trk_min_lon) / dlon) * gw);
            int sy = py1 - pad - (int)(((float)(s_trk_pts[i].lat_e7 - s_trk_min_lat) / dlat) * gh);
            if (i > 0) {
                uint16_t lcol = (i <= s_trk_cursor) ? th->accent : th->border;
                pk_pfd_draw_line_aa(fb, (float)prev_x, (float)prev_y, (float)sx, (float)sy,
                                    (i <= s_trk_cursor) ? 2.4f : 1.4f, lcol);
            }
            prev_x = sx;
            prev_y = sy;
        }

        /* Start (green) and Current Aircraft Position (bright white/cyan) */
        int sx0 = px0 + pad + (int)(((float)(s_trk_pts[0].lon_e7 - s_trk_min_lon) / dlon) * gw);
        int sy0 = py1 - pad - (int)(((float)(s_trk_pts[0].lat_e7 - s_trk_min_lat) / dlat) * gh);
        pk_pfd_fill_round_rect(fb, sx0 - 5, sy0 - 5, sx0 + 5, sy0 + 5, 5, th->green);

        int ci = (s_trk_cursor < s_trk_pt_count) ? s_trk_cursor : (s_trk_pt_count - 1);
        int cx = px0 + pad + (int)(((float)(s_trk_pts[ci].lon_e7 - s_trk_min_lon) / dlon) * gw);
        int cy = py1 - pad - (int)(((float)(s_trk_pts[ci].lat_e7 - s_trk_min_lat) / dlat) * gh);
        pk_pfd_fill_round_rect(fb, cx - 7, cy - 7, cx + 7, cy + 7, 7, pk_rgb565(0xFF, 0xFF, 0xFF));
        pk_pfd_fill_round_rect(fb, cx - 4, cy - 4, cx + 4, cy + 4, 4, th->accent);

        /* Telemetry strip */
        char telem[72];
        const trk_pt_t *pt = &s_trk_pts[ci];
        snprintf(telem, sizeof(telem), "ALT %ldft   GS %ukt   T+%02lu:%02lu   %d/%d",
                 (long)pt->alt_ft, (unsigned)pt->gs_kt,
                 (unsigned long)(pt->rel_s / 60u), (unsigned long)(pt->rel_s % 60u),
                 ci + 1, s_trk_pt_count);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx0 + 4, py1 + 6, telem, th->text, PK_AA_S);

        /* Altitude Profile Sparkline (y = SPLIT_Y0 + 196 .. SPLIT_Y0 + 266) */
        const int ay0 = SPLIT_Y0 + 196, ay1 = SPLIT_Y0 + 266;
        pk_pfd_fill_round_rect(fb, rx0, ay0, rx1, ay1, 8, th->bg);
        pk_gfx_draw_round_rect_border(fb, rx0, ay0, rx1, ay1, 8, 1, th->border);
        int32_t min_alt = s_trk_pts[0].alt_ft, max_alt = s_trk_pts[0].alt_ft;
        for (int i = 1; i < s_trk_pt_count; ++i) {
            if (s_trk_pts[i].alt_ft < min_alt) min_alt = s_trk_pts[i].alt_ft;
            if (s_trk_pts[i].alt_ft > max_alt) max_alt = s_trk_pts[i].alt_ft;
        }
        int32_t alt_span = max_alt - min_alt;
        if (alt_span < 100) alt_span = 100;
        const int ax0 = rx0 + 8, ax1 = rx1 - 8;
        const int aw = ax1 - ax0;
        const int ah = (ay1 - ay0) - 14;
        int apx = ax0, apy = ay1 - 7;
        for (int i = 0; i < s_trk_pt_count; ++i) {
            int ax = ax0 + (aw * i) / (s_trk_pt_count - 1);
            int ay = (ay1 - 7) - (int)(((int64_t)(s_trk_pts[i].alt_ft - min_alt) * ah) / alt_span);
            if (i > 0) {
                if (i <= ci) {
                    int mid_x = (apx + ax) / 2;
                    int top_y = (apy < ay) ? apy : ay;
                    pk_pfd_fill_rect(fb, apx, top_y, mid_x + 1, ay1 - 4, th->accent_bg);
                    pk_pfd_fill_rect(fb, mid_x, top_y, ax + 1, ay1 - 4, th->accent_bg);
                }
                pk_pfd_draw_line_aa(fb, (float)apx, (float)apy, (float)ax, (float)ay,
                                    (i <= ci) ? 2.0f : 1.3f,
                                    (i <= ci) ? th->accent : th->border);
            }
            apx = ax;
            apy = ay;
        }
        /* Playhead marker on altitude profile */
        int ph_x = ax0 + (aw * ci) / (s_trk_pt_count - 1);
        int ph_y = (ay1 - 7) - (int)(((int64_t)(pt->alt_ft - min_alt) * ah) / alt_span);
        pk_pfd_fill_rect(fb, ph_x, ay0 + 3, ph_x + 1, ay1 - 3, th->amber);
        pk_pfd_fill_round_rect(fb, ph_x - 4, ph_y - 4, ph_x + 4, ph_y + 4, 4, th->amber);
        char alt_hi[16], alt_lo[16];
        snprintf(alt_hi, sizeof(alt_hi), "%ldft", (long)max_alt);
        snprintf(alt_lo, sizeof(alt_lo), "%ldft", (long)min_alt);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx0 + 8, ay0 + 4, alt_hi, th->muted, PK_AA_XS);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx0 + 8, ay1 - PK_AA_XS_H - 3, alt_lo, th->muted, PK_AA_XS);

        /* Scrubbable timeline progress bar (y = SPLIT_Y0 + 282..296) */
        const int bar_y0 = SPLIT_Y0 + 282, bar_y1 = SPLIT_Y0 + 296;
        pk_pfd_fill_round_rect(fb, rx0, bar_y0, rx1, bar_y1, 7, th->surface2);
        int fill_w = (s_trk_pt_count > 1)
                         ? ((rx1 - rx0) * ci) / (s_trk_pt_count - 1)
                         : (rx1 - rx0);
        if (fill_w > 4) {
            pk_pfd_fill_round_rect(fb, rx0, bar_y0, rx0 + fill_w, bar_y1, 7, th->accent);
        }
        int knob_x = rx0 + fill_w;
        if (knob_x < rx0 + 10) knob_x = rx0 + 10;
        if (knob_x > rx1 - 10) knob_x = rx1 - 10;
        pk_pfd_fill_round_rect(fb, knob_x - 10, bar_y0 - 6, knob_x + 10, bar_y1 + 6, 10,
                               pk_rgb565(0xFF, 0xFF, 0xFF));

        /* Controls row: PLAY/PAUSE + SPEED + RESTART */
        const int cy0 = SPLIT_Y1 - 62, cy1 = SPLIT_Y1 - 12;
        draw_btn(fb, rx0, cy0, rx0 + 170, cy1, 10,
                 s_trk_playing ? th->accent : th->accent_bg, th->accent,
                 pk_i18n_text(s_trk_playing ? PK_TR_UIV2_TOOL_PAUSE : PK_TR_UIV2_TRK_PLAY),
                 s_trk_playing ? pk_rgb565(0xFF, 0xFF, 0xFF) : th->accent, PK_AA_M);
        char spdbuf[24];
        snprintf(spdbuf, sizeof(spdbuf), "%s %dx", pk_i18n_text(PK_TR_UIV2_TRK_SPEED), s_trk_speed);
        draw_btn(fb, rx0 + 182, cy0, rx0 + 340, cy1, 10,
                 th->surface2, th->border, spdbuf, th->text, PK_AA_S);
        draw_btn(fb, rx0 + 352, cy0, rx1, cy1, 10,
                 th->surface2, th->border, pk_i18n_text(PK_TR_UIV2_TOOL_RESET), th->text, PK_AA_S);
    } else {
        draw_centered_text(fb, (px0 + px1) / 2, (py0 + py1) / 2 - 12,
                           pk_i18n_text(PK_TR_UIV2_TRK_HINT), th->muted, PK_AA_M);
    }
#endif
}

static void render_storage_page(uint16_t *fb, const shell_theme_t *th)
{
    render_topbar(fb, th, pk_i18n_text(PK_TR_UIV2_TILE_STORAGE), "microSD · /sdcard/rec", true);
    pk_pfd_fill_rect(fb, 0, BAR_H, PK_DISPLAY_W, PK_DISPLAY_H, th->bg);

    /* Prototype-faithful rounded outer card with 4 inset kv-row items */
    const int cx0 = 16, cy0 = 58, cx1 = PK_DISPLAY_W - 16, cy1 = 468;
    pk_pfd_fill_round_rect(fb, cx0, cy0, cx1, cy1, 14, th->surface);
    pk_gfx_draw_round_rect_border(fb, cx0, cy0, cx1, cy1, 14, 1, th->border);

    const int rx0 = cx0 + 16, rx1 = cx1 - 16;
    const int y = cy0 + 16;

    /* Row 1: microSD capacity + visual usage bar */
    uint64_t tot = 0, fre = 0;
    const bool mnt = pk_sdcard_is_mounted();
    char sdbuf[56];
    int used_pct = 0;
    if (mnt && pk_sdcard_info(&tot, &fre) && tot > 0) {
        uint64_t used = tot - fre;
        used_pct = (int)((used * 100ULL) / tot);
        snprintf(sdbuf, sizeof(sdbuf), "%.1f / %.1f GB (%d%%)",
                 (double)used / (1024.0 * 1024.0 * 1024.0),
                 (double)tot / (1024.0 * 1024.0 * 1024.0), used_pct);
    } else {
        snprintf(sdbuf, sizeof(sdbuf), "%s", pk_i18n_text(PK_TR_UIV2_STOR_NOT_MNT));
    }
    pk_pfd_fill_round_rect(fb, rx0, y, rx1, y + 76, 10, th->surface2);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx0 + 14, y + 12,
               pk_i18n_text(PK_TR_UIV2_STOR_SD_CAP), th->text, PK_AA_M);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx1 - 14 - pk_aa_text_width(sdbuf, PK_AA_S), y + 15,
               sdbuf, mnt ? (used_pct > 90 ? th->amber : th->green) : th->amber, PK_AA_S);
    /* Usage progress bar */
    pk_pfd_fill_round_rect(fb, rx0 + 14, y + 52, rx1 - 14, y + 64, 5, th->bg);
    if (mnt && used_pct > 0) {
        int bar_w = ((rx1 - rx0 - 28) * used_pct) / 100;
        if (bar_w < 8) bar_w = 8;
        pk_pfd_fill_round_rect(fb, rx0 + 14, y + 52, rx0 + 14 + bar_w, y + 64, 5,
                               used_pct > 90 ? th->amber : th->accent);
    }

    /* Row 2: Auto Flight Tracks */
    draw_kv_row(fb, th, rx0, y + 88, rx1, 64,
                pk_i18n_text(PK_TR_UIV2_STOR_REC_TRK),
                pk_i18n_text(PK_TR_UIV2_STOR_AUTO_ON), mnt ? th->green : th->muted);

    /* Row 3: Diagnostic Log inline toggle */
    const bool dlog = pk_diaglog_enabled();
    pk_pfd_fill_round_rect(fb, rx0, y + 164, rx1, y + 228, 10, th->surface2);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx0 + 14, y + 164 + (64 - PK_AA_M_H) / 2,
               pk_i18n_text(PK_TR_UIV2_STOR_DIAG_LOG), th->text, PK_AA_M);
    draw_btn(fb, rx1 - 190, y + 174, rx1 - 12, y + 218, 9,
             dlog ? th->accent_bg : th->surface, dlog ? th->accent : th->border,
             pk_i18n_text(dlog ? PK_TR_UIV2_STOR_LOG_ON : PK_TR_UIV2_STOR_LOG_OFF),
             dlog ? th->accent : th->muted, PK_AA_S);

    /* Row 4: Danger Zone — inline 2-step Format microSD (wired to pk_settings_format_action) */
    const bool armed = (pk_settings_format_state() == 1);
    pk_airband_record_status_t rec;
    pk_airband_record_get(&rec);
    const bool in_use = record_sink_file_uses_sd() || rec.enabled || rec.active || rec.stopping;
    const bool fmt_avail = mnt && !in_use;
    pk_pfd_fill_round_rect(fb, rx0, y + 240, rx1, y + 312, 10, th->surface2);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx0 + 14, y + 240 + (72 - PK_AA_M_H) / 2,
               pk_i18n_text(PK_TR_UIV2_STOR_DANGER), th->red, PK_AA_M);
    const char *fmt_txt = !mnt ? pk_i18n_text(PK_TR_FORMAT_BTN_NO_CARD)
                        : in_use ? pk_i18n_text(PK_TR_FORMAT_BTN_IN_USE)
                        : armed  ? pk_i18n_text(PK_TR_UIV2_STOR_FMT_CONFIRM)
                                 : pk_i18n_text(PK_TR_UIV2_STOR_FMT_BTN);
    draw_btn(fb, rx1 - 240, y + 252, rx1 - 12, y + 300, 10,
             !fmt_avail ? th->surface : (armed ? th->red : th->red_bg),
             fmt_avail ? th->red : th->border,
             fmt_txt,
             !fmt_avail ? th->muted : (armed ? pk_rgb565(0xFF, 0xFF, 0xFF) : th->red),
             PK_AA_S);

    /* Bottom free heap footer note */
    char hpbuf[80];
    snprintf(hpbuf, sizeof(hpbuf), "HP-DRAM: %u KB / %u KB max  |  PSRAM: %u KB",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) / 1024),
             (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    draw_centered_text(fb, (rx0 + rx1) / 2, y + 332, hpbuf, th->muted, PK_AA_XS);
}

static bool in_rounded_box(int col, int row, int size, int r)
{
    int dx = 0, dy = 0;
    if (col < r)              dx = r - col;
    else if (col >= size - r) dx = col - (size - r - 1);
    if (row < r)              dy = r - row;
    else if (row >= size - r) dy = row - (size - r - 1);
    if (dx == 0 || dy == 0) return true;
    return dx * dx + dy * dy <= r * r;
}

static void draw_brand_logo(uint16_t *fb, int x, int y, int size)
{
    int sw = 0, sh = 0;
    const uint16_t *src = pk_logo_bitmap(&sw, &sh);
    if (!src || sw <= 0 || sh <= 0) return;
    const int pad = 8;
    const int inner = size - 2 * pad;
    const int rad = size * 20 / 100;
    const uint16_t white = pk_rgb565(0xFF, 0xFF, 0xFF);
    for (int row = 0; row < size; ++row) {
        const int yy = y + row;
        if (yy < 0 || yy >= PK_DISPLAY_H) continue;
        uint16_t *dst = fb + yy * PK_DISPLAY_W;
        for (int col = 0; col < size; ++col) {
            const int xx = x + col;
            if (xx < 0 || xx >= PK_DISPLAY_W) continue;
            if (!in_rounded_box(col, row, size, rad)) continue;
            const int ix = col - pad, iy = row - pad;
            if (ix < 0 || iy < 0 || ix >= inner || iy >= inner) {
                dst[xx] = white;
                continue;
            }
            const uint16_t v = src[(iy * sh / inner) * sw + (ix * sw / inner)];
            dst[xx] = (uint16_t)((v >> 8) | (v << 8));
        }
    }
}

static const char *friendly_board_model(void)
{
    switch (pk_board_profile()) {
    case PK_BOARD_PROFILE_V5: return "Expansion V5";
    case PK_BOARD_PROFILE_V4: return "Expansion V4";
    case PK_BOARD_PROFILE_V3: return "Expansion V3";
    default:                  return "Pilot Kit Box";
    }
}

static void split_fw_ver_commit(const char *raw, char *ver, size_t vsz,
                                char *sha, size_t ssz)
{
    if (!raw || !*raw) {
        snprintf(ver, vsz, "unknown");
        snprintf(sha, ssz, "-");
        return;
    }
    /* Match git-describe suffix: ...-<commits>-g<sha>[-dirty] or ...-g<sha> */
    const char *g = NULL;
    for (const char *p = raw; *p; ++p) {
        if (p[0] == '-' && p[1] == 'g' && p[2] != '\0') g = p;
    }
    if (!g) {
        /* Also match local CMake PROJECT_VER format "<base>-<hexsha>" (e.g. v4.12.0-5c06eb92). */
        const char *dash = strrchr(raw, '-');
        if (dash && dash > raw && strlen(dash + 1) >= 6 && strlen(dash + 1) <= 12) {
            bool hex_ok = true;
            for (const char *h = dash + 1; *h; ++h) {
                if (!((*h >= '0' && *h <= '9') || (*h >= 'a' && *h <= 'f') || (*h >= 'A' && *h <= 'F'))) {
                    hex_ok = false;
                    break;
                }
            }
            if (hex_ok) {
                size_t vlen = (size_t)(dash - raw);
                if (vlen > 22) vlen = 22;
                snprintf(ver, vsz, "%.*s", (int)vlen, raw);
                snprintf(sha, ssz, "%.12s", dash + 1);
                return;
            }
        }
        snprintf(ver, vsz, "%.24s", raw);
#if defined(PK_BUILD_GIT_SHA)
        if (PK_BUILD_GIT_SHA[0] != '\0') {
            snprintf(sha, ssz, "%.12s", PK_BUILD_GIT_SHA);
            return;
        }
#endif
        snprintf(sha, ssz, "release");
        return;
    }
    /* Extract commit SHA (up to 10 chars, plus '*' if -dirty) */
    const char *s = g + 2;
    size_t slen = 0;
    while (s[slen] && s[slen] != '-' && slen < 10) slen++;
    bool dirty = (strstr(s + slen, "dirty") != NULL);
    snprintf(sha, ssz, "%.*s%s", (int)slen, s, dirty ? "*" : "");

    /* Strip optional "-<N>" commit count before "-g" so version stays crisp */
    const char *vend = g;
    const char *q = g;
    while (q > raw && q[-1] >= '0' && q[-1] <= '9') q--;
    if (q < g && q > raw && q[-1] == '-') vend = q - 1;
    size_t vlen = (size_t)(vend - raw);
    if (vlen == 0) vlen = (size_t)(g - raw);
    if (vlen > 22) vlen = 22;
    snprintf(ver, vsz, "%.*s", (int)vlen, raw);
}

static int utf8_char_len(unsigned char c)
{
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}

/* UTF-8 word/CJK-aware wrapped text renderer: strictly clamps every line within max_w. */
static int draw_wrapped_text(uint16_t *fb, int x, int y, int max_w, int line_h,
                             int max_y, const char *s, uint16_t col, pk_aa_size_t sz)
{
    if (!s || !*s || max_w <= 20) return y;
    const char *p = s;
    char line[128];
    while (*p && y + pk_aa_cell_h(sz) <= max_y) {
        while (*p == ' ') p++;
        if (!*p) break;

        size_t len = 0;
        size_t last_space = 0;
        const char *q = p;
        while (*q) {
            int clen = utf8_char_len((unsigned char)*q);
            if (len + (size_t)clen >= sizeof(line)) break;
            memcpy(line + len, q, (size_t)clen);
            line[len + (size_t)clen] = '\0';
            if (pk_aa_text_width(line, sz) > max_w) {
                if (len == 0) {
                    /* Ensure forward progress on ultra-narrow box */
                    len += (size_t)clen;
                    q += clen;
                }
                break;
            }
            if (clen == 1 && *q == ' ') last_space = len;
            len += (size_t)clen;
            q += clen;
        }
        /* Prefer breaking at last ASCII space for Latin/Cyrillic words */
        if (*q && last_space > 0) {
            len = last_space;
            q = p + last_space;
            while (*q == ' ') q++;
        }
        while (len > 0 && line[len - 1] == ' ') len--;
        line[len] = '\0';
        if (len > 0) {
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x, y, line, col, sz);
            y += line_h;
        }
        p = q;
    }
    return y;
}

static void render_about_fw_page(uint16_t *fb, const shell_theme_t *th)
{
    render_topbar(fb, th, pk_i18n_text(PK_TR_UIV2_TILE_ABOUT), "Pilot Kit Box", true);
    pk_pfd_fill_rect(fb, 0, BAR_H, PK_DISPLAY_W, PK_DISPLAY_H, th->bg);

    const pk_tr_id_t tabs[3] = {
        PK_TR_UIV2_ABT_TAB_BRAND,
        PK_TR_UIV2_ABT_TAB_HW,
        PK_TR_UIV2_ABT_TAB_OTA
    };
    for (int i = 0; i < 3; ++i) {
        int y0 = SPLIT_Y0 + i * 64;
        bool on = (s_about_tab == i);
        draw_btn(fb, SPLIT_LEFT_X0, y0, SPLIT_LEFT_X1, y0 + 54, 10,
                 on ? th->accent_bg : th->surface, on ? th->accent : th->border,
                 pk_i18n_text(tabs[i]), on ? th->accent : th->text, PK_AA_M);
    }

    pk_pfd_fill_round_rect(fb, SPLIT_RIGHT_X0, SPLIT_Y0, SPLIT_RIGHT_X1, SPLIT_Y1, 12, th->surface);
    pk_gfx_draw_round_rect_border(fb, SPLIT_RIGHT_X0, SPLIT_Y0, SPLIT_RIGHT_X1, SPLIT_Y1, 12, 1, th->border);
    const int rx0 = SPLIT_RIGHT_X0 + 14, rx1 = SPLIT_RIGHT_X1 - 14, y = SPLIT_Y0 + 14;
    const esp_app_desc_t *app = esp_app_get_description();
    char ver_str[32], sha_str[20];
    split_fw_ver_commit(app ? app->version : "", ver_str, sizeof(ver_str), sha_str, sizeof(sha_str));

    if (s_about_tab == 0) {
        /* Tab 0: Brand About — Logo, https://air.club, Version, Wrapped Aviation Disclaimer */
        draw_brand_logo(fb, rx0 + 6, y + 4, 132);

        const int tx = rx0 + 156;
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, tx, y + 8,
                   "Pilot Kit Box", th->text, PK_AA_L);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, tx, y + 52,
                   "Portable Avionics & ADS-B", th->muted, PK_AA_S);
        pk_pfd_fill_round_rect(fb, tx, y + 86, rx1, y + 126, 9, th->accent_bg);
        pk_gfx_draw_round_rect_border(fb, tx, y + 86, rx1, y + 126, 9, 1, th->accent);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, tx + 14, y + 96,
                   "https://air.club", th->accent, PK_AA_S);

        draw_kv_row(fb, th, rx0, y + 146, rx1, 46,
                    pk_i18n_text(PK_TR_UIV2_ABT_FW), ver_str, th->text);

        /* Wrapped Aviation Safety Disclaimer box (zero horizontal overflow in all 6 locales) */
        const int dy0 = y + 202, dy1 = SPLIT_Y1 - 14;
        pk_pfd_fill_round_rect(fb, rx0, dy0, rx1, dy1, 10, th->surface2);
        pk_gfx_draw_round_rect_border(fb, rx0, dy0, rx1, dy1, 10, 1, th->border);
        const pk_tr_id_t dl[3] = {
            PK_TR_DISCLAIMER_L1, PK_TR_DISCLAIMER_L2, PK_TR_DISCLAIMER_L3
        };
        int cur_y = dy0 + 10;
        for (int i = 0; i < 3; ++i) {
            cur_y = draw_wrapped_text(fb, rx0 + 14, cur_y, (rx1 - rx0) - 28,
                                      PK_AA_XS_H + 5, dy1 - 6,
                                      pk_i18n_text(dl[i]), th->muted, PK_AA_XS);
            cur_y += 3;
        }
    } else if (s_about_tab == 1) {
        /* Tab 1: Split Hardware & Build Identity (7 crisp non-overflowing rows) */
        esp_chip_info_t ci;
        esp_chip_info(&ci);
        char socbuf[32], datebuf[36], drambuf[40], psrambuf[32];
        snprintf(socbuf, sizeof(socbuf), "ESP32-P4 v%d.%d", ci.revision / 100, ci.revision % 100);
        snprintf(datebuf, sizeof(datebuf), "%s %.5s",
                 app ? app->date : __DATE__, app ? app->time : __TIME__);
        snprintf(drambuf, sizeof(drambuf), "%u KB / %u KB max",
                 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) / 1024),
                 (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) / 1024));
        snprintf(psrambuf, sizeof(psrambuf), "%u KB free",
                 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));

        const int rh = 48, rg = 6;
        draw_kv_row(fb, th, rx0, y + 0 * (rh + rg), rx1, rh, pk_i18n_text(PK_TR_UIV2_ABT_SOC),    socbuf,               th->accent);
        draw_kv_row(fb, th, rx0, y + 1 * (rh + rg), rx1, rh, pk_i18n_text(PK_TR_UIV2_ABT_BOARD),  friendly_board_model(), th->text);
        draw_kv_row(fb, th, rx0, y + 2 * (rh + rg), rx1, rh, pk_i18n_text(PK_TR_UIV2_ABT_FW),     ver_str,              th->accent);
        draw_kv_row(fb, th, rx0, y + 3 * (rh + rg), rx1, rh, pk_i18n_text(PK_TR_UIV2_ABT_COMMIT), sha_str,              th->text);
        draw_kv_row(fb, th, rx0, y + 4 * (rh + rg), rx1, rh, pk_i18n_text(PK_TR_UIV2_ABT_DATE),   datebuf,              th->muted);
        draw_kv_row(fb, th, rx0, y + 5 * (rh + rg), rx1, rh, "DRAM",                              drambuf,              th->green);
        draw_kv_row(fb, th, rx0, y + 6 * (rh + rg), rx1, rh, "PSRAM",                             psrambuf,             th->green);
    } else {
        /* Tab 2: Firmware Maintenance, OTA Slot & Aero DB */
        const esp_partition_t *running = esp_ota_get_running_partition();
        pk_aero_db_status_t adb;
        pk_aero_db_status_get(&adb);
        char dbbuf[48];
        if (adb.state == PK_AERO_DB_READY) {
            snprintf(dbbuf, sizeof(dbbuf), "%s · %lu apt", adb.cycle, (unsigned long)adb.n_airports);
        } else {
            snprintf(dbbuf, sizeof(dbbuf), "%s", pk_i18n_text(PK_TR_UIV2_ABT_DB_MISS));
        }

        draw_kv_row(fb, th, rx0, y,       rx1, 52, pk_i18n_text(PK_TR_UIV2_ABT_SLOT),
                    running ? running->label : "factory", th->accent);
        draw_kv_row(fb, th, rx0, y + 60,  rx1, 52, pk_i18n_text(PK_TR_UIV2_ABT_DB), dbbuf,
                    adb.state == PK_AERO_DB_READY ? th->green : th->amber);
        draw_kv_row(fb, th, rx0, y + 120, rx1, 52, pk_i18n_text(PK_TR_UIV2_CONN_NAME),
                    pk_ble_device_name(), th->text);
        draw_kv_row(fb, th, rx0, y + 180, rx1, 52, pk_i18n_text(PK_TR_UIV2_ABT_SD_OTA),
                    "/sdcard/firmware", th->muted);
        if (pk_board_profile() == PK_BOARD_PROFILE_V5) {
            draw_btn(fb, rx0, y + 252, rx1, y + 318, 12,
                     th->accent_bg, th->accent,
                     pk_i18n_text(PK_TR_UIV2_ABT_OPEN_OTA), th->accent, PK_AA_M);
        }
    }
}

/* ── Standalone Battery & Power Page (PK_PAGE_BATTERY) ──────────────────
 * Tap the top-right battery icon from ANY page to open this dedicated
 * fullscreen view: 4 live KPI tiles + full-width 776x254 charge/discharge
 * curve + bottom Sleep / Restart / Safe Power Off controls. */
static power_history_sample_t s_batt_hist_buf[POWER_HISTORY_CAP];

static void fmt_batt_span(uint32_t sec, char *out, size_t n)
{
    if (sec < 60u) {
        snprintf(out, n, "%lus", (unsigned long)sec);
    } else if (sec < 3600u) {
        snprintf(out, n, "%lum", (unsigned long)(sec / 60u));
    } else {
        snprintf(out, n, "%luh%02lum", (unsigned long)(sec / 3600u),
                 (unsigned long)((sec % 3600u) / 60u));
    }
}

static uint16_t batt_curve_color(const shell_theme_t *th,
                                 const power_history_sample_t *s)
{
    if ((s->flags & POWER_HIST_FLAG_CHARGING) != 0u) return th->accent;
    if ((s->flags & POWER_HIST_FLAG_VBUS) != 0u)     return th->amber;
    return (s->pct < 20u) ? th->red : th->green;
}

static void render_battery_page(uint16_t *fb, const shell_theme_t *th)
{
    const bool zh = (pk_i18n_get_lang() == PK_LANG_ZH);
    pk_pfd_fill_rect(fb, 0, BAR_H, PK_DISPLAY_W, PK_DISPLAY_H, th->bg);
    render_topbar(fb, th, pk_i18n_text(PK_TR_UIV2_PWR_TITLE), NULL, true);

    const power_snapshot_t pwr = power_service_snapshot();
    sy6970_diag_t sy = {0};
    const bool has_sy = sy6970_diag_get(&sy) &&
                        (esp_timer_get_time() - sy.updated_us) < POWER_SERVICE_STALE_US;
    const bool ntc_stop = has_sy && (sy.st.ntc_fault == 5u || sy.st.ntc_fault == 6u);

    const size_t n = power_history_snapshot(s_batt_hist_buf, POWER_HISTORY_CAP);
    const power_history_summary_t sum = power_history_summarize(s_batt_hist_buf, n);

    /* ── Row 1: 4 Live Telemetry KPI Cards (y=58..126, h=68) ── */
    const int kpi_y0 = 58, kpi_y1 = 126;
    const int kpi_gap = 10;
    const int kpi_w = (PK_DISPLAY_W - 24 - 3 * kpi_gap) / 4; /* 186 */
    for (int i = 0; i < 4; ++i) {
        const int kx0 = 12 + i * (kpi_w + kpi_gap);
        const int kx1 = kx0 + kpi_w;
        pk_pfd_fill_round_rect(fb, kx0, kpi_y0, kx1, kpi_y1, 10, th->surface);
        pk_gfx_draw_round_rect_border(fb, kx0, kpi_y0, kx1, kpi_y1, 10, 1, th->border);
    }

    char vbuf[36], sbuf[36];

    /* Card 0: Charge % + Status */
    {
        const int kx0 = 12;
        uint16_t vc = th->muted, sc = th->muted;
        if (!pwr.stale && pwr.pct_valid) {
            snprintf(vbuf, sizeof(vbuf), "%u%%", (unsigned)pwr.pct_est);
            vc = pwr.charging ? th->accent : (pwr.pct_est < 20 ? th->red : th->green);
            if (pwr.charging) {
                snprintf(sbuf, sizeof(sbuf), "%s", pk_i18n_text(PK_TR_UIV2_PWR_CHG));
                sc = th->accent;
            } else if (has_sy && sy.st.term_done && pwr.vbus_present) {
                snprintf(sbuf, sizeof(sbuf), "%s", zh ? "USB 维持" : "FULL HOLD");
                sc = th->green;
            } else if (ntc_stop && pwr.vbus_present) {
                snprintf(sbuf, sizeof(sbuf), "%s", zh ? "NTC 停充" : "NTC STOP");
                sc = th->red;
            } else if (pwr.vbus_present) {
                snprintf(sbuf, sizeof(sbuf), "%s", pk_i18n_text(PK_TR_UIV2_PWR_USB));
                sc = th->amber;
            } else {
                snprintf(sbuf, sizeof(sbuf), "%s", pk_i18n_text(PK_TR_UIV2_PWR_BATT));
                sc = th->muted;
            }
        } else {
            snprintf(vbuf, sizeof(vbuf), "--%%");
            snprintf(sbuf, sizeof(sbuf), "%s", pk_i18n_text(PK_TR_UIV2_PWR_OFFLINE));
            sc = th->amber;
        }
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, kx0 + 12, kpi_y0 + 7,
                   zh ? "电量" : "BATTERY", th->muted, PK_AA_XS);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, kx0 + 12, kpi_y0 + 25, vbuf, vc, PK_AA_M);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, kx0 + 12, kpi_y1 - 19, sbuf, sc, PK_AA_XS);
    }

    /* Card 1: Voltage + Charge Current / VBUS */
    {
        const int kx0 = 12 + (kpi_w + kpi_gap);
        uint16_t vc = th->text, sc = th->muted;
        if (!pwr.stale && pwr.batt_mv >= 2500u) {
            snprintf(vbuf, sizeof(vbuf), "%.2f V", (double)pwr.batt_mv / 1000.0);
        } else {
            snprintf(vbuf, sizeof(vbuf), "-- V");
            vc = th->muted;
        }
        if (has_sy && sy.st.charging) {
            snprintf(sbuf, sizeof(sbuf), "+%umA  %.1fV",
                     (unsigned)sy.st.ichg_ma, (double)sy.st.vbus_mv / 1000.0);
            sc = th->accent;
        } else if (has_sy && sy.st.vbus_present) {
            snprintf(sbuf, sizeof(sbuf), "VBUS %.1fV", (double)sy.st.vbus_mv / 1000.0);
            sc = th->amber;
        } else if (has_sy) {
            snprintf(sbuf, sizeof(sbuf), "SYS %.2fV", (double)sy.st.sys_mv / 1000.0);
        } else {
            snprintf(sbuf, sizeof(sbuf), "---");
        }
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, kx0 + 12, kpi_y0 + 7,
                   zh ? "电压 / 电流" : "VOLT / CURR", th->muted, PK_AA_XS);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, kx0 + 12, kpi_y0 + 25, vbuf, vc, PK_AA_M);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, kx0 + 12, kpi_y1 - 19, sbuf, sc, PK_AA_XS);
    }

    /* Card 2: SY6970 NTC Thermal Status */
    {
        const int kx0 = 12 + 2 * (kpi_w + kpi_gap);
        uint16_t vc = th->muted, sc = th->muted;
        if (has_sy) {
            const char *lbl = power_history_ntc_label(sy.st.ntc_fault);
            snprintf(vbuf, sizeof(vbuf), "%s %lu.%lu%%", lbl,
                     (unsigned long)(sy.st.ntc_pct_x1000 / 1000u),
                     (unsigned long)((sy.st.ntc_pct_x1000 % 1000u) / 100u));
            vc = ntc_stop ? th->red : (sy.st.ntc_fault != 0u ? th->amber : th->green);
            if (sy.st.ntc_fault == 6u) {
                snprintf(sbuf, sizeof(sbuf), "%s", zh ? "过热暂停" : "HOT STOP");
                sc = th->red;
            } else if (sy.st.ntc_fault == 5u) {
                snprintf(sbuf, sizeof(sbuf), "%s", zh ? "低温暂停" : "COLD STOP");
                sc = th->red;
            } else if (sy.st.ntc_fault == 2u) {
                snprintf(sbuf, sizeof(sbuf), "%s", zh ? "偏热(正常)" : "WARM (OK)");
                sc = th->amber;
            } else {
                snprintf(sbuf, sizeof(sbuf), "%s", zh ? "温度正常" : "NORMAL");
                sc = th->green;
            }
        } else {
            snprintf(vbuf, sizeof(vbuf), "---");
            snprintf(sbuf, sizeof(sbuf), "SY6970 --");
        }
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, kx0 + 12, kpi_y0 + 7,
                   zh ? "电池温度 NTC" : "BATT NTC", th->muted, PK_AA_XS);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, kx0 + 12, kpi_y0 + 25, vbuf, vc, PK_AA_M);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, kx0 + 12, kpi_y1 - 19, sbuf, sc, PK_AA_XS);
    }

    /* Card 3: Charge / Discharge Rate */
    {
        const int kx0 = 12 + 3 * (kpi_w + kpi_gap);
        uint16_t vc = th->muted, sc = th->muted;
        if (n >= 2u && sum.rate_valid) {
            const int32_t r = sum.pct_per_hour_x10;
            const char *sign = (r > 0) ? "+" : (r < 0 ? "-" : "");
            const int32_t ar = (r >= 0) ? r : -r;
            snprintf(vbuf, sizeof(vbuf), "%s%ld.%ld%%/h", sign,
                     (long)(ar / 10), (long)(ar % 10));
            vc = (r > 5) ? th->accent : (r < -5 ? th->green : th->amber);
            char sp[16];
            fmt_batt_span(sum.span_s, sp, sizeof(sp));
            snprintf(sbuf, sizeof(sbuf), "%s  %u %s", sp, (unsigned)n, zh ? "点" : "pts");
        } else {
            snprintf(vbuf, sizeof(vbuf), "-- %%/h");
            snprintf(sbuf, sizeof(sbuf), "%u %s", (unsigned)n, zh ? "点采集中" : "samples");
        }
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, kx0 + 12, kpi_y0 + 7,
                   zh ? "充放速率" : "RATE", th->muted, PK_AA_XS);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, kx0 + 12, kpi_y0 + 25, vbuf, vc, PK_AA_M);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, kx0 + 12, kpi_y1 - 19, sbuf, sc, PK_AA_XS);
    }

    /* ── Row 2: Full-Width Charge / Discharge Curve Card (y=136..390, 776x254) ── */
    const int cx0 = 12, cy0 = 136, cx1 = PK_DISPLAY_W - 12, cy1 = 390;
    pk_pfd_fill_round_rect(fb, cx0, cy0, cx1, cy1, 12, th->surface);
    pk_gfx_draw_round_rect_border(fb, cx0, cy0, cx1, cy1, 12, 1, th->border);

    /* Header & Legend */
    {
        char chdr[64];
        if (n >= 2u) {
            snprintf(chdr, sizeof(chdr), "%s  (%.2f -> %.2f V)",
                     zh ? "电量图表" : "BATTERY CURVE",
                     (double)sum.first_mv / 1000.0, (double)sum.last_mv / 1000.0);
        } else {
            snprintf(chdr, sizeof(chdr), "%s", zh ? "电量图表" : "BATTERY CURVE");
        }
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, cx0 + 14, cy0 + 8, chdr, th->text, PK_AA_S);

        const char *l_chg  = zh ? "充电中" : "CHG";
        const char *l_dis  = zh ? "消耗"   : "DIS";
        const char *l_hold = zh ? "停充/维持" : "HOLD";
        const char *l_volt = zh ? "电压 V" : "VOLT";
        int rx = cx1 - 14;
        const int ly = cy0 + 10;
        const int dy = cy0 + 15;

        int w = pk_aa_text_width(l_volt, PK_AA_XS);
        rx -= w;
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx, ly, l_volt, th->muted, PK_AA_XS);
        rx -= 14;
        pk_pfd_fill_rect(fb, rx, dy + 2, rx + 10, dy + 4, th->muted);
        rx -= 12;

        w = pk_aa_text_width(l_hold, PK_AA_XS);
        rx -= w;
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx, ly, l_hold, th->muted, PK_AA_XS);
        rx -= 12;
        pk_pfd_fill_round_rect(fb, rx, dy, rx + 7, dy + 7, 3, th->amber);
        rx -= 12;

        w = pk_aa_text_width(l_dis, PK_AA_XS);
        rx -= w;
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx, ly, l_dis, th->muted, PK_AA_XS);
        rx -= 12;
        pk_pfd_fill_round_rect(fb, rx, dy, rx + 7, dy + 7, 3, th->green);
        rx -= 12;

        w = pk_aa_text_width(l_chg, PK_AA_XS);
        rx -= w;
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx, ly, l_chg, th->muted, PK_AA_XS);
        rx -= 12;
        pk_pfd_fill_round_rect(fb, rx, dy, rx + 7, dy + 7, 3, th->accent);
    }

    /* Plot area */
    const int gx0 = cx0 + 46;
    const int gx1 = cx1 - 50;
    const int gy0 = cy0 + 36;
    const int gy1 = cy1 - 28;
    const int gw  = gx1 - gx0;
    const int gh  = gy1 - gy0;
    pk_pfd_fill_round_rect(fb, gx0, gy0, gx1, gy1, 8, th->bg);

    /* Horizontal dashed gridlines at 75% / 50% / 25% */
    for (int q = 1; q <= 3; ++q) {
        const int gy = gy0 + gh * q / 4;
        for (int x = gx0 + 3; x < gx1 - 3; x += 8) {
            const int x2 = (x + 4 < gx1 - 3) ? (x + 4) : (gx1 - 3);
            pk_pfd_fill_rect(fb, x, gy, x2, gy + 1, th->border);
        }
    }
    pk_gfx_draw_round_rect_border(fb, gx0, gy0, gx1, gy1, 8, 1, th->border);

    /* Left Y-axis (%) and Right Y-axis (V) labels */
    static const char *const kPctLbl[5]  = { "100%", "75%", "50%", "25%", "0%" };
    static const char *const kVoltLbl[5] = { "4.3V", "4.0V", "3.6V", "3.3V", "3.0V" };
    for (int q = 0; q < 5; ++q) {
        const int gy = gy0 + gh * q / 4;
        const int ly = (q == 0) ? (gy - 2) : (q == 4 ? (gy - 12) : (gy - 7));
        const int lw = pk_aa_text_width(kPctLbl[q], PK_AA_XS);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, gx0 - 6 - lw, ly, kPctLbl[q], th->muted, PK_AA_XS);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, gx1 + 6, ly, kVoltLbl[q], th->muted, PK_AA_XS);
    }

    const int plot_x0 = gx0 + 5;
    const int plot_x1 = gx1 - 5;
    const int plot_y0 = gy0 + 5;
    const int plot_y1 = gy1 - 5;
    const int plot_w  = plot_x1 - plot_x0;

    if (n == 0u) {
        const char *msg = zh ? "等待电池采样..." : "Waiting for battery samples...";
        const int mw = pk_aa_text_width(msg, PK_AA_S);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                   gx0 + (gw - mw) / 2, gy0 + (gh - PK_AA_S_H) / 2, msg, th->muted, PK_AA_S);
    } else if (n == 1u) {
        const int py = power_history_map_y((int)s_batt_hist_buf[0].pct, 0, 100, plot_y0, plot_y1);
        const int vy = power_history_map_y((int)s_batt_hist_buf[0].batt_mv, 3000, 4300, plot_y0, plot_y1);
        const uint16_t col = batt_curve_color(th, &s_batt_hist_buf[0]);
        pk_pfd_fill_round_rect(fb, plot_x1 - 4, vy - 2, plot_x1, vy + 2, 2, th->muted);
        pk_pfd_fill_round_rect(fb, plot_x1 - 6, py - 4, plot_x1 + 2, py + 4, 4, col);
        const char *msg = zh ? "已采 1 点，30 秒后显示..." : "1 sample recorded, plotting in 30s...";
        const int mw = pk_aa_text_width(msg, PK_AA_S);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                   gx0 + (gw - mw) / 2, gy0 + (gh - PK_AA_S_H) / 2, msg, th->muted, PK_AA_S);
    } else {
        const uint32_t t0 = s_batt_hist_buf[0].uptime_s;
        const uint32_t t1 = s_batt_hist_buf[n - 1u].uptime_s;
        const uint32_t dt_tot = (t1 > t0) ? (t1 - t0) : 0u;

        /* Secondary line: physical battery voltage (3000..4300 mV) */
        int prev_vx = plot_x0;
        int prev_vy = power_history_map_y((int)s_batt_hist_buf[0].batt_mv, 3000, 4300, plot_y0, plot_y1);
        for (size_t i = 1u; i < n; ++i) {
            const int cx = (dt_tot > 0u)
                ? (plot_x0 + (int)((uint64_t)(s_batt_hist_buf[i].uptime_s - t0) * (uint64_t)plot_w / dt_tot))
                : (plot_x0 + (int)((uint64_t)i * (uint64_t)plot_w / (n - 1u)));
            const int cy = power_history_map_y((int)s_batt_hist_buf[i].batt_mv, 3000, 4300, plot_y0, plot_y1);
            pk_pfd_draw_line(fb, prev_vx, prev_vy, cx, cy, th->muted);
            prev_vx = cx;
            prev_vy = cy;
        }

        /* Primary line: battery % colored per segment by charge/discharge/hold state */
        int prev_px = plot_x0;
        int prev_py = power_history_map_y((int)s_batt_hist_buf[0].pct, 0, 100, plot_y0, plot_y1);
        for (size_t i = 1u; i < n; ++i) {
            const int cx = (dt_tot > 0u)
                ? (plot_x0 + (int)((uint64_t)(s_batt_hist_buf[i].uptime_s - t0) * (uint64_t)plot_w / dt_tot))
                : (plot_x0 + (int)((uint64_t)i * (uint64_t)plot_w / (n - 1u)));
            const int cy = power_history_map_y((int)s_batt_hist_buf[i].pct, 0, 100, plot_y0, plot_y1);
            const uint16_t scol = batt_curve_color(th, &s_batt_hist_buf[i]);
            pk_pfd_draw_line_aa(fb, (float)prev_px, (float)prev_py,
                                (float)cx, (float)cy, 2.6f, scol);
            prev_px = cx;
            prev_py = cy;
        }
        const uint16_t last_col = batt_curve_color(th, &s_batt_hist_buf[n - 1u]);
        pk_pfd_fill_round_rect(fb, prev_px - 4, prev_py - 4, prev_px + 4, prev_py + 4, 4, last_col);

        /* X-axis ticks */
        char sp_l[16], sp_m[16], v_range[64];
        fmt_batt_span(sum.span_s, sp_l, sizeof(sp_l));
        fmt_batt_span(sum.span_s / 2u, sp_m, sizeof(sp_m));
        char tl[24];
        snprintf(tl, sizeof(tl), "-%s", sp_l);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, gx0, gy1 + 6, tl, th->muted, PK_AA_XS);

        snprintf(v_range, sizeof(v_range), "-%s   min %u.%02uV / max %u.%02uV",
                 sp_m,
                 (unsigned)(sum.min_mv / 1000u), (unsigned)((sum.min_mv % 1000u) / 10u),
                 (unsigned)(sum.max_mv / 1000u), (unsigned)((sum.max_mv % 1000u) / 10u));
        const int vw = pk_aa_text_width(v_range, PK_AA_XS);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, gx0 + (gw - vw) / 2, gy1 + 6, v_range, th->muted, PK_AA_XS);

        const char *now_lbl = zh ? "当前" : "NOW";
        const int nw = pk_aa_text_width(now_lbl, PK_AA_XS);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, gx1 - nw, gy1 + 6, now_lbl, th->muted, PK_AA_XS);
    }

    /* ── Row 3: Bottom Power Action Controls (y=400..468, h=68) ── */
    const int by0 = 400, by1 = 468;
    const int bgap = 12;
    const int bw = (PK_DISPLAY_W - 24 - 2 * bgap) / 3; /* 250 */
    const int b0 = 12;
    const int b1 = b0 + bw + bgap;
    const int b2 = b1 + bw + bgap;

    /* 1. Screen Off */
    pk_pfd_fill_round_rect(fb, b0, by0, b0 + bw, by1, 12, th->surface);
    pk_gfx_draw_round_rect_border(fb, b0, by0, b0 + bw, by1, 12, 1, th->border);
    {
        const int icx = b0 + 36, icy = (by0 + by1) / 2;
        pk_pfd_draw_arc_aa(fb, (float)icx, (float)icy, 12.0f, 35.0f, 305.0f, 2.2f, th->accent);
        pk_pfd_draw_arc_aa(fb, (float)(icx + 5), (float)(icy - 3), 9.5f, 70.0f, 250.0f, 1.8f, th->accent);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, b0 + 62,
                   by0 + (by1 - by0 - PK_AA_M_H) / 2,
                   pk_i18n_text(PK_TR_UIV2_PWR_SLEEP), th->text, PK_AA_M);
    }

    /* 2. Restart P4 */
    pk_pfd_fill_round_rect(fb, b1, by0, b1 + bw, by1, 12, th->surface);
    pk_gfx_draw_round_rect_border(fb, b1, by0, b1 + bw, by1, 12, 1, th->amber);
    {
        const int icx = b1 + 36, icy = (by0 + by1) / 2;
        pk_pfd_draw_arc_aa(fb, (float)icx, (float)icy, 11.5f, 40.0f, 320.0f, 2.2f, th->amber);
        pk_pfd_draw_triangle(fb, icx + 10, icy - 10, icx + 15, icy - 3, icx + 5, icy - 5, th->amber);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, b1 + 62,
                   by0 + (by1 - by0 - PK_AA_M_H) / 2,
                   pk_i18n_text(PK_TR_POWER_RESTART), th->amber, PK_AA_M);
    }

    /* 3. Safe Power Off */
    pk_pfd_fill_round_rect(fb, b2, by0, b2 + bw, by1, 12, th->red_bg);
    pk_gfx_draw_round_rect_border(fb, b2, by0, b2 + bw, by1, 12, 2, th->red);
    {
        const int icx = b2 + 36, icy = (by0 + by1) / 2;
        pk_pfd_draw_arc_aa(fb, (float)icx, (float)icy, 11.5f, 30.0f, 330.0f, 2.3f, th->red);
        pk_pfd_fill_rect(fb, icx - 2, icy - 15, icx + 2, icy - 1, th->red);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, b2 + 62,
                   by0 + (by1 - by0 - PK_AA_M_H) / 2,
                   pk_i18n_text(PK_TR_POWER_OFF), th->red, PK_AA_M);
    }
}

void pk_shell_render_page(uint16_t *fb, int64_t now_ms, uint32_t fps_est)
{
    const shell_theme_t th = current_theme(s_router.day_theme);
    switch (pk_router_current(&s_router)) {
    case PK_PAGE_HOME:     render_home(fb, &th, fps_est); break;
    case PK_PAGE_CONNECT:  render_connect_page(fb, &th); break;
    case PK_PAGE_TOOLS:    render_tools_page(fb, &th, now_ms); break;
    case PK_PAGE_TRACKS:   render_tracks_page(fb, &th, now_ms); break;
    case PK_PAGE_STORAGE:  render_storage_page(fb, &th); break;
    case PK_PAGE_ABOUT_FW: render_about_fw_page(fb, &th); break;
    case PK_PAGE_BATTERY:  render_battery_page(fb, &th); break;
    default:               render_home(fb, &th, fps_est); break;
    }
}

void pk_shell_render_overlays(uint16_t *fb, int64_t now_ms)
{
    (void)now_ms;
    const shell_theme_t th = current_theme(s_router.day_theme);

    /* Unified Global 48 px Header across ALL non-shell pages AND Airport Search. */
    const bool show_global_bar =
        (!pk_shell_owns_current_page() || pk_search_page_active()) &&
        !pk_keyboard_page_active() && !pk_apt_detail_page_active();
    if (show_global_bar) {
        const pk_page_id_t pg = pk_search_page_active()
                                    ? PK_PAGE_NEARBY : pk_router_current(&s_router);
        char crumb[28] = {0};
        if (pg == PK_PAGE_PFD) {
            pk_imu_sample_t s = {0};
            if (pk_imu_sample_get(&s)) {
                int hdg = ((int)s.yaw_deg + 360) % 360;
                snprintf(crumb, sizeof(crumb), "HDG %03d", hdg);
            } else {
                snprintf(crumb, sizeof(crumb), "HDG ---");
            }
        }
        render_topbar(fb, &th, page_global_title(pg), crumb[0] ? crumb : NULL, true);
    }

    /* Power Modal (prototype-faithful centered dialog with vector icons & live SY6970 telemetry) */
    if (s_router.power_modal) {
        pk_pfd_darken_rect(fb, 0, 0, PK_DISPLAY_W, PK_DISPLAY_H, 185);
        const int mx0 = 110, my0 = 96, mx1 = 690, my1 = 384;
        pk_pfd_fill_round_rect(fb, mx0, my0, mx1, my1, 18, th.surface);
        pk_gfx_draw_round_rect_border(fb, mx0, my0, mx1, my1, 18, 2, th.border);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, mx0 + 22, my0 + 18,
                   pk_i18n_text(PK_TR_UIV2_PWR_TITLE), th.text, PK_AA_L);
        draw_btn(fb, mx1 - 56, my0 + 16, mx1 - 16, my0 + 56, 10,
                 th.surface2, th.border, "X", th.text, PK_AA_M);

        /* Live power summary telemetry card (tap to open Power Curve in Diagnostics) */
        power_snapshot_t pwr = power_service_snapshot();
        sy6970_diag_t sy = {0};
        const bool has_sy = sy6970_diag_get(&sy) &&
                            (esp_timer_get_time() - sy.updated_us) < POWER_SERVICE_STALE_US;
        const bool ntc_stop = has_sy && (sy.st.ntc_fault == 5u || sy.st.ntc_fault == 6u);
        char pinfo[80];
        uint16_t pcol = th.muted;
        if (!pwr.stale && pwr.pct_valid) {
            if (ntc_stop && pwr.vbus_present && !pwr.charging) {
                snprintf(pinfo, sizeof(pinfo), "%u%%  %u mV  NTC %s",
                         (unsigned)pwr.pct_est, (unsigned)pwr.batt_mv,
                         power_history_ntc_label(sy.st.ntc_fault));
                pcol = th.red;
            } else {
                snprintf(pinfo, sizeof(pinfo), "%u%%   %u mV   %s",
                         (unsigned)pwr.pct_est, (unsigned)pwr.batt_mv,
                         pk_i18n_text(pwr.charging ? PK_TR_UIV2_PWR_CHG
                                    : pwr.vbus_present ? PK_TR_UIV2_PWR_USB : PK_TR_UIV2_PWR_BATT));
                pcol = pwr.charging ? th.accent : (pwr.pct_est < 20 ? th.red : th.green);
            }
        } else if (!pwr.stale && pwr.batt_mv >= 2500) {
            snprintf(pinfo, sizeof(pinfo), "%u mV   %s",
                     (unsigned)pwr.batt_mv,
                     pk_i18n_text(pwr.vbus_present ? PK_TR_UIV2_PWR_USB : PK_TR_UIV2_PWR_BATT));
            pcol = th.green;
        } else if (!pwr.stale && pwr.vbus_present) {
            snprintf(pinfo, sizeof(pinfo), "%s", pk_i18n_text(PK_TR_UIV2_PWR_USB));
            pcol = th.accent;
        } else {
            snprintf(pinfo, sizeof(pinfo), "%s", pk_i18n_text(PK_TR_UIV2_PWR_OFFLINE));
            pcol = th.amber;
        }
        pk_pfd_fill_round_rect(fb, mx0 + 22, my0 + 68, mx1 - 22, my0 + 108, 10, th.surface2);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, mx0 + 36, my0 + 78, pinfo, pcol, PK_AA_S);
        {
            const bool zh = (pk_i18n_get_lang() == PK_LANG_ZH);
            draw_btn(fb, mx1 - 126, my0 + 73, mx1 - 28, my0 + 103, 8,
                     th.accent_bg, th.accent, zh ? "图表 >" : "Chart >",
                     th.accent, PK_AA_XS);
        }
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, mx0 + 22, my0 + 118,
                   pk_i18n_text(PK_TR_POWER_HINT), th.muted, PK_AA_XS);

        /* 3 large prototype cards with crisp vector symbols */
        const int by0 = my0 + 150, by1 = my1 - 22;
        const int bw = (mx1 - mx0 - 44 - 24) / 3; /* 170 */
        const int b0 = mx0 + 22;
        const int b1 = b0 + bw + 12;
        const int b2 = b1 + bw + 12;

        /* 1. Screen Off (moon crescent) */
        pk_pfd_fill_round_rect(fb, b0, by0, b0 + bw, by1, 14, th.surface2);
        pk_gfx_draw_round_rect_border(fb, b0, by0, b0 + bw, by1, 14, 1, th.border);
        {
            int icx = b0 + bw / 2, icy = by0 + 36;
            pk_pfd_draw_arc_aa(fb, icx, icy, 15.0f, 35.0f, 305.0f, 2.5f, th.accent);
            pk_pfd_draw_arc_aa(fb, icx + 6, icy - 4, 12.0f, 70.0f, 250.0f, 2.0f, th.accent);
        }
        draw_centered_text(fb, b0 + bw / 2, by1 - 36, pk_i18n_text(PK_TR_UIV2_PWR_SLEEP), th.text, PK_AA_M);

        /* 2. Restart P4 (circular arrow) */
        pk_pfd_fill_round_rect(fb, b1, by0, b1 + bw, by1, 14, th.surface2);
        pk_gfx_draw_round_rect_border(fb, b1, by0, b1 + bw, by1, 14, 1, th.amber);
        {
            int icx = b1 + bw / 2, icy = by0 + 36;
            pk_pfd_draw_arc_aa(fb, icx, icy, 14.0f, 40.0f, 320.0f, 2.5f, th.amber);
            pk_pfd_draw_triangle(fb, icx + 12, icy - 12, icx + 18, icy - 4, icx + 6, icy - 6, th.amber);
        }
        draw_centered_text(fb, b1 + bw / 2, by1 - 36, pk_i18n_text(PK_TR_POWER_RESTART), th.amber, PK_AA_M);

        /* 3. Safe Power Off (IEC power symbol) */
        pk_pfd_fill_round_rect(fb, b2, by0, b2 + bw, by1, 14, th.red_bg);
        pk_gfx_draw_round_rect_border(fb, b2, by0, b2 + bw, by1, 14, 2, th.red);
        {
            int icx = b2 + bw / 2, icy = by0 + 36;
            pk_pfd_draw_arc_aa(fb, icx, icy, 14.0f, 30.0f, 330.0f, 2.6f, th.red);
            pk_pfd_fill_rect(fb, icx - 2, icy - 18, icx + 2, icy - 1, th.red);
        }
        draw_centered_text(fb, b2 + bw / 2, by1 - 36, pk_i18n_text(PK_TR_POWER_OFF), th.red, PK_AA_M);
    }

    /* Inline Tools Numeric Input Modal (Quick Presets + Custom Keypad) */
    if (s_numpad.open) {
        pk_pfd_darken_rect(fb, 0, 0, PK_DISPLAY_W, PK_DISPLAY_H, 185);
        const int mx0 = 116, my0 = 26, mx1 = 684, my1 = 454;
        pk_pfd_fill_round_rect(fb, mx0, my0, mx1, my1, 16, th.surface);
        pk_gfx_draw_round_rect_border(fb, mx0, my0, mx1, my1, 16, 2, th.accent);

        /* Header: Field Title + Range + Close */
        char hdr_hint[48];
        snprintf(hdr_hint, sizeof(hdr_hint), "%d..%d %s", s_numpad.min_v, s_numpad.max_v, s_numpad.unit);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, mx0 + 18, my0 + 14,
                   s_numpad.title, th.text, PK_AA_M);
        int tw = pk_aa_text_width(s_numpad.title, PK_AA_M);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, mx0 + 28 + tw, my0 + 18,
                   hdr_hint, th.muted, PK_AA_XS);
        draw_btn(fb, mx1 - 52, my0 + 10, mx1 - 12, my0 + 46, 9,
                 th.surface2, th.border, "X", th.text, PK_AA_M);

        /* Editable Numeric Readout Box */
        const int dx0 = mx0 + 18, dx1 = mx1 - 18, dy0 = my0 + 54, dy1 = my0 + 102;
        pk_pfd_fill_round_rect(fb, dx0, dy0, dx1, dy1, 10, th.bg);
        pk_gfx_draw_round_rect_border(fb, dx0, dy0, dx1, dy1, 10, 2, th.accent);
        char disp[32];
        snprintf(disp, sizeof(disp), "%s %s", s_numpad.buf, s_numpad.unit);
        draw_centered_text(fb, (dx0 + dx1) / 2, dy0 + (48 - PK_AA_L_H) / 2,
                           disp, th.accent, PK_AA_L);

        /* Context-Aware Quick Preset Chips */
        if (s_numpad.n_presets > 0) {
            const int py0 = my0 + 112, py1 = my0 + 154;
            const int gap = 8;
            const int pw = ((dx1 - dx0) - (s_numpad.n_presets - 1) * gap) / s_numpad.n_presets;
            for (int i = 0; i < s_numpad.n_presets; ++i) {
                const int px0 = dx0 + i * (pw + gap);
                char pbuf[16];
                snprintf(pbuf, sizeof(pbuf), "%d", s_numpad.presets[i]);
                draw_btn(fb, px0, py0, px0 + pw, py1, 9,
                         th.accent_bg, th.accent, pbuf, th.accent, PK_AA_S);
            }
        }

        /* 4x4 Custom Numeric Keypad */
        static const char *const kLabels[4][4] = {
            { "7",  "8",  "9",    NULL },
            { "4",  "5",  "6",    NULL },
            { "1",  "2",  "3",    "+/-" },
            { "0",  "00", NULL,   NULL },
        };
        const int ky0 = my0 + 164;
        const int gap = 8;
        const int kw = ((dx1 - dx0) - 3 * gap) / 4;
        const int kh = 56;
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) {
                const int kx0 = dx0 + c * (kw + gap);
                const int ktop = ky0 + r * (kh + gap);
                const char *lbl = kLabels[r][c];
                uint16_t bg = th.surface2, bd = th.border, fg = th.text;
                pk_aa_size_t ksz = PK_AA_M;
                if (r == 0 && c == 3) {
                    lbl = pk_i18n_text(PK_TR_KBD_DELETE);
                    bg = th.red_bg; bd = th.red; fg = th.red; ksz = PK_AA_S;
                } else if (r == 1 && c == 3) {
                    lbl = pk_i18n_text(PK_TR_KBD_CLEAR);
                    ksz = PK_AA_S;
                } else if (r == 2 && c == 3) {
                    if (!s_numpad.allow_neg) { bg = th.bg; fg = th.muted; }
                    ksz = PK_AA_S;
                } else if (r == 3 && c == 2) {
                    lbl = pk_i18n_text(PK_TR_KBD_CANCEL);
                    bg = th.red_bg; bd = th.red; fg = th.red; ksz = PK_AA_S;
                } else if (r == 3 && c == 3) {
                    lbl = pk_i18n_text(PK_TR_KBD_OK);
                    bg = th.accent; bd = th.accent; fg = pk_rgb565(0xFF, 0xFF, 0xFF); ksz = PK_AA_S;
                }
                draw_btn(fb, kx0, ktop, kx0 + kw, ktop + kh, 10, bg, bd, lbl, fg, ksz);
            }
        }
    }

    /* Demo Mode persistent safety indicator: 2 px red perimeter frame + non-overlapping badge */
    if (s_demo_on) {
        pk_pfd_fill_rect(fb, 0, 0, PK_DISPLAY_W, 2, th.red);
        pk_pfd_fill_rect(fb, 0, PK_DISPLAY_H - 2, PK_DISPLAY_W, PK_DISPLAY_H, th.red);
        pk_pfd_fill_rect(fb, 0, 0, 2, PK_DISPLAY_H, th.red);
        pk_pfd_fill_rect(fb, PK_DISPLAY_W - 2, 0, PK_DISPLAY_W, PK_DISPLAY_H, th.red);

        const char *dm = pk_i18n_text(PK_TR_DEMO_BADGE);
        int dw = pk_aa_text_width(dm, PK_AA_XS) + 18;
        int dx0 = (PK_DISPLAY_W - dw) / 2;
        pk_pfd_fill_round_rect(fb, dx0, BAR_H + 2, dx0 + dw, BAR_H + 24, 6, th.red);
        draw_centered_text(fb, PK_DISPLAY_W / 2, BAR_H + 5, dm, pk_rgb565(0xFF, 0xFF, 0xFF), PK_AA_XS);
    }

    /* Transient Toast (bottom center, non-interactive; Day & Night readable) */
    if (s_toast_text[0]) {
        int tw = pk_aa_text_width(s_toast_text, PK_AA_M) + 32;
        if (tw > PK_DISPLAY_W - 40) tw = PK_DISPLAY_W - 40;
        int tx0 = (PK_DISPLAY_W - tw) / 2;
        uint16_t bg = s_toast_err ? th.red : th.surface2;
        uint16_t bd = s_toast_err ? pk_rgb565(0xFF, 0xFF, 0xFF) : th.accent;
        uint16_t fg = s_toast_err ? pk_rgb565(0xFF, 0xFF, 0xFF) : th.text;
        pk_pfd_fill_round_rect(fb, tx0, 412, tx0 + tw, 456, 12, bg);
        pk_gfx_draw_round_rect_border(fb, tx0, 412, tx0 + tw, 456, 12, 2, bd);
        draw_centered_text(fb, PK_DISPLAY_W / 2, 424, s_toast_text, fg, PK_AA_M);
    }

    /* 移动设备推送飞行计划全局置顶确认模态窗（任意页面可见） */
    pk_fpl_incoming_modal_render(fb);
}

/* ── Input Handling (Tap-only on buttons — zero drag misclicks!) ─────── */
static bool handle_power_modal_tap(int x, int y)
{
    const int mx0 = 110, my0 = 96, mx1 = 690, my1 = 384;
    if (!in_rect(x, y, mx0, my0, mx1, my1) || in_rect(x, y, mx1 - 56, my0 + 16, mx1 - 16, my0 + 56)) {
        pk_router_set_power_modal(&s_router, false);
        return true;
    }
    /* Tap on telemetry summary bar / Chart button -> jump to standalone Battery page */
    if (in_rect(x, y, mx0 + 22, my0 + 68, mx1 - 22, my0 + 108)) {
        pk_router_set_power_modal(&s_router, false);
        pk_shell_navigate(PK_PAGE_BATTERY);
        return true;
    }
    const int by0 = my0 + 150, by1 = my1 - 22;
    const int bw = (mx1 - mx0 - 44 - 24) / 3;
    const int b0 = mx0 + 22, b1 = b0 + bw + 12, b2 = b1 + bw + 12;
    if (in_rect(x, y, b0, by0, b0 + bw, by1)) {
        pk_router_set_power_modal(&s_router, false);
        pk_display_screen_set_awake(false);
        return true;
    }
    if (in_rect(x, y, b1, by0, b1 + bw, by1)) {
        pk_rec_store_pre_unmount();
        pk_display_panel_off();
        esp_restart();
        return true;
    }
    if (in_rect(x, y, b2, by0, b2 + bw, by1)) {
        power_snapshot_t pwr = power_service_snapshot();
        if (pwr.vbus_present) {
            pk_ui_toast_show(PK_TR_POWER_NEED_UNPLUG, true);
        } else {
            pk_rec_store_pre_unmount();
            if (!power_sy6970_shutdown()) {
                pk_ui_toast_show(PK_TR_POWER_OFF_FAILED, true);
            }
        }
        pk_router_set_power_modal(&s_router, false);
        return true;
    }
    return true;
}

static bool handle_tool_numpad_tap(int x, int y)
{
    const int mx0 = 116, my0 = 26, mx1 = 684, my1 = 454;
    if (!in_rect(x, y, mx0, my0, mx1, my1) || in_rect(x, y, mx1 - 52, my0 + 10, mx1 - 12, my0 + 46)) {
        s_numpad.open = false;
        return true;
    }
    const int dx0 = mx0 + 18, dx1 = mx1 - 18;
    /* Quick Preset Chips: immediate apply + close */
    if (s_numpad.n_presets > 0 && y >= my0 + 108 && y < my0 + 158) {
        const int gap = 8;
        const int pw = ((dx1 - dx0) - (s_numpad.n_presets - 1) * gap) / s_numpad.n_presets;
        for (int i = 0; i < s_numpad.n_presets; ++i) {
            const int px0 = dx0 + i * (pw + gap);
            if (x >= px0 && x < px0 + pw) {
                if (s_numpad.target) {
                    int v = s_numpad.presets[i];
                    if (s_numpad.wrap_360) v = ((v % 360) + 360) % 360;
                    *s_numpad.target = v;
                }
                s_numpad.open = false;
                return true;
            }
        }
        return true;
    }

    /* 4x4 Numeric Keypad */
    const int ky0 = my0 + 164, gap = 8, kh = 56;
    const int kw = ((dx1 - dx0) - 3 * gap) / 4;
    for (int r = 0; r < 4; ++r) {
        const int ktop = ky0 + r * (kh + gap);
        if (y < ktop || y >= ktop + kh) continue;
        for (int c = 0; c < 4; ++c) {
            const int kx0 = dx0 + c * (kw + gap);
            if (x < kx0 || x >= kx0 + kw) continue;
            if (r == 0 && c == 3) {
                /* DEL */
                size_t len = strlen(s_numpad.buf);
                if (len > 1) s_numpad.buf[len - 1] = '\0';
                else { strcpy(s_numpad.buf, "0"); s_numpad.pristine = true; }
                if (strcmp(s_numpad.buf, "-") == 0) { strcpy(s_numpad.buf, "0"); s_numpad.pristine = true; }
                return true;
            }
            if (r == 1 && c == 3) {
                /* CLR */
                strcpy(s_numpad.buf, "0");
                s_numpad.pristine = true;
                return true;
            }
            if (r == 2 && c == 3) {
                /* +/- */
                if (!s_numpad.allow_neg) return true;
                if (s_numpad.buf[0] == '-') {
                    memmove(s_numpad.buf, s_numpad.buf + 1, strlen(s_numpad.buf));
                } else if (strcmp(s_numpad.buf, "0") != 0 && strlen(s_numpad.buf) + 1 < sizeof(s_numpad.buf)) {
                    memmove(s_numpad.buf + 1, s_numpad.buf, strlen(s_numpad.buf) + 1);
                    s_numpad.buf[0] = '-';
                }
                s_numpad.pristine = false;
                return true;
            }
            if (r == 3 && c == 2) {
                /* Cancel */
                s_numpad.open = false;
                return true;
            }
            if (r == 3 && c == 3) {
                /* OK — commit with clamp or 360 wrap */
                int v = atoi(s_numpad.buf);
                if (s_numpad.wrap_360) {
                    v = ((v % 360) + 360) % 360;
                } else {
                    if (v < s_numpad.min_v) v = s_numpad.min_v;
                    if (v > s_numpad.max_v) v = s_numpad.max_v;
                }
                if (s_numpad.target) *s_numpad.target = v;
                s_numpad.open = false;
                return true;
            }
            static const char *const kDig[4][3] = {
                { "7", "8", "9" }, { "4", "5", "6" }, { "1", "2", "3" }, { "0", "00", "" }
            };
            const char *dig = kDig[r][c];
            if (dig[0]) {
                if (s_numpad.pristine || strcmp(s_numpad.buf, "0") == 0) {
                    snprintf(s_numpad.buf, sizeof(s_numpad.buf), "%s",
                             (strcmp(dig, "00") == 0) ? "0" : dig);
                    s_numpad.pristine = false;
                } else if (strlen(s_numpad.buf) + strlen(dig) <= 7) {
                    strcat(s_numpad.buf, dig);
                }
            }
            return true;
        }
    }
    return true;
}

static bool handle_topbar_pills(int x, int y)
{
    if (y >= BAR_H) return false;
#if defined(CONFIG_PK_BOARD_PROFILE_V5) && defined(ESP_PLATFORM)
    if (in_rect(x, y, 246, 0, 340, BAR_H) &&
        pk_tools_get_tank_badge(NULL, 0, NULL, esp_timer_get_time() / 1000LL)) {
        pk_tools_page_open_timer_tab();
        pk_shell_navigate(PK_PAGE_TOOLS);
        return true;
    }
#endif
    if (in_rect(x, y, PILL_APP_X0 - 2, 0, PILL_APP_X1 + 2, BAR_H)) {
        pk_shell_navigate(PK_PAGE_CONNECT);
        return true;
    }
    if (in_rect(x, y, PILL_TFC_X0 - 2, 0, PILL_TFC_X1 + 2, BAR_H)) {
        pk_shell_navigate(PK_PAGE_ADSB_LIST);
        return true;
    }
    if (in_rect(x, y, PILL_GNSS_X0 - 2, 0, PILL_GNSS_X1 + 2, BAR_H)) {
        pk_shell_navigate(PK_PAGE_DIAG);
        return true;
    }
    if (in_rect(x, y, PILL_AHRS_X0 - 2, 0, PILL_AHRS_X1 + 2, BAR_H)) {
        pk_shell_navigate(pk_router_current(&s_router) == PK_PAGE_PFD
                              ? PK_PAGE_CAL : PK_PAGE_PFD);
        return true;
    }
    if (in_rect(x, y, PILL_BATT_X0 - 2, 0, PILL_BATT_X1 + 2, BAR_H)) {
        if (pk_router_current(&s_router) == PK_PAGE_BATTERY) {
            pk_shell_go_back();
        } else {
            pk_shell_navigate(PK_PAGE_BATTERY);
        }
        return true;
    }
    return false;
}

static bool handle_home_tap(int x, int y)
{
    if (handle_topbar_pills(x, y)) return true;
    if (y >= FOOT_Y) {
        if (in_rect(x, y, TAB0_X0, FOOT_BTN_Y0, TAB0_X1, FOOT_BTN_Y1)) {
            pk_router_set_home_page(&s_router, 0);
        } else if (in_rect(x, y, TAB1_X0, FOOT_BTN_Y0, TAB1_X1, FOOT_BTN_Y1)) {
            pk_router_set_home_page(&s_router, 1);
        } else if (in_rect(x, y, BR0_X0, FOOT_BTN_Y0, BR0_X1, FOOT_BTN_Y1)) {
            pk_backlight_step_set(0);
        } else if (in_rect(x, y, BR1_X0, FOOT_BTN_Y0, BR1_X1, FOOT_BTN_Y1)) {
            pk_backlight_step_set(1);
        } else if (in_rect(x, y, BR2_X0, FOOT_BTN_Y0, BR2_X1, FOOT_BTN_Y1)) {
            pk_backlight_step_set(2);
        } else if (in_rect(x, y, THM_X0, FOOT_BTN_Y0, THM_X1, FOOT_BTN_Y1)) {
            pk_shell_set_day_theme(!s_router.day_theme);
        } else if (in_rect(x, y, TARE_X0, FOOT_BTN_Y0, TARE_X1, FOOT_BTN_Y1)) {
            /* Short tap safeguard: Level requires 1 s press-and-hold (handled on DOWN/MOVE). */
            pk_ui_toast_show(PK_TR_ACT_LEVEL_HINT, false);
        }
        return true;
    }
    if (y >= BAR_H && y < FOOT_Y) {
        for (int i = 0; i < 8; ++i) {
            const int col = i % 4, row = i / 4;
            const int x0 = GRID_PAD_X + col * (TILE_W + GRID_GAP);
            const int y0 = BAR_H + GRID_PAD_Y + row * (TILE_H + GRID_GAP);
            if (in_rect(x, y, x0, y0, x0 + TILE_W, y0 + TILE_H)) {
                pk_shell_navigate(s_tiles[s_router.home_page][i].target);
                return true;
            }
        }
    }
    return true;
}

static bool handle_global_nav_tap(int x, int y)
{
    const bool can_back = pk_router_can_back(&s_router) || pk_search_page_active();
    if (can_back) {
        if (in_rect(x, y, BTN_LEFT_X0, 0, BTN_LEFT_X1 + 2, BAR_H)) {
            pk_shell_go_back();
            return true;
        }
        if (in_rect(x, y, BTN_RIGHT_X0 - 2, 0, BTN_RIGHT_X1 + 2, BAR_H)) {
            pk_shell_go_home();
            return true;
        }
    } else {
        if (in_rect(x, y, BTN_LEFT_X0, 0, BTN_LEFT_X1 + 2, BAR_H)) {
            pk_shell_go_home();
            return true;
        }
    }
    return handle_topbar_pills(x, y);
}

static bool handle_shell_subpage_tap(int x, int y, int64_t now_ms)
{
    /* Unified Top Bar buttons (Back on far-left, Home next to it) */
    if (y < BAR_H) {
        (void)handle_global_nav_tap(x, y);
        return true;
    }

    const pk_page_id_t cur = pk_router_current(&s_router);
    const int rx0 = SPLIT_RIGHT_X0 + 14, rx1 = SPLIT_RIGHT_X1 - 14;

    if (cur == PK_PAGE_CONNECT) {
        for (int i = 0; i < 4; ++i) {
            const int y0 = SPLIT_Y0 + i * 62;
            if (in_rect(x, y, SPLIT_LEFT_X0, y0, SPLIT_LEFT_X1, y0 + 54)) {
                s_conn_tab = i;
                return true;
            }
        }
        const int wy0 = SPLIT_Y0 + 14;
        const int by0 = SPLIT_Y1 - 64, by1 = SPLIT_Y1 - 12;
        const pk_wifi_sta_status_t wst = pk_wifi_sta_status();

        if (s_conn_tab == 0) {
            /* Tab 0: Overview unified list pagination + per-row Kick / Restore */
            const bool ble_conn = ble_gatt_is_connected();
            const size_t n_ble = ble_conn ? 1u : 0u;
            const size_t total_rows = n_ble + s_conn_net_total;
            if (total_rows > CONN_ALL_PAGE_SZ) {
                if (s_conn_all_off > 0 && in_rect(x, y, rx1 - 180, wy0 + 62, rx1 - 112, wy0 + 100)) {
                    s_conn_all_off = (s_conn_all_off >= CONN_ALL_PAGE_SZ)
                        ? (s_conn_all_off - CONN_ALL_PAGE_SZ) : 0;
                    return true;
                }
                if (s_conn_all_off + CONN_ALL_PAGE_SZ < total_rows &&
                    in_rect(x, y, rx1 - 66, wy0 + 62, rx1 + 4, wy0 + 100)) {
                    s_conn_all_off += CONN_ALL_PAGE_SZ;
                    return true;
                }
            }
            if (total_rows > 0) {
                size_t show = total_rows - s_conn_all_off;
                if (show > CONN_ALL_PAGE_SZ) show = CONN_ALL_PAGE_SZ;
                for (size_t i = 0; i < show; ++i) {
                    const int ry0 = wy0 + 104 + (int)i * 66;
                    const int ry1 = ry0 + 60;
                    if (in_rect(x, y, rx1 - 102, ry0 + 4, rx1 - 4, ry1 - 4)) {
                        const size_t gi = s_conn_all_off + i;
                        if (ble_conn && gi == 0) {
                            (void)ble_gatt_disconnect_peer();
                        } else {
                            const size_t wi = gi - n_ble;
                            if (wi < s_conn_net_total) {
                                conn_kick_net_peer(&s_conn_net_peers[wi], wst.hotspot);
                            }
                        }
                        return true;
                    }
                }
            }
        } else if (s_conn_tab == 1) {
            /* Tab 1: Dedicated BLE management */
            const int cy0 = wy0 + 86;
            if (ble_gatt_is_connected() &&
                in_rect(x, y, rx1 - 114, cy0 + 10, rx1 - 8, cy0 + 62)) {
                (void)ble_gatt_disconnect_peer();
                return true;
            }
            const int mid = rx0 + (rx1 - rx0) / 2;
            if (in_rect(x, y, rx0, by0, mid - 6, by1)) {
                ble_gatt_airband_owner_window_toggle();
            } else if (in_rect(x, y, mid + 6, by0, rx1, by1)) {
                pk_ble_enabled_set(!pk_ble_enabled_get());
                pk_ui_toast_show(PK_TR_SETTINGS_RESTART_HINT, false);
            }
        } else if (s_conn_tab == 2) {
            /* Tab 2: Dedicated Hotspot AP mode */
            if (wst.hotspot) {
                if (s_conn_net_total > 0 &&
                    in_rect(x, y, rx1 - 120, wy0 + 50, rx1 + 4, wy0 + 90)) {
                    (void)pk_wifi_ap_kick_all();
                    s_conn_cli_off = 0;
                    return true;
                }
                if (s_conn_net_total > 0) {
                    size_t show = s_conn_net_total - s_conn_cli_off;
                    if (show > CONN_CLI_PAGE_SZ) show = CONN_CLI_PAGE_SZ;
                    for (size_t i = 0; i < show; ++i) {
                        const int ry0 = wy0 + 94 + (int)i * 62;
                        const int ry1 = ry0 + 56;
                        if (in_rect(x, y, rx1 - 102, ry0 + 4, rx1 - 4, ry1 - 4)) {
                            conn_kick_net_peer(&s_conn_net_peers[s_conn_cli_off + i], true);
                            return true;
                        }
                    }
                    if (s_conn_net_total > CONN_CLI_PAGE_SZ) {
                        const int py0 = wy0 + 284, py1 = wy0 + 316;
                        if (s_conn_cli_off > 0 && in_rect(x, y, rx0, py0, rx0 + 116, py1)) {
                            s_conn_cli_off = (s_conn_cli_off >= CONN_CLI_PAGE_SZ)
                                ? (s_conn_cli_off - CONN_CLI_PAGE_SZ) : 0;
                            return true;
                        }
                        if (s_conn_cli_off + CONN_CLI_PAGE_SZ < s_conn_net_total &&
                            in_rect(x, y, rx1 - 116, py0, rx1, py1)) {
                            s_conn_cli_off += CONN_CLI_PAGE_SZ;
                            return true;
                        }
                    }
                }
            }
            if (in_rect(x, y, rx0, by0, rx1, by1)) {
                s_conn_cli_off = 0;
                if (wst.hotspot || wst.state != PK_WIFI_STA_DISCONNECTED) {
                    pk_wifi_sta_leave();
                } else {
                    pk_wifi_hotspot_start(pk_ble_device_name(), "pilotkit");
                }
                return true;
            }
        } else {
            /* Tab 3: Dedicated LAN STA mode */
            const bool sta_online = (!wst.hotspot && wst.state == PK_WIFI_STA_CONNECTED);
            if (sta_online && in_rect(x, y, rx1 - 96, wy0 + 4, rx1 - 4, wy0 + 42)) {
                s_conn_cli_off = 0;
                pk_wifi_sta_leave();
                return true;
            }
            int list_top = wy0 + 54;
            if (sta_online) {
                const int sw = (rx1 - rx0 - 8) / 2;
                if (in_rect(x, y, rx0, wy0 + 50, rx0 + sw, wy0 + 92)) {
                    s_conn_sta_view = 0;
                    return true;
                }
                if (in_rect(x, y, rx0 + sw + 8, wy0 + 50, rx1, wy0 + 92)) {
                    s_conn_sta_view = 1;
                    return true;
                }
                list_top = wy0 + 96;
            }

            const bool show_lan_devices = sta_online && (s_conn_sta_view == 0);
            if (show_lan_devices && s_conn_net_total > 0) {
                size_t show = s_conn_net_total - s_conn_cli_off;
                if (show > CONN_CLI_PAGE_SZ) show = CONN_CLI_PAGE_SZ;
                for (size_t i = 0; i < show; ++i) {
                    const int ry0 = list_top + (int)i * 62;
                    const int ry1 = ry0 + 56;
                    if (in_rect(x, y, rx1 - 102, ry0 + 4, rx1 - 4, ry1 - 4)) {
                        conn_kick_net_peer(&s_conn_net_peers[s_conn_cli_off + i], false);
                        return true;
                    }
                }
                if (s_conn_net_total > CONN_CLI_PAGE_SZ) {
                    const int py0 = list_top + 188, py1 = list_top + 220;
                    if (s_conn_cli_off > 0 && in_rect(x, y, rx0, py0, rx0 + 116, py1)) {
                        s_conn_cli_off = (s_conn_cli_off >= CONN_CLI_PAGE_SZ)
                            ? (s_conn_cli_off - CONN_CLI_PAGE_SZ) : 0;
                        return true;
                    }
                    if (s_conn_cli_off + CONN_CLI_PAGE_SZ < s_conn_net_total &&
                        in_rect(x, y, rx1 - 116, py0, rx1, py1)) {
                        s_conn_cli_off += CONN_CLI_PAGE_SZ;
                        return true;
                    }
                }
            } else if (!show_lan_devices && !wst.hotspot && s_conn_ap_cnt > 0) {
                for (size_t i = 0; i < s_conn_ap_cnt; ++i) {
                    const int ry0 = list_top + (int)i * 58;
                    if (in_rect(x, y, rx0, ry0, rx1, ry0 + 50)) {
                        s_conn_ap_sel = s_conn_aps[i];
                        s_conn_manual_mode = false;
                        s_conn_sta_view = 0;
                        if (s_conn_ap_sel.open) {
                            (void)pk_wifi_sta_join_network(&s_conn_ap_sel, "");
                        } else {
                            pk_keyboard_page_open_wifi(pk_i18n_text(PK_TR_WIFI_STA_PASSWORD),
                                                       NULL, PK_WIFI_STA_PASSWORD_MAX,
                                                       true, conn_wifi_pw_commit, NULL);
                        }
                        return true;
                    }
                }
                if (s_conn_ap_total > CONN_AP_PAGE_SZ) {
                    const int py0 = list_top + 178, py1 = list_top + 214;
                    if (s_conn_ap_off > 0 && in_rect(x, y, rx0, py0, rx0 + 120, py1)) {
                        s_conn_ap_off = (s_conn_ap_off >= CONN_AP_PAGE_SZ)
                            ? (s_conn_ap_off - CONN_AP_PAGE_SZ) : 0;
                        return true;
                    }
                    if (s_conn_ap_off + CONN_AP_PAGE_SZ < s_conn_ap_total &&
                        in_rect(x, y, rx1 - 120, py0, rx1, py1)) {
                        s_conn_ap_off += CONN_AP_PAGE_SZ;
                        return true;
                    }
                }
            }

            const int bw = (rx1 - rx0 - 16) / 3;
            if (in_rect(x, y, rx0, by0, rx0 + bw, by1)) {
                s_conn_ap_off = 0;
                s_conn_sta_view = 1;
                pk_wifi_sta_scan_start();
            } else if (in_rect(x, y, rx0 + bw + 8, by0, rx0 + 2 * bw + 8, by1)) {
                s_conn_manual_ssid[0] = '\0';
                s_conn_sta_view = 0;
                pk_keyboard_page_open_wifi(pk_i18n_text(PK_TR_UIV2_CONN_ENTER_SSID),
                                           NULL, PK_WIFI_STA_SSID_MAX,
                                           false, conn_wifi_ssid_commit, NULL);
            } else if (in_rect(x, y, rx0 + 2 * bw + 16, by0, rx1, by1)) {
                s_conn_cli_off = 0;
                pk_wifi_sta_leave();
            }
        }
        return true;
    }

    if (cur == PK_PAGE_TOOLS) {
#if defined(CONFIG_PK_BOARD_PROFILE_V5) && defined(ESP_PLATFORM)
        return pk_tools_page_touch(x, y, now_ms);
#endif
        for (int i = 0; i < 8; ++i) {
            int y0 = SPLIT_Y0 + i * 51;
            if (in_rect(x, y, SPLIT_LEFT_X0, y0, SPLIT_LEFT_X1, y0 + 45)) {
                s_tool_tab = i;
                s_sw_reset_armed_ms = 0;
                return true;
            }
        }
        const int y0 = SPLIT_Y0 + 14;
        int d = 0;
        static const int p_rwy[]   = { 90, 180, 270, 360 };
        static const int p_wdir[]  = { 0, 90, 180, 270, 330 };
        static const int p_wspd[]  = { 0, 5, 10, 15, 25 };
        static const int p_tas[]   = { 80, 100, 120, 150, 180 };
        static const int p_pa[]    = { 0, 2000, 5000, 8500, 12000 };
        static const int p_oat[]   = { -10, 0, 15, 25, 35 };
        static const int p_ias[]   = { 70, 90, 105, 120, 150 };
        static const int p_calt[]  = { 3000, 5500, 8500, 10500, 15000 };
        static const int p_talt[]  = { 500, 1000, 1500, 2500, 4000 };
        static const int p_dist[]  = { 25, 50, 100, 150, 300 };
        static const int p_fuel[]  = { 20, 30, 40, 50, 80 };
        static const int p_flow[]  = { 6, 8, 10, 12, 16 };

        if (s_tool_tab == 0) {
            if ((d = hit_tool_stepper(x, y, rx0, y0, rx1, 52)) != 0) {
                if (d == 2) open_tool_numpad(&s_calc_rwy, pk_i18n_text(PK_TR_UIV2_TOOL_RWY), "deg", 0, 360, false, true, p_rwy, 4);
                else s_calc_rwy = (s_calc_rwy + d * 10 + 360) % 360;
            } else if ((d = hit_tool_stepper(x, y, rx0, y0 + 60, rx1, 52)) != 0) {
                if (d == 2) open_tool_numpad(&s_calc_wdir, pk_i18n_text(PK_TR_UIV2_TOOL_WDIR), "deg", 0, 360, false, true, p_wdir, 5);
                else s_calc_wdir = (s_calc_wdir + d * 10 + 360) % 360;
            } else if ((d = hit_tool_stepper(x, y, rx0, y0 + 120, rx1, 52)) != 0) {
                if (d == 2) open_tool_numpad(&s_calc_wspd, pk_i18n_text(PK_TR_UIV2_TOOL_WSPD), "kt", 0, 80, false, false, p_wspd, 5);
                else { s_calc_wspd += d * 2; if (s_calc_wspd < 0) s_calc_wspd = 0; if (s_calc_wspd > 80) s_calc_wspd = 80; }
            }
        } else if (s_tool_tab == 1) {
            if ((d = hit_tool_stepper(x, y, rx0, y0, rx1, 50)) != 0) {
                if (d == 2) open_tool_numpad(&s_calc_tc, pk_i18n_text(PK_TR_UIV2_TOOL_COURSE), "deg", 0, 360, false, true, p_wdir, 5);
                else s_calc_tc = (s_calc_tc + d * 10 + 360) % 360;
            } else if ((d = hit_tool_stepper(x, y, rx0, y0 + 56, rx1, 50)) != 0) {
                if (d == 2) open_tool_numpad(&s_calc_tas, pk_i18n_text(PK_TR_UIV2_TOOL_TAS), "kt", 50, 450, false, false, p_tas, 5);
                else { s_calc_tas += d * 10; if (s_calc_tas < 50) s_calc_tas = 50; if (s_calc_tas > 450) s_calc_tas = 450; }
            } else if ((d = hit_tool_stepper(x, y, rx0, y0 + 112, rx1, 50)) != 0) {
                if (d == 2) open_tool_numpad(&s_calc_wdir, pk_i18n_text(PK_TR_UIV2_TOOL_WDIR), "deg", 0, 360, false, true, p_wdir, 5);
                else s_calc_wdir = (s_calc_wdir + d * 10 + 360) % 360;
            } else if ((d = hit_tool_stepper(x, y, rx0, y0 + 168, rx1, 50)) != 0) {
                if (d == 2) open_tool_numpad(&s_calc_wspd, pk_i18n_text(PK_TR_UIV2_TOOL_WSPD), "kt", 0, 80, false, false, p_wspd, 5);
                else { s_calc_wspd += d * 2; if (s_calc_wspd < 0) s_calc_wspd = 0; if (s_calc_wspd > 80) s_calc_wspd = 80; }
            }
        } else if (s_tool_tab == 2) {
            if ((d = hit_tool_stepper(x, y, rx0, y0, rx1, 52)) != 0) {
                if (d == 2) open_tool_numpad(&s_calc_pa, pk_i18n_text(PK_TR_UIV2_TOOL_PA), "ft", 0, 24000, false, false, p_pa, 5);
                else { s_calc_pa += d * 500; if (s_calc_pa < 0) s_calc_pa = 0; if (s_calc_pa > 24000) s_calc_pa = 24000; }
            } else if ((d = hit_tool_stepper(x, y, rx0, y0 + 60, rx1, 52)) != 0) {
                if (d == 2) open_tool_numpad(&s_calc_oat, pk_i18n_text(PK_TR_UIV2_TOOL_OAT), "C", -40, 55, true, false, p_oat, 5);
                else { s_calc_oat += d * 2; if (s_calc_oat < -40) s_calc_oat = -40; if (s_calc_oat > 55) s_calc_oat = 55; }
            } else if ((d = hit_tool_stepper(x, y, rx0, y0 + 120, rx1, 52)) != 0) {
                if (d == 2) open_tool_numpad(&s_calc_ias, pk_i18n_text(PK_TR_UIV2_TOOL_IAS), "kt", 40, 350, false, false, p_ias, 5);
                else { s_calc_ias += d * 5; if (s_calc_ias < 40) s_calc_ias = 40; if (s_calc_ias > 350) s_calc_ias = 350; }
            }
        } else if (s_tool_tab == 3) {
            if ((d = hit_tool_stepper(x, y, rx0, y0, rx1, 52)) != 0) {
                if (d == 2) open_tool_numpad(&s_calc_cur_alt, pk_i18n_text(PK_TR_UIV2_TOOL_CUR_ALT), "ft", 500, 30000, false, false, p_calt, 5);
                else { s_calc_cur_alt += d * 500; if (s_calc_cur_alt < 500) s_calc_cur_alt = 500; if (s_calc_cur_alt > 30000) s_calc_cur_alt = 30000; }
            } else if ((d = hit_tool_stepper(x, y, rx0, y0 + 60, rx1, 52)) != 0) {
                if (d == 2) open_tool_numpad(&s_calc_tgt_alt, pk_i18n_text(PK_TR_UIV2_TOOL_TGT_ALT), "ft", 0, 25000, false, false, p_talt, 5);
                else { s_calc_tgt_alt += d * 500; if (s_calc_tgt_alt < 0) s_calc_tgt_alt = 0; if (s_calc_tgt_alt > 25000) s_calc_tgt_alt = 25000; }
            } else if ((d = hit_tool_stepper(x, y, rx0, y0 + 120, rx1, 52)) != 0) {
                if (d == 2) open_tool_numpad(&s_calc_gs, pk_i18n_text(PK_TR_UIV2_TOOL_GS), "kt", 50, 400, false, false, p_tas, 5);
                else { s_calc_gs += d * 10; if (s_calc_gs < 50) s_calc_gs = 50; if (s_calc_gs > 400) s_calc_gs = 400; }
            }
        } else if (s_tool_tab == 4) {
            if ((d = hit_tool_stepper(x, y, rx0, y0, rx1, 50)) != 0) {
                if (d == 2) open_tool_numpad(&s_calc_dist, pk_i18n_text(PK_TR_UIV2_TOOL_DIST), "NM", 10, 2000, false, false, p_dist, 5);
                else { s_calc_dist += d * 10; if (s_calc_dist < 10) s_calc_dist = 10; if (s_calc_dist > 2000) s_calc_dist = 2000; }
            } else if ((d = hit_tool_stepper(x, y, rx0, y0 + 56, rx1, 50)) != 0) {
                if (d == 2) open_tool_numpad(&s_calc_gs, pk_i18n_text(PK_TR_UIV2_TOOL_GS), "kt", 50, 400, false, false, p_tas, 5);
                else { s_calc_gs += d * 10; if (s_calc_gs < 50) s_calc_gs = 50; if (s_calc_gs > 400) s_calc_gs = 400; }
            } else if ((d = hit_tool_stepper(x, y, rx0, y0 + 112, rx1, 50)) != 0) {
                if (d == 2) open_tool_numpad(&s_calc_fuel_g, pk_i18n_text(PK_TR_UIV2_TOOL_FUEL_QTY), "gal", 5, 200, false, false, p_fuel, 5);
                else { s_calc_fuel_g += d * 5; if (s_calc_fuel_g < 5) s_calc_fuel_g = 5; if (s_calc_fuel_g > 200) s_calc_fuel_g = 200; }
            } else if ((d = hit_tool_stepper(x, y, rx0, y0 + 168, rx1, 50)) != 0) {
                if (d == 2) open_tool_numpad(&s_calc_flow_g, pk_i18n_text(PK_TR_UIV2_TOOL_FUEL_FLOW), "gph", 3, 60, false, false, p_flow, 5);
                else { s_calc_flow_g += d * 1; if (s_calc_flow_g < 3) s_calc_flow_g = 3; if (s_calc_flow_g > 60) s_calc_flow_g = 60; }
            }
        } else if (s_tool_tab == 5) {
            if ((d = hit_tool_stepper(x, y, rx0, y0, rx1, 56)) != 0) {
                if (d == 2) open_tool_numpad(&s_calc_turn_tas, pk_i18n_text(PK_TR_UIV2_TOOL_TAS), "kt", 50, 400, false, false, p_tas, 5);
                else { s_calc_turn_tas += d * 10; if (s_calc_turn_tas < 50) s_calc_turn_tas = 50; if (s_calc_turn_tas > 400) s_calc_turn_tas = 400; }
            }
        } else if (s_tool_tab == 6) {
            const int cw = (rx1 - rx0 - 25) / 6;
            if (y >= y0 && y < y0 + 40) {
                for (int c = 0; c < 6; ++c) {
                    int cx0 = rx0 + c * (cw + 5);
                    if (x >= cx0 && x < cx0 + cw) { s_unit_cat = c; return true; }
                }
            }
            static const int kStep[6] = { 10, 10, 500, 1, 2, 5 };
            static const int kMin[6]  = { 10, 5, 0, 950, -40, 5 };
            static const int kMax[6]  = { 500, 1000, 40000, 1060, 60, 300 };
            static const char *const kUnit[6] = { "kt", "NM", "ft", "hPa", "C", "gal" };
            static const pk_tr_id_t kCatTr[6] = {
                PK_TR_UIV2_TOOL_SPEED, PK_TR_UIV2_TOOL_DIST_U, PK_TR_UIV2_TOOL_ALTITUDE,
                PK_TR_UIV2_TOOL_PRESSURE, PK_TR_UIV2_TOOL_TEMP, PK_TR_UIV2_TOOL_FUEL_U
            };
            static const int kPresets[6][5] = {
                { 60, 90, 110, 140, 180 },
                { 10, 25, 50, 100, 250 },
                { 1500, 3000, 5000, 8500, 12000 },
                { 995, 1005, 1013, 1020, 1030 },
                { -10, 0, 15, 25, 35 },
                { 10, 20, 30, 50, 80 },
            };
            if (in_rect(x, y, rx0, y0 + 54, rx1, y0 + 106)) {
                open_tool_numpad(&s_unit_val[s_unit_cat], pk_i18n_text(kCatTr[s_unit_cat]),
                                 kUnit[s_unit_cat], kMin[s_unit_cat], kMax[s_unit_cat],
                                 s_unit_cat == 4, false, kPresets[s_unit_cat], 5);
            } else if (in_rect(x, y, rx0, y0 + 260, rx0 + 240, y0 + 320)) {
                s_unit_val[s_unit_cat] -= kStep[s_unit_cat];
                if (s_unit_val[s_unit_cat] < kMin[s_unit_cat]) s_unit_val[s_unit_cat] = kMin[s_unit_cat];
            } else if (in_rect(x, y, rx0 + 256, y0 + 260, rx1, y0 + 320)) {
                s_unit_val[s_unit_cat] += kStep[s_unit_cat];
                if (s_unit_val[s_unit_cat] > kMax[s_unit_cat]) s_unit_val[s_unit_cat] = kMax[s_unit_cat];
            }
        } else {
            /* Stopwatch controls: Start/Pause | Lap | Reset (2-step warn) + Tank 15/30 */
            const int64_t now_us = esp_timer_get_time();
            const int bw3 = (rx1 - rx0 - 16) / 3;
            const int bx0 = rx0;
            const int bx1 = bx0 + bw3 + 8;
            const int bx2 = bx1 + bw3 + 8;
            if (in_rect(x, y, bx0, y0 + 112, bx0 + bw3, y0 + 164)) {
                s_sw_reset_armed_ms = 0;
                if (s_sw_running) {
                    s_sw_acc_us += (now_us - s_sw_start_us);
                    s_sw_running = false;
                } else {
                    s_sw_start_us = now_us;
                    s_sw_running = true;
                }
            } else if (in_rect(x, y, bx1, y0 + 112, bx1 + bw3, y0 + 164)) {
                s_sw_reset_armed_ms = 0;
                const int64_t cur_us = s_sw_acc_us + (s_sw_running ? (now_us - s_sw_start_us) : 0);
                if (cur_us > 0 || s_sw_running) {
                    if (s_sw_lap_cnt < MAX_SW_LAPS) {
                        s_sw_laps_us[s_sw_lap_cnt++] = cur_us;
                    } else {
                        memmove(&s_sw_laps_us[0], &s_sw_laps_us[1], (MAX_SW_LAPS - 1) * sizeof(s_sw_laps_us[0]));
                        s_sw_laps_us[MAX_SW_LAPS - 1] = cur_us;
                    }
                    s_sw_lap_seq++;
                }
            } else if (in_rect(x, y, bx2, y0 + 112, rx1, y0 + 164)) {
                const int64_t cur_us = s_sw_acc_us + (s_sw_running ? (now_us - s_sw_start_us) : 0);
                if (s_sw_reset_armed_ms > 0 && now_ms <= s_sw_reset_armed_ms) {
                    s_sw_running = false;
                    s_sw_acc_us = 0;
                    s_sw_lap_cnt = 0;
                    s_sw_lap_seq = 0;
                    s_sw_tank_min = 0;
                    s_sw_reset_armed_ms = 0;
                } else if (cur_us > 0 || s_sw_lap_cnt > 0 || s_sw_running) {
                    s_sw_reset_armed_ms = now_ms + 3500;
                }
            } else if (in_rect(x, y, rx0, y0 + 332, rx0 + 244, y0 + 378)) {
                s_sw_reset_armed_ms = 0;
                s_sw_tank_min = (s_sw_tank_min == 15) ? 0 : 15;
                if (s_sw_tank_min && !s_sw_running) { s_sw_acc_us = 0; s_sw_start_us = now_us; s_sw_running = true; }
            } else if (in_rect(x, y, rx0 + 258, y0 + 332, rx1, y0 + 378)) {
                s_sw_reset_armed_ms = 0;
                s_sw_tank_min = (s_sw_tank_min == 30) ? 0 : 30;
                if (s_sw_tank_min && !s_sw_running) { s_sw_acc_us = 0; s_sw_start_us = now_us; s_sw_running = true; }
            }
        }
        return true;
    }

#if !(defined(CONFIG_PK_BOARD_PROFILE_V5) && defined(ESP_PLATFORM))
    if (cur == PK_PAGE_TRACKS) {
        const int trx0 = SPLIT_RIGHT_X0 + 14;
        const int trx1 = SPLIT_RIGHT_X1 - 14;
        if (s_track_count == 0) {
            if (in_rect(x, y, SPLIT_LEFT_X0 + 12, SPLIT_Y0 + 156, SPLIT_LEFT_X1 - 12, SPLIT_Y0 + 210)) {
                load_demo_track();
                return true;
            }
            if (in_rect(x, y, SPLIT_LEFT_X0 + 12, SPLIT_Y0 + 224, SPLIT_LEFT_X1 - 12, SPLIT_Y0 + 278)) {
                s_tracks_scanned = false;
                scan_tracks_once();
                return true;
            }
        } else {
            for (int i = 0; i < s_track_count && i < 5; ++i) {
                int y0 = SPLIT_Y0 + 10 + i * 62;
                if (in_rect(x, y, SPLIT_LEFT_X0 + 8, y0, SPLIT_LEFT_X1 - 8, y0 + 52)) {
                    s_track_sel = i;
                    load_selected_track(i);
                    return true;
                }
            }
            if (in_rect(x, y, SPLIT_LEFT_X0 + 8, SPLIT_Y1 - 56, SPLIT_LEFT_X1 - 8, SPLIT_Y1 - 8)) {
                s_tracks_scanned = false;
                scan_tracks_once();
                return true;
            }
        }
        if (s_trk_pt_count > 1) {
            /* Scrub timeline bar + altitude profile tap */
            if (in_rect(x, y, trx0 - 8, SPLIT_Y0 + 196, trx1 + 8, SPLIT_Y0 + 316)) {
                int frac = (x - trx0) * (s_trk_pt_count - 1) / (trx1 - trx0);
                if (frac < 0) frac = 0;
                if (frac >= s_trk_pt_count) frac = s_trk_pt_count - 1;
                s_trk_cursor = frac;
                return true;
            }
            const int cy0 = SPLIT_Y1 - 62, cy1 = SPLIT_Y1 - 12;
            if (in_rect(x, y, trx0, cy0, trx0 + 170, cy1)) {
                if (!s_trk_playing && s_trk_cursor >= s_trk_pt_count - 1) s_trk_cursor = 0;
                s_trk_playing = !s_trk_playing;
                s_trk_last_step_ms = now_ms;
            } else if (in_rect(x, y, trx0 + 182, cy0, trx0 + 340, cy1)) {
                s_trk_speed = (s_trk_speed == 1) ? 4 : (s_trk_speed == 4 ? 16 : 1);
            } else if (in_rect(x, y, trx0 + 352, cy0, trx1, cy1)) {
                s_trk_playing = false;
                s_trk_cursor = 0;
            }
        }
        return true;
    }
#endif

    if (cur == PK_PAGE_STORAGE) {
        const int sr0 = 32, sr1 = PK_DISPLAY_W - 32, sy = 74;
        if (in_rect(x, y, sr1 - 196, sy + 168, sr1 - 6, sy + 224)) {
            pk_diaglog_set(!pk_diaglog_enabled());
        } else if (in_rect(x, y, sr1 - 246, sy + 246, sr1 - 6, sy + 306)) {
            pk_settings_format_action();
        }
        (void)sr0;
        return true;
    }

    if (cur == PK_PAGE_BATTERY) {
        const int by0 = 400, by1 = 468;
        const int bgap = 12;
        const int bw = (PK_DISPLAY_W - 24 - 2 * bgap) / 3;
        const int b0 = 12;
        const int b1 = b0 + bw + bgap;
        const int b2 = b1 + bw + bgap;
        if (in_rect(x, y, b0, by0, b0 + bw, by1)) {
            pk_display_screen_set_awake(false);
            return true;
        }
        if (in_rect(x, y, b1, by0, b1 + bw, by1)) {
            pk_rec_store_pre_unmount();
            pk_display_panel_off();
            esp_restart();
            return true;
        }
        if (in_rect(x, y, b2, by0, b2 + bw, by1)) {
            power_snapshot_t pwr = power_service_snapshot();
            if (pwr.vbus_present) {
                pk_ui_toast_show(PK_TR_POWER_NEED_UNPLUG, true);
            } else {
                pk_rec_store_pre_unmount();
                if (!power_sy6970_shutdown()) {
                    pk_ui_toast_show(PK_TR_POWER_OFF_FAILED, true);
                }
            }
            return true;
        }
        return true;
    }

    if (cur == PK_PAGE_ABOUT_FW) {
        for (int i = 0; i < 3; ++i) {
            int y0 = SPLIT_Y0 + i * 64;
            if (in_rect(x, y, SPLIT_LEFT_X0, y0, SPLIT_LEFT_X1, y0 + 54)) {
                s_about_tab = i;
                return true;
            }
        }
        if (s_about_tab == 2 && pk_board_profile() == PK_BOARD_PROFILE_V5 &&
            in_rect(x, y, rx0, SPLIT_Y0 + 266, rx1, SPLIT_Y0 + 332)) {
            pk_shell_navigate(PK_PAGE_FW_MAINT);
        }
        return true;
    }
    return true;
}

bool pk_shell_handle_input(const pk_input_event_t *ev, int64_t now_ms)
{
    if (!ev || ev->kind == PK_INPUT_NONE) return false;

    /* Incoming Flight Plan confirmation modal eats all input until confirmed/dismissed */
    if (pk_fpl_incoming_modal_visible()) {
        if (ev->kind == PK_INPUT_TAP) {
            int action = pk_fpl_incoming_modal_tap(ev->x, ev->y);
            if (action == 1) {
                /* 用户点击「查看并确认」：自动居中缩放至整条规划航路并切换至地图页 */
                double clat = 0.0, clon = 0.0;
                int zoom = 9;
                if (pk_fpl_store_compute_bounds(&clat, &clon, &zoom)) {
                    pk_map_page_goto(clat, clon, zoom);
                }
                pk_shell_navigate(PK_PAGE_MAP);
            }
        }
        return true;
    }

    /* Power Modal eats all input until dismissed */
    if (s_router.power_modal) {
        if (ev->kind == PK_INPUT_TAP) handle_power_modal_tap(ev->x, ev->y);
        return true;
    }

    /* Inline Tools Numeric Popup eats all input until dismissed */
    if (s_numpad.open) {
        if (ev->kind == PK_INPUT_TAP) handle_tool_numpad_tap(ev->x, ev->y);
        return true;
    }

    /* Full-screen legacy modals (Wi-Fi/Text Keyboard, Airport Detail) own ALL input.
     * Never allow shell-owned pages beneath them (e.g. Connect) to intercept touches! */
    if (pk_keyboard_page_active() || pk_apt_detail_page_active()) {
        return false;
    }

    /* Unified Global 48 px Header input across ALL pages (on Home only pills are clickable) */
    if (ev->down_y < BAR_H) {
        if (ev->kind == PK_INPUT_TAP) {
            if (pk_router_current(&s_router) == PK_PAGE_HOME && !pk_search_page_active()) {
                (void)handle_topbar_pills(ev->x, ev->y);
            } else {
                (void)handle_global_nav_tap(ev->x, ev->y);
            }
        }
        return true;
    }
    /* When Airport Search modal is open on top of a shell-owned page (e.g. Home),
     * let y >= BAR_H events pass through to dispatch_legacy_input -> search_page. */
    if (pk_search_page_active()) {
        return false;
    }

    /* Shell-owned pages: crisp PK_INPUT_TAP on buttons + live drag scrub/scroll on Tracks */
    if (pk_shell_owns_current_page()) {
#if defined(CONFIG_PK_BOARD_PROFILE_V5) && defined(ESP_PLATFORM)
        if (pk_router_current(&s_router) == PK_PAGE_TRACKS) {
            if (ev->kind == PK_INPUT_DOWN) {
                return pk_tracks_v5_touch_down(ev->x, ev->y, now_ms);
            }
            if (ev->kind == PK_INPUT_MOVE) {
                return pk_tracks_v5_touch_move(ev->x, ev->y, now_ms);
            }
            if (ev->kind == PK_INPUT_TAP || ev->kind == PK_INPUT_UP) {
                pk_tracks_v5_touch_up(ev->kind == PK_INPUT_TAP, ev->down_x, ev->down_y, now_ms);
                return true;
            }
            return true;
        }
#else
        if (pk_router_current(&s_router) == PK_PAGE_TRACKS &&
            s_trk_pt_count > 1 &&
            (ev->kind == PK_INPUT_MOVE || ev->kind == PK_INPUT_DOWN)) {
            const int trx0 = SPLIT_RIGHT_X0 + 14;
            const int trx1 = SPLIT_RIGHT_X1 - 14;
            if (in_rect(ev->down_x, ev->down_y, trx0 - 8, SPLIT_Y0 + 196, trx1 + 8, SPLIT_Y0 + 316)) {
                int frac = (ev->x - trx0) * (s_trk_pt_count - 1) / (trx1 - trx0);
                if (frac < 0) frac = 0;
                if (frac >= s_trk_pt_count) frac = s_trk_pt_count - 1;
                s_trk_cursor = frac;
                return true;
            }
        }
#endif
        if (pk_router_current(&s_router) == PK_PAGE_HOME) {
            if (ev->kind == PK_INPUT_DOWN) {
                if (in_rect(ev->x, ev->y, TARE_X0, FOOT_BTN_Y0, TARE_X1, FOOT_BTN_Y1)) {
                    pk_level_hold_down(&s_home_level_hold, now_ms);
                    return true;
                }
            } else if (ev->kind == PK_INPUT_MOVE) {
                if (s_home_level_hold.holding) {
                    const bool inside = in_rect(ev->x, ev->y,
                                                TARE_X0 - 12, FOOT_BTN_Y0 - 12,
                                                TARE_X1 + 12, FOOT_BTN_Y1 + 12);
                    if (pk_level_hold_tick(&s_home_level_hold, now_ms, inside) ==
                        PK_LEVEL_HOLD_COMMIT) {
                        shell_commit_level();
                    }
                    return true;
                }
            } else if (ev->kind == PK_INPUT_TAP || ev->kind == PK_INPUT_UP) {
                if (s_home_level_hold.holding || s_home_level_hold.fired) {
                    if (pk_level_hold_up(&s_home_level_hold) == PK_LEVEL_HOLD_SHORT_TAP) {
                        pk_ui_toast_show(PK_TR_ACT_LEVEL_HINT, false);
                    }
                    return true;
                }
            }
        } else if (s_home_level_hold.holding || s_home_level_hold.fired) {
            pk_level_hold_reset(&s_home_level_hold);
        }
        if (ev->kind == PK_INPUT_TAP) {
            if (pk_router_current(&s_router) == PK_PAGE_HOME) {
                return handle_home_tap(ev->x, ev->y);
            }
            return handle_shell_subpage_tap(ev->x, ev->y, now_ms);
        }
        return true;
    }
    return false;
}
