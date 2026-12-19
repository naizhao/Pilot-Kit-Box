/*
 * pk_tracks_v5.c — Pilot Kit Box V5 Flight & Airspace Track Replay Deck.
 */
#include "pk_tracks_v5.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ════════════════════════════════════════════════════════════════════════
 * Part 1: Pure Host-Testable Parsing, Classification & Math Helpers
 * ════════════════════════════════════════════════════════════════════════ */

static const char *find_json_key(const char *json, const char *key)
{
    if (!json || !key) return NULL;
    char pat[48];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return NULL;
    p += strlen(pat);
    while (*p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    if (*p != ':') return NULL;
    p++;
    while (*p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    return p;
}

static bool parse_json_i64(const char *json, const char *key, int64_t *out)
{
    const char *p = find_json_key(json, key);
    if (!p || (*p != '-' && !isdigit((unsigned char)*p))) return false;
    char *end = NULL;
    long long v = strtoll(p, &end, 10);
    if (end == p) return false;
    *out = (int64_t)v;
    return true;
}

static bool parse_json_double(const char *json, const char *key, double *out)
{
    const char *p = find_json_key(json, key);
    if (!p || (*p != '-' && *p != '+' && !isdigit((unsigned char)*p))) return false;
    char *end = NULL;
    double v = strtod(p, &end);
    if (end == p) return false;
    *out = v;
    return true;
}

static bool parse_json_bool(const char *json, const char *key, bool *out)
{
    const char *p = find_json_key(json, key);
    if (!p) return false;
    if (strncmp(p, "true", 4) == 0) { *out = true; return true; }
    if (strncmp(p, "false", 5) == 0) { *out = false; return true; }
    return false;
}

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

bool pk_tracks_parse_session_json(const char *json, pk_tracks_sess_meta_t *out)
{
    if (!json || !out) return false;
    memset(out, 0, sizeof(*out));
    out->end_ts_ms = -1;

    int64_t v = 0;
    bool got_any = false;
    if (parse_json_i64(json, "seq", &v) && v >= 0 && v < 10000) {
        out->seq = (uint16_t)v;
        got_any = true;
    }
    if (parse_json_i64(json, "start_ts_ms", &v)) { out->start_ts_ms = v; got_any = true; }
    if (parse_json_i64(json, "wall_ts_ms", &v))  { out->wall_ts_ms  = v; }
    if (parse_json_i64(json, "end_ts_ms", &v))   { out->end_ts_ms   = v; }
    if (parse_json_i64(json, "duration_s", &v) && v >= 0) {
        out->duration_s = (uint32_t)v;
    } else if (out->end_ts_ms > out->start_ts_ms && out->start_ts_ms >= 0) {
        out->duration_s = (uint32_t)((out->end_ts_ms - out->start_ts_ms) / 1000);
    }
    (void)parse_json_bool(json, "complete", &out->complete);

    if (parse_json_i64(json, "traffic_pos", &v) && v >= 0)    out->traffic_pos    = (uint32_t)v;
    if (parse_json_i64(json, "traffic_id", &v) && v >= 0)     out->traffic_id     = (uint32_t)v;
    if (parse_json_i64(json, "own", &v) && v >= 0)            out->own_records    = (uint32_t)v;
    if (parse_json_i64(json, "adsb_lines", &v) && v >= 0)     out->adsb_lines     = (uint32_t)v;
    if (parse_json_i64(json, "own_adsb_lines", &v) && v >= 0) out->own_adsb_lines = (uint32_t)v;

    const char *oi = find_json_key(json, "own_icao");
    if (oi && *oi == '"') {
        oi++;
        int b[6];
        bool ok = true;
        for (int i = 0; i < 6; ++i) {
            b[i] = oi[i] ? hex_nibble(oi[i]) : -1;
            if (b[i] < 0) { ok = false; break; }
        }
        if (ok && oi[6] == '"') {
            out->own_icao[0] = (uint8_t)((b[0] << 4) | b[1]);
            out->own_icao[1] = (uint8_t)((b[2] << 4) | b[3]);
            out->own_icao[2] = (uint8_t)((b[4] << 4) | b[5]);
            out->has_own_icao = true;
        }
    }

    double min_lat = 0, max_lat = 0, min_lon = 0, max_lon = 0;
    if (parse_json_double(json, "minLat", &min_lat) &&
        parse_json_double(json, "maxLat", &max_lat) &&
        parse_json_double(json, "minLon", &min_lon) &&
        parse_json_double(json, "maxLon", &max_lon)) {
        out->has_bounds = true;
        out->min_lat = min_lat;
        out->max_lat = max_lat;
        out->min_lon = min_lon;
        out->max_lon = max_lon;
    }

    return got_any;
}

pk_trk_session_kind_t pk_tracks_classify_session(const pk_tracks_sess_meta_t *m,
                                                 uint32_t aircraft_count)
{
    if (!m) return PK_TRK_KIND_EMPTY;
    const bool has_own = (m->own_records > 0);
    const bool has_trf = (m->traffic_pos > 0 || aircraft_count > 0);
    if (!has_own && !has_trf) return PK_TRK_KIND_EMPTY;
    if (m->has_own_icao && (has_own || has_trf)) return PK_TRK_KIND_BOUND;
    if (has_own) return PK_TRK_KIND_OWN;
    return PK_TRK_KIND_AIRSPACE;
}

double pk_tracks_haversine_nm(int32_t lat1_e7, int32_t lon1_e7,
                              int32_t lat2_e7, int32_t lon2_e7)
{
    const double lat1 = ((double)lat1_e7 * 1e-7) * (M_PI / 180.0);
    const double lon1 = ((double)lon1_e7 * 1e-7) * (M_PI / 180.0);
    const double lat2 = ((double)lat2_e7 * 1e-7) * (M_PI / 180.0);
    const double lon2 = ((double)lon2_e7 * 1e-7) * (M_PI / 180.0);
    const double dlat = lat2 - lat1;
    const double dlon = lon2 - lon1;
    const double s1 = sin(dlat * 0.5);
    const double s2 = sin(dlon * 0.5);
    double a = s1 * s1 + cos(lat1) * cos(lat2) * s2 * s2;
    if (a > 1.0) a = 1.0;
    if (a < 0.0) a = 0.0;
    const double c = 2.0 * atan2(sqrt(a), sqrt(1.0 - a));
    return 3440.065 * c; /* Earth mean radius in NM */
}

float pk_tracks_bearing_deg(int32_t lat1_e7, int32_t lon1_e7,
                            int32_t lat2_e7, int32_t lon2_e7)
{
    const double mid_lat = 0.5 * ((double)lat1_e7 + (double)lat2_e7) * 1e-7 * (M_PI / 180.0);
    const double dx = ((double)lon2_e7 - (double)lon1_e7) * cos(mid_lat);
    const double dy = (double)lat2_e7 - (double)lat1_e7;
    if (fabs(dx) < 1e-6 && fabs(dy) < 1e-6) return 0.0f;
    double deg = atan2(dx, dy) * (180.0 / M_PI);
    if (deg < 0.0) deg += 360.0;
    return (float)deg;
}

void pk_tracks_detect_moments(const pk_tracks_moment_pt_t *pts, int count,
                              pk_tracks_moments_t *out)
{
    if (!out) return;
    out->idx_takeoff = -1;
    out->idx_max_alt = -1;
    out->idx_landing = -1;
    if (!pts || count < 2) return;

    int32_t max_alt = pts[0].alt_ft;
    int32_t min_alt = pts[0].alt_ft;
    int max_idx = 0;
    for (int i = 1; i < count; ++i) {
        if (pts[i].alt_ft > max_alt) { max_alt = pts[i].alt_ft; max_idx = i; }
        if (pts[i].alt_ft < min_alt) { min_alt = pts[i].alt_ft; }
    }
    if (max_alt - min_alt >= 150) out->idx_max_alt = max_idx;

    /* Takeoff: first TAKEOFF_ROLL (phase=3), or first ground->air transition */
    for (int i = 0; i < count; ++i) {
        if (pts[i].phase == 3u) { out->idx_takeoff = i; break; }
    }
    if (out->idx_takeoff < 0) {
        for (int i = 1; i < count; ++i) {
            if ((pts[i - 1].flags & 1u) != 0u && (pts[i].flags & 1u) == 0u) {
                out->idx_takeoff = i;
                break;
            }
        }
    }

    /* Landing: first LANDING_ROLLOUT (phase=5) after max_alt, or last air->ground */
    const int start_ldg = (max_idx > 0) ? max_idx : 1;
    for (int i = start_ldg; i < count; ++i) {
        if (pts[i].phase == 5u) { out->idx_landing = i; break; }
    }
    if (out->idx_landing < 0) {
        for (int i = count - 1; i >= start_ldg; --i) {
            if ((pts[i - 1].flags & 1u) == 0u && (pts[i].flags & 1u) != 0u) {
                out->idx_landing = i;
                break;
            }
        }
    }
}

void pk_tracks_format_duration(uint32_t sec, char *out, size_t cap)
{
    if (!out || cap == 0) return;
    if (sec == 0) {
        snprintf(out, cap, "0s");
    } else if (sec < 60u) {
        snprintf(out, cap, "%lus", (unsigned long)sec);
    } else if (sec < 3600u) {
        snprintf(out, cap, "%lum%02lus", (unsigned long)(sec / 60u), (unsigned long)(sec % 60u));
    } else {
        snprintf(out, cap, "%luh%02lum", (unsigned long)(sec / 3600u),
                 (unsigned long)((sec % 3600u) / 60u));
    }
}

void pk_tracks_format_mmss(uint32_t sec, char *out, size_t cap)
{
    if (!out || cap == 0) return;
    if (sec >= 3600u) {
        snprintf(out, cap, "%lu:%02lu:%02lu",
                 (unsigned long)(sec / 3600u),
                 (unsigned long)((sec % 3600u) / 60u),
                 (unsigned long)(sec % 60u));
    } else {
        snprintf(out, cap, "%02lu:%02lu",
                 (unsigned long)(sec / 60u),
                 (unsigned long)(sec % 60u));
    }
}

void pk_tracks_format_wall_utc(int64_t wall_ms, char *out, size_t cap)
{
    if (!out || cap == 0) return;
    if (wall_ms < 1577836800000LL) {
        out[0] = '\0';
        return;
    }
    time_t sec = (time_t)(wall_ms / 1000LL);
    struct tm tmv;
    memset(&tmv, 0, sizeof(tmv));
    if (!gmtime_r(&sec, &tmv)) {
        out[0] = '\0';
        return;
    }
    snprintf(out, cap, "%02d-%02d %02d:%02dZ",
             tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min);
}

void pk_tracks_format_clock_hm(int64_t wall_ms, char *out, size_t cap)
{
    if (!out || cap == 0) return;
    if (wall_ms < 1577836800000LL) {
        out[0] = '\0';
        return;
    }
    time_t sec = (time_t)(wall_ms / 1000LL);
    struct tm tmv;
    memset(&tmv, 0, sizeof(tmv));
    if (!gmtime_r(&sec, &tmv)) {
        out[0] = '\0';
        return;
    }
    snprintf(out, cap, "%02d:%02dZ", tmv.tm_hour, tmv.tm_min);
}

uint64_t pk_tracks_peek_u64_le(const uint8_t buf[8])
{
    if (!buf) return 0;
    return ((uint64_t)buf[0]) |
           ((uint64_t)buf[1] << 8) |
           ((uint64_t)buf[2] << 16) |
           ((uint64_t)buf[3] << 24) |
           ((uint64_t)buf[4] << 32) |
           ((uint64_t)buf[5] << 40) |
           ((uint64_t)buf[6] << 48) |
           ((uint64_t)buf[7] << 56);
}

void pk_tracks_plan_scan(uint32_t range_records, uint32_t rec_len,
                         uint32_t max_budget_bytes, uint32_t window_records,
                         uint32_t max_windows, pk_tracks_scan_plan_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (range_records == 0 || rec_len == 0 || window_records == 0) return;

    out->range_records = range_records;
    const uint64_t total_bytes = (uint64_t)range_records * (uint64_t)rec_len;
    if (max_budget_bytes == 0 || total_bytes <= (uint64_t)max_budget_bytes) {
        out->use_windowed   = false;
        out->window_count   = 1u;
        out->window_records = range_records;
        out->read_records   = range_records;
        return;
    }

    const uint64_t win_bytes = (uint64_t)window_records * (uint64_t)rec_len;
    uint32_t wc = (win_bytes > 0) ? (uint32_t)((uint64_t)max_budget_bytes / win_bytes) : 1u;
    if (wc < 1u) wc = 1u;
    if (max_windows > 0 && wc > max_windows) wc = max_windows;

    if ((uint64_t)wc * (uint64_t)window_records >= (uint64_t)range_records) {
        out->use_windowed   = false;
        out->window_count   = 1u;
        out->window_records = range_records;
        out->read_records   = range_records;
        return;
    }

    out->use_windowed   = true;
    out->window_count   = wc;
    out->window_records = window_records;
    out->read_records   = wc * window_records;
}

uint32_t pk_tracks_window_start_rec(const pk_tracks_scan_plan_t *plan,
                                    uint32_t range_start_rec,
                                    uint32_t window_idx)
{
    if (!plan || !plan->use_windowed || plan->window_count <= 1u) {
        return range_start_rec;
    }
    if (window_idx >= plan->window_count) {
        window_idx = plan->window_count - 1u;
    }
    const uint32_t span = (plan->range_records > plan->window_records)
                              ? (plan->range_records - plan->window_records) : 0u;
    const uint32_t off = (uint32_t)(((uint64_t)span * (uint64_t)window_idx) /
                                    (uint64_t)(plan->window_count - 1u));
    return range_start_rec + off;
}

uint32_t pk_tracks_calc_stride(uint32_t est_matches,
                               uint32_t range_records,
                               uint32_t read_records,
                               uint32_t target_points)
{
    if (target_points == 0 || est_matches == 0) return 1u;
    uint32_t scaled = est_matches;
    if (range_records > 0 && read_records > 0 && read_records < range_records) {
        scaled = (uint32_t)(((uint64_t)est_matches * (uint64_t)read_records +
                             (uint64_t)range_records - 1u) / (uint64_t)range_records);
        if (scaled < 1u) scaled = 1u;
    }
    uint32_t st = (scaled > target_points)
                      ? ((scaled + target_points - 1u) / target_points) : 1u;
    return (st < 1u) ? 1u : st;
}

#ifndef PK_TRACKS_V5_HOST_TEST

/* ════════════════════════════════════════════════════════════════════════
 * Part 2: V5 Target UI, SD Loader, Dual Curves, Airspace & Map Overlay
 * ════════════════════════════════════════════════════════════════════════ */

#include <dirent.h>
#include <sys/stat.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "display.h"
#include "i18n.h"
#include "pfd_aa_text.h"
#include "pfd_draw.h"
#include "pfd_icon_font.h"
#include "pk_aero_db.h"
#include "pk_flight_phase.h"
#include "pk_input.h"
#include "pk_rec_format.h"
#include "pk_rec_idx.h"
#include "pk_rec_store.h"
#include "pk_router.h"
#include "pk_sdcard.h"
#include "pk_shell.h"
#include "pk_tile_loader.h"
#include "pk_ui_theme.h"

static const char *TAG = "pk_tracks";

/* ── Layout geometry (800x480 below 48 px topbar) ─────────────────────── */
#define TRK_TOP        48
#define TRK_PAD        10
#define LEFT_X0        10
#define LEFT_X1        244
#define LEFT_Y0        56
#define LEFT_Y1        472
#define RIGHT_X0       254
#define RIGHT_X1       790
#define RIGHT_Y0       56
#define RIGHT_Y1       472

#define SESS_LIST_Y0   94
#define SESS_LIST_Y1   424
#define SESS_ROW_H     60
#define SESS_ROW_GAP   5

#define AC_LIST_Y0     102
#define AC_LIST_Y1     464
#define AC_ROW_H       54
#define AC_ROW_GAP     5

#define MAX_SESSIONS       64
#define TRK_MAX_PTS        384
#define AIR_MAX_AC         16
#define AIR_MAX_PTS_PER_AC 64

typedef enum {
    FLT_ALL = 0,
    FLT_OWN,
    FLT_AIR,
} sess_filter_t;

typedef enum {
    RTAB_OVERVIEW = 0,
    RTAB_OWN,
    RTAB_AIRSPACE,
    RTAB_AIRCRAFT,
} right_tab_t;

typedef enum {
    ZOOM_NONE = 0,
    ZOOM_TRACK_2D,
    ZOOM_CURVES,
    ZOOM_AIRSPACE,
} zoom_mode_t;

typedef struct {
    char     dir_name[16];
    uint16_t seq;
    bool     is_live;
    bool     is_demo;
    pk_tracks_sess_meta_t meta;
    uint32_t own_file_recs;
    uint32_t trf_file_recs;
    uint32_t ac_count;
    pk_trk_session_kind_t kind;
    char     area_icao[6]; /* Nearest airport ICAO for session logbook title */
} sess_entry_t;

typedef struct {
    int32_t lat_e7;
    int32_t lon_e7;
    char    icao[6];
} map_apt_pin_t;

#define MAX_MAP_APTS 6

typedef struct {
    uint64_t ts_ms;
    int32_t  lat_e7;
    int32_t  lon_e7;
    int32_t  alt_ft;
    uint16_t gs_kt;
    int16_t  vs_fpm;
    uint16_t track_deg10;
    int16_t  roll_d10;
    int16_t  pitch_d10;
    uint32_t rel_s;
    uint8_t  phase;
    uint8_t  flags; /* bit0=ground, bit1=imu, bit2=vs, bit3=gs */
} replay_pt_t;

typedef struct {
    int32_t  lat_e7;
    int32_t  lon_e7;
    int32_t  alt_ft;
    uint32_t rel_s;
    uint8_t  flags; /* bit0=ground */
} air_pt_t;

typedef struct {
    uint8_t  icao24[3];
    char     label[10];
    bool     is_own;
    int      idx_tbl_pos;
    uint16_t count;
    uint32_t total_pts;
} air_ac_t;

/* ── PSRAM state buffers (zero internal .bss footprint) ───────────────── */
#define TRK_IO_BUF_BYTES     16384u
#define TRK_OWN_SEQ_MAX_B    (512u * 1024u)
#define TRK_TRF_BUDGET_B     (1024u * 1024u)
#define TRK_IDX_REBUILD_MAX  (1024u * 1024u)

static EXT_RAM_BSS_ATTR sess_entry_t       s_sessions[MAX_SESSIONS];
static EXT_RAM_BSS_ATTR replay_pt_t        s_pts[TRK_MAX_PTS];
static EXT_RAM_BSS_ATTR pk_rec_idx_table_t s_idx_tbl;
static EXT_RAM_BSS_ATTR air_ac_t           s_air_ac[AIR_MAX_AC];
static EXT_RAM_BSS_ATTR air_pt_t           s_air_pts[AIR_MAX_AC][AIR_MAX_PTS_PER_AC];
static EXT_RAM_BSS_ATTR pk_tile_grid_entry_t s_tile_grid[48];
static EXT_RAM_BSS_ATTR uint8_t            s_trk_io_buf[TRK_IO_BUF_BYTES];
static map_apt_pin_t                       s_map_apts[MAX_MAP_APTS];
static int                                 s_map_apt_count = 0;

/* Fullscreen interactive map camera state */
static bool          s_cam_custom = false;
static bool          s_cam_follow = false;
static double        s_cam_lat = 23.3924;
static double        s_cam_lon = 113.2989;
static int           s_cam_zoom = 11;
static int           s_last_auto_zoom = 11;
static double        s_last_auto_lat = 23.3924;
static double        s_last_auto_lon = 113.2989;
static bool          s_map_tiles_pending = false;

/* ── Compact scalar UI state ──────────────────────────────────────────── */
static int           s_sess_count = 0;
static int           s_sess_sel = -1;       /* index into s_sessions, or -1 for demo */
static int           s_own_loaded_sess = -1;/* >=0: loaded own sess, -2: demo, -1: none/drilled */
static bool          s_demo_active = false;
static bool          s_scanned = false;
static sess_filter_t s_filter = FLT_ALL;
static int           s_sess_scroll = 0;

static right_tab_t   s_rtab = RTAB_OVERVIEW;
static right_tab_t   s_drill_from_tab = RTAB_AIRCRAFT;
static zoom_mode_t   s_zoom = ZOOM_NONE;
static int           s_ac_scroll = 0;

/* Active single-track state (either Ownship/Bound or Drilled-in ADS-B aircraft) */
static bool          s_drill_active = false;
static uint8_t       s_drill_icao[3];
static char          s_track_title[32];
static char          s_track_source[24];
static char          s_route_label[20]; /* e.g. "ZGGG->ZGGG" or "ZGGG" */
static bool          s_track_is_own = true;
static int           s_pt_count = 0;
static int           s_cursor = 0;
static int32_t       s_min_lat, s_max_lat, s_min_lon, s_max_lon;
static int32_t       s_min_alt, s_max_alt;
static int           s_max_alt_idx = -1;
static pk_tracks_moments_t s_moments = { -1, -1, -1 };
static uint16_t      s_max_gs = 0;
static uint16_t      s_avg_gs = 0;
static int16_t       s_max_climb_fpm = 0;
static int16_t       s_max_sink_fpm = 0;
static int           s_max_bank_deg = 0;
static bool          s_have_imu = false;
static uint32_t      s_phase_s[6];
static uint32_t      s_airborne_s = 0;
static uint32_t      s_ground_s = 0;
static int64_t       s_start_ts_ms = 0;
static int64_t       s_end_ts_ms = 0;
static double        s_total_nm = 0.0;
static uint32_t      s_total_dur_s = 0;

/* Airspace multi-aircraft state */
static bool          s_air_loaded = false;
static int           s_air_ac_count = 0;
static uint32_t      s_air_dur_s = 0;
static uint32_t      s_air_cur_s = 0;
static int32_t       s_air_min_lat, s_air_max_lat, s_air_min_lon, s_air_max_lon;

/* Shared transport playback state */
static bool          s_playing = false;
static int           s_speed = 4;           /* 1, 4, 16 */
static int64_t       s_last_step_ms = 0;

/* Touch & drag state */
typedef enum {
    DRAG_NONE = 0,
    DRAG_SESS_LIST,
    DRAG_AC_LIST,
    DRAG_SCRUB,
    DRAG_MAP,
} drag_kind_t;

static bool          s_touch_down = false;
static bool          s_touch_moved = false;
static drag_kind_t   s_drag = DRAG_NONE;
static int           s_tx0 = 0, s_ty0 = 0, s_last_x = 0, s_last_y = 0;
static int           s_scrub_x0 = 0, s_scrub_x1 = 0;

/* Hit-box registry per frame */
typedef enum {
    ACT_NONE = 0,
    ACT_FLT_ALL,
    ACT_FLT_OWN,
    ACT_FLT_AIR,
    ACT_SESS_ROW,
    ACT_DEMO,
    ACT_REFRESH,
    ACT_TAB_OVERVIEW,
    ACT_TAB_OWN,
    ACT_TAB_AIRSPACE,
    ACT_TAB_AIRCRAFT,
    ACT_OV_PLAY_OWN,
    ACT_DRILL_BACK,
    ACT_AC_ROW,
    ACT_PLAY_PAUSE,
    ACT_SPEED,
    ACT_RESTART,
    ACT_ZOOM_TRACK,
    ACT_ZOOM_CURVES,
    ACT_ZOOM_AIRSPACE,
    ACT_ZOOM_CLOSE,
    ACT_MAP_ZIN,
    ACT_MAP_ZOUT,
    ACT_MAP_FIT,
    ACT_MAP_FOLLOW,
    ACT_JUMP_MOMENT,
    ACT_AIR_TAP_AC,
    ACT_SCRUB_BAR,
} hit_act_t;

typedef struct {
    int x0, y0, x1, y1;
    hit_act_t act;
    int arg;
} hit_t;

#define MAX_HITS 96
static hit_t s_hits[MAX_HITS];
static int   s_nhits = 0;

static inline bool is_zh(void) { return pk_i18n_get_lang() == PK_LANG_ZH; }

static void add_hit(int x0, int y0, int x1, int y1, hit_act_t act, int arg)
{
    if (s_nhits >= MAX_HITS) return;
    s_hits[s_nhits++] = (hit_t){ x0, y0, x1, y1, act, arg };
}

static bool in_rect(int x, int y, int x0, int y0, int x1, int y1)
{
    return x >= x0 && x <= x1 && y >= y0 && y <= y1;
}

static void fit_puts(uint16_t *fb, int x, int y, int max_w,
                     const char *text, uint16_t col, pk_aa_size_t sz)
{
    if (!text || !text[0] || max_w <= 6) return;
    char buf[96];
    snprintf(buf, sizeof(buf), "%s", text);
    while (buf[0] && pk_aa_text_width(buf, sz) > max_w) {
        size_t l = strlen(buf);
        while (l > 0 && (((uint8_t)buf[l - 1]) & 0xC0u) == 0x80u) l--;
        if (l > 0) l--;
        buf[l] = '\0';
    }
    if (buf[0]) pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x, y, buf, col, sz);
}

static void draw_centered(uint16_t *fb, int cx, int y, const char *txt,
                          uint16_t col, pk_aa_size_t sz)
{
    int tw = pk_aa_text_width(txt, sz);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, cx - tw / 2, y, txt, col, sz);
}

