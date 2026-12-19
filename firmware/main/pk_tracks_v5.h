/*
 * pk_tracks_v5.h — Pilot Kit Box V5 Flight & Airspace Track Replay Deck.
 *
 * Unified replay console for /sdcard/rec/<NNNN> sessions supporting BOTH:
 *   1) Ownship / Bound Aircraft replay (own.trk with automatic fallback to
 *      traffic.trk IS_OWN track when GNSS fix was unavailable):
 *        - Aspect-preserving 2D track plot (altitude / phase colored)
 *        - Dual synchronized Altitude + Ground Speed profile curves + phase bar
 *        - Attitude / VS / Phase telemetry strip + scrubbable timeline
 *        - Fullscreen tap-to-zoom for BOTH 2D track and dual curves
 *        - 1-tap Real Vector Map Overlay (pk_map_page_set_replay_track)
 *   2) Full Airspace replay & per-aircraft drilldown (traffic.idx + traffic.trk,
 *      with automatic power-loss index rebuild via pk_rec_store_rebuild_index):
 *        - Synchronized multi-aircraft airspace replay along session timeline
 *        - Scrollable aircraft list with OWN/GND badges and point counts
 *        - Tap any aircraft to replay its complete track, curves & map overlay
 *
 * Pure parsing/classification/math helpers are compiled cleanly on host when
 * PK_TRACKS_V5_HOST_TEST is defined.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PK_TRK_KIND_EMPTY = 0,
    PK_TRK_KIND_BOUND,
    PK_TRK_KIND_OWN,
    PK_TRK_KIND_AIRSPACE,
} pk_trk_session_kind_t;

typedef struct {
    uint16_t seq;
    bool     complete;
    bool     has_own_icao;
    uint8_t  own_icao[3];
    int64_t  start_ts_ms;
    int64_t  wall_ts_ms;
    int64_t  end_ts_ms;
    uint32_t duration_s;
    uint32_t own_records;
    uint32_t traffic_pos;
    uint32_t traffic_id;
    uint32_t adsb_lines;
    uint32_t own_adsb_lines;
    bool     has_bounds;
    double   min_lat, max_lat, min_lon, max_lon;
} pk_tracks_sess_meta_t;

typedef struct {
    int idx_takeoff; /* -1 if not detected */
    int idx_max_alt; /* -1 if not detected */
    int idx_landing; /* -1 if not detected */
} pk_tracks_moments_t;

typedef struct {
    int32_t alt_ft;
    int16_t vs_fpm;
    uint8_t phase;
    uint8_t flags; /* bit0 = on_ground */
} pk_tracks_moment_pt_t;

typedef struct {
    uint32_t range_records;
    uint32_t window_count;
    uint32_t window_records;
    uint32_t read_records;
    bool     use_windowed;
} pk_tracks_scan_plan_t;

/* Pure host-testable helpers */
bool pk_tracks_parse_session_json(const char *json, pk_tracks_sess_meta_t *out);
pk_trk_session_kind_t pk_tracks_classify_session(const pk_tracks_sess_meta_t *m,
                                                 uint32_t aircraft_count);
double pk_tracks_haversine_nm(int32_t lat1_e7, int32_t lon1_e7,
                              int32_t lat2_e7, int32_t lon2_e7);
float pk_tracks_bearing_deg(int32_t lat1_e7, int32_t lon1_e7,
                            int32_t lat2_e7, int32_t lon2_e7);
void pk_tracks_detect_moments(const pk_tracks_moment_pt_t *pts, int count,
                              pk_tracks_moments_t *out);
void pk_tracks_format_duration(uint32_t sec, char *out, size_t cap);
void pk_tracks_format_mmss(uint32_t sec, char *out, size_t cap);
void pk_tracks_format_wall_utc(int64_t wall_ms, char *out, size_t cap);
void pk_tracks_format_clock_hm(int64_t wall_ms, char *out, size_t cap);
void pk_tracks_plan_scan(uint32_t range_records, uint32_t rec_len,
                         uint32_t max_budget_bytes, uint32_t window_records,
                         uint32_t max_windows, pk_tracks_scan_plan_t *out);
uint32_t pk_tracks_window_start_rec(const pk_tracks_scan_plan_t *plan,
                                    uint32_t range_start_rec,
                                    uint32_t window_idx);
uint32_t pk_tracks_calc_stride(uint32_t est_matches,
                               uint32_t range_records,
                               uint32_t read_records,
                               uint32_t target_points);
uint64_t pk_tracks_peek_u64_le(const uint8_t buf[8]);

#ifndef PK_TRACKS_V5_HOST_TEST

/* Called when entering PK_PAGE_TRACKS (triggers live checkpoint + scan once) */
void pk_tracks_v5_on_enter(void);

/* True when animation/playback requires continuous repainting */
bool pk_tracks_v5_is_animating(void);

/* Render full Tracks page below 48 px topbar (y = 48..480) */
void pk_tracks_v5_render(uint16_t *fb, int64_t now_ms);

/* Touch & drag handlers (return true if consumed) */
bool pk_tracks_v5_touch_down(int x, int y, int64_t now_ms);
bool pk_tracks_v5_touch_move(int x, int y, int64_t now_ms);
void pk_tracks_v5_touch_up(bool is_tap, int tap_x, int tap_y, int64_t now_ms);

/* Handle global topbar Back button: exits fullscreen zoom (or single-aircraft
 * drilldown) and returns true if consumed; false lets shell pop the page. */
bool pk_tracks_v5_handle_back(void);

#endif /* !PK_TRACKS_V5_HOST_TEST */

#ifdef __cplusplus
}
#endif
