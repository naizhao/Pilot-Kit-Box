/*
 * pk_scroll.h — Reusable UI v2 Kinetic Inertia & Rubber-Band Overscroll Physics.
 *
 * Features:
 *   - Smooth velocity estimation during touch drag (EMA + pause decay so a
 *     hold-then-release never misfires an accidental flick)
 *   - Progressive rubber-band overscroll resistance past [0, max_scroll]
 *   - Silky exponential deceleration coasting after finger lift
 *   - Soft boundary overshoot + critically-damped jelly bounce back to edge
 *
 * Pure C11 + <math.h>, zero dynamic allocation, safe for firmware & host tests.
 */
#pragma once

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    float   pos;          /* current scroll offset in px (may overscroll <0 or >max) */
    float   vel;          /* current velocity in px/s */
    float   anchor_pos;   /* logical unclamped scroll offset at drag start */
    int     last_y;       /* previous finger Y sample */
    int64_t last_us;      /* timestamp of previous drag/step sample */
    bool    dragging;     /* finger is actively dragging */
    bool    animating;    /* coasting or springing back */
} pk_scroll_t;

#define PK_SCROLL_OVERSCROLL_MAX_PX  68.0f
#define PK_SCROLL_MAX_VEL_PX_S       2600.0f
#define PK_SCROLL_MIN_FLICK_VEL      45.0f
#define PK_SCROLL_STOP_VEL           16.0f
#define PK_SCROLL_FRICTION_RATE      3.8f     /* exp(-3.8 * dt) smooth glide */
#define PK_SCROLL_SPRING_OMEGA       13.0f    /* critically-damped natural freq (rad/s) */

static inline float pk_scroll_rubber_band(float over)
{
    /* Progressive iOS-like resistance: ~0.48x at 0 px, smoothly saturating at MAX. */
    if (over <= 0.0f) return 0.0f;
    float r = (over * 0.48f) / (1.0f + over / 140.0f);
    return (r > PK_SCROLL_OVERSCROLL_MAX_PX) ? PK_SCROLL_OVERSCROLL_MAX_PX : r;
}

static inline void pk_scroll_reset(pk_scroll_t *s, float pos)
{
    if (!s) return;
    s->pos        = pos;
    s->vel        = 0.0f;
    s->anchor_pos = pos;
    s->last_y     = 0;
    s->last_us    = 0;
    s->dragging   = false;
    s->animating  = false;
}

static inline void pk_scroll_begin(pk_scroll_t *s, int y, int max_scroll, int64_t now_us)
{
    if (!s) return;
    /* Catch in-flight animation cleanly on touch down */
    if (s->pos < 0.0f) s->pos = 0.0f;
    if (max_scroll >= 0 && s->pos > (float)max_scroll) s->pos = (float)max_scroll;
    s->anchor_pos = s->pos;
    s->vel        = 0.0f;
    s->last_y     = y;
    s->last_us    = now_us;
    s->dragging   = true;
    s->animating  = false;
}

static inline void pk_scroll_drag(pk_scroll_t *s, int press_y, int cur_y,
                                  int max_scroll, int64_t now_us)
{
    if (!s) return;
    if (max_scroll < 0) max_scroll = 0;

    if (!s->dragging) {
        pk_scroll_begin(s, press_y, max_scroll, now_us);
    }

    const float raw = s->anchor_pos - (float)(cur_y - press_y);
    float target;
    if (raw < 0.0f) {
        target = -pk_scroll_rubber_band(-raw);
    } else if (raw > (float)max_scroll) {
        target = (float)max_scroll + pk_scroll_rubber_band(raw - (float)max_scroll);
    } else {
        target = raw;
    }

    const float dt = (s->last_us > 0 && now_us > s->last_us)
                         ? (float)(now_us - s->last_us) * 1e-6f
                         : 0.016f;
    if (dt >= 0.002f && dt <= 0.25f) {
        const float inst_v = -(float)(cur_y - s->last_y) / dt;
        /* EMA smooths noisy touch controller timestamps while keeping flicks crisp */
        s->vel = s->vel * 0.35f + inst_v * 0.65f;
        if (s->vel >  PK_SCROLL_MAX_VEL_PX_S) s->vel =  PK_SCROLL_MAX_VEL_PX_S;
        if (s->vel < -PK_SCROLL_MAX_VEL_PX_S) s->vel = -PK_SCROLL_MAX_VEL_PX_S;
    } else if (dt > 0.25f) {
        s->vel = 0.0f;
    }

    s->pos     = target;
    s->last_y  = cur_y;
    s->last_us = now_us;
}