static void draw_pill(uint16_t *fb, int x0, int y0, int x1, int y1, int r,
                      uint16_t bg, uint16_t bdr, const char *txt,
                      uint16_t fg, pk_aa_size_t sz)
{
    pk_pfd_fill_round_rect(fb, x0, y0, x1, y1, r, bg);
    pk_gfx_draw_round_rect_border(fb, x0, y0, x1, y1, r, 1, bdr);
    if (txt && txt[0]) {
        int tw = pk_aa_text_width(txt, sz);
        int max_w = (x1 - x0) - 8;
        int ty = y0 + ((y1 - y0) - pk_aa_cell_h(sz)) / 2;
        if (tw <= max_w) {
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, (x0 + x1 - tw) / 2, ty, txt, fg, sz);
        } else {
            fit_puts(fb, x0 + 4, ty, max_w, txt, fg, sz);
        }
    }
}

static void draw_expand_icon(uint16_t *fb, int x0, int y0, int x1, int y1,
                             uint16_t bg, uint16_t bdr, uint16_t fg)
{
    pk_pfd_fill_round_rect(fb, x0, y0, x1, y1, 6, bg);
    pk_gfx_draw_round_rect_border(fb, x0, y0, x1, y1, 6, 1, bdr);
    /* Four tiny corner brackets */
    pk_pfd_fill_rect(fb, x0 + 6,  y0 + 5,  x0 + 12, y0 + 7,  fg);
    pk_pfd_fill_rect(fb, x0 + 6,  y0 + 5,  x0 + 8,  y0 + 11, fg);
    pk_pfd_fill_rect(fb, x1 - 12, y0 + 5,  x1 - 6,  y0 + 7,  fg);
    pk_pfd_fill_rect(fb, x1 - 8,  y0 + 5,  x1 - 6,  y0 + 11, fg);
    pk_pfd_fill_rect(fb, x0 + 6,  y1 - 7,  x0 + 12, y1 - 5,  fg);
    pk_pfd_fill_rect(fb, x0 + 6,  y1 - 11, x0 + 8,  y1 - 5,  fg);
    pk_pfd_fill_rect(fb, x1 - 12, y1 - 7,  x1 - 6,  y1 - 5,  fg);
    pk_pfd_fill_rect(fb, x1 - 8,  y1 - 11, x1 - 6,  y1 - 5,  fg);
}

/* Crisp 11x11 miniature airplane icon (nose pointing right) for logbook cards */
static void draw_mini_plane(uint16_t *fb, int cx, int cy, uint16_t col)
{
    /* Fuselage (horizontal) */
    pk_pfd_fill_rect(fb, cx - 5, cy, cx + 6, cy + 2, col);
    pk_pfd_fill_rect(fb, cx + 4, cy, cx + 7, cy + 1, col);
    /* Swept main wings */
    pk_pfd_draw_line_aa(fb, (float)(cx + 2), (float)cy, (float)(cx - 2), (float)(cy - 5), 1.8f, col);
    pk_pfd_draw_line_aa(fb, (float)(cx + 2), (float)(cy + 1), (float)(cx - 2), (float)(cy + 6), 1.8f, col);
    /* Tail stabilizer */
    pk_pfd_draw_line_aa(fb, (float)(cx - 3), (float)cy, (float)(cx - 5), (float)(cy - 3), 1.4f, col);
    pk_pfd_draw_line_aa(fb, (float)(cx - 3), (float)(cy + 1), (float)(cx - 5), (float)(cy + 4), 1.4f, col);
}

/* Rotated crisp vector airplane silhouette for airspace targets (deg: 0=North, CW) */
static void draw_rot_airspace_plane(uint16_t *fb, int cx, int cy, float deg,
                                    uint16_t col, bool is_own)
{
    const float rad = deg * (float)(M_PI / 180.0);
    const float sn = sinf(rad), cs = cosf(rad);
    const float sc = is_own ? 1.15f : 0.90f;
    /* Forward unit = (sn, -cs), right unit = (cs, sn) */
    float nx = (float)cx + sn * (7.0f * sc);
    float ny = (float)cy - cs * (7.0f * sc);
    float tx = (float)cx - sn * (6.0f * sc);
    float ty = (float)cy + cs * (6.0f * sc);
    float lw_x = (float)cx - cs * (6.5f * sc) - sn * (1.5f * sc);
    float lw_y = (float)cy - sn * (6.5f * sc) + cs * (1.5f * sc);
    float rw_x = (float)cx + cs * (6.5f * sc) - sn * (1.5f * sc);
    float rw_y = (float)cy + sn * (6.5f * sc) + cs * (1.5f * sc);
    float lt_x = tx - cs * (3.2f * sc);
    float lt_y = ty - sn * (3.2f * sc);
    float rt_x = tx + cs * (3.2f * sc);
    float rt_y = ty + sn * (3.2f * sc);

    /* Dark outline halo for legibility on both day & night map tiles */
    const uint16_t halo = pk_rgb565(12, 18, 28);
    pk_pfd_draw_line_aa(fb, nx, ny, tx, ty, 3.6f, halo);
    pk_pfd_draw_line_aa(fb, lw_x, lw_y, rw_x, rw_y, 3.4f, halo);
    pk_pfd_draw_line_aa(fb, lt_x, lt_y, rt_x, rt_y, 2.8f, halo);

    pk_pfd_draw_line_aa(fb, nx, ny, tx, ty, 2.1f, col);
    pk_pfd_draw_line_aa(fb, lw_x, lw_y, rw_x, rw_y, 2.0f, col);
    pk_pfd_draw_line_aa(fb, lt_x, lt_y, rt_x, rt_y, 1.5f, col);
}

static bool lookup_nearest_icao(double lat, double lon, double max_nm, char out[6])
{
    out[0] = '\0';
    if (pk_aero_db_state() != PK_AERO_DB_READY) return false;
    pk_aero_near_t nr[1];
    int n = pk_aero_db_nearest_airports_with_freqs(lat, lon, nr, 1);
    if (n <= 0) n = pk_aero_db_nearest_airports(lat, lon, nr, 1);
    if (n <= 0 || nr[0].dist_nm > max_nm) return false;
    pk_aero_airport_t apt;
    if (!pk_aero_db_airport_get(nr[0].idx, &apt) || !apt.icao[0]) return false;
    snprintf(out, 6, "%.4s", apt.icao);
    return true;
}

static void cache_nearby_airports(double center_lat, double center_lon)
{
    s_map_apt_count = 0;
    if (pk_aero_db_state() != PK_AERO_DB_READY) return;
    pk_aero_near_t nr[MAX_MAP_APTS];
    int n = pk_aero_db_nearest_airports_with_freqs(center_lat, center_lon, nr, MAX_MAP_APTS);
    if (n <= 0) n = pk_aero_db_nearest_airports(center_lat, center_lon, nr, MAX_MAP_APTS);
    for (int i = 0; i < n && s_map_apt_count < MAX_MAP_APTS; ++i) {
        if (nr[i].dist_nm > 45.0) continue;
        pk_aero_airport_t apt;
        if (pk_aero_db_airport_get(nr[i].idx, &apt) && apt.icao[0]) {
            map_apt_pin_t *dst = &s_map_apts[s_map_apt_count++];
            dst->lat_e7 = apt.lat_e7;
            dst->lon_e7 = apt.lon_e7;
            snprintf(dst->icao, sizeof(dst->icao), "%.4s", apt.icao);
        }
    }
}

static uint16_t alt_ramp_color(int32_t alt_ft, int32_t min_alt, int32_t max_alt,
                               bool on_ground, const pk_theme_t *th)
{
    if (on_ground) return th->green;
    int32_t span = max_alt - min_alt;
    if (span < 200) return th->accent;
    int pct = (int)(((int64_t)(alt_ft - min_alt) * 100) / span);
    if (pct < 33) return th->accent;
    if (pct < 68) return th->amber;
    return pk_rgb565(255, 108, 60);
}

static uint16_t phase_color(uint8_t ph, bool on_ground, const pk_theme_t *th)
{
    if (ph == PK_PHASE_UNKNOWN) return on_ground ? th->green : th->accent;
    switch ((pk_flight_phase_t)ph) {
    case PK_PHASE_GROUND_STOPPED:  return th->muted;
    case PK_PHASE_TAXI:            return th->green;
    case PK_PHASE_TAKEOFF_ROLL:    return th->amber;
    case PK_PHASE_AIRBORNE:        return th->accent;
    case PK_PHASE_LANDING_ROLLOUT: return pk_rgb565(255, 112, 82);
    default:                       return th->muted;
    }
}

static const char *phase_short_label(uint8_t ph, bool on_ground)
{
    const bool zh = is_zh();
    if (ph == PK_PHASE_UNKNOWN) {
        return on_ground ? (zh ? "地面" : "GND") : (zh ? "空中" : "AIR");
    }
    switch ((pk_flight_phase_t)ph) {
    case PK_PHASE_GROUND_STOPPED:  return zh ? "停机" : "PARK";
    case PK_PHASE_TAXI:            return zh ? "滑行" : "TAXI";
    case PK_PHASE_TAKEOFF_ROLL:    return zh ? "起飞" : "T/O";
    case PK_PHASE_AIRBORNE:        return zh ? "空中" : "AIR";
    case PK_PHASE_LANDING_ROLLOUT: return zh ? "着陆" : "LDG";
    default:                       return "--";
    }
}

/* ── Track stats, key flight moments & nearby airports cache ──────────── */
static void finalize_single_track_stats(void)
{
    s_total_nm = 0.0;
    s_total_dur_s = 0;
    s_max_gs = 0;
    s_avg_gs = 0;
    s_max_climb_fpm = 0;
    s_max_sink_fpm = 0;
    s_max_bank_deg = 0;
    s_have_imu = false;
    memset(s_phase_s, 0, sizeof(s_phase_s));
    s_airborne_s = 0;
    s_ground_s = 0;
    s_start_ts_ms = 0;
    s_end_ts_ms = 0;
    s_max_alt_idx = -1;
    s_moments.idx_takeoff = -1;
    s_moments.idx_max_alt = -1;
    s_moments.idx_landing = -1;
    s_route_label[0] = '\0';
    if (s_pt_count <= 0) return;

    s_min_lat = s_max_lat = s_pts[0].lat_e7;
    s_min_lon = s_max_lon = s_pts[0].lon_e7;
    s_min_alt = s_max_alt = s_pts[0].alt_ft;
    s_max_alt_idx = 0;
    s_max_gs = s_pts[0].gs_kt;
    s_start_ts_ms = (int64_t)s_pts[0].ts_ms;
    s_end_ts_ms = (int64_t)s_pts[s_pt_count - 1].ts_ms;

    uint64_t gs_sum = 0;
    uint32_t gs_cnt = 0;
    static EXT_RAM_BSS_ATTR pk_tracks_moment_pt_t s_mpts[TRK_MAX_PTS];
    for (int i = 0; i < s_pt_count; ++i) {
        const replay_pt_t *p = &s_pts[i];
        s_mpts[i].alt_ft = p->alt_ft;
        s_mpts[i].vs_fpm = p->vs_fpm;
        s_mpts[i].phase  = p->phase;
        s_mpts[i].flags  = p->flags & 1u;
        if (p->flags & 0x08u) { gs_sum += p->gs_kt; gs_cnt++; }
        if (p->flags & 0x04u) {
            if (p->vs_fpm > s_max_climb_fpm) s_max_climb_fpm = p->vs_fpm;
            if (p->vs_fpm < s_max_sink_fpm)  s_max_sink_fpm  = p->vs_fpm;
        }
        if (p->flags & 0x02u) {
            s_have_imu = true;
            int bdeg = abs(p->roll_d10) / 10;
            if (bdeg > s_max_bank_deg) s_max_bank_deg = bdeg;
        }
        if (i == 0) continue;
        uint32_t dt = (p->rel_s >= s_pts[i - 1].rel_s) ? (p->rel_s - s_pts[i - 1].rel_s) : 0u;
        if (p->phase < 6u) s_phase_s[p->phase] += dt;
        if (p->flags & 1u) s_ground_s += dt;
        else               s_airborne_s += dt;
        if (p->lat_e7 < s_min_lat) s_min_lat = p->lat_e7;
        if (p->lat_e7 > s_max_lat) s_max_lat = p->lat_e7;
        if (p->lon_e7 < s_min_lon) s_min_lon = p->lon_e7;
        if (p->lon_e7 > s_max_lon) s_max_lon = p->lon_e7;
        if (p->alt_ft < s_min_alt) s_min_alt = p->alt_ft;
        if (p->alt_ft > s_max_alt) { s_max_alt = p->alt_ft; s_max_alt_idx = i; }
        if (p->gs_kt > s_max_gs) s_max_gs = p->gs_kt;
        s_total_nm += pk_tracks_haversine_nm(s_pts[i - 1].lat_e7, s_pts[i - 1].lon_e7,
                                             p->lat_e7, p->lon_e7);
    }
    if (gs_cnt > 0) s_avg_gs = (uint16_t)(gs_sum / gs_cnt);
    pk_tracks_detect_moments(s_mpts, s_pt_count, &s_moments);

    if (s_max_lat - s_min_lat < 1200) { s_min_lat -= 600; s_max_lat += 600; }
    if (s_max_lon - s_min_lon < 1200) { s_min_lon -= 600; s_max_lon += 600; }
    s_total_dur_s = s_pts[s_pt_count - 1].rel_s;
    if (s_cursor >= s_pt_count) s_cursor = s_pt_count - 1;

    /* Detect departure & arrival airports (event path, never in render loop) */
    char dep[6] = "", arr[6] = "";
    lookup_nearest_icao((double)s_pts[0].lat_e7 * 1e-7,
                        (double)s_pts[0].lon_e7 * 1e-7, 10.0, dep);
    lookup_nearest_icao((double)s_pts[s_pt_count - 1].lat_e7 * 1e-7,
                        (double)s_pts[s_pt_count - 1].lon_e7 * 1e-7, 10.0, arr);
    if (dep[0] && arr[0]) {
        snprintf(s_route_label, sizeof(s_route_label), "%s->%s", dep, arr);
    } else if (dep[0]) {
        snprintf(s_route_label, sizeof(s_route_label), "%s", dep);
    } else if (arr[0]) {
        snprintf(s_route_label, sizeof(s_route_label), "%s", arr);
    }

    cache_nearby_airports(((double)s_min_lat + (double)s_max_lat) * 0.5e-7,
                          ((double)s_min_lon + (double)s_max_lon) * 0.5e-7);
}

/* ── Demo session generator (Ownship + 6 Airspace aircraft around ZGGG) ─ */
static void load_demo_session(void)
{
    s_demo_active = true;
    s_sess_sel = -1;
    s_own_loaded_sess = -2;
    s_drill_active = false;
    s_playing = false;
    s_last_step_ms = esp_timer_get_time() / 1000;
    s_rtab = RTAB_OVERVIEW;
    s_ac_scroll = 0;

    /* 1) Ownship bound flight B-102G: 96 points over 24 min (1440 s) around ZGGG */
    s_pt_count = 96;
    s_cursor = 0;
    s_track_is_own = true;
    snprintf(s_track_title, sizeof(s_track_title), "B-102G");
    snprintf(s_track_source, sizeof(s_track_source), "%s", is_zh() ? "演示 · 绑定机" : "DEMO · BOUND");

    const double base_lat = 23.3924;
    const double base_lon = 113.2989;
    const uint64_t t0_ms = 1796020800000ULL;

    for (int i = 0; i < s_pt_count; ++i) {
        float u = (float)i / (float)(s_pt_count - 1);
        float ang = u * 2.0f * (float)M_PI;
        /* Departure straight north, right teardrop climb, downwind, base, final */
        double rx = 0.058 * sin(ang) + 0.014 * sin(2.0 * ang);
        double ry = 0.044 * (1.0 - cos(ang));
        replay_pt_t *p = &s_pts[i];
        memset(p, 0, sizeof(*p));
        p->rel_s = (uint32_t)(i * 15);
        p->ts_ms = t0_ms + (uint64_t)p->rel_s * 1000ULL;
        p->lat_e7 = (int32_t)lround((base_lat + ry) * 1e7);
        p->lon_e7 = (int32_t)lround((base_lon + rx) * 1e7);

        if (u < 0.08f) {
            p->phase = PK_PHASE_TAXI;
            p->alt_ft = 55;
            p->gs_kt = (uint16_t)(8 + (int)(u * 120.0f));
            p->vs_fpm = 0;
            p->flags = 0x0Fu; /* ground + imu + vs + gs */
        } else if (u < 0.14f) {
            p->phase = PK_PHASE_TAKEOFF_ROLL;
            float f = (u - 0.08f) / 0.06f;
            p->alt_ft = 55 + (int32_t)(f * 320.0f);
            p->gs_kt = (uint16_t)(48 + (int)(f * 36.0f));
            p->vs_fpm = 680;
            p->pitch_d10 = 85;
            p->flags = 0x0Eu;
        } else if (u < 0.86f) {
            p->phase = PK_PHASE_AIRBORNE;
            float f = (u - 0.14f) / 0.72f;
            float env = sinf(f * (float)M_PI);
            p->alt_ft = 380 + (int32_t)(env * 2820.0f);
            p->gs_kt = (uint16_t)(86 + (int)(env * 34.0f));
            p->vs_fpm = (int16_t)(cosf(f * (float)M_PI) * 640.0f);
            p->roll_d10 = (int16_t)(sinf(ang * 2.0f) * 180.0f);
            p->pitch_d10 = (int16_t)(p->vs_fpm / 14);
            p->flags = 0x0Eu;
        } else {
            p->phase = PK_PHASE_LANDING_ROLLOUT;
            float f = (u - 0.86f) / 0.14f;
            p->alt_ft = 380 - (int32_t)(f * 325.0f);
            if (p->alt_ft < 55) p->alt_ft = 55;
            p->gs_kt = (uint16_t)(68 - (int)(f * 58.0f));
            p->vs_fpm = -360;
            p->flags = (f > 0.65f) ? 0x0Fu : 0x0Eu;
        }
        p->track_deg10 = (uint16_t)(((int)(u * 3600.0f)) % 3600);
    }
    finalize_single_track_stats();

    /* 2) Populate 6 Demo Airspace aircraft in s_idx_tbl & s_air_ac */
    pk_rec_idx_reset(&s_idx_tbl);
    static const struct {
        uint8_t icao[3];
        const char *cs;
        bool is_own;
        bool on_gnd;
        double lat0, lon0, dlat, dlon;
        int32_t alt0, alt1;
    } k_demo_ac[6] = {
        { {0x78,0x0A,0x12}, "B-102G", true,  false, 23.3924, 113.2989,  0.000,  0.000,   55, 3200 },
        { {0x78,0x11,0x40}, "CZ3340", false, false, 23.3200, 113.2100,  0.145,  0.165, 6200, 14800 },
        { {0x78,0x05,0x31}, "MU5301", false, false, 23.4850, 113.4100, -0.150, -0.160, 18500, 7400 },
        { {0x78,0x0C,0x22}, "CA1322", false, false, 23.4550, 113.2050, -0.055,  0.220, 24000, 24000 },
        { {0x78,0x03,0x90}, "CX390",  false, false, 23.3300, 113.4050,  0.130, -0.175, 11200, 21000 },
        { {0x78,0x09,0x18}, "FM9218", false, true,  23.3860, 113.2930,  0.012,  0.008,    55,   55 },
    };

    s_air_ac_count = 6;
    s_air_dur_s = s_total_dur_s;
    s_air_cur_s = 0;
    s_air_loaded = true;
    s_air_min_lat = INT32_MAX; s_air_max_lat = INT32_MIN;
    s_air_min_lon = INT32_MAX; s_air_max_lon = INT32_MIN;

    for (int a = 0; a < 6; ++a) {
        pk_idx_rec_t *ir = &s_idx_tbl.entries[s_idx_tbl.count++];
        memset(ir, 0, sizeof(*ir));
        memcpy(ir->icao24, k_demo_ac[a].icao, 3);
        snprintf(ir->callsign, sizeof(ir->callsign), "%s", k_demo_ac[a].cs);
        ir->flags = PK_IDX_FLAG_HAD_POSITION | PK_IDX_FLAG_HAD_CALLSIGN;
        if (k_demo_ac[a].is_own) ir->flags |= PK_IDX_FLAG_IS_OWN;
        if (k_demo_ac[a].on_gnd) ir->flags |= PK_IDX_FLAG_HAD_GROUND;
        ir->first_ts_ms = t0_ms;
        ir->last_ts_ms  = t0_ms + (uint64_t)s_air_dur_s * 1000ULL;
        ir->point_count = (a == 0) ? (uint32_t)s_pt_count : 64u;
        ir->identity_count = 1;

        air_ac_t *aa = &s_air_ac[a];
        memcpy(aa->icao24, k_demo_ac[a].icao, 3);
        snprintf(aa->label, sizeof(aa->label), "%s", k_demo_ac[a].cs);
        aa->is_own = k_demo_ac[a].is_own;
        aa->idx_tbl_pos = a;
        aa->count = 64;
        aa->total_pts = ir->point_count;

        for (int k = 0; k < 64; ++k) {
            air_pt_t *ap = &s_air_pts[a][k];
            if (a == 0) {
                int src = (k * (s_pt_count - 1)) / 63;
                ap->lat_e7 = s_pts[src].lat_e7;
                ap->lon_e7 = s_pts[src].lon_e7;
                ap->alt_ft = s_pts[src].alt_ft;
                ap->rel_s  = s_pts[src].rel_s;
                ap->flags  = s_pts[src].flags & 1u;
            } else {
                double f = (double)k / 63.0;
                double lat = k_demo_ac[a].lat0 + k_demo_ac[a].dlat * f;
                double lon = k_demo_ac[a].lon0 + k_demo_ac[a].dlon * f;
                ap->lat_e7 = (int32_t)lround(lat * 1e7);
                ap->lon_e7 = (int32_t)lround(lon * 1e7);
                ap->alt_ft = k_demo_ac[a].alt0 + (int32_t)((k_demo_ac[a].alt1 - k_demo_ac[a].alt0) * f);
                ap->rel_s  = (uint32_t)(f * (double)s_air_dur_s);
                ap->flags  = k_demo_ac[a].on_gnd ? 1u : 0u;
            }
            if (ap->lat_e7 < s_air_min_lat) s_air_min_lat = ap->lat_e7;
            if (ap->lat_e7 > s_air_max_lat) s_air_max_lat = ap->lat_e7;
            if (ap->lon_e7 < s_air_min_lon) s_air_min_lon = ap->lon_e7;
            if (ap->lon_e7 > s_air_max_lon) s_air_max_lon = ap->lon_e7;
        }
    }
}

