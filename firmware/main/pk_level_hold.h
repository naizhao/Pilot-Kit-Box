/*
 * pk_level_hold.h — Shared 1-second press-and-hold state machine for all
 * touchscreen "Level / 调平" buttons (Home footer + Calibration Wizard).
 *
 * Pure C11 header-only helper (no IDF dependencies) so host tests verify
 * short-tap rejection, drag-out cancellation, 0..1 progress, single-shot
 * commit at 1000 ms, and green completion flash.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PK_LEVEL_HOLD_MS   1000
#define PK_LEVEL_FLASH_MS   350

typedef enum {
    PK_LEVEL_HOLD_NONE = 0,
    PK_LEVEL_HOLD_PROGRESS,
    PK_LEVEL_HOLD_COMMIT,     /* held full 1000 ms -> execute tare once */
    PK_LEVEL_HOLD_SHORT_TAP,  /* released before 1000 ms -> show hint toast */
    PK_LEVEL_HOLD_CANCELLED,  /* finger dragged off button */
} pk_level_hold_event_t;

typedef struct {
    bool    holding;
    bool    fired;
    int64_t down_ms;
    int64_t flash_until_ms;
} pk_level_hold_t;

static inline void pk_level_hold_reset(pk_level_hold_t *h)
{
    if (!h) return;
    h->holding = false;
    h->fired   = false;
    h->down_ms = 0;
}

static inline void pk_level_hold_down(pk_level_hold_t *h, int64_t now_ms)
{
    if (!h) return;
    h->holding = true;
    h->fired   = false;
    h->down_ms = now_ms;
}

static inline pk_level_hold_event_t pk_level_hold_tick(pk_level_hold_t *h,
                                                       int64_t now_ms,
                                                       bool inside_btn)
{
    if (!h || !h->holding) return PK_LEVEL_HOLD_NONE;
    if (!inside_btn) {
        h->holding = false;
        h->fired   = false;
        return PK_LEVEL_HOLD_CANCELLED;
    }
    if (!h->fired && (now_ms - h->down_ms) >= PK_LEVEL_HOLD_MS) {
        h->fired          = true;
        h->holding        = false;
        h->flash_until_ms = now_ms + PK_LEVEL_FLASH_MS;
        return PK_LEVEL_HOLD_COMMIT;
    }
    return PK_LEVEL_HOLD_PROGRESS;
}

static inline pk_level_hold_event_t pk_level_hold_up(pk_level_hold_t *h)
{
    if (!h) return PK_LEVEL_HOLD_NONE;
    const bool short_tap = h->holding && !h->fired;
    h->holding = false;
    h->fired   = false;
    return short_tap ? PK_LEVEL_HOLD_SHORT_TAP : PK_LEVEL_HOLD_NONE;
}

/* Returns [0.0, 1.0] while actively holding, or -1.0f when idle. */
static inline float pk_level_hold_progress(const pk_level_hold_t *h, int64_t now_ms)
{
    if (!h || !h->holding) return -1.0f;
    const int64_t held = now_ms - h->down_ms;
    if (held <= 0) return 0.0f;
    if (held >= PK_LEVEL_HOLD_MS) return 1.0f;
    return (float)held / (float)PK_LEVEL_HOLD_MS;
}

static inline bool pk_level_hold_flashing(const pk_level_hold_t *h, int64_t now_ms)
{
    return h && h->flash_until_ms > 0 && now_ms < h->flash_until_ms;
}

static inline bool pk_level_hold_animating(const pk_level_hold_t *h, int64_t now_ms)
{
    return h && (h->holding || pk_level_hold_flashing(h, now_ms));
}

#ifdef __cplusplus
}
#endif
