/* Host unit tests for pk_input.c (zero-LVGL gesture state machine).
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I firmware/main \
 *      -o /tmp/test_pk_input firmware/test/test_pk_input.c \
 *      && /tmp/test_pk_input
 */
#include <assert.h>
#include <stdio.h>

#include "../main/pk_input.c"

static void test_clean_tap_and_small_jitter(void)
{
    pk_input_state_t st;
    pk_input_event_t ev;
    pk_input_init(&st);

    assert(pk_input_update(&st, false, 0, 0, 10, &ev) == PK_INPUT_NONE);
    assert(pk_input_update(&st, true, 100, 200, 20, &ev) == PK_INPUT_DOWN);
    assert(ev.x == 100 && ev.y == 200 && !ev.dragging);

    /* Small jitter (< PK_INPUT_DRAG_PX) must still register as TAP on release */
    assert(pk_input_update(&st, true, 106, 195, 50, &ev) == PK_INPUT_MOVE);
    assert(!ev.dragging && ev.hold_ms == 30);

    assert(pk_input_update(&st, false, 0, 0, 80, &ev) == PK_INPUT_TAP);
    assert(ev.x == 106 && ev.y == 195 && ev.down_x == 100 && ev.down_y == 200);
    assert(!ev.dragging && ev.hold_ms == 60);
    assert(pk_input_update(&st, false, 0, 0, 100, &ev) == PK_INPUT_NONE);
}

static void test_drag_permanently_cancels_tap(void)
{
    pk_input_state_t st;
    pk_input_event_t ev;
    pk_input_init(&st);

    assert(pk_input_update(&st, true, 300, 240, 100, &ev) == PK_INPUT_DOWN);
    assert(pk_input_update(&st, true, 320, 240, 130, &ev) == PK_INPUT_MOVE);
    assert(ev.dragging && ev.dx == 20);

    /* Even if finger drags back to exact start point, TAP must NOT fire */
    assert(pk_input_update(&st, true, 300, 240, 160, &ev) == PK_INPUT_MOVE);
    assert(ev.dragging);
    assert(pk_input_update(&st, false, 0, 0, 190, &ev) == PK_INPUT_UP);
    assert(ev.dragging);
}

static void test_cancel_suppresses_tap_on_page_switch(void)
{
    pk_input_state_t st;
    pk_input_event_t ev;
    pk_input_init(&st);

    assert(pk_input_update(&st, true, 50, 50, 10, &ev) == PK_INPUT_DOWN);
    pk_input_cancel(&st);
    assert(pk_input_update(&st, true, 51, 51, 30, &ev) == PK_INPUT_NONE);
    assert(pk_input_update(&st, false, 0, 0, 60, &ev) == PK_INPUT_UP);
}

int main(void)
{
    test_clean_tap_and_small_jitter();
    test_drag_permanently_cancels_tap();
    test_cancel_suppresses_tap_on_page_switch();
    printf("PASS test_pk_input\n");
    return 0;
}