/* ── SD Card Session Scanner & Track Loaders ──────────────────────────── */
static void sort_idx_table(void)
{
    /* Put IS_OWN first, then sort by point_count descending */
    for (size_t i = 0; i < s_idx_tbl.count; ++i) {
        for (size_t j = i + 1; j < s_idx_tbl.count; ++j) {
            const pk_idx_rec_t *a = &s_idx_tbl.entries[i];
            const pk_idx_rec_t *b = &s_idx_tbl.entries[j];
            bool a_own = (a->flags & PK_IDX_FLAG_IS_OWN) != 0;
            bool b_own = (b->flags & PK_IDX_FLAG_IS_OWN) != 0;
            bool swap = false;
            if (b_own && !a_own) swap = true;
            else if (a_own == b_own && b->point_count > a->point_count) swap = true;
            if (swap) {
                pk_idx_rec_t tmp = s_idx_tbl.entries[i];
                s_idx_tbl.entries[i] = s_idx_tbl.entries[j];
                s_idx_tbl.entries[j] = tmp;
            }
        }
    }
}

static bool read_trk_rec_ts(FILE *fp, uint32_t rec_idx, uint64_t *out_ts)
{
    long off = (long)PK_REC_HEADER_LEN + (long)rec_idx * (long)PK_TRK_RECORD_LEN;
    if (fseek(fp, off, SEEK_SET) != 0) return false;
    uint8_t tsbuf[8];
    if (fread(tsbuf, 1, sizeof(tsbuf), fp) != sizeof(tsbuf)) return false;
    *out_ts = pk_tracks_peek_u64_le(tsbuf);
    return true;
}

static uint32_t find_trk_rec_by_ts(FILE *fp, uint32_t nrec, uint64_t target_ts, bool upper)
{
    uint32_t lo = 0, hi = nrec;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        uint64_t mts = 0;
        if (!read_trk_rec_ts(fp, mid, &mts)) return upper ? nrec : 0u;
        if (upper ? (mts <= target_ts) : (mts < target_ts)) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return lo;
}

static bool load_session_idx(const char *sess_dir, const uint8_t *own_icao)
{
    pk_rec_idx_reset(&s_idx_tbl);
    if (!pk_sdcard_is_mounted()) return false;

    char path[80];
    snprintf(path, sizeof(path), "%s/traffic.idx", sess_dir);
    bool loaded_from_idx = false;
    bool can_sync_rebuild = false;

    if (pk_sdcard_io_acquire()) {
        FILE *fp = fopen(path, "rb");
        if (fp) {
            uint8_t hbuf[PK_REC_HEADER_LEN];
            pk_rec_header_t hdr;
            if (fread(hbuf, 1, sizeof(hbuf), fp) == sizeof(hbuf) &&
                pk_rec_header_decode(hbuf, &hdr) &&
                hdr.file_kind == PK_REC_FILE_KIND_TRAFFIC_IDX) {
                const size_t batch = TRK_IO_BUF_BYTES / PK_IDX_RECORD_LEN;
                while (s_idx_tbl.count < PK_REC_IDX_MAX_AIRCRAFT) {
                    size_t want = PK_REC_IDX_MAX_AIRCRAFT - s_idx_tbl.count;
                    if (want > batch) want = batch;
                    size_t got = fread(s_trk_io_buf, PK_IDX_RECORD_LEN, want, fp);
                    if (got == 0) break;
                    for (size_t i = 0; i < got; ++i) {
                        pk_idx_rec_decode(&s_trk_io_buf[i * PK_IDX_RECORD_LEN],
                                          &s_idx_tbl.entries[s_idx_tbl.count++]);
                    }
                    if (got < want) break;
                }
                loaded_from_idx = (s_idx_tbl.count > 0);
            }
            fclose(fp);
        }
        if (!loaded_from_idx) {
            char tpath[80];
            snprintf(tpath, sizeof(tpath), "%s/traffic.trk", sess_dir);
            struct stat st;
            if (stat(tpath, &st) == 0 && st.st_size > (off_t)PK_REC_HEADER_LEN) {
                if (st.st_size <= (off_t)TRK_IDX_REBUILD_MAX) {
                    can_sync_rebuild = true;
                } else {
                    ESP_LOGW(TAG, "skip sync idx rebuild for large %s (%ld B)",
                             tpath, (long)st.st_size);
                }
            }
        }
        pk_sdcard_io_release();
    }

    if (!loaded_from_idx && can_sync_rebuild) {
        /* Automatic power-loss rebuild directly from traffic.trk (bounded <= 1 MiB) */
        (void)pk_rec_store_rebuild_index(sess_dir, own_icao, &s_idx_tbl);
    }

    /* Filter out entries without positions if needed? Keep all so identity-only still visible,
     * but sort positioned aircraft first. */
    sort_idx_table();
    return s_idx_tbl.count > 0;
}

static void scan_single_aircraft_range(FILE *fp, const uint8_t target_icao[3],
                                       uint32_t range_start, uint32_t range_count,
                                       uint32_t est_pts)
{
    if (range_count == 0) return;
    const uint32_t chunk_recs = TRK_IO_BUF_BYTES / PK_TRK_RECORD_LEN;
    pk_tracks_scan_plan_t plan;
    pk_tracks_plan_scan(range_count, PK_TRK_RECORD_LEN,
                        TRK_TRF_BUDGET_B, chunk_recs, 64u, &plan);
    const uint32_t stride = pk_tracks_calc_stride(est_pts, plan.range_records,
                                                  plan.read_records, TRK_MAX_PTS);

    uint64_t t0 = 0;
    uint32_t seen = 0;
    for (uint32_t w = 0; w < plan.window_count && s_pt_count < TRK_MAX_PTS; ++w) {
        const uint32_t w_start = pk_tracks_window_start_rec(&plan, range_start, w);
        const long off = (long)PK_REC_HEADER_LEN + (long)w_start * (long)PK_TRK_RECORD_LEN;
        if (fseek(fp, off, SEEK_SET) != 0) break;

        uint32_t rem = plan.window_records;
        while (rem > 0 && s_pt_count < TRK_MAX_PTS) {
            uint32_t want = (rem > chunk_recs) ? chunk_recs : rem;
            size_t got = fread(s_trk_io_buf, PK_TRK_RECORD_LEN, want, fp);
            if (got == 0) break;
            for (size_t i = 0; i < got && s_pt_count < TRK_MAX_PTS; ++i) {
                const uint8_t *rec = &s_trk_io_buf[i * PK_TRK_RECORD_LEN];
                if (pk_trk_rec_type_peek(rec) != PK_TRK_REC_POSITION) continue;
                if (memcmp(&rec[8], target_icao, 3) != 0) continue;
                if ((seen++ % stride) != 0u) continue;
                pk_trk_pos_t pos;
                pk_trk_pos_decode(rec, &pos);
                if (t0 == 0) t0 = pos.ts_ms;
                replay_pt_t *dst = &s_pts[s_pt_count++];
                memset(dst, 0, sizeof(*dst));
                dst->ts_ms  = pos.ts_ms;
                dst->lat_e7 = pos.lat_e7;
                dst->lon_e7 = pos.lon_e7;
                dst->alt_ft = (pos.alt_d25 == PK_REC_ALT_INVALID) ? 0 : ((int32_t)pos.alt_d25 * 25);
                dst->gs_kt  = (pos.gs_kt == PK_REC_GS_INVALID) ? 0 : pos.gs_kt;
                dst->vs_fpm = (pos.vs_fpm_d64 == PK_REC_VS_INVALID) ? 0 : (int16_t)(pos.vs_fpm_d64 * 64);
                dst->track_deg10 = (pos.track_deg10 == PK_REC_TRACK_INVALID) ? 0 : pos.track_deg10;
                dst->rel_s  = (pos.ts_ms >= t0) ? (uint32_t)((pos.ts_ms - t0) / 1000ULL) : 0u;
                dst->phase  = PK_PHASE_UNKNOWN;
                dst->flags  = 0;
                if (pos.flags & PK_TRK_FLAG_ON_GROUND) dst->flags |= 0x01u;
                if (pos.vs_fpm_d64 != PK_REC_VS_INVALID) dst->flags |= 0x04u;
                if (pos.gs_kt != PK_REC_GS_INVALID)      dst->flags |= 0x08u;
            }
            rem -= (uint32_t)got;
            if (got < want) break;
        }
    }
}

static void load_single_aircraft_track_from_file(const char *sess_dir,
                                                 const uint8_t target_icao[3],
                                                 const char *label,
                                                 bool is_own)
{
    const int64_t t_start_us = esp_timer_get_time();
    s_pt_count = 0;
    s_cursor = 0;
    s_playing = false;
    s_track_is_own = is_own;
    s_own_loaded_sess = -1;
    if (label && label[0]) {
        snprintf(s_track_title, sizeof(s_track_title), "%.20s", label);
    } else {
        snprintf(s_track_title, sizeof(s_track_title), "%02X%02X%02X",
                 target_icao[0], target_icao[1], target_icao[2]);
    }
    snprintf(s_track_source, sizeof(s_track_source), "%s",
             is_own ? (is_zh() ? "绑定 ADS-B" : "BOUND ADS-B")
                    : (is_zh() ? "空域 ADS-B" : "AIRSPACE"));

    if (s_demo_active) {
        /* Load from demo airspace buffer */
        for (int a = 0; a < s_air_ac_count; ++a) {
            if (memcmp(s_air_ac[a].icao24, target_icao, 3) == 0) {
                for (int k = 0; k < s_air_ac[a].count && s_pt_count < TRK_MAX_PTS; ++k) {
                    const air_pt_t *ap = &s_air_pts[a][k];
                    replay_pt_t *p = &s_pts[s_pt_count++];
                    memset(p, 0, sizeof(*p));
                    p->lat_e7 = ap->lat_e7;
                    p->lon_e7 = ap->lon_e7;
                    p->alt_ft = ap->alt_ft;
                    p->rel_s  = ap->rel_s;
                    p->gs_kt  = (ap->flags & 1u) ? 14u : (uint16_t)(210 + (a * 35));
                    p->vs_fpm = (k > 0)
                        ? (int16_t)(((ap->alt_ft - s_air_pts[a][k - 1].alt_ft) * 60) /
                                    (int32_t)((ap->rel_s > s_air_pts[a][k - 1].rel_s)
                                                  ? (ap->rel_s - s_air_pts[a][k - 1].rel_s) : 1))
                        : 0;
                    p->flags  = (ap->flags & 1u) | 0x0Cu;
                }
                break;
            }
        }
        finalize_single_track_stats();
        return;
    }

    if (!pk_sdcard_is_mounted() || !pk_sdcard_io_acquire()) return;

    char path[80];
    snprintf(path, sizeof(path), "%s/traffic.trk", sess_dir);
    FILE *fp = fopen(path, "rb");
    uint32_t nrec = 0, lo_rec = 0, hi_rec = 0;
    if (fp) {
        uint8_t hbuf[PK_REC_HEADER_LEN];
        pk_rec_header_t hdr;
        if (fread(hbuf, 1, sizeof(hbuf), fp) == sizeof(hbuf) &&
            pk_rec_header_decode(hbuf, &hdr) &&
            hdr.file_kind == PK_REC_FILE_KIND_TRAFFIC_TRK &&
            fseek(fp, 0, SEEK_END) == 0) {
            long fsz = ftell(fp);
            if (fsz > (long)PK_REC_HEADER_LEN) {
                nrec = (uint32_t)((fsz - (long)PK_REC_HEADER_LEN) / (long)PK_TRK_RECORD_LEN);
            }
            uint32_t est_pts = 0;
            uint64_t first_ts = 0, last_ts = 0;
            for (size_t i = 0; i < s_idx_tbl.count; ++i) {
                if (memcmp(s_idx_tbl.entries[i].icao24, target_icao, 3) == 0) {
                    est_pts  = s_idx_tbl.entries[i].point_count;
                    first_ts = s_idx_tbl.entries[i].first_ts_ms;
                    last_ts  = s_idx_tbl.entries[i].last_ts_ms;
                    break;
                }
            }

            lo_rec = 0;
            hi_rec = nrec;
            if (nrec > 1024u && first_ts > 0 && last_ts >= first_ts) {
                uint64_t ts_first = 0, ts_last = 0;
                if (read_trk_rec_ts(fp, 0u, &ts_first) &&
                    read_trk_rec_ts(fp, nrec - 1u, &ts_last) &&
                    ts_first > 0 && ts_last >= ts_first) {
                    uint32_t lo = find_trk_rec_by_ts(fp, nrec, first_ts, false);
                    uint32_t hi = find_trk_rec_by_ts(fp, nrec, last_ts, true);
                    lo = (lo > 64u) ? (lo - 64u) : 0u;
                    hi = (hi + 64u < nrec) ? (hi + 64u) : nrec;
                    if (lo < hi) {
                        lo_rec = lo;
                        hi_rec = hi;
                    }
                }
            }

            scan_single_aircraft_range(fp, target_icao, lo_rec, hi_rec - lo_rec, est_pts);
            /* Fallback to budgeted full-file scan if clock jump invalidated narrowed bounds */
            if (s_pt_count < 2 && est_pts >= 2 && (lo_rec > 0u || hi_rec < nrec)) {
                s_pt_count = 0;
                scan_single_aircraft_range(fp, target_icao, 0u, nrec, est_pts);
            }
        }
        fclose(fp);
    }
    pk_sdcard_io_release();
    finalize_single_track_stats();
    ESP_LOGI(TAG, "load_ac %s: %d pts (range %lu..%lu/%lu) in %lld ms",
             s_track_title, s_pt_count, (unsigned long)lo_rec,
             (unsigned long)hi_rec, (unsigned long)nrec,
             (long long)((esp_timer_get_time() - t_start_us) / 1000LL));
}

static void load_airspace_timeline(const char *sess_dir)
{
    if (s_air_loaded || s_demo_active) return;
    const int64_t t_start_us = esp_timer_get_time();
    s_air_ac_count = 0;
    s_air_dur_s = 0;
    s_air_cur_s = 0;
    s_air_min_lat = INT32_MAX; s_air_max_lat = INT32_MIN;
    s_air_min_lon = INT32_MAX; s_air_max_lon = INT32_MIN;

    if (s_idx_tbl.count == 0) { s_air_loaded = true; return; }

    /* Pick top AIR_MAX_AC aircraft with positions */
    uint64_t t_min = UINT64_MAX;
    uint32_t strides[AIR_MAX_AC] = {0};
    uint32_t seen[AIR_MAX_AC] = {0};

    for (size_t i = 0; i < s_idx_tbl.count && s_air_ac_count < AIR_MAX_AC; ++i) {
        const pk_idx_rec_t *ir = &s_idx_tbl.entries[i];
        if (ir->point_count == 0) continue;
        air_ac_t *aa = &s_air_ac[s_air_ac_count];
        memset(aa, 0, sizeof(*aa));
        memcpy(aa->icao24, ir->icao24, 3);
        if (ir->callsign[0]) {
            snprintf(aa->label, sizeof(aa->label), "%.8s", ir->callsign);
        } else {
            snprintf(aa->label, sizeof(aa->label), "%02X%02X%02X",
                     ir->icao24[0], ir->icao24[1], ir->icao24[2]);
        }
        aa->is_own = (ir->flags & PK_IDX_FLAG_IS_OWN) != 0;
        aa->idx_tbl_pos = (int)i;
        aa->total_pts = ir->point_count;
        strides[s_air_ac_count] = 1u;
        if (ir->first_ts_ms > 0 && ir->first_ts_ms < t_min) t_min = ir->first_ts_ms;
        s_air_ac_count++;
    }
    if (s_air_ac_count == 0) { s_air_loaded = true; return; }

    if (!pk_sdcard_is_mounted() || !pk_sdcard_io_acquire()) {
        s_air_loaded = true;
        return;
    }

    char path[80];
    snprintf(path, sizeof(path), "%s/traffic.trk", sess_dir);
    FILE *fp = fopen(path, "rb");
    uint32_t nrec = 0;
    uint32_t wins = 0;
    if (fp) {
        uint8_t hbuf[PK_REC_HEADER_LEN];
        pk_rec_header_t hdr;
        if (fread(hbuf, 1, sizeof(hbuf), fp) == sizeof(hbuf) &&
            pk_rec_header_decode(hbuf, &hdr) &&
            hdr.file_kind == PK_REC_FILE_KIND_TRAFFIC_TRK &&
            fseek(fp, 0, SEEK_END) == 0) {
            long fsz = ftell(fp);
            if (fsz > (long)PK_REC_HEADER_LEN) {
                nrec = (uint32_t)((fsz - (long)PK_REC_HEADER_LEN) / (long)PK_TRK_RECORD_LEN);
            }
            const uint32_t chunk_recs = TRK_IO_BUF_BYTES / PK_TRK_RECORD_LEN;
            pk_tracks_scan_plan_t plan;
            pk_tracks_plan_scan(nrec, PK_TRK_RECORD_LEN,
                                TRK_TRF_BUDGET_B, chunk_recs, 64u, &plan);
            wins = plan.window_count;
            for (int a = 0; a < s_air_ac_count; ++a) {
                strides[a] = pk_tracks_calc_stride(s_air_ac[a].total_pts,
                                                   plan.range_records,
                                                   plan.read_records,
                                                   AIR_MAX_PTS_PER_AC);
            }

            int full_slots = 0;
            for (uint32_t w = 0; w < plan.window_count && full_slots < s_air_ac_count; ++w) {
                const uint32_t w_start = pk_tracks_window_start_rec(&plan, 0u, w);
                const long off = (long)PK_REC_HEADER_LEN + (long)w_start * (long)PK_TRK_RECORD_LEN;
                if (fseek(fp, off, SEEK_SET) != 0) break;

                uint32_t rem = plan.window_records;
                while (rem > 0 && full_slots < s_air_ac_count) {
                    uint32_t want = (rem > chunk_recs) ? chunk_recs : rem;
                    size_t got = fread(s_trk_io_buf, PK_TRK_RECORD_LEN, want, fp);
                    if (got == 0) break;
                    for (size_t i = 0; i < got && full_slots < s_air_ac_count; ++i) {
                        const uint8_t *rec = &s_trk_io_buf[i * PK_TRK_RECORD_LEN];
                        if (pk_trk_rec_type_peek(rec) != PK_TRK_REC_POSITION) continue;
                        int slot = -1;
                        for (int a = 0; a < s_air_ac_count; ++a) {
                            if (memcmp(&rec[8], s_air_ac[a].icao24, 3) == 0) { slot = a; break; }
                        }
                        if (slot < 0) continue;
                        if (s_air_ac[slot].count >= AIR_MAX_PTS_PER_AC) continue;
                        if ((seen[slot]++ % strides[slot]) != 0u) continue;
                        pk_trk_pos_t pos;
                        pk_trk_pos_decode(rec, &pos);
                        if (t_min == UINT64_MAX) t_min = pos.ts_ms;
                        air_pt_t *ap = &s_air_pts[slot][s_air_ac[slot].count++];
                        ap->lat_e7 = pos.lat_e7;
                        ap->lon_e7 = pos.lon_e7;
                        ap->alt_ft = (pos.alt_d25 == PK_REC_ALT_INVALID) ? 0 : ((int32_t)pos.alt_d25 * 25);
                        ap->rel_s  = (pos.ts_ms >= t_min) ? (uint32_t)((pos.ts_ms - t_min) / 1000ULL) : 0u;
                        ap->flags  = (pos.flags & PK_TRK_FLAG_ON_GROUND) ? 1u : 0u;
                        if (ap->rel_s > s_air_dur_s) s_air_dur_s = ap->rel_s;
                        if (ap->lat_e7 < s_air_min_lat) s_air_min_lat = ap->lat_e7;
                        if (ap->lat_e7 > s_air_max_lat) s_air_max_lat = ap->lat_e7;
                        if (ap->lon_e7 < s_air_min_lon) s_air_min_lon = ap->lon_e7;
                        if (ap->lon_e7 > s_air_max_lon) s_air_max_lon = ap->lon_e7;
                        if (s_air_ac[slot].count >= AIR_MAX_PTS_PER_AC) full_slots++;
                    }
                    rem -= (uint32_t)got;
                    if (got < want) break;
                }
            }
        }
        fclose(fp);
    }
    pk_sdcard_io_release();
    if (s_air_max_lat - s_air_min_lat < 1200) { s_air_min_lat -= 600; s_air_max_lat += 600; }
    if (s_air_max_lon - s_air_min_lon < 1200) { s_air_min_lon -= 600; s_air_max_lon += 600; }
    if (s_air_ac_count > 0) {
        cache_nearby_airports(((double)s_air_min_lat + (double)s_air_max_lat) * 0.5e-7,
                              ((double)s_air_min_lon + (double)s_air_max_lon) * 0.5e-7);
    }
    s_air_loaded = true;
    ESP_LOGI(TAG, "load_airspace: %d ac from %lu recs (win=%lu) in %lld ms",
             s_air_ac_count, (unsigned long)nrec, (unsigned long)wins,
             (long long)((esp_timer_get_time() - t_start_us) / 1000LL));
}

