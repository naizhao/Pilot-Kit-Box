/*
 * pk_router.h — Unified push/pop page navigation stack for UI v2 (depth <= 2 typical).
 *
 * Pure C (no FreeRTOS/IDF deps) so host tests verify every navigation transition.
 * Replaces the 4 conflicting legacy back handlers and modal boolean priorities.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PK_ROUTER_MAX_DEPTH 8

typedef enum {
    PK_PAGE_HOME = 0,       /* Boot default: Garmin 2-page 16-tile checkerboard */
    /* Page 1: In-Flight (8 tiles) */
    PK_PAGE_PFD,
    PK_PAGE_MAP,
    PK_PAGE_TRAFFIC,
    PK_PAGE_ADSB_LIST,
    PK_PAGE_AIRBAND,
    PK_PAGE_NEARBY,         /* Airport/Navaid search */
    PK_PAGE_TRACKS,         /* Auto-recorded flight tracks & replay */
    PK_PAGE_TOOLS,          /* Quick E6B flight calculators */
    /* Page 2: Connect & System (8 tiles) */
    PK_PAGE_CONNECT,        /* Standalone Phone / App / BLE / Wi-Fi / GDL90 hub */
    PK_PAGE_RECORDINGS,     /* Full SD airband recordings directory */
    PK_PAGE_DIAG,
    PK_PAGE_CAL,
    PK_PAGE_SETTINGS,
    PK_PAGE_STORAGE,
    PK_PAGE_ABOUT_FW,       /* Device info + V5 firmware maintenance */
    /* Auxiliary / subpages pushed from parent pages */
    PK_PAGE_ANT_ADV,
    PK_PAGE_FW_MAINT,
    PK_PAGE_BATTERY,        /* Standalone Battery & Power telemetry + curve */
    PK_PAGE_COUNT
} pk_page_id_t;

typedef struct {
    pk_page_id_t stack[PK_ROUTER_MAX_DEPTH];
    int depth;          /* always >= 1; stack[0] is always PK_PAGE_HOME */
    int home_page;      /* 0 = Flight (1/2), 1 = Connect & System (2/2) */
    bool power_modal;   /* true when Power management modal is open */
    bool day_theme;     /* false = cockpit night (default), true = day */
} pk_router_t;

void pk_router_init(pk_router_t *r);
pk_page_id_t pk_router_current(const pk_router_t *r);
bool pk_router_can_back(const pk_router_t *r);

/* Push page onto navigation stack. Pushing PK_PAGE_HOME resets to Home.
 * Pushing a page that is already top is a no-op. Closes power modal. */
void pk_router_push(pk_router_t *r, pk_page_id_t page);

/* Pop top page and return to exact caller. Never pops below PK_PAGE_HOME.
 * If power_modal is open, closes power_modal first. */
void pk_router_pop(pk_router_t *r);

/* Jump straight to Home checkerboard (preserves home_page 0/1). */
void pk_router_home(pk_router_t *r);

/* Switch Home checkerboard page (0 = Flight 1/2, 1 = Connect & System 2/2). */
void pk_router_set_home_page(pk_router_t *r, int page_idx);

/* Open/close Power Management modal. */
void pk_router_set_power_modal(pk_router_t *r, bool open);

#ifdef __cplusplus
}
#endif
