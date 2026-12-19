/*
 * pk_map_sheet.h — V5 APP V3.0 Unified Map Right Context Sheet.
 *
 * Non-blocking 380 px right split drawer (expandable to 800 px fullscreen) that
 * keeps the left 420x432 live map interactive while browsing:
 *   - PK_MSHEET_SEARCH  : Search box + horizontal recent chips + type filters
 *                         (ALL / APT / NAV / FIX) + dual-action nearby/result rows
 *   - PK_MSHEET_AIRPORT : 4-Tab Airport Info (INFO / RWY / FREQ + 1-tap Airband
 *                         VHF tune / NEAR navaids & live ADS-B traffic)
 *   - PK_MSHEET_ADSB    : Unified ADS-B traffic card + 1-tap Bind Ownship
 *   - PK_MSHEET_NAVAID  : Unified Navaid (VOR/DME/NDB) & FIX waypoint card
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "aircraft_state.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PK_MAP_SHEET_SIDE_W  380

typedef enum {
    PK_MSHEET_NONE = 0,
    PK_MSHEET_SEARCH,
    PK_MSHEET_AIRPORT,
    PK_MSHEET_ADSB,
    PK_MSHEET_NAVAID,
} pk_msheet_view_t;

typedef struct {
    void (*focus_target)(double lat, double lon, int min_zoom, bool side_open);
    void (*show_toast)(const char *msg, bool is_error);
} pk_map_sheet_host_t;

void pk_map_sheet_set_host(const pk_map_sheet_host_t *host);

/* Open views. */
void pk_map_sheet_open_search(double ref_lat, double ref_lon);
void pk_map_sheet_open_airport(uint32_t apt_idx, double ref_lat, double ref_lon, bool from_search);
void pk_map_sheet_open_navaid(bool is_fix, uint32_t idx, double ref_lat, double ref_lon, bool from_search);
void pk_map_sheet_open_adsb(uint32_t icao24);

/* Close / collapse / restore. */
void pk_map_sheet_close(bool clear_selection);
bool pk_map_sheet_restore(void);

/* State queries for map_page HUD layout & target highlighting. */
bool pk_map_sheet_is_open(void);
bool pk_map_sheet_is_expanded(void);
int  pk_map_sheet_left_x(void); /* 800 when closed, 420 when side-open, 0 when expanded */

/* Returns true if a collapsed target exists and fills a readable resume chip label. */
bool pk_map_sheet_has_resume(char *out_label, size_t cap);

/* Returns true if an airport/navaid/aircraft is currently selected for map highlight. */
bool pk_map_sheet_selected_target(double *out_lat, double *out_lon,
                                  char *out_code, size_t code_cap,
                                  uint32_t *out_adsb_icao);

/* Render the sheet onto fb (y=48..480) if open. */
void pk_map_sheet_render(uint16_t *fb,
                         double ref_lat, double ref_lon, bool ref_valid,
                         const aircraft_t *ac_list, size_t n_ac,
                         int own_palt, int64_t now_us);

/* Touch lifecycle (called from map_page_touch / map_page_touch_up).
 * pk_map_sheet_touch returns true iff the sheet owns this press. */
bool pk_map_sheet_touch_down(int x, int y);
bool pk_map_sheet_touch_move(int x, int y);
void pk_map_sheet_touch_up(void);
bool pk_map_sheet_owns_press(void);

#ifdef __cplusplus
}
#endif
