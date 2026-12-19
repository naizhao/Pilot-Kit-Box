/* Host unit tests for pk_scroll.h kinetic inertia & rubber-band overscroll physics. */
#include "pk_scroll.h"

#include <assert.h>
#include <stdio.h>

static void test_flick_coasts_and_settles(void)
{
    pk_scroll_t s;
    pk_scroll_reset(&s, 0.0f);
    const int max_scroll = 600;
    int64_t t = 1000000;

    pk_scroll_begin(&s, 300, max_scroll, t);
    for (int i = 1; i <= 5; ++i) {
        t += 16000; /* 16 ms frames */
        pk_scroll_drag(&s, 300, 300 - i * 24, max_scroll, t);
    }
    const float pos_at_release = s.pos;
    assert(pos_at_release > 100.0f);
    pk_scroll_release(&s, max_scroll, t + 16000);
    assert(s.animating);
    assert(s.vel > 400.0f);

    int frames = 0;
    while (s.animating && frames < 200) {
        t += 33000;
        pk_scroll_step(&s, max_scroll, t);
        frames++;
    }
    assert(!s.animating);
    assert(s.pos > pos_at_release + 80.0f); /* coasted significantly past release */
    assert(s.pos <= (float)max_scroll);
}

static void test_rubber_band_top_and_bounce_back(void)
{
    pk_scroll_t s;
    pk_scroll_reset(&s, 0.0f);
    const int max_scroll = 400;
    int64_t t = 1000000;

    pk_scroll_begin(&s, 100, max_scroll, t);
    t += 20000;
    pk_scroll_drag(&s, 100, 260, max_scroll, t); /* pull down 160 px past top */
    assert(s.pos < 0.0f);
    assert(s.pos > -80.0f); /* soft rubber-band resistance (< raw 160 px) */

    pk_scroll_release(&s, max_scroll, t + 16000);
    assert(s.animating);

    int frames = 0;
    while (s.animating && frames < 150) {
        t += 33000;
        pk_scroll_step(&s, max_scroll, t);
        frames++;
    }
    assert(!s.animating);
    assert(pk_scroll_pos_int(&s) == 0);
}

static void test_fast_flick_hits_bottom_and_bounces_back(void)
{
    pk_scroll_t s;
    pk_scroll_reset(&s, 300.0f);
    const int max_scroll = 400;
    int64_t t = 1000000;

    pk_scroll_begin(&s, 380, max_scroll, t);
    for (int i = 1; i <= 4; ++i) {
        t += 16000;
        pk_scroll_drag(&s, 380, 380 - i * 32, max_scroll, t);
    }
    pk_scroll_release(&s, max_scroll, t + 16000);
    assert(s.animating);

    float max_seen = s.pos;
    int frames = 0;
    while (s.animating && frames < 200) {
        t += 33000;
        pk_scroll_step(&s, max_scroll, t);
        if (s.pos > max_seen) max_seen = s.pos;
        frames++;
    }
    assert(max_seen > (float)max_scroll + 2.0f); /* visible jelly overshoot */
    assert(!s.animating);
    assert(pk_scroll_pos_int(&s) == max_scroll);
}

static void test_hold_before_release_does_not_flick(void)
{
    pk_scroll_t s;
    pk_scroll_reset(&s, 100.0f);
    int64_t t = 1000000;
    pk_scroll_begin(&s, 300, 500, t);
    t += 16000;
    pk_scroll_drag(&s, 300, 220, 500, t);
    /* Hold still for 150 ms before lifting */
    pk_scroll_release(&s, 500, t + 150000);
    assert(!s.animating);
    assert(s.vel == 0.0f);
}

static void test_low_fps_edge_return_monotonic_no_bounce(void)
{
    /* Real 14-15 FPS (~65 ms/frame) and 10 FPS (~100 ms/frame): pulling past
     * top or bottom edge and releasing must return smoothly to the exact edge
     * with ZERO sign-flip oscillation and ZERO rebound into the interior. */
    const int64_t frame_us_cases[2] = { 65000, 100000 };
    for (int c = 0; c < 2; ++c) {
        const int64_t fdt = frame_us_cases[c];
        const int max_scroll = 300;
        pk_scroll_t s;
        pk_scroll_reset(&s, 0.0f);
        int64_t t = 1000000;
        pk_scroll_begin(&s, 100, max_scroll, t);
        pk_scroll_drag(&s, 100, 260, max_scroll, t + fdt);
        pk_scroll_release(&s, max_scroll, t + 2 * fdt);
        assert(s.animating && s.pos < -10.0f);

        float prev = s.pos;
        bool was_returning = (s.vel >= 0.0f);
        int frames = 0;
        t += 2 * fdt;
        while (s.animating && frames < 40) {
            t += fdt;
            pk_scroll_step(&s, max_scroll, t);
            /* Must never rebound past 0 into interior or oscillate backwards once returning */
            assert(s.pos <= 0.0f);
            if (was_returning) assert(s.pos >= prev - 0.01f);
            was_returning = (s.vel >= 0.0f);
            prev = s.pos;
            frames++;
        }
        assert(!s.animating);
        assert(pk_scroll_pos_int(&s) == 0);
        assert(frames < 20);
    }
}

int main(void)
{
    test_flick_coasts_and_settles();
    test_rubber_band_top_and_bounce_back();
    test_fast_flick_hits_bottom_and_bounces_back();
    test_hold_before_release_does_not_flick();
    test_low_fps_edge_return_monotonic_no_bounce();
    puts("PASS test_pk_scroll");
    return 0;
}
