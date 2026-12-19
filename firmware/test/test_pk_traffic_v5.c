/* Host unit test for pk_traffic_v5 CPA/TA, fast-breathing pulse & ring-hit logic. */
#include <math.h>
#include <stdio.h>

#ifndef PK_TRAFFIC_V5_HOST_TEST
#define PK_TRAFFIC_V5_HOST_TEST
#endif
#include "../main/pk_traffic_v5.c"

static int s_fail = 0;
#define EXPECT(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        s_fail++; \
    } \
} while (0)

int main(void)
{
    /* 1. Head-on converging target at 2.5 NM, +400 ft -> MUST trigger TA */
    pk_traffic_cpa_t c1 = pk_traffic_calc_cpa(
        2.5f, 0.0f,
        true, 0.0f, 120.0f,
        true, 180.0f, 180.0f,
        true, 400, false);
    EXPECT(c1.closing, "head-on is closing");
    EXPECT(c1.is_ta, "head-on close alt triggers TA");
    EXPECT(c1.d_cpa_nm < 0.2f, "head-on CPA near 0 NM");
    EXPECT(c1.t_cpa_s > 20.0f && c1.t_cpa_s < 40.0f, "head-on CPA time ~30s");

    /* 2. Head-on but 3000 ft higher -> closing, NOT TA */
    pk_traffic_cpa_t c2 = pk_traffic_calc_cpa(
        2.5f, 0.0f,
        true, 0.0f, 120.0f,
        true, 180.0f, 180.0f,
        true, 3000, false);
    EXPECT(c2.closing, "high head-on still closing");
    EXPECT(!c2.is_ta, "3000 ft vertical sep must NOT trigger TA");

    /* 3. Diverging target flying away -> NOT closing, NOT TA */
    pk_traffic_cpa_t c3 = pk_traffic_calc_cpa(
        3.0f, 90.0f,
        true, 270.0f, 100.0f,
        true, 90.0f, 180.0f,
        true, 200, false);
    EXPECT(!c3.closing && !c3.is_ta, "diverging target is clear");

    /* 4. Ground aircraft -> never triggers airborne TA */
    pk_traffic_cpa_t c4 = pk_traffic_calc_cpa(
        0.5f, 0.0f,
        true, 0.0f, 100.0f,
        true, 180.0f, 15.0f,
        true, 0, true);
    EXPECT(!c4.is_ta, "ground traffic suppressed from airborne TA");

    /* 5. Fast-breathing pulse range 55..255 across 460 ms period */
    uint8_t a0 = pk_traffic_breath_alpha(0LL);
    uint8_t a_mid = pk_traffic_breath_alpha(230000LL);
    EXPECT(a0 == 255u, "phase 0 peak brightness 255");
    EXPECT(a_mid <= 60u && a_mid >= 50u, "half-period trough ~55");

    /* 6. Tap outside radar ring vs inside radar ring */
    EXPECT(!pk_traffic_is_outside_ring(260, 260, 260, 260, 186), "center is inside");
    EXPECT(!pk_traffic_is_outside_ring(260 + 180, 260, 260, 260, 186), "r=180 is inside");
    EXPECT(pk_traffic_is_outside_ring(260 + 190, 260, 260, 260, 186), "r=190 is outside");
    EXPECT(pk_traffic_is_outside_ring(20, 70, 260, 260, 186), "corner outside ring triggers zoom");

    /* 7. Clockwise radar sweep angle [0, 360) with 4.0 s period */
    EXPECT(fabsf(pk_traffic_sweep_angle_deg(0LL) - 0.0f) < 0.01f, "t=0s is 0 deg");
    EXPECT(fabsf(pk_traffic_sweep_angle_deg(1000000LL) - 90.0f) < 0.01f, "t=1s is 90 deg");
    EXPECT(fabsf(pk_traffic_sweep_angle_deg(2000000LL) - 180.0f) < 0.01f, "t=2s is 180 deg");
    EXPECT(fabsf(pk_traffic_sweep_angle_deg(3000000LL) - 270.0f) < 0.01f, "t=3s is 270 deg");
    EXPECT(fabsf(pk_traffic_sweep_angle_deg(4000000LL) - 0.0f) < 0.01f, "t=4s wraps to 0 deg");
    EXPECT(fabsf(pk_traffic_sweep_angle_deg(-1000000LL) - 270.0f) < 0.01f, "negative timestamp wraps cleanly");

    if (s_fail == 0) {
        printf("test_pk_traffic_v5: ALL PASSED (0 fail)\n");
        return 0;
    }
    fprintf(stderr, "test_pk_traffic_v5: %d FAILED\n", s_fail);
    return 1;
}
