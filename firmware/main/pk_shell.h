/*
 * pk_shell.h — Zero-LVGL UI v2 Shell:
 *   - Unified 48px Top Avionics Bar (with clickable App/BLE pill)
 *   - Garmin-style 2-Page 16-Tile Home Checkerboard (default boot view)
 *   - Standalone Connect App page (BLE / Owner Pairing / Wi-Fi / GDL90)
 *   - Quick E6B Flight Tools page (Crosswind, Density Alt, TOD, Units, Stopwatch)
 *   - Recorded Flight Tracks list, Storage, About/FW, Power Modal
 *   - Self-drawn Toast & Demo Mode Banner
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "pk_input.h"
#include "pk_router.h"

#ifdef __cplusplus
extern "C" {
#endif

void pk_shell_init(void);

/* Router accessors (called by pfd.c loop and nav compatibility shim). */
pk_router_t *pk_shell_router(void);
pk_page_id_t pk_shell_current_page(void);

/* Sync legacy pk_ui_mode_t <-> pk_router when external callers (e.g. cal_wizard,
 * settings subpages, map search) change mode. */
void pk_shell_sync_from_legacy_mode(void);

/* Push a page via the unified router and sync legacy mode + open hooks. */
void pk_shell_navigate(pk_page_id_t page);
void pk_shell_go_back(void);
void pk_shell_go_home(void);

/* Set transient toast text (called every frame from sync_toast). */
void pk_shell_set_toast(const char *msg, bool is_error);
void pk_shell_set_demo(bool on);
void pk_shell_set_subpage(bool on, const char *parent_title);

/* Handle one frame's touch event.
 * Returns true if the shell (top bar, power modal, or a shell-owned page)
 * consumed the event; false if it should be passed to the active legacy page. */
bool pk_shell_handle_input(const pk_input_event_t *ev, int64_t now_ms);

/* Returns true if the current page is rendered directly by pk_shell (Home,
 * Connect, Tracks, Tools, Storage, About/FW), false if a legacy renderer runs. */
bool pk_shell_owns_current_page(void);

/* True when a pk_shell-owned page has an active animation (track replay / stopwatch). */
bool pk_shell_needs_animation(void);

/* True when a shell-owned modal overlay (Power Modal or Tools Numeric Popup) is open. */
bool pk_shell_modal_active(void);

/* True when UI v2 Day (high-contrast daylight) theme is active; false for Night theme. */
bool pk_shell_is_day_theme(void);

/* Switch UI v2 Day/Night theme, persist to NVS, and sync V5 vector map night mode. */
void pk_shell_set_day_theme(bool day);

/* Render shell-owned pages directly into fb (800x480 RGB565-swapped). */
void pk_shell_render_page(uint16_t *fb, int64_t now_ms, uint32_t fps_est);

/* Render global overlays on top of ANY page (legacy corner Home/Back keys,
 * Power Modal, Demo Mode badge, Toast). */
void pk_shell_render_overlays(uint16_t *fb, int64_t now_ms);

#ifdef __cplusplus
}
#endif