static void append_own_sample(const pk_own_sample_t *smp, uint64_t *t0)
{
    if (*t0 == 0) *t0 = smp->ts_ms;
    replay_pt_t *dst = &s_pts[s_pt_count++];
    memset(dst, 0, sizeof(*dst));
    dst->ts_ms = smp->ts_ms;
    dst->lat_e7 = smp->lat_e7;
    dst->lon_e7 = smp->lon_e7;
    dst->alt_ft = (smp->flags & PK_OWN_FLAG_BARO_VALID)
                      ? smp->alt_baro_ft : smp->alt_gnss_msl_ft;
    dst->gs_kt  = (smp->gs_kt == PK_REC_GS_INVALID) ? 0 : smp->gs_kt;
    dst->vs_fpm = (smp->vs_fpm == PK_REC_VS_INVALID) ? 0 : smp->vs_fpm;
    dst->track_deg10 = (smp->track_deg10 == PK_REC_TRACK_INVALID) ? 0 : smp->track_deg10;
    dst->roll_d10  = smp->roll_d10;
    dst->pitch_d10 = smp->pitch_d10;
    dst->rel_s  = (smp->ts_ms >= *t0) ? (uint32_t)((smp->ts_ms - *t0) / 1000ULL) : 0u;
    dst->phase  = smp->phase;
    dst->flags  = 0;
    if (pk_flight_phase_is_ground_family((pk_flight_phase_t)smp->phase))
        dst->flags |= 0x01u;
    if (smp->flags & PK_OWN_FLAG_IMU_VALID) dst->flags |= 0x02u;
    if (smp->vs_fpm != PK_REC_VS_INVALID)   dst->flags |= 0x04u;
    if (smp->gs_kt != PK_REC_GS_INVALID)    dst->flags |= 0x08u;
}

static void load_own_track_for_session(int idx)
{
    const int64_t t_start_us = esp_timer_get_time();
    s_pt_count = 0;
    s_cursor = 0;
    s_playing = false;
    s_drill_active = false;
    s_track_is_own = true;
    s_own_loaded_sess = -1;
    if (idx < 0 || idx >= s_sess_count) return;

    const sess_entry_t *se = &s_sessions[idx];
    char sess_dir[48];
    snprintf(sess_dir, sizeof(sess_dir), "/sdcard/rec/%.15s", se->dir_name);

    if (se->meta.has_own_icao) {
        /* Try matching callsign from s_idx_tbl */
        const char *cs = NULL;
        for (size_t i = 0; i < s_idx_tbl.count; ++i) {
            if (memcmp(s_idx_tbl.entries[i].icao24, se->meta.own_icao, 3) == 0 &&
                s_idx_tbl.entries[i].callsign[0]) {
                cs = s_idx_tbl.entries[i].callsign;
                break;
            }
        }
        if (cs) snprintf(s_track_title, sizeof(s_track_title), "%.12s", cs);
        else    snprintf(s_track_title, sizeof(s_track_title), "%02X%02X%02X",
                         se->meta.own_icao[0], se->meta.own_icao[1], se->meta.own_icao[2]);
    } else {
        snprintf(s_track_title, sizeof(s_track_title), "%s #%s",
                 is_zh() ? "本机" : "OWN", se->dir_name);
    }
    snprintf(s_track_source, sizeof(s_track_source), "own.trk");

    uint32_t nrec = 0;
    bool windowed = false;
    if (pk_sdcard_is_mounted() && pk_sdcard_io_acquire()) {
        char path[80];
        snprintf(path, sizeof(path), "%s/own.trk", sess_dir);
        FILE *fp = fopen(path, "rb");
        if (fp) {
            uint8_t hbuf[PK_REC_HEADER_LEN];
            pk_rec_header_t hdr;
            if (fread(hbuf, 1, sizeof(hbuf), fp) == sizeof(hbuf) &&
                pk_rec_header_decode(hbuf, &hdr) &&
                hdr.file_kind == PK_REC_FILE_KIND_OWN_TRK &&
                fseek(fp, 0, SEEK_END) == 0) {
                long fsz = ftell(fp);
                if (fsz > (long)PK_REC_HEADER_LEN) {
                    nrec = (uint32_t)((fsz - (long)PK_REC_HEADER_LEN) / (long)PK_OWN_RECORD_LEN);
                }
                uint64_t t0 = 0;
                if (nrec > 0 && (uint64_t)nrec * (uint64_t)PK_OWN_RECORD_LEN <= (uint64_t)TRK_OWN_SEQ_MAX_B) {
                    /* Fast bulk sequential read (<= 512 KiB in 16 KiB chunks) */
                    (void)fseek(fp, (long)PK_REC_HEADER_LEN, SEEK_SET);
                    const uint32_t chunk_recs = TRK_IO_BUF_BYTES / PK_OWN_RECORD_LEN;
                    uint32_t stride = 1u;
                    bool stride_init = false;
                    uint32_t seen = 0;
                    while (s_pt_count < TRK_MAX_PTS) {
                        size_t got = fread(s_trk_io_buf, PK_OWN_RECORD_LEN, chunk_recs, fp);
                        if (got == 0) break;
                        if (!stride_init) {
                            /* Estimate SAMPLE ratio so interleaved SENSOR_EXT doesn't halve density */
                            uint32_t smp_cnt = 0;
                            for (size_t i = 0; i < got; ++i) {
                                if (pk_own_rec_type_peek(&s_trk_io_buf[i * PK_OWN_RECORD_LEN]) == PK_OWN_REC_SAMPLE) {
                                    smp_cnt++;
                                }
                            }
                            uint32_t est_smps = (smp_cnt > 0)
                                ? (uint32_t)(((uint64_t)nrec * (uint64_t)smp_cnt + got - 1u) / got)
                                : nrec;
                            stride = pk_tracks_calc_stride(est_smps, nrec, nrec, TRK_MAX_PTS);
                            stride_init = true;
                        }
                        for (size_t i = 0; i < got && s_pt_count < TRK_MAX_PTS; ++i) {
                            const uint8_t *rbuf = &s_trk_io_buf[i * PK_OWN_RECORD_LEN];
                            if (pk_own_rec_type_peek(rbuf) != PK_OWN_REC_SAMPLE) continue;
                            if ((seen++ % stride) != 0u) continue;
                            pk_own_sample_t smp;
                            pk_own_sample_decode(rbuf, &smp);
                            if ((smp.flags & PK_OWN_FLAG_GPS_FIX) == 0) continue;
                            append_own_sample(&smp, &t0);
                        }
                        if (got < chunk_recs) break;
                    }
                } else if (nrec > 0) {
                    /* Large multi-hour own.trk: monotonically-forward strided seek sampling
                     * (<= 384 stops x 16 recs = 294 KiB max SD read, immune to SENSOR_EXT). */
                    windowed = true;
                    const uint32_t burst_recs = 16u;
                    pk_tracks_scan_plan_t plan;
                    pk_tracks_plan_scan(nrec, PK_OWN_RECORD_LEN,
                                        (uint32_t)TRK_MAX_PTS * burst_recs * PK_OWN_RECORD_LEN,
                                        burst_recs, TRK_MAX_PTS, &plan);
                    for (uint32_t w = 0; w < plan.window_count && s_pt_count < TRK_MAX_PTS; ++w) {
                        const uint32_t w_start = pk_tracks_window_start_rec(&plan, 0u, w);
                        const long off = (long)PK_REC_HEADER_LEN + (long)w_start * (long)PK_OWN_RECORD_LEN;
                        if (fseek(fp, off, SEEK_SET) != 0) break;
                        size_t got = fread(s_trk_io_buf, PK_OWN_RECORD_LEN, burst_recs, fp);
                        for (size_t i = 0; i < got; ++i) {
                            const uint8_t *rbuf = &s_trk_io_buf[i * PK_OWN_RECORD_LEN];
                            if (pk_own_rec_type_peek(rbuf) != PK_OWN_REC_SAMPLE) continue;
                            pk_own_sample_t smp;
                            pk_own_sample_decode(rbuf, &smp);
                            if ((smp.flags & PK_OWN_FLAG_GPS_FIX) == 0) continue;
                            append_own_sample(&smp, &t0);
                            break;
                        }
                    }
                }
            }
            fclose(fp);
        }
        pk_sdcard_io_release();
    }

    finalize_single_track_stats();
    ESP_LOGI(TAG, "load_own #%s: %d pts from %lu recs (%s) in %lld ms",
             se->dir_name, s_pt_count, (unsigned long)nrec,
             windowed ? "strided" : "seq",
             (long long)((esp_timer_get_time() - t_start_us) / 1000LL));

    /* If own.trk had <2 GPS points but a bound ICAO exists in traffic.trk,
     * seamlessly fall back to the bound aircraft's ADS-B trajectory! */
    if (s_pt_count < 2 && se->meta.has_own_icao && s_idx_tbl.count > 0) {
        for (size_t i = 0; i < s_idx_tbl.count; ++i) {
            if (memcmp(s_idx_tbl.entries[i].icao24, se->meta.own_icao, 3) == 0 &&
                s_idx_tbl.entries[i].point_count >= 2) {
                load_single_aircraft_track_from_file(sess_dir, se->meta.own_icao,
                                                     s_idx_tbl.entries[i].callsign, true);
                break;
            }
        }
    }
    s_own_loaded_sess = idx;
}

static void select_session(int idx)
{
    s_demo_active = false;
    s_sess_sel = idx;
    s_drill_active = false;
    s_air_loaded = false;
    s_air_ac_count = 0;
    s_air_dur_s = 0;
    s_air_cur_s = 0;
    s_ac_scroll = 0;
    s_playing = false;
    s_zoom = ZOOM_NONE;

    if (idx < 0 || idx >= s_sess_count) {
        s_pt_count = 0;
        s_own_loaded_sess = -1;
        pk_rec_idx_reset(&s_idx_tbl);
        return;
    }

    sess_entry_t *se = &s_sessions[idx];
    char sess_dir[48];
    snprintf(sess_dir, sizeof(sess_dir), "/sdcard/rec/%.15s", se->dir_name);

    const uint8_t *own_ptr = se->meta.has_own_icao ? se->meta.own_icao : NULL;
    load_session_idx(sess_dir, own_ptr);
    se->ac_count = (uint32_t)s_idx_tbl.count;
    se->kind = pk_tracks_classify_session(&se->meta, se->ac_count);

    /* Derive airspace duration cheaply in RAM from traffic.idx; load traffic.trk
     * lazily only when the user actually opens Airspace or Full Map! */
    uint64_t tmin = UINT64_MAX, tmax = 0;
    for (size_t i = 0; i < s_idx_tbl.count; ++i) {
        const pk_idx_rec_t *ir = &s_idx_tbl.entries[i];
        if (ir->first_ts_ms > 0 && ir->first_ts_ms < tmin) tmin = ir->first_ts_ms;
        if (ir->last_ts_ms > tmax) tmax = ir->last_ts_ms;
    }
    if (tmin < UINT64_MAX && tmax > tmin) {
        s_air_dur_s = (uint32_t)((tmax - tmin) / 1000ULL);
    }

    load_own_track_for_session(idx);
    /* Always open on the Flight / Session Overview logbook summary first! */
    s_rtab = RTAB_OVERVIEW;
}

static void scan_sessions(bool force)
{
    if (s_scanned && !force) return;
    const int64_t t_start_us = esp_timer_get_time();
    s_scanned = true;
    s_own_loaded_sess = -1;

    /* Flush live active session first so current recording is readable! */
    pk_rec_store_checkpoint();

    s_sess_count = 0;
    s_sess_scroll = 0;
    uint16_t live_seq = 0;
    bool have_live = pk_rec_store_current_seq(&live_seq);

    if (!pk_sdcard_is_mounted() || !pk_sdcard_io_acquire()) {
        if (!s_demo_active) { s_sess_sel = -1; s_pt_count = 0; }
        return;
    }

    DIR *d = opendir("/sdcard/rec");
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL && s_sess_count < MAX_SESSIONS) {
            if (ent->d_name[0] == '.') continue;
            if (strlen(ent->d_name) != 4 ||
                !isdigit((unsigned char)ent->d_name[0]) ||
                !isdigit((unsigned char)ent->d_name[1]) ||
                !isdigit((unsigned char)ent->d_name[2]) ||
                !isdigit((unsigned char)ent->d_name[3])) {
                continue;
            }
            sess_entry_t *se = &s_sessions[s_sess_count++];
            memset(se, 0, sizeof(*se));
            snprintf(se->dir_name, sizeof(se->dir_name), "%.15s", ent->d_name);
            se->seq = (uint16_t)atoi(ent->d_name);
            se->is_live = (have_live && se->seq == live_seq);
        }
        closedir(d);
    }

    /* Sort newest (largest seq) first */
    for (int i = 0; i < s_sess_count; ++i) {
        for (int j = i + 1; j < s_sess_count; ++j) {
            if (s_sessions[j].seq > s_sessions[i].seq) {
                sess_entry_t tmp = s_sessions[i];
                s_sessions[i] = s_sessions[j];
                s_sessions[j] = tmp;
            }
        }
    }

    /* Read session.json + file sizes for each session */
    char jbuf[768];
    for (int i = 0; i < s_sess_count; ++i) {
        sess_entry_t *se = &s_sessions[i];
        char p[80];
        snprintf(p, sizeof(p), "/sdcard/rec/%.15s/session.json", se->dir_name);
        FILE *fp = fopen(p, "rb");
        if (fp) {
            size_t nr = fread(jbuf, 1, sizeof(jbuf) - 1, fp);
            jbuf[nr] = '\0';
            fclose(fp);
            pk_tracks_parse_session_json(jbuf, &se->meta);
        }

        struct stat st;
        snprintf(p, sizeof(p), "/sdcard/rec/%.15s/own.trk", se->dir_name);
        if (stat(p, &st) == 0 && st.st_size > (off_t)PK_REC_HEADER_LEN) {
            se->own_file_recs = (uint32_t)((st.st_size - (off_t)PK_REC_HEADER_LEN) / (off_t)PK_OWN_RECORD_LEN);
            if (se->meta.own_records < se->own_file_recs) se->meta.own_records = se->own_file_recs;
            if (se->meta.duration_s == 0 && se->own_file_recs > 0) se->meta.duration_s = se->own_file_recs;
        }
        snprintf(p, sizeof(p), "/sdcard/rec/%.15s/traffic.trk", se->dir_name);
        if (stat(p, &st) == 0 && st.st_size > (off_t)PK_REC_HEADER_LEN) {
            se->trf_file_recs = (uint32_t)((st.st_size - (off_t)PK_REC_HEADER_LEN) / (off_t)PK_TRK_RECORD_LEN);
            if (se->meta.traffic_pos == 0 && se->trf_file_recs > 0) se->meta.traffic_pos = se->trf_file_recs;
        }
        snprintf(p, sizeof(p), "/sdcard/rec/%.15s/traffic.idx", se->dir_name);
        if (stat(p, &st) == 0 && st.st_size > (off_t)PK_REC_HEADER_LEN) {
            se->ac_count = (uint32_t)((st.st_size - (off_t)PK_REC_HEADER_LEN) / (off_t)PK_IDX_RECORD_LEN);
        }
        se->kind = pk_tracks_classify_session(&se->meta, se->ac_count);
    }

    pk_sdcard_io_release();

    /* Lookup nearest airport ICAO for sessions that recorded geographic bounds */
    for (int i = 0; i < s_sess_count; ++i) {
        sess_entry_t *se = &s_sessions[i];
        if (se->meta.has_bounds) {
            double clat = 0.5 * (se->meta.min_lat + se->meta.max_lat);
            double clon = 0.5 * (se->meta.min_lon + se->meta.max_lon);
            lookup_nearest_icao(clat, clon, 25.0, se->area_icao);
        }
    }

    /* Auto-select newest non-empty session if available, else newest session */
    if (s_sess_count > 0) {
        int pick = 0;
        for (int i = 0; i < s_sess_count; ++i) {
            if (s_sessions[i].kind != PK_TRK_KIND_EMPTY) { pick = i; break; }
        }
        select_session(pick);
    } else if (!s_demo_active) {
        s_sess_sel = -1;
        s_pt_count = 0;
    }
    ESP_LOGI(TAG, "scan_sessions: %d sessions, sel=%d in %lld ms",
             s_sess_count, s_sess_sel,
             (long long)((esp_timer_get_time() - t_start_us) / 1000LL));
}

/* ── Native Web Mercator Clipped Vector Map Backdrop ──────────────────── */
#define MAP_TILE_PX 256
#define MAP_Z_MIN   5
#define MAP_Z_MAX   14

typedef struct {
    int    cx0, cy0, cx1, cy1;
    int    vcx, vcy;
    int    zoom;
    double cwx, cwy;
} merc_view_t;

static void merc_lonlat_to_world(double lon_deg, double lat_deg, int zoom,
                                 double *wx, double *wy)
{
    if (lat_deg > 85.0511) lat_deg = 85.0511;
    if (lat_deg < -85.0511) lat_deg = -85.0511;
    double n = (double)(1u << zoom) * (double)MAP_TILE_PX;
    *wx = (lon_deg + 180.0) / 360.0 * n;
    double rad = lat_deg * (M_PI / 180.0);
    *wy = (1.0 - log(tan(rad) + 1.0 / cos(rad)) / M_PI) * 0.5 * n;
}

static void merc_world_to_lonlat(double wx, double wy, int zoom,
                                 double *lon_deg, double *lat_deg)
{
    double n = (double)(1u << zoom) * (double)MAP_TILE_PX;
    *lon_deg = (wx / n) * 360.0 - 180.0;
    double y = M_PI * (1.0 - 2.0 * wy / n);
    *lat_deg = atan(sinh(y)) * (180.0 / M_PI);
}

static int merc_fit_zoom(int32_t min_lat, int32_t max_lat,
                         int32_t min_lon, int32_t max_lon,
                         int avail_w, int avail_h)
{
    if (avail_w < 40) avail_w = 40;
    if (avail_h < 40) avail_h = 40;
    int best = MAP_Z_MIN;
    for (int z = MAP_Z_MAX; z >= MAP_Z_MIN; --z) {
        double wx0, wy0, wx1, wy1;
        merc_lonlat_to_world((double)min_lon * 1e-7, (double)max_lat * 1e-7, z, &wx0, &wy0);
        merc_lonlat_to_world((double)max_lon * 1e-7, (double)min_lat * 1e-7, z, &wx1, &wy1);
        if (fabs(wx1 - wx0) <= (double)avail_w && fabs(wy1 - wy0) <= (double)avail_h) {
            best = z;
            break;
        }
        best = z;
    }
    return best;
}

static void merc_to_screen(const merc_view_t *mv, int32_t lat_e7, int32_t lon_e7,
                           int *sx, int *sy)
{
    double wx, wy;
    merc_lonlat_to_world((double)lon_e7 * 1e-7, (double)lat_e7 * 1e-7, mv->zoom, &wx, &wy);
    *sx = mv->vcx + (int)lround(wx - mv->cwx);
    *sy = mv->vcy + (int)lround(wy - mv->cwy);
}

static void blit_tile_clipped(const pk_tile_grid_entry_t *e, uint16_t *fb,
                              int dst_x0, int dst_y0,
                              int cx0, int cy0, int cx1, int cy1)
{
    int rx0 = (dst_x0 > cx0) ? dst_x0 : cx0;
    int ry0 = (dst_y0 > cy0) ? dst_y0 : cy0;
    int rx1 = (dst_x0 + MAP_TILE_PX < cx1) ? (dst_x0 + MAP_TILE_PX) : cx1;
    int ry1 = (dst_y0 + MAP_TILE_PX < cy1) ? (dst_y0 + MAP_TILE_PX) : cy1;
    if (rx0 < 0) rx0 = 0;
    if (ry0 < 0) ry0 = 0;
    if (rx1 > PK_DISPLAY_W) rx1 = PK_DISPLAY_W;
    if (ry1 > PK_DISPLAY_H) ry1 = PK_DISPLAY_H;
    if (rx0 >= rx1 || ry0 >= ry1) return;

    if (e->shift == 0) {
        const size_t row_bytes = (size_t)(rx1 - rx0) * sizeof(uint16_t);
        const int src_x0 = rx0 - dst_x0;
        for (int y = ry0; y < ry1; ++y) {
            const uint16_t *src = &e->data[(y - dst_y0) * MAP_TILE_PX + src_x0];
            uint16_t *dst = &fb[y * PK_DISPLAY_W + rx0];
            memcpy(dst, src, row_bytes);
        }
    } else {
        const uint32_t sh = e->shift;
        const uint32_t sx_off = e->crop_x0;
        const uint32_t sy_off = e->crop_y0;
        for (int y = ry0; y < ry1; ++y) {
            const uint32_t sy = sy_off + ((uint32_t)(y - dst_y0) >> sh);
            const uint16_t *src_row = &e->data[sy * MAP_TILE_PX];
            uint16_t *dst = &fb[y * PK_DISPLAY_W + rx0];
            for (int x = rx0; x < rx1; ++x) {
                const uint32_t sx = sx_off + ((uint32_t)(x - dst_x0) >> sh);
                *dst++ = src_row[sx];
            }
        }
    }
}

static bool draw_map_backdrop_clipped(uint16_t *fb, const pk_theme_t *th,
                                      int x0, int y0, int x1, int y1,
                                      double center_lat, double center_lon, int zoom,
                                      int64_t now_ms, merc_view_t *out_mv)
{
    const int cx0 = x0 + 2, cy0 = y0 + 2, cx1 = x1 - 2, cy1 = y1 - 2;
    out_mv->cx0 = cx0; out_mv->cy0 = cy0; out_mv->cx1 = cx1; out_mv->cy1 = cy1;
    out_mv->vcx = (cx0 + cx1) / 2;
    out_mv->vcy = (cy0 + cy1) / 2;
    out_mv->zoom = zoom;
    merc_lonlat_to_world(center_lon, center_lat, zoom, &out_mv->cwx, &out_mv->cwy);

    pk_pfd_fill_round_rect(fb, x0, y0, x1, y1, 10, th->bg);

    bool any_tile = false;
    bool any_missing = false;
    if (pk_tile_loader_pack_count() > 0 && !pk_tile_loader_is_scanning()) {
        const int32_t ntiles = (int32_t)(1u << zoom);
        const double w_left   = out_mv->cwx - (double)(out_mv->vcx - cx0);
        const double w_right  = out_mv->cwx + (double)(cx1 - out_mv->vcx);
        const double w_top    = out_mv->cwy - (double)(out_mv->vcy - cy0);
        const double w_bottom = out_mv->cwy + (double)(cy1 - out_mv->vcy);
        const int32_t tx0 = (int32_t)floor(w_left / (double)MAP_TILE_PX);
        const int32_t tx1 = (int32_t)floor(w_right / (double)MAP_TILE_PX);
        const int32_t ty0 = (int32_t)floor(w_top / (double)MAP_TILE_PX);
        const int32_t ty1 = (int32_t)floor(w_bottom / (double)MAP_TILE_PX);
        const int gw = (int)(tx1 - tx0 + 1);
        const int gh = (int)(ty1 - ty0 + 1);

        if (gw > 0 && gh > 0 && gw * gh <= 48) {
#if PK_MAP_STORE_VECTOR
            pk_tile_loader_set_viewport((uint8_t)zoom, tx0, ty0, tx1, ty1);
#endif
            pk_tile_loader_lock_grid((uint8_t)zoom, tx0, ty0, gw, gh,
                                     (uint32_t)now_ms, s_tile_grid);
            for (int gy = 0; gy < gh; ++gy) {
                const int32_t ty = ty0 + gy;
                if (ty < 0 || ty >= ntiles) continue;
                const int dst_y0 = out_mv->vcy + (int)lround((double)ty * MAP_TILE_PX - out_mv->cwy);
                for (int gx = 0; gx < gw; ++gx) {
                    const int32_t tx = tx0 + gx;
                    if (tx < 0 || tx >= ntiles) continue;
                    const pk_tile_grid_entry_t *e = &s_tile_grid[gy * gw + gx];
                    if (e->data) {
                        const int dst_x0 = out_mv->vcx + (int)lround((double)tx * MAP_TILE_PX - out_mv->cwx);
                        blit_tile_clipped(e, fb, dst_x0, dst_y0, cx0, cy0, cx1, cy1);
                        any_tile = true;
                    }
                }
            }
            pk_tile_loader_unlock_grid();

            int reqs = 0;
            for (int gy = 0; gy < gh && reqs < 6; ++gy) {
                const int32_t ty = ty0 + gy;
                if (ty < 0 || ty >= ntiles) continue;
                for (int gx = 0; gx < gw && reqs < 6; ++gx) {
                    const int32_t tx = tx0 + gx;
                    if (tx < 0 || tx >= ntiles) continue;
                    const pk_tile_grid_entry_t *e = &s_tile_grid[gy * gw + gx];
                    if (!e->exact_hit && !e->negative) {
                        pk_map_route_result_t route;
                        if (pk_tile_loader_route((uint8_t)zoom, (uint32_t)tx, (uint32_t)ty, &route)) {
                            pk_tile_loader_request(&route);
                            reqs++;
                            any_missing = true;
                        }
                    }
                }
            }
        }
    }

    if (any_missing) s_map_tiles_pending = true;

    if (!any_tile) {
        /* Fallback subtle grid when no map tiles are cached/mounted yet */
        for (int g = 1; g <= 3; ++g) {
            int gx = x0 + ((x1 - x0) * g) / 4;
            int gy = y0 + ((y1 - y0) * g) / 4;
            pk_pfd_fill_rect(fb, gx, y0 + 2, gx + 1, y1 - 2, th->surface);
            pk_pfd_fill_rect(fb, x0 + 2, gy, x1 - 2, gy + 1, th->surface);
        }
    }
    return any_tile;
}

