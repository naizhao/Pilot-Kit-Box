/*
 * pk_input.h — Zero-LVGL single-source touch & gesture state machine.
 *
 * Pure C (no FreeRTOS / ESP-IDF dependencies) so host unit tests verify every
 * edge case directly. Once pointer movement exceeds PK_INPUT_DRAG_PX, TAP is
 * permanently cancelled for that press — eliminating swipe-vs-tap misclicks.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PK_INPUT_DRAG_PX 14

typedef enum {
    PK_INPUT_NONE = 0,
    PK_INPUT_DOWN,      /* finger touched down this frame */
    PK_INPUT_MOVE,      /* finger still pressed (check ev.dragging) */
    PK_INPUT_TAP,       /* finger released cleanly without dragging */
    PK_INPUT_UP,        /* finger released after drag (or cancelled) */
} pk_input_kind_t;

typedef struct {
    pk_input_kind_t kind;
    int x, y;           /* current (or release) coordinates */
    int down_x, down_y; /* initial touch-down coordinates */
    int dx, dy;         /* delta from down_x/down_y */
    bool dragging;      /* true once movement crossed PK_INPUT_DRAG_PX */
    uint32_t hold_ms;   /* elapsed ms since down */
} pk_input_event_t;

typedef struct {
    bool pressed;
    bool dragging;
    bool cancelled;
    int down_x, down_y;
    int last_x, last_y;
    int64_t down_ms;
} pk_input_state_t;

void pk_input_init(pk_input_state_t *st);

/* Cancel current press (e.g. on page switch or screen sleep) so lifting the
 * finger never triggers a stray TAP on the newly opened page. */
void pk_input_cancel(pk_input_state_t *st);

/* Feed one frame's raw touch sample. Returns ev->kind (PK_INPUT_NONE if idle). */
pk_input_kind_t pk_input_update(pk_input_state_t *st, bool pressed,
                                int x, int y, int64_t now_ms,
                                pk_input_event_t *ev);

#ifdef __cplusplus
}
#endif