static inline void pk_scroll_release(pk_scroll_t *s, int max_scroll, int64_t now_us)
{
    if (!s) return;
    if (max_scroll < 0) max_scroll = 0;
    s->dragging = false;

    /* If finger stopped moving for >90 ms before lifting, treat as intentional stop */
    if (s->last_us > 0 && now_us > s->last_us && (now_us - s->last_us) > 90000LL) {
        s->vel = 0.0f;
    }
    if (fabsf(s->vel) < PK_SCROLL_MIN_FLICK_VEL) {
        s->vel = 0.0f;
    }

    const bool overscrolled = (s->pos < -0.5f) || (s->pos > (float)max_scroll + 0.5f);
    if (overscrolled) {
        /* Dampen outward flick velocity when already stretched at edge */
        if ((s->pos < 0.0f && s->vel < 0.0f) || (s->pos > (float)max_scroll && s->vel > 0.0f)) {
            s->vel *= 0.25f;
        }
        s->animating = true;
    } else if (fabsf(s->vel) >= PK_SCROLL_MIN_FLICK_VEL) {
        s->animating = true;
    } else {
        s->pos       = (s->pos < 0.0f) ? 0.0f : (s->pos > (float)max_scroll ? (float)max_scroll : s->pos);
        s->vel       = 0.0f;
        s->animating = false;
    }
    s->last_us = now_us;
}

static inline void pk_scroll_cancel(pk_scroll_t *s, int max_scroll)
{
    if (!s) return;
    if (max_scroll < 0) max_scroll = 0;
    s->dragging = false;
    if (s->pos < 0.0f || s->pos > (float)max_scroll) {
        s->vel       = 0.0f;
        s->animating = true;
    }
}

/* Advance kinetic inertia & rubber-band spring by one frame; returns true while moving. */
static inline bool pk_scroll_step(pk_scroll_t *s, int max_scroll, int64_t now_us)
{
    if (!s) return false;
    if (max_scroll < 0) max_scroll = 0;
    if (s->dragging) return false;

    /* Clamp stale pos if content shrank while idle */
    if (!s->animating) {
        if (s->pos < 0.0f) s->pos = 0.0f;
        if (s->pos > (float)max_scroll) s->pos = (float)max_scroll;
        return false;
    }

    float dt = (s->last_us > 0 && now_us > s->last_us)
                   ? (float)(now_us - s->last_us) * 1e-6f
                   : 0.033f;
    s->last_us = now_us;
    if (dt < 0.004f) dt = 0.004f;
    if (dt > 0.060f) dt = 0.060f;

    const float fmax = (float)max_scroll;
    if (s->pos < 0.0f || s->pos > fmax) {
        /* Exact closed-form critically-damped spring (unconditionally stable at
         * ANY frame rate — 10 FPS, 15 FPS, 30 FPS, 60 FPS — with zero Euler
         * oscillation and zero rebound past the edge into the content area). */
        const float edge = (s->pos < 0.0f) ? 0.0f : fmax;
        const float x0   = s->pos - edge;
        const float v0   = s->vel;
        const float w    = PK_SCROLL_SPRING_OMEGA;
        const float e    = expf(-w * dt);
        const float c2   = v0 + w * x0;
        float xn         = (x0 + c2 * dt) * e;
        float vn         = (v0 - w * c2 * dt) * e;
        if (xn < -PK_SCROLL_OVERSCROLL_MAX_PX) {
            xn = -PK_SCROLL_OVERSCROLL_MAX_PX;
            if (vn < 0.0f) vn = 0.0f;
        } else if (xn > PK_SCROLL_OVERSCROLL_MAX_PX) {
            xn = PK_SCROLL_OVERSCROLL_MAX_PX;
            if (vn > 0.0f) vn = 0.0f;
        }
        s->pos = edge + xn;
        s->vel = vn;

        const bool crossed = (x0 < 0.0f && xn >= -0.4f) || (x0 > 0.0f && xn <= 0.4f);
        const bool settled = (fabsf(xn) < 0.6f && fabsf(vn) < 16.0f);
        if (crossed || settled) {
            s->pos       = edge;
            s->vel       = 0.0f;
            s->animating = false;
        }
    } else {
        /* Smooth coasting with exponential friction */
        const float prev = s->pos;
        s->pos += s->vel * dt;
        s->vel *= expf(-PK_SCROLL_FRICTION_RATE * dt);

        /* Softly dampen velocity on boundary impact so fast flicks produce a jelly bounce */
        if (prev >= 0.0f && s->pos < 0.0f) {
            s->vel *= 0.42f;
        } else if (prev <= fmax && s->pos > fmax) {
            s->vel *= 0.42f;
        }

        if (s->pos >= 0.0f && s->pos <= fmax && fabsf(s->vel) < PK_SCROLL_STOP_VEL) {
            s->vel       = 0.0f;
            s->animating = false;
        }
    }
    return s->animating;
}

static inline int pk_scroll_pos_int(const pk_scroll_t *s)
{
    return s ? (int)lroundf(s->pos) : 0;
}

static inline int pk_scroll_clamped_int(const pk_scroll_t *s, int max_scroll)
{
    int p = pk_scroll_pos_int(s);
    if (max_scroll < 0) max_scroll = 0;
    if (p < 0) return 0;
    if (p > max_scroll) return max_scroll;
    return p;
}