/* Cohen-Sutherland clipped AA polyline segment inside [cx0..cx1] x [cy0..cy1] */
static int cs_outcode(float x, float y, float cx0, float cy0, float cx1, float cy1)
{
    int c = 0;
    if (x < cx0) c |= 1;
    else if (x > cx1) c |= 2;
    if (y < cy0) c |= 4;
    else if (y > cy1) c |= 8;
    return c;
}

static void draw_line_clipped_aa(uint16_t *fb, float x0, float y0, float x1, float y1,
                                 float width, uint16_t col,
                                 int icx0, int icy0, int icx1, int icy1)
{
    const float cx0 = (float)icx0, cy0 = (float)icy0;
    const float cx1 = (float)icx1, cy1 = (float)icy1;
    int c0 = cs_outcode(x0, y0, cx0, cy0, cx1, cy1);
    int c1 = cs_outcode(x1, y1, cx0, cy0, cx1, cy1);
    for (int iter = 0; iter < 8; ++iter) {
        if ((c0 | c1) == 0) {
            pk_pfd_draw_line_aa(fb, x0, y0, x1, y1, width, col);
            return;
        }
        if ((c0 & c1) != 0) return;
        int co = c0 ? c0 : c1;
        float x = 0.0f, y = 0.0f;
        if (co & 8) {
            x = x0 + (x1 - x0) * (cy1 - y0) / (y1 - y0);
            y = cy1;
        } else if (co & 4) {
            x = x0 + (x1 - x0) * (cy0 - y0) / (y1 - y0);
            y = cy0;
        } else if (co & 2) {
            y = y0 + (y1 - y0) * (cx1 - x0) / (x1 - x0);
            x = cx1;
        } else {
            y = y0 + (y1 - y0) * (cx0 - x0) / (x1 - x0);
            x = cx0;
        }
        if (co == c0) { x0 = x; y0 = y; c0 = cs_outcode(x0, y0, cx0, cy0, cx1, cy1); }
        else          { x1 = x; y1 = y; c1 = cs_outcode(x1, y1, cx0, cy0, cx1, cy1); }
    }
}

static void draw_map_hud_tag(uint16_t *fb, const pk_theme_t *th,
                             int x, int y, int max_w, const char *txt, uint16_t fg)
{
    if (!txt || !txt[0] || max_w < 24) return;
    int tw = pk_aa_text_width(txt, PK_AA_XS);
    int pw = tw + 12;
    if (pw > max_w) pw = max_w;
    pk_pfd_fill_round_rect(fb, x, y, x + pw, y + 20, 6, th->surface);
    pk_gfx_draw_round_rect_border(fb, x, y, x + pw, y + 20, 6, 1, th->border);
    fit_puts(fb, x + 6, y + 2, pw - 12, txt, fg, PK_AA_XS);
}

static void draw_map_airports(uint16_t *fb, const merc_view_t *mv, const pk_theme_t *th)
{
    const uint16_t apt_col = pk_rgb565(68, 172, 255);
    const uint16_t bg = th->surface;
    for (int i = 0; i < s_map_apt_count; ++i) {
        int sx, sy;
        merc_to_screen(mv, s_map_apts[i].lat_e7, s_map_apts[i].lon_e7, &sx, &sy);
        if (!in_rect(sx, sy, mv->cx0 + 10, mv->cy0 + 26, mv->cx1 - 44, mv->cy1 - 14)) continue;
        /* Aviation airport ring + runway bar */
        pk_pfd_fill_round_rect(fb, sx - 6, sy - 6, sx + 6, sy + 6, 6, bg);
        pk_gfx_draw_round_rect_border(fb, sx - 6, sy - 6, sx + 6, sy + 6, 6, 1, apt_col);
        pk_pfd_fill_rect(fb, sx - 4, sy - 1, sx + 4, sy + 1, apt_col);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, sx + 8, sy - 8,
                   s_map_apts[i].icao, apt_col, PK_AA_XS);
    }
}

static void draw_fullscreen_map_controls(uint16_t *fb, const pk_theme_t *th,
                                         int x1, int y0, int y1, int zoom,
                                         bool allow_follow)
{
    const int bx1 = x1 - 8;
    const int bx0 = bx1 - 44;
    const int by0 = y0 + 8;
    /* Zoom + / - / FOLLOW / FIT stack on right edge of fullscreen map */
    draw_pill(fb, bx0, by0, bx1, by0 + 34, 8, th->surface, th->border, "+", th->text, PK_AA_M);
    add_hit(bx0 - 4, by0 - 2, bx1 + 4, by0 + 36, ACT_MAP_ZIN, 0);

    draw_pill(fb, bx0, by0 + 40, bx1, by0 + 74, 8, th->surface, th->border, "-", th->text, PK_AA_M);
    add_hit(bx0 - 4, by0 + 38, bx1 + 4, by0 + 76, ACT_MAP_ZOUT, 0);

    int ny = by0 + 80;
    if (allow_follow) {
        draw_pill(fb, bx0, ny, bx1, ny + 34, 8,
                  s_cam_follow ? th->amber : th->surface,
                  s_cam_follow ? th->amber : th->border,
                  is_zh() ? "跟随" : "FOL",
                  s_cam_follow ? pk_rgb565(12, 18, 28) : th->text, PK_AA_XS);
        add_hit(bx0 - 4, ny - 2, bx1 + 4, ny + 36, ACT_MAP_FOLLOW, 0);
        ny += 40;
    }

    draw_pill(fb, bx0, ny, bx1, ny + 34, 8,
              (s_cam_custom || s_cam_follow) ? th->accent_bg : th->surface,
              (s_cam_custom || s_cam_follow) ? th->accent : th->border,
              is_zh() ? "适配" : "FIT",
              (s_cam_custom || s_cam_follow) ? th->accent : th->muted, PK_AA_XS);
    add_hit(bx0 - 4, ny - 2, bx1 + 4, ny + 36, ACT_MAP_FIT, 0);

    /* Zoom badge bottom-right */
    char zb[12];
    snprintf(zb, sizeof(zb), "Z%d", zoom);
    draw_map_hud_tag(fb, th, bx0, y1 - 26, 44, zb, th->muted);
}

/* ── Shared Drawing Helpers: 2D Track, Dual Curves, Airspace, Scrub Bar ─ */
static void draw_single_2d_plot(uint16_t *fb, const pk_theme_t *th,
                                int x0, int y0, int x1, int y1, bool full,
                                int64_t now_ms)
{
    if (s_pt_count < 2) {
        pk_pfd_fill_round_rect(fb, x0, y0, x1, y1, 10, th->bg);
        pk_gfx_draw_round_rect_border(fb, x0, y0, x1, y1, 10, 1, th->border);
        const char *msg = is_zh()
            ? "当前会话无有效经纬度轨迹（可切到「空域」或点击「演示」）"
            : "No GPS/ADS-B track points (try AIRSPACE tab or DEMO)";
        fit_puts(fb, x0 + 16, (y0 + y1 - PK_AA_XS_H) / 2, (x1 - x0) - 32,
                 msg, th->muted, PK_AA_XS);
        return;
    }

    const int ci = (s_cursor < s_pt_count) ? s_cursor : (s_pt_count - 1);
    const int pad = full ? 52 : 24;
    const double auto_lat = ((double)s_min_lat + (double)s_max_lat) * 0.5e-7;
    const double auto_lon = ((double)s_min_lon + (double)s_max_lon) * 0.5e-7;
    const int auto_z = merc_fit_zoom(s_min_lat, s_max_lat, s_min_lon, s_max_lon,
                                     (x1 - x0) - 2 * pad, (y1 - y0) - 2 * pad);
    s_last_auto_lat = auto_lat;
    s_last_auto_lon = auto_lon;
    s_last_auto_zoom = auto_z;

    double clat = auto_lat, clon = auto_lon;
    int zoom = auto_z;
    if (full && s_cam_follow) {
        clat = (double)s_pts[ci].lat_e7 * 1e-7;
        clon = (double)s_pts[ci].lon_e7 * 1e-7;
        zoom = s_cam_custom ? s_cam_zoom : (auto_z < 12 ? 12 : auto_z);
    } else if (full && s_cam_custom) {
        clat = s_cam_lat;
        clon = s_cam_lon;
        zoom = s_cam_zoom;
    }

    merc_view_t mv;
    (void)draw_map_backdrop_clipped(fb, th, x0, y0, x1, y1, clat, clon, zoom, now_ms, &mv);
    draw_map_airports(fb, &mv, th);

    int prev_x = 0, prev_y = 0;
    for (int i = 0; i < s_pt_count; ++i) {
        int sx, sy;
        merc_to_screen(&mv, s_pts[i].lat_e7, s_pts[i].lon_e7, &sx, &sy);
        if (i > 0) {
            bool flown = (i <= ci);
            uint16_t lc = flown
                ? alt_ramp_color(s_pts[i].alt_ft, s_min_alt, s_max_alt,
                                 (s_pts[i].flags & 1u) != 0, th)
                : pk_rgb565(126, 142, 168);
            draw_line_clipped_aa(fb, (float)prev_x, (float)prev_y, (float)sx, (float)sy,
                                 flown ? (full ? 3.2f : 2.6f) : 1.3f, lc,
                                 mv.cx0, mv.cy0, mv.cx1, mv.cy1);
        }
        prev_x = sx;
        prev_y = sy;
    }

    /* Start (green), End (coral), Max Alt (amber), Playhead (REAL rotated airplane!) */
    int sx0, sy0, ex, ey, cx, cy;
    merc_to_screen(&mv, s_pts[0].lat_e7, s_pts[0].lon_e7, &sx0, &sy0);
    merc_to_screen(&mv, s_pts[s_pt_count - 1].lat_e7, s_pts[s_pt_count - 1].lon_e7, &ex, &ey);
    merc_to_screen(&mv, s_pts[ci].lat_e7, s_pts[ci].lon_e7, &cx, &cy);

    if (in_rect(sx0, sy0, mv.cx0 + 6, mv.cy0 + 6, mv.cx1 - 6, mv.cy1 - 6)) {
        pk_pfd_fill_round_rect(fb, sx0 - 5, sy0 - 5, sx0 + 5, sy0 + 5, 5, pk_rgb565(255, 255, 255));
        pk_pfd_fill_round_rect(fb, sx0 - 3, sy0 - 3, sx0 + 3, sy0 + 3, 3, th->green);
    }
    if (in_rect(ex, ey, mv.cx0 + 6, mv.cy0 + 6, mv.cx1 - 6, mv.cy1 - 6)) {
        pk_pfd_fill_round_rect(fb, ex - 5, ey - 5, ex + 5, ey + 5, 5, pk_rgb565(255, 255, 255));
        pk_pfd_fill_round_rect(fb, ex - 3, ey - 3, ex + 3, ey + 3, 3, th->red);
    }

    if (s_max_alt_idx > 0 && s_max_alt_idx < s_pt_count - 1) {
        int mx, my;
        merc_to_screen(&mv, s_pts[s_max_alt_idx].lat_e7, s_pts[s_max_alt_idx].lon_e7, &mx, &my);
        if (in_rect(mx, my, mv.cx0 + 6, mv.cy0 + 6, mv.cx1 - 6, mv.cy1 - 6)) {
            pk_pfd_fill_round_rect(fb, mx - 4, my - 4, mx + 4, my + 4, 4, th->amber);
            if (full) {
                char mb[20];
                snprintf(mb, sizeof(mb), "MAX %ldft", (long)s_max_alt);
                int lx = (mx + 84 < mv.cx1 - 56) ? (mx + 8) : (mx - 88);
                draw_map_hud_tag(fb, th, lx, my - 10, 82, mb, th->amber);
            }
        }
    }

    /* Real rotated anti-aliased aircraft icon pointing along flight track */
    if (in_rect(cx, cy, mv.cx0 + 12, mv.cy0 + 12, mv.cx1 - 12, mv.cy1 - 12)) {
        float hdg = 0.0f;
        if (ci > 0) {
            hdg = pk_tracks_bearing_deg(s_pts[ci - 1].lat_e7, s_pts[ci - 1].lon_e7,
                                        s_pts[ci].lat_e7, s_pts[ci].lon_e7);
        } else if (s_pt_count > 1) {
            hdg = pk_tracks_bearing_deg(s_pts[0].lat_e7, s_pts[0].lon_e7,
                                        s_pts[1].lat_e7, s_pts[1].lon_e7);
        } else if (s_pts[ci].track_deg10 > 0) {
            hdg = (float)s_pts[ci].track_deg10 * 0.1f;
        }
        const uint8_t *ac_bmp = pk_icon_bitmap
            + (size_t)PK_ICON_OWNSHIP * (((size_t)PK_ICON_W * PK_ICON_H + 1) / 2);
        /* Crisp dark outline halo behind aircraft for high daylight/night contrast */
        pk_aa_blit_4bpp_rot(fb, PK_DISPLAY_W, PK_DISPLAY_H, cx + 1, cy + 1,
                            ac_bmp, PK_ICON_W, PK_ICON_H, hdg, pk_rgb565(8, 12, 20));
        pk_aa_blit_4bpp_rot(fb, PK_DISPLAY_W, PK_DISPLAY_H, cx, cy,
                            ac_bmp, PK_ICON_W, PK_ICON_H, hdg,
                            s_track_is_own ? pk_rgb565(255, 255, 255) : th->accent);
    }

    /* Frame border over tiles */
    pk_gfx_draw_round_rect_border(fb, x0, y0, x1, y1, 10, 1, th->border);

    /* Top-left summary HUD tag (Route ICAO if known + NM + Duration) */
    char sum[96], dur_s[20];
    pk_tracks_format_duration(s_total_dur_s, dur_s, sizeof(dur_s));
    int nm10 = (s_total_nm > 9999.0) ? 99999 : (int)lround(s_total_nm * 10.0);
    if (nm10 < 0) nm10 = 0;
    if (s_route_label[0]) {
        snprintf(sum, sizeof(sum), "%s · %d.%dNM · %s",
                 s_route_label, nm10 / 10, nm10 % 10, dur_s);
    } else {
        snprintf(sum, sizeof(sum), "%s · %d.%dNM · %s",
                 s_track_source, nm10 / 10, nm10 % 10, dur_s);
    }
    draw_map_hud_tag(fb, th, x0 + 6, y0 + 6, (x1 - x0) - (full ? 68 : 44), sum, th->text);

    if (full) {
        char leg[48];
        snprintf(leg, sizeof(leg), "ALT %ld–%ldft · MAX %ukt",
                 (long)s_min_alt, (long)s_max_alt, (unsigned)s_max_gs);
        draw_map_hud_tag(fb, th, x0 + 6, y1 - 26, 260, leg, th->muted);
        draw_fullscreen_map_controls(fb, th, x1, y0, y1, zoom, true);
    } else {
        draw_expand_icon(fb, x1 - 29, y0 + 6, x1 - 6, y0 + 27, th->surface, th->border, th->accent);
        add_hit(x0, y0, x1, y1, ACT_ZOOM_TRACK, 0);
    }
}

static void draw_dual_curves(uint16_t *fb, const pk_theme_t *th,
                             int x0, int y0, int x1, int y1, bool full)
{
    pk_pfd_fill_round_rect(fb, x0, y0, x1, y1, 9, th->bg);
    pk_gfx_draw_round_rect_border(fb, x0, y0, x1, y1, 9, 1, th->border);

    if (s_pt_count < 2) return;

    const int ci = (s_cursor < s_pt_count) ? s_cursor : (s_pt_count - 1);
    const int gx0 = x0 + 10;
    const int gx1 = x1 - 10;
    const int gw = gx1 - gx0;
    const int ribbon_h = 6;
    const int gy0 = y0 + (full ? 26 : 18);
    const int gy1 = y1 - ribbon_h - 6;
    const int gh = gy1 - gy0;
    if (gw < 20 || gh < 20) return;

    /* Subtle horizontal mid grid */
    pk_pfd_fill_rect(fb, gx0, gy0 + gh / 2, gx1, gy0 + gh / 2 + 1, th->surface);

    int32_t alt_span = s_max_alt - s_min_alt;
    if (alt_span < 100) alt_span = 100;
    int32_t gs_max = (s_max_gs > 40) ? (int32_t)s_max_gs : 40;

    /* 1) Altitude filled curve (cyan/accent) + 2) Ground Speed curve (amber) */
    int apx = gx0, apy = gy1, spx = gx0, spy = gy1;
    for (int i = 0; i < s_pt_count; ++i) {
        int px = gx0 + (gw * i) / (s_pt_count - 1);
        int ay = gy1 - (int)(((int64_t)(s_pts[i].alt_ft - s_min_alt) * gh) / alt_span);
        int sy = gy1 - (int)(((int64_t)s_pts[i].gs_kt * gh) / gs_max);
        if (ay < gy0) ay = gy0;
        if (ay > gy1) ay = gy1;
        if (sy < gy0) sy = gy0;
        if (sy > gy1) sy = gy1;

        if (i > 0) {
            if (i <= ci) {
                int mid_x = (apx + px) / 2;
                int top_y = (apy < ay) ? apy : ay;
                pk_pfd_fill_rect(fb, apx, top_y, mid_x + 1, gy1, th->accent_bg);
                pk_pfd_fill_rect(fb, mid_x, top_y, px + 1, gy1, th->accent_bg);
            }
            /* Altitude line */
            pk_pfd_draw_line_aa(fb, (float)apx, (float)apy, (float)px, (float)ay,
                                (i <= ci) ? 2.1f : 1.2f,
                                (i <= ci) ? th->accent : th->border);
            /* Ground Speed line (amber) */
            pk_pfd_draw_line_aa(fb, (float)spx, (float)spy, (float)px, (float)sy,
                                (i <= ci) ? 1.8f : 1.0f,
                                (i <= ci) ? th->amber : pk_rgb565(92, 78, 46));
            /* Bottom flight-phase / ground-air ribbon */
            uint16_t pc = phase_color(s_pts[i].phase, (s_pts[i].flags & 1u) != 0, th);
            pk_pfd_fill_rect(fb, apx, gy1 + 3, px + 1, gy1 + 3 + ribbon_h, pc);
        }
        apx = px; apy = ay;
        spx = px; spy = sy;
    }

    /* Key Flight Moments markers on curve (T/O green, MAX amber, LDG coral) */
    const int m_idx[3] = { s_moments.idx_takeoff, s_moments.idx_max_alt, s_moments.idx_landing };
    const uint16_t m_col[3] = { th->green, th->amber, pk_rgb565(255, 112, 82) };
    const char *m_tag[3] = { "T/O", "MAX", "LDG" };
    for (int m = 0; m < 3; ++m) {
        if (m_idx[m] < 0 || m_idx[m] >= s_pt_count) continue;
        int mx = gx0 + (gw * m_idx[m]) / (s_pt_count - 1);
        for (int yy = gy0 + 2; yy < gy1; yy += 6) {
            pk_pfd_fill_rect(fb, mx, yy, mx + 1, (yy + 3 < gy1) ? (yy + 3) : gy1, m_col[m]);
        }
        if (full) {
            int tw = pk_aa_text_width(m_tag[m], PK_AA_XS);
            int tx = mx - tw / 2;
            if (tx < gx0) tx = gx0;
            if (tx + tw > gx1) tx = gx1 - tw;
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, tx, gy0 + 2, m_tag[m], m_col[m], PK_AA_XS);
        }
    }

    /* Playhead line & dots */
    int ph_x = gx0 + (gw * ci) / (s_pt_count - 1);
    int ph_ay = gy1 - (int)(((int64_t)(s_pts[ci].alt_ft - s_min_alt) * gh) / alt_span);
    int ph_sy = gy1 - (int)(((int64_t)s_pts[ci].gs_kt * gh) / gs_max);
    pk_pfd_fill_rect(fb, ph_x, gy0, ph_x + 1, gy1 + ribbon_h + 2, pk_rgb565(255, 255, 255));
    pk_pfd_fill_round_rect(fb, ph_x - 3, ph_ay - 3, ph_x + 3, ph_ay + 3, 3, th->accent);
    pk_pfd_fill_round_rect(fb, ph_x - 3, ph_sy - 3, ph_x + 3, ph_sy + 3, 3, th->amber);

    /* Legend & Axis Labels */
    char lbuf[40], rbuf[32];
    snprintf(lbuf, sizeof(lbuf), "%s %ld–%ldft", is_zh() ? "高度" : "ALT",
             (long)s_min_alt, (long)s_max_alt);
    snprintf(rbuf, sizeof(rbuf), "%s 0–%ldkt", is_zh() ? "地速" : "GS", (long)gs_max);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + 8, y0 + 2, lbuf, th->accent, PK_AA_XS);
    int rw = pk_aa_text_width(rbuf, PK_AA_XS);
    int rx = full ? (x1 - 10 - rw) : (x1 - 34 - rw);
    if (rx > x0 + 180) {
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx, y0 + 2, rbuf, th->amber, PK_AA_XS);
    }

    if (!full) {
        draw_expand_icon(fb, x1 - 28, y0 + 3, x1 - 5, y0 + 22, th->surface, th->border, th->accent);
        add_hit(x0, y0, x1, y1, ACT_ZOOM_CURVES, 0);
    }
}

