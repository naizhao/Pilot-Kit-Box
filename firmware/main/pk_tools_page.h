/*
 * pk_tools_page.h — V5 Cockpit-First E6B Tools Page (800x480).
 *
 * Features:
 *   - Top 7-capsule navigation reclaiming full 800 px width:
 *       0: Crosswind (XWIND) + Runway Wind Dial + nearby airport RWY chips + 180 flip
 *       1: Wind Correction (WCA) + Wind Triangle Vector + live HDG sync + shared wind
 *       2: Performance (DA · TAS · Std Turn) + impact bar + BMP388 Baro PA sync
 *       3: Top of Descent (TOD) + 2D descent profile + 3°/500/700 fpm + live Alt/GS sync
 *       4: Fuel & ETE + C172/DA40/SR22 presets + 45-min reserve redline bar
 *       5: Bidirectional Unit Converter (tap any unit row to edit directly)
 *       6: Cockpit Stopwatch (MM:SS.d) + 15/30/45/60m persistent topbar Tank Timer
 *   - Right half-screen non-blocking inline keypad with PREVENTIVE prefix-reachability
 *     validation: keys that cannot lead to a valid value in [min, max] (e.g. "888" for
 *     0..360 deg or "94" for 950..1060 hPa) are dimmed & blocked BEFORE entry!
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    double min_v;
    double max_v;
    bool   allow_neg;
    bool   allow_dec;
    int    max_dec;   /* max digits after '.', e.g. 1 or 2 */
} pk_tools_numpad_cfg_t;

/* Pure preventive prefix-reachability validator (host-tested in test_pk_tools_input.c).
 * Returns true iff pressing `key` ("0".."9", "00", ".", "+/-") on `(buf, pristine)`
 * yields a buffer that is either valid in [min_v, max_v] now OR can be extended with
 * further digits/decimals into [min_v, max_v]. */
bool pk_tools_input_can_accept(const char *buf, bool pristine,
                               const char *key,
                               const pk_tools_numpad_cfg_t *cfg);

/* Apply `key` to `buf` (cap >= 12) if accepted by pk_tools_input_can_accept.
 * Returns true if buffer was modified; sets *pristine_io appropriately. */
bool pk_tools_input_apply_key(char *buf, size_t cap, bool *pristine_io,
                              const char *key,
                              const pk_tools_numpad_cfg_t *cfg);

#ifndef PK_TOOLS_HOST_TEST

void pk_tools_page_render(uint16_t *fb, int64_t now_ms);
bool pk_tools_page_touch(int x, int y, int64_t now_ms);
bool pk_tools_page_needs_animation(int64_t now_ms);
void pk_tools_page_open_timer_tab(void);
void pk_tools_page_preset_airport(uint32_t apt_idx, const char *rwy_desig,
                                  int rwy_hdg_deg, int elev_ft, bool open_perf);
bool pk_tools_page_handle_back(void);

/* Global topbar persistent Fuel Tank Timer badge.
 * Returns true when a tank countdown is active; fills compact text (e.g. "T 14:32"
 * or "TANK!") and sets *out_alert when remaining time reached 0. */
bool pk_tools_get_tank_badge(char *out, size_t cap, bool *out_alert, int64_t now_ms);

#endif /* !PK_TOOLS_HOST_TEST */

#ifdef __cplusplus
}
#endif
