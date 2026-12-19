#include "pk_input.h"

#include <stdlib.h>
#include <string.h>

void pk_input_init(pk_input_state_t *st)
{
    if (st) memset(st, 0, sizeof(*st));
}

void pk_input_cancel(pk_input_state_t *st)
{
    if (!st) return;
    if (st->pressed) {
        st->cancelled = true;
        st->dragging  = false;
    }
}

pk_input_kind_t pk_input_update(pk_input_state_t *st, bool pressed,
                                int x, int y, int64_t now_ms,
                                pk_input_event_t *ev)
{
    pk_input_event_t out = {0};
    if (!st) {
        if (ev) *ev = out;
        return PK_INPUT_NONE;
    }

    if (pressed) {
        if (!st->pressed) {
            /* New press */
            st->pressed   = true;
            st->dragging  = false;
            st->cancelled = false;
            st->down_x    = x;
            st->down_y    = y;
            st->last_x    = x;
            st->last_y    = y;
            st->down_ms   = now_ms;

            out.kind   = PK_INPUT_DOWN;
            out.x      = x;
            out.y      = y;
            out.down_x = x;
            out.down_y = y;
        } else if (st->cancelled) {
            st->last_x = x;
            st->last_y = y;
            out.kind = PK_INPUT_NONE;
        } else {
            st->last_x = x;
            st->last_y = y;
            const int dx = x - st->down_x;
            const int dy = y - st->down_y;
            if (!st->dragging &&
                (abs(dx) >= PK_INPUT_DRAG_PX || abs(dy) >= PK_INPUT_DRAG_PX)) {
                st->dragging = true;
            }
            out.kind     = PK_INPUT_MOVE;
            out.x        = x;
            out.y        = y;
            out.down_x   = st->down_x;
            out.down_y   = st->down_y;
            out.dx       = dx;
            out.dy       = dy;
            out.dragging = st->dragging;
            out.hold_ms  = (now_ms > st->down_ms) ? (uint32_t)(now_ms - st->down_ms) : 0;
        }
    } else if (st->pressed) {
        /* Release */
        const bool was_drag = st->dragging;
        const bool was_canc = st->cancelled;
        const int dx = st->last_x - st->down_x;
        const int dy = st->last_y - st->down_y;
        const uint32_t hold = (now_ms > st->down_ms) ? (uint32_t)(now_ms - st->down_ms) : 0;

        out.x        = st->last_x;
        out.y        = st->last_y;
        out.down_x   = st->down_x;
        out.down_y   = st->down_y;
        out.dx       = dx;
        out.dy       = dy;
        out.dragging = was_drag;
        out.hold_ms  = hold;
        out.kind     = (was_drag || was_canc) ? PK_INPUT_UP : PK_INPUT_TAP;

        st->pressed   = false;
        st->dragging  = false;
        st->cancelled = false;
    }

    if (ev) *ev = out;
    return out.kind;
}