/* Color-coded pilot telemetry bar with high-sink-rate & steep-bank alerts + key moment chips */
static void draw_pilot_telemetry_bar(uint16_t *fb, const pk_theme_t *th,
                                     int x0, int y, int x1, bool full)
{
    if (s_pt_count <= 0) return;
    const int ci = (s_cursor < s_pt_count) ? s_cursor : (s_pt_count - 1);
    const replay_pt_t *p = &s_pts[ci];
    const pk_aa_size_t sz = full ? PK_AA_S : PK_AA_XS;

    /* Right-aligned key-moment 1-tap jump chips (T/O, MAX, LDG) */
    int right_lim = x1;
    const int mids[3] = { s_moments.idx_landing, s_moments.idx_max_alt, s_moments.idx_takeoff };
    const char *mlbl[3] = { "LDG", "MAX", "T/O" };
    const uint16_t mcol[3] = { pk_rgb565(255, 112, 82), th->amber, th->green };
    const int ch = full ? 24 : 18;
    for (int m = 0; m < 3; ++m) {
        if (mids[m] < 0) continue;
        int cw = full ? 46 : 36;
        int bx1 = right_lim;
        int bx0 = bx1 - cw;
        if (bx0 < x0 + (full ? 420 : 300)) break;
        bool near = (abs(ci - mids[m]) <= 2);
        draw_pill(fb, bx0, y - 1, bx1, y - 1 + ch, 5,
                  near ? mcol[m] : th->surface2, mcol[m], mlbl[m],
                  near ? pk_rgb565(10, 16, 24) : mcol[m], PK_AA_XS);
        add_hit(bx0 - 2, y - 3, bx1 + 2, y + ch + 1, ACT_JUMP_MOMENT, mids[m]);
        right_lim = bx0 - 4;
    }

    int tx = x0;
    char seg[32];

    snprintf(seg, sizeof(seg), "ALT %ldft ", (long)p->alt_ft);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, tx, y, seg, th->text, sz);
    tx += pk_aa_text_width(seg, sz) + 4;

    if (tx + 50 < right_lim) {
        snprintf(seg, sizeof(seg), "GS %ukt ", (unsigned)p->gs_kt);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, tx, y, seg, th->amber, sz);
        tx += pk_aa_text_width(seg, sz) + 4;
    }

    if (tx + 56 < right_lim) {
        uint16_t vs_c = th->text;
        if (p->vs_fpm <= -1000)      vs_c = th->red;
        else if (p->vs_fpm <= -700)  vs_c = th->amber;
        else if (p->vs_fpm >= 300)   vs_c = th->green;
        snprintf(seg, sizeof(seg), full ? "VS %+dfpm " : "VS %+d ", (int)p->vs_fpm);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, tx, y, seg, vs_c, sz);
        tx += pk_aa_text_width(seg, sz) + 4;
    }

    if ((p->flags & 0x02u) && tx + 64 < right_lim) {
        int roll = p->roll_d10 / 10;
        int pitch = p->pitch_d10 / 10;
        uint16_t rc = (abs(roll) >= 35) ? th->red : ((abs(roll) >= 25) ? th->amber : th->muted);
        snprintf(seg, sizeof(seg), "R%+d° P%+d° ", roll, pitch);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, tx, y, seg, rc, sz);
        tx += pk_aa_text_width(seg, sz) + 4;
    }

    if (tx + 28 < right_lim) {
        fit_puts(fb, tx, y, right_lim - tx,
                 phase_short_label(p->phase, (p->flags & 1u) != 0),
                 phase_color(p->phase, (p->flags & 1u) != 0, th), sz);
    }
}

static void draw_airspace_plot(uint16_t *fb, const pk_theme_t *th,
                               int x0, int y0, int x1, int y1, bool full,
                               int64_t now_ms)
{
    if (s_air_ac_count == 0) {
        pk_pfd_fill_round_rect(fb, x0, y0, x1, y1, 10, th->bg);
        pk_gfx_draw_round_rect_border(fb, x0, y0, x1, y1, 10, 1, th->border);
        const char *msg = is_zh() ? "本会话无空域 ADS-B 目标记录" : "No airspace ADS-B targets in session";
        draw_centered(fb, (x0 + x1) / 2, (y0 + y1 - PK_AA_S_H) / 2, msg, th->muted, PK_AA_S);
        return;
    }

    const int pad = full ? 52 : 28;
    const double auto_lat = ((double)s_air_min_lat + (double)s_air_max_lat) * 0.5e-7;
    const double auto_lon = ((double)s_air_min_lon + (double)s_air_max_lon) * 0.5e-7;
    const int auto_z = merc_fit_zoom(s_air_min_lat, s_air_max_lat,
                                     s_air_min_lon, s_air_max_lon,
                                     (x1 - x0) - 2 * pad, (y1 - y0) - 2 * pad);
    s_last_auto_lat = auto_lat;
    s_last_auto_lon = auto_lon;
    s_last_auto_zoom = auto_z;

    const double clat = (full && s_cam_custom) ? s_cam_lat : auto_lat;
    const double clon = (full && s_cam_custom) ? s_cam_lon : auto_lon;
    const int zoom    = (full && s_cam_custom) ? s_cam_zoom : auto_z;

    merc_view_t mv;
    (void)draw_map_backdrop_clipped(fb, th, x0, y0, x1, y1, clat, clon, zoom, now_ms, &mv);
    draw_map_airports(fb, &mv, th);

    /* Register background zoom hit BEFORE aircraft hits so tapping an aircraft
     * drills directly into that aircraft, while tapping empty map opens fullscreen! */
    if (!full) {
        add_hit(x0, y0, x1, y1, ACT_ZOOM_AIRSPACE, 0);
    }

    int active_n = 0;
    for (int a = 0; a < s_air_ac_count; ++a) {
        const air_ac_t *aa = &s_air_ac[a];
        if (aa->count == 0) continue;

        /* Find latest sample <= s_air_cur_s */
        int last_k = -1;
        for (int k = 0; k < aa->count; ++k) {
            if (s_air_pts[a][k].rel_s <= s_air_cur_s) last_k = k;
            else break;
        }
        if (last_k < 0) continue;
        /* Fade out aircraft that vanished > 120s before current cursor */
        if (s_air_cur_s > s_air_pts[a][last_k].rel_s + 120u && last_k == aa->count - 1) {
            continue;
        }
        active_n++;

        const air_pt_t *cur = &s_air_pts[a][last_k];
        const bool gnd = (cur->flags & 1u) != 0;
        uint16_t col = aa->is_own ? th->amber
                     : (gnd ? th->green : (cur->alt_ft > 15000 ? pk_rgb565(255, 130, 70) : th->accent));

        /* Draw clipped trail up to last_k */
        int prev_x = 0, prev_y = 0;
        int start_k = (last_k > 24) ? (last_k - 24) : 0;
        for (int k = start_k; k <= last_k; ++k) {
            int sx, sy;
            merc_to_screen(&mv, s_air_pts[a][k].lat_e7, s_air_pts[a][k].lon_e7, &sx, &sy);
            if (k > start_k) {
                draw_line_clipped_aa(fb, (float)prev_x, (float)prev_y, (float)sx, (float)sy,
                                     aa->is_own ? 2.8f : 2.0f, col,
                                     mv.cx0, mv.cy0, mv.cx1, mv.cy1);
            }
            prev_x = sx;
            prev_y = sy;
        }

        /* Draw rotated aircraft silhouette + tappable callsign badge */
        if (in_rect(prev_x, prev_y, mv.cx0 + 10, mv.cy0 + 10, mv.cx1 - 10, mv.cy1 - 10)) {
            float hdg = 0.0f;
            if (last_k > 0) {
                hdg = pk_tracks_bearing_deg(s_air_pts[a][last_k - 1].lat_e7,
                                            s_air_pts[a][last_k - 1].lon_e7,
                                            cur->lat_e7, cur->lon_e7);
            } else if (aa->count > 1) {
                hdg = pk_tracks_bearing_deg(s_air_pts[a][0].lat_e7, s_air_pts[a][0].lon_e7,
                                            s_air_pts[a][1].lat_e7, s_air_pts[a][1].lon_e7);
            }
            draw_rot_airspace_plane(fb, prev_x, prev_y, hdg, col, aa->is_own);

            int lw = pk_aa_text_width(aa->label, PK_AA_XS) + 8;
            int lx = prev_x + 10;
            int ly = prev_y - 10;
            const int rlim = full ? (mv.cx1 - 56) : (mv.cx1 - 4);
            if (lx + lw > rlim) lx = prev_x - lw - 8;
            if (lx < mv.cx0 + 4) lx = mv.cx0 + 4;
            if (ly < mv.cy0 + 28) ly = mv.cy0 + 28;
            if (ly > mv.cy1 - 22) ly = mv.cy1 - 22;
            pk_pfd_fill_round_rect(fb, lx, ly, lx + lw, ly + 17, 5, th->surface);
            pk_gfx_draw_round_rect_border(fb, lx, ly, lx + lw, ly + 17, 5, 1,
                                          aa->is_own ? th->amber : th->border);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, lx + 4, ly + 1, aa->label,
                       aa->is_own ? th->amber : th->text, PK_AA_XS);

            /* Tap aircraft icon OR its callsign pill -> drill directly into its replay! */
            add_hit(prev_x - 14, prev_y - 14, prev_x + 14, prev_y + 14,
                    ACT_AIR_TAP_AC, aa->idx_tbl_pos);
            add_hit(lx - 2, ly - 2, lx + lw + 2, ly + 19,
                    ACT_AIR_TAP_AC, aa->idx_tbl_pos);
        }
    }

    pk_gfx_draw_round_rect_border(fb, x0, y0, x1, y1, 10, 1, th->border);

    char hdr[64], tcur[20], tdur[20];
    pk_tracks_format_duration(s_air_cur_s, tcur, sizeof(tcur));
    pk_tracks_format_duration(s_air_dur_s, tdur, sizeof(tdur));
    snprintf(hdr, sizeof(hdr), "T+%s / %s · %d/%u",
             tcur, tdur, active_n, (unsigned)s_idx_tbl.count);
    draw_map_hud_tag(fb, th, x0 + 6, y0 + 6, (x1 - x0) - (full ? 68 : 44), hdr, th->text);
    if (full) {
        draw_map_hud_tag(fb, th, x0 + 6, y1 - 26, 240,
                         is_zh() ? "点击任意飞机查看单机曲线" : "Tap any aircraft for profile",
                         th->muted);
        draw_fullscreen_map_controls(fb, th, x1, y0, y1, zoom, false);
    } else {
        draw_expand_icon(fb, x1 - 29, y0 + 6, x1 - 6, y0 + 27, th->surface, th->border, th->accent);
        add_hit(x1 - 34, y0 + 2, x1 - 2, y0 + 32, ACT_ZOOM_AIRSPACE, 0);
    }
}

static void draw_scrub_bar(uint16_t *fb, const pk_theme_t *th,
                           int x0, int y0, int x1, int y1,
                           uint32_t cur_s, uint32_t total_s, int64_t base_wall_ms)
{
    float frac = (total_s > 0) ? ((float)cur_s / (float)total_s) : 0.0f;
    if (frac < 0.0f) frac = 0.0f;
    if (frac > 1.0f) frac = 1.0f;

    char l_lbl[16], r_lbl[16];
    if (base_wall_ms >= 1577836800000LL) {
        pk_tracks_format_clock_hm(base_wall_ms + (int64_t)cur_s * 1000LL, l_lbl, sizeof(l_lbl));
    } else {
        pk_tracks_format_mmss(cur_s, l_lbl, sizeof(l_lbl));
    }
    pk_tracks_format_mmss(total_s, r_lbl, sizeof(r_lbl));

    const int lw = pk_aa_text_width(l_lbl, PK_AA_XS);
    const int rw = pk_aa_text_width(r_lbl, PK_AA_XS);
    const int cy = (y0 + y1) / 2;
    const int ty = cy - PK_AA_XS_H / 2;

    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0, ty, l_lbl, th->text, PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x1 - rw, ty, r_lbl, th->muted, PK_AA_XS);

    const int bx0 = x0 + lw + 10;
    const int bx1 = x1 - rw - 10;
    if (bx1 - bx0 < 40) return;

    pk_pfd_fill_round_rect(fb, bx0, cy - 5, bx1, cy + 5, 5, th->surface2);
    int fw = (int)((float)(bx1 - bx0) * frac);
    if (fw > 4) {
        pk_pfd_fill_round_rect(fb, bx0, cy - 5, bx0 + fw, cy + 5, 5, th->accent);
    }
    int kx = bx0 + fw;
    if (kx < bx0 + 9) kx = bx0 + 9;
    if (kx > bx1 - 9) kx = bx1 - 9;
    pk_pfd_fill_round_rect(fb, kx - 9, cy - 9, kx + 9, cy + 9, 9, pk_rgb565(255, 255, 255));
    pk_pfd_fill_round_rect(fb, kx - 5, cy - 5, kx + 5, cy + 5, 5, th->accent);

    s_scrub_x0 = bx0;
    s_scrub_x1 = bx1;
    add_hit(bx0 - 6, y0 - 4, bx1 + 6, y1 + 4, ACT_SCRUB_BAR, 0);
}

static void draw_kpi_card(uint16_t *fb, const pk_theme_t *th,
                          int x0, int y0, int x1, int y1,
                          const char *label, const char *val, uint16_t val_col,
                          const char *sub, bool with_plane_icon)
{
    pk_pfd_fill_round_rect(fb, x0, y0, x1, y1, 9, th->surface2);
    pk_gfx_draw_round_rect_border(fb, x0, y0, x1, y1, 9, 1, th->border);
    fit_puts(fb, x0 + 9, y0 + 5, (x1 - x0) - 16, label, th->muted, PK_AA_XS);
    int vx = x0 + 9;
    if (with_plane_icon) {
        draw_mini_plane(fb, vx + 6, y0 + 34, val_col);
        vx += 18;
    }
    fit_puts(fb, vx, y0 + 23, (x1 - 8) - vx, val, val_col, PK_AA_S);
    if (sub && sub[0]) {
        fit_puts(fb, x0 + 9, y1 - PK_AA_XS_H - 3, (x1 - x0) - 16, sub, th->muted, PK_AA_XS);
    }
}

static void draw_overview_tab(uint16_t *fb, const pk_theme_t *th,
                              int rx0, int rx1)
{
    const bool zh = is_zh();
    const sess_entry_t *se = (!s_demo_active && s_sess_sel >= 0 && s_sess_sel < s_sess_count)
                                 ? &s_sessions[s_sess_sel] : NULL;

    /* Resolve session start/end wall timestamps & total duration */
    int64_t wall0 = 0, wall1 = 0;
    uint32_t dur_s = 0;
    if (s_demo_active) {
        wall0 = s_start_ts_ms;
        wall1 = s_end_ts_ms;
        dur_s = s_total_dur_s;
    } else if (se) {
        dur_s = se->meta.duration_s;
        if (s_total_dur_s > dur_s) dur_s = s_total_dur_s;
        if (s_air_dur_s > dur_s)   dur_s = s_air_dur_s;
        wall0 = se->meta.wall_ts_ms;
        if (wall0 < 1577836800000LL && s_start_ts_ms >= 1577836800000LL) wall0 = s_start_ts_ms;
        if (wall0 >= 1577836800000LL) wall1 = wall0 + (int64_t)dur_s * 1000LL;
    }
    const bool has_own = (s_pt_count >= 2);
    const bool has_air = (s_idx_tbl.count > 0);
    const bool is_empty = (!has_own && !has_air);

    /* ── 1) Hero Time & Duration Card (y = 100..176) ─────────────────── */
    uint16_t arc = is_empty ? th->muted : (has_own ? th->green : th->accent);
    if (se && se->is_live) arc = th->red;
    pk_gfx_draw_accent_card(fb, rx0, 100, rx1, 176, 10, 5, arc, th->surface2, th->border);

    /* Right side: big bold Total Duration + Airborne time */
    char dur_big[24];
    pk_tracks_format_duration(dur_s, dur_big, sizeof(dur_big));
    int dw = pk_aa_text_width(dur_big, PK_AA_M);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx1 - 12 - dw, 109, dur_big,
               is_empty ? th->muted : th->accent, PK_AA_M);

    char sub_dur[32];
    if (s_airborne_s > 0) {
        char ab[16];
        pk_tracks_format_duration(s_airborne_s, ab, sizeof(ab));
        snprintf(sub_dur, sizeof(sub_dur), zh ? "空中 %s" : "AIR %s", ab);
    } else {
        snprintf(sub_dur, sizeof(sub_dur), "%s", zh ? "总持续时长" : "DURATION");
    }
    int sdw = pk_aa_text_width(sub_dur, PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx1 - 12 - sdw, 145, sub_dur, th->muted, PK_AA_XS);

    /* Left side: Route / Title + Callsign badge + Start->End UTC clock range */
    const int left_lim = rx1 - 24 - (dw > sdw ? dw : sdw);
    char htitle[40];
    if (s_route_label[0]) {
        snprintf(htitle, sizeof(htitle), "%s", s_route_label);
    } else if (se && se->area_icao[0]) {
        snprintf(htitle, sizeof(htitle), "%s %s", se->area_icao, zh ? "空域" : "AREA");
    } else if (se) {
        snprintf(htitle, sizeof(htitle), "%s #%s", zh ? "会话" : "SESSION", se->dir_name);
    } else {
        snprintf(htitle, sizeof(htitle), "%s", s_track_title);
    }
    int htw = pk_aa_text_width(htitle, PK_AA_M);
    fit_puts(fb, rx0 + 14, 108, left_lim - (rx0 + 14), htitle, th->text, PK_AA_M);
    if (rx0 + 14 + htw + 70 < left_lim && s_track_title[0]) {
        int bx = rx0 + 14 + htw + 8;
        const char *tag = (se && se->is_live) ? "REC" : s_track_title;
        uint16_t tcol = (se && se->is_live) ? th->red : th->green;
        int tw = pk_aa_text_width(tag, PK_AA_XS) + 12;
        if (bx + tw <= left_lim) {
            draw_pill(fb, bx, 111, bx + tw, 132, 6, th->surface, tcol, tag, tcol, PK_AA_XS);
        }
    }

    char time_span[56];
    if (wall0 >= 1577836800000LL) {
        char d_s[20], hm1[12];
        pk_tracks_format_wall_utc(wall0, d_s, sizeof(d_s));
        pk_tracks_format_clock_hm(wall1, hm1, sizeof(hm1));
        snprintf(time_span, sizeof(time_span), "%s  ->  %s", d_s, hm1);
    } else if (dur_s > 0) {
        char e_s[16];
        pk_tracks_format_mmss(dur_s, e_s, sizeof(e_s));
        snprintf(time_span, sizeof(time_span), zh ? "未校时 · T+00:00 -> T+%s" : "Unsynced · 00:00 -> %s", e_s);
    } else {
        snprintf(time_span, sizeof(time_span), "%s", zh ? "本会话无有效起止轨迹时间" : "No valid track timestamps");
    }
    fit_puts(fb, rx0 + 14, 145, left_lim - (rx0 + 14), time_span, th->muted, PK_AA_XS);

    /* ── 2) 6-KPI Debrief Grid (y = 184..318, 2 rows x 3 cards) ─────── */
    const int gap = 8;
    const int cw = ((rx1 - rx0) - 2 * gap) / 3;
    const int ch = 63;
    int kx[3] = { rx0, rx0 + cw + gap, rx0 + 2 * (cw + gap) };

    char v1[24], v2[24], s2[24], v3[24], s3[24];
    char v4[28], v5[24], v6[16], s6[24];

    if (has_own) {
        int nm10 = (s_total_nm > 9999.0) ? 99999 : (int)lround(s_total_nm * 10.0);
        snprintf(v1, sizeof(v1), "%d.%d NM", nm10 / 10, nm10 % 10);
        snprintf(v2, sizeof(v2), "%ld ft", (long)s_max_alt);
        snprintf(s2, sizeof(s2), "MIN %ld ft", (long)s_min_alt);
        snprintf(v3, sizeof(v3), "%u kt", (unsigned)s_max_gs);
        snprintf(s3, sizeof(s3), "AVG %u kt", (unsigned)s_avg_gs);
        snprintf(v4, sizeof(v4), "+%d / %d", (int)s_max_climb_fpm, (int)s_max_sink_fpm);
        if (s_have_imu) snprintf(v5, sizeof(v5), "+/- %d deg", s_max_bank_deg);
        else            snprintf(v5, sizeof(v5), "--");
    } else {
        snprintf(v1, sizeof(v1), "--");
        snprintf(v2, sizeof(v2), "--");
        s2[0] = '\0';
        snprintf(v3, sizeof(v3), "--");
        s3[0] = '\0';
        snprintf(v4, sizeof(v4), "--");
        snprintf(v5, sizeof(v5), "--");
    }
    snprintf(v6, sizeof(v6), "%u", (unsigned)s_idx_tbl.count);
    snprintf(s6, sizeof(s6), "%s", has_air ? (zh ? "点击查看架次" : "Tap for list")
                                           : (zh ? "空域无目标" : "No traffic"));

    uint16_t vs_col = (s_max_sink_fpm <= -1000) ? th->red
                    : (s_max_sink_fpm <= -700 ? th->amber : (has_own ? th->text : th->muted));
    uint16_t bk_col = (s_have_imu && s_max_bank_deg >= 35) ? th->red
                    : ((s_have_imu && s_max_bank_deg >= 25) ? th->amber
                       : (s_have_imu ? th->text : th->muted));

    draw_kpi_card(fb, th, kx[0], 184, kx[0] + cw, 184 + ch,
                  zh ? "总航程" : "DISTANCE", v1, has_own ? th->accent : th->muted,
                  has_own ? (zh ? "轨迹累计" : "Track total") : "", false);
    draw_kpi_card(fb, th, kx[1], 184, kx[1] + cw, 184 + ch,
                  zh ? "最高高度" : "MAX ALT", v2, has_own ? th->text : th->muted, s2, false);
    draw_kpi_card(fb, th, kx[2], 184, rx1, 184 + ch,
                  zh ? "最大地速" : "MAX GS", v3, has_own ? th->amber : th->muted, s3, false);

    draw_kpi_card(fb, th, kx[0], 255, kx[0] + cw, 255 + ch,
                  zh ? "垂速极值 (fpm)" : "MAX VS (fpm)", v4, vs_col,
                  has_own ? (zh ? "爬升 / 下降" : "Climb / Sink") : "", false);
    draw_kpi_card(fb, th, kx[1], 255, kx[1] + cw, 255 + ch,
                  zh ? "最大坡度" : "MAX BANK", v5, bk_col,
                  s_have_imu ? "IMU" : "", false);
    draw_kpi_card(fb, th, kx[2], 255, rx1, 255 + ch,
                  zh ? "空域架次" : "TRAFFIC", v6, has_air ? th->accent : th->muted, s6, true);
    if (has_air) {
        add_hit(kx[2], 255, rx1, 255 + ch, ACT_TAB_AIRCRAFT, 0);
    }

    /* ── 3) Flight Phase / Airspace Timeline Bar (y = 326..398) ──────── */
    pk_pfd_fill_round_rect(fb, rx0, 326, rx1, 398, 9, th->surface2);
    pk_gfx_draw_round_rect_border(fb, rx0, 326, rx1, 398, 9, 1, th->border);
    fit_puts(fb, rx0 + 10, 332, 240,
             has_own ? (zh ? "飞行阶段时间分布" : "FLIGHT PHASE BREAKDOWN")
                     : (zh ? "空域录制概览" : "AIRSPACE RECORDING SPAN"),
             th->text, PK_AA_XS);

    const int bx0 = rx0 + 10, bx1 = rx1 - 10, by0 = 356, by1 = 370;
    pk_pfd_fill_round_rect(fb, bx0, by0, bx1, by1, 5, th->bg);

    if (has_own && s_total_dur_s > 0) {
        char ag[40], as[16], gs[16];
        pk_tracks_format_duration(s_airborne_s, as, sizeof(as));
        pk_tracks_format_duration(s_ground_s, gs, sizeof(gs));
        snprintf(ag, sizeof(ag), zh ? "空中 %s · 地面 %s" : "AIR %s · GND %s", as, gs);
        int agw = pk_aa_text_width(ag, PK_AA_XS);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx1 - 10 - agw, 332, ag, th->muted, PK_AA_XS);

        const uint8_t order[5] = {
            PK_PHASE_GROUND_STOPPED, PK_PHASE_TAXI, PK_PHASE_TAKEOFF_ROLL,
            PK_PHASE_AIRBORNE, PK_PHASE_LANDING_ROLLOUT
        };
        uint32_t sum_ph = 0;
        for (int k = 0; k < 5; ++k) sum_ph += s_phase_s[order[k]];
        int cur_x = bx0;
        const int bw = bx1 - bx0;
        if (sum_ph > 0) {
            for (int k = 0; k < 5; ++k) {
                uint32_t ps = s_phase_s[order[k]];
                if (ps == 0) continue;
                int seg_w = (int)(((uint64_t)bw * ps) / sum_ph);
                if (seg_w < 3) seg_w = 3;
                int nx = cur_x + seg_w;
                if (nx > bx1) nx = bx1;
                pk_pfd_fill_rect(fb, cur_x, by0 + 1, nx, by1 - 1,
                                 phase_color(order[k], order[k] <= PK_PHASE_TAXI, th));
                cur_x = nx;
            }
        } else {
            /* Fallback when phase == UNKNOWN (e.g. ADS-B bound aircraft): air vs ground */
            int air_w = (int)(((uint64_t)bw * s_airborne_s) / s_total_dur_s);
            if (air_w > 0) pk_pfd_fill_rect(fb, bx0, by0 + 1, bx0 + air_w, by1 - 1, th->accent);
            if (air_w < bw) pk_pfd_fill_rect(fb, bx0 + air_w, by0 + 1, bx1, by1 - 1, th->green);
        }

        /* Compact phase legend */
        int lx = bx0;
        for (int k = 0; k < 5; ++k) {
            uint32_t ps = s_phase_s[order[k]];
            if (ps == 0) continue;
            char ds[14], item[28];
            pk_tracks_format_duration(ps, ds, sizeof(ds));
            snprintf(item, sizeof(item), "%s %s", phase_short_label(order[k], false), ds);
            int iw = pk_aa_text_width(item, PK_AA_XS) + 14;
            if (lx + iw > bx1) break;
            pk_pfd_fill_round_rect(fb, lx, 379, lx + 7, 386, 3,
                                   phase_color(order[k], order[k] <= PK_PHASE_TAXI, th));
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, lx + 10, 375, item, th->muted, PK_AA_XS);
            lx += iw + 6;
        }
    } else if (has_air) {
        pk_pfd_fill_round_rect(fb, bx0 + 1, by0 + 1, bx1 - 1, by1 - 1, 4, th->accent);
        char am[64];
        snprintf(am, sizeof(am),
                 zh ? "纯空域录制 · 共记录 %u 架次，点下方「空域回放」观看多机动态"
                    : "Airspace session · %u aircraft captured, tap AIRSPACE to replay",
                 (unsigned)s_idx_tbl.count);
        fit_puts(fb, bx0, 375, bx1 - bx0, am, th->muted, PK_AA_XS);
    } else {
        fit_puts(fb, bx0, 375, bx1 - bx0,
                 zh ? "空会话（无 GPS 本机轨迹且无 ADS-B 空域记录）"
                    : "Empty session (no ownship GPS track or ADS-B traffic)",
                 th->muted, PK_AA_XS);
    }

    /* ── 4) Quick Launch Action Row (y = 408..460) ──────────────────── */
    const int bw3 = ((rx1 - rx0) - 2 * gap) / 3;
    draw_pill(fb, kx[0], 408, kx[0] + bw3, 460, 9,
              has_own ? th->green_bg : th->surface2,
              has_own ? th->green    : th->border,
              zh ? "播放本机" : "REPLAY OWN",
              has_own ? th->green    : th->muted, PK_AA_S);
    if (has_own) add_hit(kx[0], 406, kx[0] + bw3, 462, ACT_OV_PLAY_OWN, 0);

    draw_pill(fb, kx[1], 408, kx[1] + bw3, 460, 9,
              has_air ? th->accent_bg : th->surface2,
              has_air ? th->accent    : th->border,
              zh ? "空域回放" : "AIRSPACE",
              has_air ? th->accent    : th->muted, PK_AA_S);
    if (has_air) add_hit(kx[1], 406, kx[1] + bw3, 462, ACT_TAB_AIRSPACE, 0);

    const bool can_map = (has_own || has_air);
    draw_pill(fb, kx[2], 408, rx1, 460, 9,
              can_map ? th->accent : th->surface2,
              can_map ? th->accent : th->border,
              zh ? "全屏地图" : "FULL MAP",
              can_map ? pk_rgb565(255, 255, 255) : th->muted, PK_AA_S);
    if (can_map) {
        add_hit(kx[2], 406, rx1, 462, has_own ? ACT_ZOOM_TRACK : ACT_ZOOM_AIRSPACE, 0);
    }
}

static void draw_transport_row(uint16_t *fb, const pk_theme_t *th,
                               int x0, int y0, int x1, int y1,
                               hit_act_t right_act, const char *right_lbl,
                               bool right_enabled, bool right_green)
{
    const bool zh = is_zh();
    const int gap = 8;
    const int play_w = 122;
    const int spd_w  = 92;
    const int rst_w  = 78;
    int cx = x0;

    draw_pill(fb, cx, y0, cx + play_w, y1, 9,
              s_playing ? th->accent : th->accent_bg, th->accent,
              s_playing ? (zh ? "暂停" : "PAUSE") : (zh ? "播放" : "PLAY"),
              s_playing ? pk_rgb565(255, 255, 255) : th->accent, PK_AA_S);
    add_hit(cx, y0, cx + play_w, y1, ACT_PLAY_PAUSE, 0);
    cx += play_w + gap;

    char sp[20];
    snprintf(sp, sizeof(sp), "%s %dx", zh ? "倍速" : "SPD", s_speed);
    draw_pill(fb, cx, y0, cx + spd_w, y1, 9, th->surface2, th->border, sp, th->text, PK_AA_XS);
    add_hit(cx, y0, cx + spd_w, y1, ACT_SPEED, 0);
    cx += spd_w + gap;

    draw_pill(fb, cx, y0, cx + rst_w, y1, 9, th->surface2, th->border,
              zh ? "重播" : "RESET", th->text, PK_AA_XS);
    add_hit(cx, y0, cx + rst_w, y1, ACT_RESTART, 0);
    cx += rst_w + gap;

    if (right_act != ACT_NONE && right_lbl && x1 - cx >= 84) {
        uint16_t bg  = !right_enabled ? th->surface2 : (right_green ? th->green_bg : th->accent_bg);
        uint16_t bdr = !right_enabled ? th->border   : (right_green ? th->green    : th->accent);
        uint16_t fg  = !right_enabled ? th->muted    : (right_green ? th->green    : th->accent);
        draw_pill(fb, cx, y0, x1, y1, 9, bg, bdr, right_lbl, fg, PK_AA_S);
        if (right_enabled) add_hit(cx, y0, x1, y1, right_act, 0);
    }
}

/* ── Main Render ──────────────────────────────────────────────────────── */
static bool session_passes_filter(const sess_entry_t *se)
{
    if (s_filter == FLT_ALL) return true;
    if (s_filter == FLT_OWN) {
        return se->kind == PK_TRK_KIND_BOUND || se->kind == PK_TRK_KIND_OWN;
    }
    return se->kind == PK_TRK_KIND_AIRSPACE || se->ac_count > 0 || se->meta.traffic_pos > 0;
}

static void advance_playback(int64_t now_ms)
{
    if (!s_playing) return;
    int64_t step_ms = (s_speed == 16) ? 35 : (s_speed == 4 ? 100 : 280);
    if (now_ms - s_last_step_ms < step_ms) return;
    s_last_step_ms = now_ms;

    if (s_rtab == RTAB_AIRSPACE || s_zoom == ZOOM_AIRSPACE) {
        if (s_air_dur_s > 0) {
            uint32_t inc = (s_speed == 16) ? 16u : (s_speed == 4 ? 5u : 2u);
            s_air_cur_s += inc;
            if (s_air_cur_s >= s_air_dur_s) {
                s_air_cur_s = s_air_dur_s;
                s_playing = false;
            }
        } else {
            s_playing = false;
        }
    } else if (s_pt_count > 1) {
        s_cursor++;
        if (s_cursor >= s_pt_count) {
            s_cursor = s_pt_count - 1;
            s_playing = false;
        }
    } else {
        s_playing = false;
    }
}

static void render_fullscreen_zoom(uint16_t *fb, const pk_theme_t *th, int64_t now_ms)
{
    const bool zh = is_zh();
    pk_pfd_fill_rect(fb, 0, TRK_TOP, PK_DISPLAY_W, PK_DISPLAY_H, th->bg);

    /* Header bar inside zoom (y = 52..88) with prominent high-contrast Exit pill */
    char ztitle[64];
    if (s_zoom == ZOOM_TRACK_2D) {
        snprintf(ztitle, sizeof(ztitle), "%s · %s", s_track_title,
                 zh ? "全屏地图回放" : "FULLSCREEN MAP REPLAY");
    } else if (s_zoom == ZOOM_CURVES) {
        snprintf(ztitle, sizeof(ztitle), "%s · %s", s_track_title,
                 zh ? "高度 / 地速剖面全屏" : "ALT / SPEED PROFILE");
    } else {
        snprintf(ztitle, sizeof(ztitle), "%s", zh ? "空域多机全屏地图回放" : "AIRSPACE MAP REPLAY");
    }
    fit_puts(fb, 14, 59, 636, ztitle, th->text, PK_AA_S);

    /* Prominent coral-red Exit Fullscreen button (also works via topbar < BACK) */
    const int ex0 = 662, ey0 = 52, ex1 = 790, ey1 = 86;
    pk_pfd_fill_round_rect(fb, ex0, ey0, ex1, ey1, 9, th->red_bg);
    pk_gfx_draw_round_rect_border(fb, ex0, ey0, ex1, ey1, 9, 2, th->red);
    draw_centered(fb, (ex0 + ex1) / 2, ey0 + (ey1 - ey0 - PK_AA_S_H) / 2,
                  zh ? "X 退出全屏" : "X EXIT", th->red, PK_AA_S);
    add_hit(ex0 - 6, ey0 - 4, ex1 + 4, ey1 + 4, ACT_ZOOM_CLOSE, 0);

    const int64_t own_wall = (s_start_ts_ms >= 1577836800000LL) ? s_start_ts_ms
        : ((!s_demo_active && s_sess_sel >= 0 && s_sess_sel < s_sess_count)
               ? s_sessions[s_sess_sel].meta.wall_ts_ms : 0);
    const uint32_t own_cur_s = (s_pt_count > 0)
        ? s_pts[(s_cursor < s_pt_count) ? s_cursor : (s_pt_count - 1)].rel_s : 0u;

    if (s_zoom == ZOOM_TRACK_2D) {
        draw_single_2d_plot(fb, th, 12, 92, 788, 368, true, now_ms);
        draw_scrub_bar(fb, th, 14, 376, 786, 406, own_cur_s, s_total_dur_s, own_wall);
        draw_transport_row(fb, th, 14, 414, 786, 468,
                           ACT_ZOOM_CURVES, zh ? "查看双曲线" : "ALT/GS CURVES",
                           s_pt_count >= 2, false);
    } else if (s_zoom == ZOOM_CURVES) {
        draw_dual_curves(fb, th, 12, 92, 788, 336, true);
        draw_pilot_telemetry_bar(fb, th, 16, 344, 784, true);
        draw_scrub_bar(fb, th, 14, 376, 786, 406, own_cur_s, s_total_dur_s, own_wall);
        draw_transport_row(fb, th, 14, 414, 786, 468,
                           ACT_ZOOM_TRACK, zh ? "切换全屏地图" : "FULLSCREEN MAP",
                           s_pt_count >= 2, true);
    } else {
        draw_airspace_plot(fb, th, 12, 92, 788, 368, true, now_ms);
        draw_scrub_bar(fb, th, 14, 376, 786, 406, s_air_cur_s, s_air_dur_s, own_wall);
        char ac_lbl[28];
        snprintf(ac_lbl, sizeof(ac_lbl), zh ? "查看架次 (%u)" : "AIRCRAFT (%u)",
                 (unsigned)s_idx_tbl.count);
        draw_transport_row(fb, th, 14, 414, 786, 468,
                           ACT_TAB_AIRCRAFT, ac_lbl, s_idx_tbl.count > 0, false);
    }
}

void pk_tracks_v5_on_enter(void)
{
    s_zoom = ZOOM_NONE;
    s_cam_custom = false;
    s_cam_follow = false;
    s_touch_down = false;
    s_touch_moved = false;
    s_drag = DRAG_NONE;
    scan_sessions(false);
}

bool pk_tracks_v5_is_animating(void)
{
    if (s_drag == DRAG_SCRUB) return true;
    if (s_map_tiles_pending && pk_tile_loader_pending() > 0) return true;
    if (s_map_tiles_pending && pk_tile_loader_pending() == 0) {
        s_map_tiles_pending = false;
        return true; /* one final repaint after last tile lands in cache */
    }
    if (!s_playing) return false;
    if (s_rtab == RTAB_AIRSPACE || s_zoom == ZOOM_AIRSPACE) return s_air_dur_s > 0;
    return s_pt_count > 1;
}

bool pk_tracks_v5_handle_back(void)
{
    s_touch_down = false;
    s_touch_moved = false;
    s_drag = DRAG_NONE;
    if (s_zoom != ZOOM_NONE) {
        s_zoom = ZOOM_NONE;
        s_cam_custom = false;
        s_cam_follow = false;
        return true;
    }
    if (s_drill_active) {
        s_drill_active = false;
        s_rtab = s_drill_from_tab;
        s_playing = false;
        return true;
    }
    return false;
}

void pk_tracks_v5_render(uint16_t *fb, int64_t now_ms)
{
    s_nhits = 0;
    const pk_theme_t th = pk_ui_theme_current();
    const bool zh = is_zh();

    advance_playback(now_ms);

    if (s_zoom != ZOOM_NONE) {
        render_fullscreen_zoom(fb, &th, now_ms);
        return;
    }

    pk_pfd_fill_rect(fb, 0, TRK_TOP, PK_DISPLAY_W, PK_DISPLAY_H, th.bg);

    /* ── Left Pane: Session Catalog ─────────────────────────────────── */
    pk_pfd_fill_round_rect(fb, LEFT_X0, LEFT_Y0, LEFT_X1, LEFT_Y1, 12, th.surface);
    pk_gfx_draw_round_rect_border(fb, LEFT_X0, LEFT_Y0, LEFT_X1, LEFT_Y1, 12, 1, th.border);

    /* Filter pills: ALL / OWN / AIR */
    const int fx0 = LEFT_X0 + 8;
    const int fw = (LEFT_X1 - LEFT_X0 - 16 - 8) / 3;
    const char *flbl[3] = { zh ? "全部" : "ALL", zh ? "本机" : "OWN", zh ? "空域" : "AIR" };
    const hit_act_t fact[3] = { ACT_FLT_ALL, ACT_FLT_OWN, ACT_FLT_AIR };
    for (int i = 0; i < 3; ++i) {
        int bx0 = fx0 + i * (fw + 4);
        bool on = ((int)s_filter == i);
        draw_pill(fb, bx0, LEFT_Y0 + 6, bx0 + fw, LEFT_Y0 + 32, 8,
                  on ? th.accent_bg : th.surface2, on ? th.accent : th.border,
                  flbl[i], on ? th.accent : th.muted, PK_AA_XS);
        add_hit(bx0, LEFT_Y0 + 4, bx0 + fw, LEFT_Y0 + 34, fact[i], i);
    }

    /* Count filtered sessions and clamp scroll */
    int vis_idx[MAX_SESSIONS];
    int vis_n = 0;
    for (int i = 0; i < s_sess_count; ++i) {
        if (session_passes_filter(&s_sessions[i])) vis_idx[vis_n++] = i;
    }
    const int list_h = SESS_LIST_Y1 - SESS_LIST_Y0;
    const int total_h = vis_n * (SESS_ROW_H + SESS_ROW_GAP);
    int max_scroll = total_h - list_h;
    if (max_scroll < 0) max_scroll = 0;
    if (s_sess_scroll < 0) s_sess_scroll = 0;
    if (s_sess_scroll > max_scroll) s_sess_scroll = max_scroll;

    if (vis_n == 0) {
        const char *em = pk_sdcard_is_mounted()
            ? (zh ? "暂无匹配会话" : "No sessions")
            : (zh ? "未检测到 SD 卡" : "No SD card");
        draw_centered(fb, (LEFT_X0 + LEFT_X1) / 2, SESS_LIST_Y0 + 96, em, th.muted, PK_AA_S);
        const char *sub = zh ? "点击下方「演示」体验" : "Tap DEMO below";
        draw_centered(fb, (LEFT_X0 + LEFT_X1) / 2, SESS_LIST_Y0 + 126, sub, th.muted, PK_AA_XS);
    } else {
        for (int vi = 0; vi < vis_n; ++vi) {
            const int si = vis_idx[vi];
            const sess_entry_t *se = &s_sessions[si];
            const int ry0 = SESS_LIST_Y0 + vi * (SESS_ROW_H + SESS_ROW_GAP) - s_sess_scroll;
            const int ry1 = ry0 + SESS_ROW_H;
            if (ry0 < SESS_LIST_Y0 - 4 || ry1 > SESS_LIST_Y1 + 4) continue;

            const bool sel = (!s_demo_active && s_sess_sel == si);
            uint16_t arc = th.muted;
            if (se->kind == PK_TRK_KIND_BOUND)         arc = th.green;
            else if (se->kind == PK_TRK_KIND_OWN)      arc = th.accent;
            else if (se->kind == PK_TRK_KIND_AIRSPACE) arc = pk_rgb565(64, 168, 255);
            if (se->is_live)                           arc = th.red;

            pk_gfx_draw_accent_card(fb, LEFT_X0 + 8, ry0, LEFT_X1 - 10, ry1, 9, 5,
                                    sel ? th.amber : arc,
                                    sel ? th.accent_bg : th.surface2,
                                    sel ? th.amber : th.border);

            /* Line 1: Wall time or #NNNN + right badge */
            char l1[24];
            pk_tracks_format_wall_utc(se->meta.wall_ts_ms, l1, sizeof(l1));
            if (!l1[0]) snprintf(l1, sizeof(l1), "#%s", se->dir_name);

            char badge[16];
            uint16_t bcol = th.muted;
            if (se->is_live) {
                snprintf(badge, sizeof(badge), "REC");
                bcol = th.red;
            } else if (se->kind == PK_TRK_KIND_EMPTY) {
                snprintf(badge, sizeof(badge), "0");
                bcol = th.muted;
            } else if (se->meta.has_own_icao) {
                snprintf(badge, sizeof(badge), "%02X%02X%02X",
                         se->meta.own_icao[0], se->meta.own_icao[1], se->meta.own_icao[2]);
                bcol = th.green;
            } else if (se->kind == PK_TRK_KIND_OWN) {
                snprintf(badge, sizeof(badge), "%s", zh ? "本机" : "OWN");
                bcol = th.accent;
            } else {
                snprintf(badge, sizeof(badge), "%s", zh ? "空域" : "AIR");
                bcol = pk_rgb565(64, 168, 255);
            }
            int bw = pk_aa_text_width(badge, PK_AA_XS);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, LEFT_X1 - 16 - bw, ry0 + 7,
                       badge, bcol, PK_AA_XS);
            fit_puts(fb, LEFT_X0 + 18, ry0 + 7, (LEFT_X1 - 22 - bw) - (LEFT_X0 + 18),
                     l1, th.text, PK_AA_XS);

            /* Line 2: Logbook style — Airport/Duration on left, vector plane icon + count on right! */
            char ac_num[12];
            uint32_t shown_ac = se->ac_count;
            snprintf(ac_num, sizeof(ac_num), "%lu", (unsigned long)shown_ac);
            int nw = pk_aa_text_width(ac_num, PK_AA_XS);
            uint16_t pcol = (shown_ac > 0) ? (se->meta.has_own_icao ? th.green : th.accent) : th.muted;
            int rx_num = LEFT_X1 - 16 - nw;
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx_num, ry0 + 32, ac_num, pcol, PK_AA_XS);
            draw_mini_plane(fb, rx_num - 11, ry0 + 40, pcol);

            char l2[32], durs[16];
            if (se->kind == PK_TRK_KIND_EMPTY) {
                snprintf(l2, sizeof(l2), "%s", zh ? "无记录" : "Empty");
            } else {
                pk_tracks_format_duration(se->meta.duration_s, durs, sizeof(durs));
                if (se->area_icao[0]) {
                    snprintf(l2, sizeof(l2), "%s · %s", se->area_icao, durs);
                } else {
                    snprintf(l2, sizeof(l2), "%s", durs);
                }
            }
            fit_puts(fb, LEFT_X0 + 18, ry0 + 32, (rx_num - 24) - (LEFT_X0 + 18),
                     l2, th.muted, PK_AA_XS);

            add_hit(LEFT_X0 + 8, ry0, LEFT_X1 - 10, ry1, ACT_SESS_ROW, si);
        }

        /* Subtle vertical scrollbar */
        if (max_scroll > 0) {
            int track_h = list_h;
            int thumb_h = (track_h * list_h) / total_h;
            if (thumb_h < 20) thumb_h = 20;
            int ty = SESS_LIST_Y0 + ((track_h - thumb_h) * s_sess_scroll) / max_scroll;
            pk_pfd_fill_rect(fb, LEFT_X1 - 5, SESS_LIST_Y0, LEFT_X1 - 3, SESS_LIST_Y1, th.surface2);
            pk_pfd_fill_rect(fb, LEFT_X1 - 5, ty, LEFT_X1 - 3, ty + thumb_h, th.muted);
        }
    }

    /* Bottom left action row: DEMO + REFRESH */
    const int bx_mid = (LEFT_X0 + LEFT_X1) / 2;
    draw_pill(fb, LEFT_X0 + 8, 430, bx_mid - 3, 466, 8,
              s_demo_active ? th.amber : th.surface2,
              s_demo_active ? th.amber : th.border,
              zh ? "演示" : "DEMO",
              s_demo_active ? pk_rgb565(12, 18, 28) : th.text, PK_AA_XS);
    add_hit(LEFT_X0 + 8, 428, bx_mid - 3, 468, ACT_DEMO, 0);

    draw_pill(fb, bx_mid + 3, 430, LEFT_X1 - 8, 466, 8,
              th.surface2, th.border, zh ? "刷新" : "SCAN", th.text, PK_AA_XS);
    add_hit(bx_mid + 3, 428, LEFT_X1 - 8, 468, ACT_REFRESH, 0);

    /* ── Right Pane: Dual-Mode Replay Deck ──────────────────────────── */
    pk_pfd_fill_round_rect(fb, RIGHT_X0, RIGHT_Y0, RIGHT_X1, RIGHT_Y1, 12, th.surface);
    pk_gfx_draw_round_rect_border(fb, RIGHT_X0, RIGHT_Y0, RIGHT_X1, RIGHT_Y1, 12, 1, th.border);

    const int rx0 = RIGHT_X0 + 12;
    const int rx1 = RIGHT_X1 - 12;

    /* Right Header: either Drilldown Back Bar OR 3 Mode Tabs (OWN / AIRSPACE / AIRCRAFT) */
    if (s_drill_active) {
        const char *blbl = (s_drill_from_tab == RTAB_AIRSPACE)
            ? (zh ? "< 返回空域" : "< AIRSPACE")
            : (zh ? "< 返回架次" : "< AIRCRAFT");
        draw_pill(fb, rx0, RIGHT_Y0 + 6, rx0 + 114, RIGHT_Y0 + 36, 8,
                  th.surface2, th.border, blbl, th.accent, PK_AA_XS);
        add_hit(rx0, RIGHT_Y0 + 4, rx0 + 116, RIGHT_Y0 + 38, ACT_DRILL_BACK, 0);

        char dhead[48];
        snprintf(dhead, sizeof(dhead), "%s  (%02X%02X%02X)",
                 s_track_title, s_drill_icao[0], s_drill_icao[1], s_drill_icao[2]);
        fit_puts(fb, rx0 + 126, RIGHT_Y0 + 10, (rx1 - rx0) - 130, dhead, th.text, PK_AA_S);
    } else {
        char t_ov[16], t_own[16], t_air[16], t_ac[28];
        snprintf(t_ov,  sizeof(t_ov),  "%s", zh ? "概览" : "SUM");
        snprintf(t_own, sizeof(t_own), "%s", zh ? "本机" : "OWN");
        snprintf(t_air, sizeof(t_air), "%s", zh ? "空域" : "AIR");
        snprintf(t_ac,  sizeof(t_ac),  zh ? "架次(%u)" : "LIST(%u)", (unsigned)s_idx_tbl.count);

        const int tw[4] = { 76, 76, 76, 108 };
        const char *tlbl[4] = { t_ov, t_own, t_air, t_ac };
        const right_tab_t tids[4] = { RTAB_OVERVIEW, RTAB_OWN, RTAB_AIRSPACE, RTAB_AIRCRAFT };
        const hit_act_t tacts[4] = { ACT_TAB_OVERVIEW, ACT_TAB_OWN, ACT_TAB_AIRSPACE, ACT_TAB_AIRCRAFT };
        int tx = rx0;
        for (int i = 0; i < 4; ++i) {
            bool on = (s_rtab == tids[i]);
            draw_pill(fb, tx, RIGHT_Y0 + 6, tx + tw[i], RIGHT_Y0 + 36, 8,
                      on ? th.accent_bg : th.surface2,
                      on ? th.accent    : th.border,
                      tlbl[i], on ? th.accent : th.muted, PK_AA_XS);
            add_hit(tx, RIGHT_Y0 + 4, tx + tw[i], RIGHT_Y0 + 38, tacts[i], 0);
            tx += tw[i] + 6;
        }

        /* Right-side compact callsign / route badge */
        if (rx1 - tx > 50) {
            fit_puts(fb, tx + 4, RIGHT_Y0 + 12, rx1 - tx - 4, s_track_title, th.text, PK_AA_XS);
        }
    }

    /* Right Body */
    if (!s_drill_active && s_rtab == RTAB_OVERVIEW) {
        draw_overview_tab(fb, &th, rx0, rx1);
    } else if (!s_drill_active && s_rtab == RTAB_AIRCRAFT) {
        /* ── View 3: Scrollable Aircraft List (traffic.idx) ────────── */
        if (s_idx_tbl.count == 0) {
            const char *msg = zh ? "该会话暂无 ADS-B 架次记录" : "No ADS-B aircraft in this session";
            draw_centered(fb, (rx0 + rx1) / 2, 240, msg, th.muted, PK_AA_S);
        } else {
            const int list_h2 = AC_LIST_Y1 - AC_LIST_Y0;
            const int total_h2 = (int)s_idx_tbl.count * (AC_ROW_H + AC_ROW_GAP);
            int max_sc2 = total_h2 - list_h2;
            if (max_sc2 < 0) max_sc2 = 0;
            if (s_ac_scroll < 0) s_ac_scroll = 0;
            if (s_ac_scroll > max_sc2) s_ac_scroll = max_sc2;

            for (size_t i = 0; i < s_idx_tbl.count; ++i) {
                const int ry0 = AC_LIST_Y0 + (int)i * (AC_ROW_H + AC_ROW_GAP) - s_ac_scroll;
                const int ry1 = ry0 + AC_ROW_H;
                if (ry0 < AC_LIST_Y0 - 4 || ry1 > AC_LIST_Y1 + 4) continue;

                const pk_idx_rec_t *ir = &s_idx_tbl.entries[i];
                const bool is_own = (ir->flags & PK_IDX_FLAG_IS_OWN) != 0;
                const bool has_gnd = (ir->flags & PK_IDX_FLAG_HAD_GROUND) != 0;
                uint16_t arc = is_own ? th.amber : (has_gnd ? th.green : th.accent);

                pk_gfx_draw_accent_card(fb, rx0, ry0, rx1 - 6, ry1, 9, 5,
                                        arc, th.surface2, th.border);

                char name[24];
                if (ir->callsign[0]) {
                    snprintf(name, sizeof(name), "%.8s  %02X%02X%02X",
                             ir->callsign, ir->icao24[0], ir->icao24[1], ir->icao24[2]);
                } else {
                    snprintf(name, sizeof(name), "%02X%02X%02X",
                             ir->icao24[0], ir->icao24[1], ir->icao24[2]);
                }
                pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx0 + 14, ry0 + 7, name, th.text, PK_AA_S);

                /* Badges */
                int bx = rx0 + 14 + pk_aa_text_width(name, PK_AA_S) + 8;
                if (is_own && bx + 44 < rx1 - 90) {
                    draw_pill(fb, bx, ry0 + 7, bx + 44, ry0 + 25, 5, th.amber, th.amber,
                              "OWN", pk_rgb565(12, 18, 28), PK_AA_XS);
                    bx += 50;
                }
                if (has_gnd && bx + 44 < rx1 - 90) {
                    draw_pill(fb, bx, ry0 + 7, bx + 44, ry0 + 25, 5, th.green_bg, th.green,
                              "GND", th.green, PK_AA_XS);
                }

                uint32_t durs_s = (ir->last_ts_ms > ir->first_ts_ms)
                                      ? (uint32_t)((ir->last_ts_ms - ir->first_ts_ms) / 1000ULL) : 0u;
                char dstr[16], meta[64];
                pk_tracks_format_duration(durs_s, dstr, sizeof(dstr));
                snprintf(meta, sizeof(meta), zh ? "时长 %s · %lu 航点" : "Duration %s · %lu fixes",
                         dstr, (unsigned long)ir->point_count);
                pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx0 + 14, ry0 + 31, meta, th.muted, PK_AA_XS);

                const char *cue = zh ? "回放 >" : "VIEW >";
                int cw = pk_aa_text_width(cue, PK_AA_XS);
                pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx1 - 16 - cw,
                           ry0 + (AC_ROW_H - PK_AA_XS_H) / 2, cue, th.accent, PK_AA_XS);

                add_hit(rx0, ry0, rx1 - 6, ry1, ACT_AC_ROW, (int)i);
            }

            if (max_sc2 > 0) {
                int thumb_h = (list_h2 * list_h2) / total_h2;
                if (thumb_h < 22) thumb_h = 22;
                int ty = AC_LIST_Y0 + ((list_h2 - thumb_h) * s_ac_scroll) / max_sc2;
                pk_pfd_fill_rect(fb, rx1 - 3, AC_LIST_Y0, rx1 - 1, AC_LIST_Y1, th.surface2);
                pk_pfd_fill_rect(fb, rx1 - 3, ty, rx1 - 1, ty + thumb_h, th.muted);
            }
        }
    } else if (!s_drill_active && s_rtab == RTAB_AIRSPACE) {
        /* ── View 2: Airspace Multi-Aircraft Synchronized Replay ───── */
        draw_airspace_plot(fb, &th, rx0, 100, rx1, 344, false, now_ms);
        const int64_t air_wall = (s_start_ts_ms >= 1577836800000LL) ? s_start_ts_ms
            : ((!s_demo_active && s_sess_sel >= 0 && s_sess_sel < s_sess_count)
                   ? s_sessions[s_sess_sel].meta.wall_ts_ms : 0);
        draw_scrub_bar(fb, &th, rx0, 356, rx1, 394, s_air_cur_s, s_air_dur_s, air_wall);
        draw_transport_row(fb, &th, rx0, 408, rx1, 460,
                           ACT_ZOOM_AIRSPACE, zh ? "全屏地图" : "FULL MAP",
                           s_air_ac_count > 0, true);
    } else {
        /* ── View 1: Single-Track Replay (Ownship / Bound / Drilled) ─ */
        draw_single_2d_plot(fb, &th, rx0, 100, rx1, 234, false, now_ms);

        /* Telemetry readout line (y = 239..257) with VS/Roll alerts & T/O·MAX·LDG jump chips */
        draw_pilot_telemetry_bar(fb, &th, rx0 + 2, 239, rx1, false);

        draw_dual_curves(fb, &th, rx0, 260, rx1, 354, false);

        const int64_t own_wall = (s_start_ts_ms >= 1577836800000LL) ? s_start_ts_ms
            : ((!s_demo_active && s_sess_sel >= 0 && s_sess_sel < s_sess_count)
                   ? s_sessions[s_sess_sel].meta.wall_ts_ms : 0);
        const uint32_t own_cur_s = (s_pt_count > 0)
            ? s_pts[(s_cursor < s_pt_count) ? s_cursor : (s_pt_count - 1)].rel_s : 0u;
        draw_scrub_bar(fb, &th, rx0, 364, rx1, 398, own_cur_s, s_total_dur_s, own_wall);
        draw_transport_row(fb, &th, rx0, 408, rx1, 460,
                           ACT_ZOOM_TRACK, zh ? "全屏地图" : "FULL MAP",
                           s_pt_count >= 2, true);
    }
}

/* ── Touch & Drag Interaction ─────────────────────────────────────────── */
static void apply_scrub_x(int x)
{
    if (s_scrub_x1 <= s_scrub_x0) return;
    float f = (float)(x - s_scrub_x0) / (float)(s_scrub_x1 - s_scrub_x0);
    if (f < 0.0f) f = 0.0f;
    if (f > 1.0f) f = 1.0f;
    if (s_rtab == RTAB_AIRSPACE || s_zoom == ZOOM_AIRSPACE) {
        s_air_cur_s = (uint32_t)lroundf(f * (float)s_air_dur_s);
    } else if (s_pt_count > 1) {
        s_cursor = (int)lroundf(f * (float)(s_pt_count - 1));
    }
}

bool pk_tracks_v5_touch_down(int x, int y, int64_t now_ms)
{
    (void)now_ms;
    if (y < TRK_TOP) {
        s_touch_down = false;
        s_touch_moved = false;
        s_drag = DRAG_NONE;
        return false;
    }

    /* Always start a fresh gesture unconditionally — never blocked by stale state */
    s_touch_down = true;
    s_touch_moved = false;
    s_tx0 = x;
    s_ty0 = y;
    s_last_x = x;
    s_last_y = y;
    s_drag = DRAG_NONE;

    /* Immediate scrub grab if touching progress bar */
    for (int i = s_nhits - 1; i >= 0; --i) {
        if (s_hits[i].act == ACT_SCRUB_BAR &&
            in_rect(x, y, s_hits[i].x0, s_hits[i].y0, s_hits[i].x1, s_hits[i].y1)) {
            s_drag = DRAG_SCRUB;
            s_playing = false;
            apply_scrub_x(x);
            return true;
        }
    }
    if (s_zoom == ZOOM_NONE) {
        if (in_rect(x, y, LEFT_X0, SESS_LIST_Y0, LEFT_X1, SESS_LIST_Y1)) {
            s_drag = DRAG_SESS_LIST;
        } else if (!s_drill_active && s_rtab == RTAB_AIRCRAFT &&
                   in_rect(x, y, RIGHT_X0, AC_LIST_Y0, RIGHT_X1, AC_LIST_Y1)) {
            s_drag = DRAG_AC_LIST;
        }
    } else if ((s_zoom == ZOOM_TRACK_2D || s_zoom == ZOOM_AIRSPACE) &&
               in_rect(x, y, 12, 92, 740, 368)) {
        /* Drag anywhere on fullscreen map canvas (outside right zoom buttons) to pan */
        s_drag = DRAG_MAP;
    }
    return true;
}

bool pk_tracks_v5_touch_move(int x, int y, int64_t now_ms)
{
    (void)now_ms;
    if (!s_touch_down) return false;

    if (s_drag == DRAG_SCRUB) {
        apply_scrub_x(x);
        s_touch_moved = true;
        return true;
    }
    int dx = x - s_last_x;
    int dy = y - s_last_y;
    s_last_x = x;
    s_last_y = y;
    if (abs(x - s_tx0) >= PK_INPUT_DRAG_PX || abs(y - s_ty0) >= PK_INPUT_DRAG_PX) {
        s_touch_moved = true;
    }

    if (s_touch_moved && s_drag == DRAG_SESS_LIST) {
        s_sess_scroll -= dy;
    } else if (s_touch_moved && s_drag == DRAG_AC_LIST) {
        s_ac_scroll -= dy;
    } else if (s_touch_moved && s_drag == DRAG_MAP && (dx != 0 || dy != 0)) {
        if (s_cam_follow) {
            s_cam_follow = false;
            if (s_pt_count > 0) {
                int ci = (s_cursor < s_pt_count) ? s_cursor : (s_pt_count - 1);
                s_cam_lat = (double)s_pts[ci].lat_e7 * 1e-7;
                s_cam_lon = (double)s_pts[ci].lon_e7 * 1e-7;
            }
            if (!s_cam_custom) {
                s_cam_zoom = (s_last_auto_zoom < 12) ? 12 : s_last_auto_zoom;
                s_cam_custom = true;
            }
        } else if (!s_cam_custom) {
            s_cam_lat = s_last_auto_lat;
            s_cam_lon = s_last_auto_lon;
            s_cam_zoom = s_last_auto_zoom;
            s_cam_custom = true;
        }
        double wx, wy;
        merc_lonlat_to_world(s_cam_lon, s_cam_lat, s_cam_zoom, &wx, &wy);
        wx -= (double)dx;
        wy -= (double)dy;
        merc_world_to_lonlat(wx, wy, s_cam_zoom, &s_cam_lon, &s_cam_lat);
    }
    return true;
}

void pk_tracks_v5_touch_up(bool is_tap, int tap_x, int tap_y, int64_t now_ms)
{
    const bool was_scrub = (s_touch_down && s_drag == DRAG_SCRUB);
    const bool was_moved = (s_touch_down && s_touch_moved);
    const int x = s_touch_down ? s_tx0 : tap_x;
    const int y = s_touch_down ? s_ty0 : tap_y;
    s_touch_down = false;
    s_touch_moved = false;
    s_drag = DRAG_NONE;

    if (was_scrub || was_moved || !is_tap || y < TRK_TOP) return;

    /* Match top-most hit box */
    for (int i = s_nhits - 1; i >= 0; --i) {
        if (!in_rect(x, y, s_hits[i].x0, s_hits[i].y0, s_hits[i].x1, s_hits[i].y1)) continue;
        const hit_act_t act = s_hits[i].act;
        const int arg = s_hits[i].arg;

        switch (act) {
        case ACT_FLT_ALL: s_filter = FLT_ALL; s_sess_scroll = 0; break;
        case ACT_FLT_OWN: s_filter = FLT_OWN; s_sess_scroll = 0; break;
        case ACT_FLT_AIR: s_filter = FLT_AIR; s_sess_scroll = 0; break;
        case ACT_SESS_ROW:
            if (arg != s_sess_sel || s_demo_active) {
                select_session(arg);
            }
            break;
        case ACT_DEMO:
            load_demo_session();
            break;
        case ACT_REFRESH:
            scan_sessions(true);
            break;
        case ACT_TAB_OVERVIEW:
            s_rtab = RTAB_OVERVIEW;
            s_drill_active = false;
            s_playing = false;
            if (!s_demo_active && s_sess_sel >= 0 && s_own_loaded_sess != s_sess_sel) {
                load_own_track_for_session(s_sess_sel);
            } else if (s_demo_active && s_own_loaded_sess != -2) {
                load_demo_session();
            }
            break;
        case ACT_OV_PLAY_OWN:
            s_rtab = RTAB_OWN;
            s_drill_active = false;
            if (!s_demo_active && s_sess_sel >= 0 && s_own_loaded_sess != s_sess_sel) {
                load_own_track_for_session(s_sess_sel);
            }
            if (s_pt_count > 1) {
                if (s_cursor >= s_pt_count - 1) s_cursor = 0;
                s_playing = true;
                s_last_step_ms = now_ms;
            }
            break;
        case ACT_TAB_OWN:
            s_rtab = RTAB_OWN;
            s_drill_active = false;
            s_playing = false;
            if (!s_demo_active && s_sess_sel >= 0 && s_own_loaded_sess != s_sess_sel) {
                load_own_track_for_session(s_sess_sel);
            } else if (s_demo_active && s_own_loaded_sess != -2) {
                load_demo_session();
                s_rtab = RTAB_OWN;
            }
            break;
        case ACT_TAB_AIRSPACE:
            s_rtab = RTAB_AIRSPACE;
            s_drill_active = false;
            s_zoom = ZOOM_NONE;
            if (!s_demo_active && s_sess_sel >= 0) {
                char sd[48];
                snprintf(sd, sizeof(sd), "/sdcard/rec/%.15s", s_sessions[s_sess_sel].dir_name);
                load_airspace_timeline(sd);
            }
            break;
        case ACT_TAB_AIRCRAFT:
            s_rtab = RTAB_AIRCRAFT;
            s_drill_active = false;
            s_zoom = ZOOM_NONE;
            s_playing = false;
            break;
        case ACT_DRILL_BACK:
            s_drill_active = false;
            s_rtab = s_drill_from_tab;
            s_playing = false;
            break;
        case ACT_AC_ROW:
        case ACT_AIR_TAP_AC:
            if (arg >= 0 && (size_t)arg < s_idx_tbl.count) {
                const pk_idx_rec_t *ir = &s_idx_tbl.entries[arg];
                memcpy(s_drill_icao, ir->icao24, 3);
                s_drill_from_tab = (act == ACT_AIR_TAP_AC) ? RTAB_AIRSPACE : RTAB_AIRCRAFT;
                s_drill_active = true;
                s_zoom = ZOOM_NONE;
                s_cam_custom = false;
                s_cam_follow = false;
                char sd[48] = "";
                if (!s_demo_active && s_sess_sel >= 0) {
                    snprintf(sd, sizeof(sd), "/sdcard/rec/%.15s", s_sessions[s_sess_sel].dir_name);
                }
                load_single_aircraft_track_from_file(sd, ir->icao24, ir->callsign,
                                                     (ir->flags & PK_IDX_FLAG_IS_OWN) != 0);
                s_playing = (s_pt_count > 1);
                s_last_step_ms = now_ms;
            }
            break;
        case ACT_PLAY_PAUSE:
            if (s_rtab == RTAB_AIRSPACE || s_zoom == ZOOM_AIRSPACE) {
                if (s_air_dur_s > 0) {
                    if (!s_playing && s_air_cur_s >= s_air_dur_s) s_air_cur_s = 0;
                    s_playing = !s_playing;
                    s_last_step_ms = now_ms;
                }
            } else if (s_pt_count > 1) {
                if (!s_playing && s_cursor >= s_pt_count - 1) s_cursor = 0;
                s_playing = !s_playing;
                s_last_step_ms = now_ms;
            }
            break;
        case ACT_SPEED:
            s_speed = (s_speed == 1) ? 4 : (s_speed == 4 ? 16 : 1);
            break;
        case ACT_RESTART:
            if (s_rtab == RTAB_AIRSPACE || s_zoom == ZOOM_AIRSPACE) s_air_cur_s = 0;
            else s_cursor = 0;
            s_playing = true;
            s_last_step_ms = now_ms;
            break;
        case ACT_ZOOM_TRACK:
            if (s_pt_count >= 2) {
                s_cam_custom = false;
                s_zoom = ZOOM_TRACK_2D;
            }
            break;
        case ACT_ZOOM_CURVES:
            if (s_pt_count >= 2) s_zoom = ZOOM_CURVES;
            break;
        case ACT_ZOOM_AIRSPACE:
            if (!s_demo_active && s_sess_sel >= 0 && !s_air_loaded) {
                char sd[48];
                snprintf(sd, sizeof(sd), "/sdcard/rec/%.15s", s_sessions[s_sess_sel].dir_name);
                load_airspace_timeline(sd);
            }
            if (s_air_ac_count > 0) {
                s_cam_custom = false;
                s_zoom = ZOOM_AIRSPACE;
            }
            break;
        case ACT_ZOOM_CLOSE:
            s_zoom = ZOOM_NONE;
            s_cam_custom = false;
            s_cam_follow = false;
            break;
        case ACT_MAP_FOLLOW:
            s_cam_follow = !s_cam_follow;
            if (s_cam_follow && !s_cam_custom) {
                s_cam_zoom = (s_last_auto_zoom < 12) ? 12 : s_last_auto_zoom;
                s_cam_custom = true;
            }
            pk_tile_loader_bump_view();
            break;
        case ACT_JUMP_MOMENT:
            if (arg >= 0 && arg < s_pt_count) {
                s_cursor = arg;
                s_playing = false;
            }
            break;
        case ACT_MAP_ZIN:
            if (!s_cam_custom) {
                s_cam_lat = s_last_auto_lat;
                s_cam_lon = s_last_auto_lon;
                s_cam_zoom = s_last_auto_zoom;
                s_cam_custom = true;
            }
            if (s_cam_zoom < MAP_Z_MAX) {
                s_cam_zoom++;
                pk_tile_loader_bump_view();
            }
            break;
        case ACT_MAP_ZOUT:
            if (!s_cam_custom) {
                s_cam_lat = s_last_auto_lat;
                s_cam_lon = s_last_auto_lon;
                s_cam_zoom = s_last_auto_zoom;
                s_cam_custom = true;
            }
            if (s_cam_zoom > MAP_Z_MIN) {
                s_cam_zoom--;
                pk_tile_loader_bump_view();
            }
            break;
        case ACT_MAP_FIT:
            s_cam_custom = false;
            s_cam_follow = false;
            pk_tile_loader_bump_view();
            break;
        default:
            break;
        }
        return;
    }
}

#endif /* !PK_TRACKS_V5_HOST_TEST */
