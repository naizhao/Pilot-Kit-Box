/*
 * test_imu_mount_align.c — Comprehensive host verification for:
 *   1. Exact 3D right-multiply mounting calibration (zero horizon drift across
 *      0..360 deg heading turns, zero gimbal lock, pitch/roll/heading/accel
 *      consistency).
 *   2. Automatic forward-direction ("nose") alignment from straight positive
 *      acceleration on arbitrary side-window mounts (-45, -90, +45, 180 deg,
 *      with or without prior Level press, with 1 s GPS latency).
 *   3. Adversarial / negative-case rejection: braking (180 deg reverse),
 *      turning while accelerating (centripetal), handheld shaking / walking,
 *      and wind-shear GPS speed jump without matching IMU acceleration.
 *   4. Re-lock when moved to another window, and cruise Level trim preserving
 *      locked nose yaw (taildragger scenario).
 *   5. Shared 1-second press-and-hold Level button state machine
 *      (pk_level_hold.h): short-tap rejection, drag-out cancel, progress 0..1,
 *      single-shot commit at 1000 ms, and green flash.
 *
 * Build & run:
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I firmware/main \
 *      -o /tmp/test_imu_mount_align firmware/test/test_imu_mount_align.c \
 *      firmware/main/pk_imu_mount_align.c -lm && /tmp/test_imu_mount_align
 */
#include "pk_imu_mount_align.h"
#include "pk_level_hold.h"

#include <math.h>
#include <stdbool.h>
#include <stdio.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define DEG2RAD ((float)M_PI / 180.0f)
#define MPS_TO_KT 1.9438445f

static int g_checks = 0;
static int g_fail = 0;

static void check_true(const char *what, bool cond)
{
    g_checks++;
    if (!cond) {
        printf("  [FAIL] %s\n", what);
        g_fail++;
    }
}

static void check_ang(const char *what, float got, float want, float tol)
{
    g_checks++;
    float d = pk_imu_wrap180(got - want);
    if (fabsf(d) > tol) {
        printf("  [FAIL] %-44s got=%+8.2f want=%+8.2f tol=%.2f\n",
               what, (double)got, (double)want, (double)tol);
        g_fail++;
    }
}

static void check_num(const char *what, float got, float want, float tol)
{
    g_checks++;
    if (fabsf(got - want) > tol) {
        printf("  [FAIL] %-44s got=%+8.3f want=%+8.3f tol=%.3f\n",
               what, (double)got, (double)want, (double)tol);
        g_fail++;
    }
}

/* ZYX Tait-Bryan Euler (deg) -> unit quaternion q = Rz(yaw)·Ry(pitch)·Rx(roll). */
static void euler_to_quat(float roll_deg, float pitch_deg, float yaw_deg, float q[4])
{
    const float r = roll_deg * DEG2RAD * 0.5f;
    const float p = pitch_deg * DEG2RAD * 0.5f;
    const float y = yaw_deg * DEG2RAD * 0.5f;
    const float cr = cosf(r), sr = sinf(r);
    const float cp = cosf(p), sp = sinf(p);
    const float cy = cosf(y), sy = sinf(y);
    q[0] = cr * cp * cy + sr * sp * sy;
    q[1] = sr * cp * cy - cr * sp * sy;
    q[2] = cr * sp * cy + sr * cp * sy;
    q[3] = cr * cp * sy - sr * sp * cy;
    pk_imu_quat_norm(q);
}

/* Given true aircraft pose q_ac_true and constant box-in-aircraft mount q_b2a,
 * return box pose q_box = q_ac_true · q_b2a and box-frame linear acceleration
 * for a given aircraft-frame linear acceleration a_ac. */
static void sim_box_from_aircraft(const float q_ac_true[4],
                                  const float q_b2a[4],
                                  const float a_ac[3],
                                  float q_box_out[4],
                                  float a_box_out[3])
{
    pk_imu_quat_mul(q_ac_true, q_b2a, q_box_out);
    pk_imu_quat_norm(q_box_out);
    if (a_ac && a_box_out) {
        /* a_box = R_{ac->box} * a_ac = conj(q_b2a) * a_ac * q_b2a */
        pk_imu_quat_rotate_vec_inv(q_b2a, a_ac, a_box_out);
    }
}

/* Simulate a straight runway/road acceleration run with 1 Hz delayed GPS. */
static bool run_straight_accel(pk_imu_mount_align_t *st,
                               int64_t *t_us,
                               const float q_b2a[4],
                               float hdg_deg,
                               float pitch_deg,
                               float roll_deg,
                               float accel_mps2,
                               float dur_s,
                               float gs_start_kt,
                               int64_t gps_lag_us)
{
    bool committed = false;
    float q_ac[4];
    euler_to_quat(roll_deg, pitch_deg, hdg_deg, q_ac);

    /* Feed 0.5 s stationary baseline + initial GPS fix. */
    const float a_zero[3] = { 0.0f, 0.0f, 0.0f };
    float q_box[4], a_box[3];
    sim_box_from_aircraft(q_ac, q_b2a, a_zero, q_box, a_box);
    for (int i = 0; i < 25; ++i) {
        *t_us += 20000LL;
        pk_imu_mount_align_feed_attitude(st, *t_us, q_box, NULL, NULL, NULL, NULL);
        if (i == 0) {
            pk_imu_mount_align_feed_ground_motion(st, *t_us, true, gs_start_kt,
                                                  gs_start_kt >= 5.0f, hdg_deg);
        }
        pk_imu_mount_align_feed_accel(st, *t_us, a_box, NULL);
    }

    const int steps = (int)(dur_s / 0.02f);
    int64_t t_accel_start = *t_us;
    int64_t next_gps_us = *t_us + 1000000LL;

    for (int i = 0; i < steps; ++i) {
        *t_us += 20000LL;
        const float a_ac[3] = { accel_mps2, 0.0f, 0.0f };
        sim_box_from_aircraft(q_ac, q_b2a, a_ac, q_box, a_box);
        pk_imu_mount_align_feed_attitude(st, *t_us, q_box, NULL, NULL, NULL, NULL);
        if (pk_imu_mount_align_feed_accel(st, *t_us, a_box, NULL)) {
            committed = true;
        }
        if (*t_us >= next_gps_us) {
            next_gps_us += 1000000LL;
            float eff_s = (float)(*t_us - t_accel_start - gps_lag_us) * 1e-6f;
            if (eff_s < 0.0f) eff_s = 0.0f;
            float gs = gs_start_kt + accel_mps2 * eff_s * MPS_TO_KT;
            if (gs < 0.0f) gs = 0.0f;
            if (pk_imu_mount_align_feed_ground_motion(st, *t_us, true, gs,
                                                      gs >= 5.0f, hdg_deg)) {
                committed = true;
            }
        }
    }

    /* Coast 1.5 s after acceleration ends so delayed 1 Hz GPS confirms! */
    float final_gs = gs_start_kt + accel_mps2 * dur_s * MPS_TO_KT;
    if (final_gs < 0.0f) final_gs = 0.0f;
    for (int i = 0; i < 75; ++i) {
        *t_us += 20000LL;
        sim_box_from_aircraft(q_ac, q_b2a, a_zero, q_box, a_box);
        pk_imu_mount_align_feed_attitude(st, *t_us, q_box, NULL, NULL, NULL, NULL);
        if (pk_imu_mount_align_feed_accel(st, *t_us, a_box, NULL)) {
            committed = true;
        }
        if (*t_us >= next_gps_us) {
            next_gps_us += 1000000LL;
            float eff_s = (float)(*t_us - t_accel_start - gps_lag_us) * 1e-6f;
            if (eff_s > dur_s) eff_s = dur_s;
            if (eff_s < 0.0f) eff_s = 0.0f;
            float gs = gs_start_kt + accel_mps2 * eff_s * MPS_TO_KT;
            if (gs < 0.0f) gs = 0.0f;
            if (pk_imu_mount_align_feed_ground_motion(st, *t_us, true, gs,
                                                      gs >= 5.0f, hdg_deg)) {
                committed = true;
            }
        }
    }
    (void)final_gs;
    return committed;
}

/* Test 1: The exact user-reported scenario (left window -45 deg & -90 deg,
 * plus right window +45 deg & rear 180 deg, WITH tilted suction cup). */
static void test_side_window_auto_align(void)
{
    printf("Scenario 1: Side-window suction mounts auto-align + pure nose-down\n");
    const struct {
        const char *name;
        float mount_yaw;   /* box yaw relative to nose (-45 = left window) */
        float mount_pitch; /* suction cup tilt */
        float mount_roll;
        float hdg;
        bool  level_before_accel;
    } cases[] = {
        { "Left window -45 deg, level first",       -45.0f, +14.0f,  -8.0f, 120.0f, true  },
        { "Left window -90 deg, level first",       -90.0f, +10.0f, +12.0f, 270.0f, true  },
        { "Right window +45 deg, level first",      +45.0f, -12.0f,  +9.0f,  35.0f, true  },
        { "Left window -45 deg, accel THEN level",  -45.0f, +18.0f,  -6.0f, 210.0f, false },
        { "Rear-facing 180 deg, level first",       180.0f,  +8.0f,  +5.0f,  90.0f, true  },
    };

    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); ++c) {
        pk_imu_mount_align_t st;
        pk_imu_mount_align_init(&st);
        int64_t t_us = 1000000LL;

        float q_b2a[4];
        euler_to_quat(cases[c].mount_roll, cases[c].mount_pitch, cases[c].mount_yaw, q_b2a);

        float q_ac0[4], q_box0[4];
        euler_to_quat(0.0f, 0.0f, cases[c].hdg, q_ac0);
        sim_box_from_aircraft(q_ac0, q_b2a, NULL, q_box0, NULL);
        pk_imu_mount_align_feed_attitude(&st, t_us, q_box0, NULL, NULL, NULL, NULL);

        if (cases[c].level_before_accel) {
            check_true("level_now succeeds", pk_imu_mount_align_level_now(&st));
        }

        /* Straight takeoff / car acceleration (2.5 m/s^2 for 2.6 s, 1 s GPS lag). */
        bool locked = run_straight_accel(&st, &t_us, q_b2a, cases[c].hdg,
                                         0.0f, 0.0f, 2.5f, 2.6f, 2.0f, 900000LL);
        check_true(cases[c].name, locked);

        if (!cases[c].level_before_accel) {
            /* Now pilot levels AFTER auto-aligning — must yield exact result! */
            check_true("level_now after accel succeeds", pk_imu_mount_align_level_now(&st));
        }

        pk_imu_mount_status_t ms = {0};
        pk_imu_mount_align_status(&st, &ms);
        check_true("yaw_locked == true", ms.yaw_locked);
        check_ang("estimated mount_yaw matches physical", ms.mount_yaw_deg, cases[c].mount_yaw, 1.0f);

        /* NOW THE CRITICAL TEST: Aircraft pitches PURE NOSE DOWN -20 deg!
         * Previously showed pitch -14 + roll +14 ("往右前方下降").
         * Now MUST show roll = 0.0 deg, pitch = -20.0 deg, yaw = hdg! */
        float q_dive[4], q_box_dive[4], r, p, y;
        euler_to_quat(0.0f, -20.0f, cases[c].hdg, q_dive);
        sim_box_from_aircraft(q_dive, q_b2a, NULL, q_box_dive, NULL);
        pk_imu_mount_align_feed_attitude(&st, t_us + 20000LL, q_box_dive, NULL, &r, &p, &y);
        check_ang("pure nose-down -> roll == 0",   r,   0.0f, 0.5f);
        check_ang("pure nose-down -> pitch == -20", p, -20.0f, 0.5f);
        check_ang("pure nose-down -> yaw == hdg",  y, cases[c].hdg, 1.0f);

        /* Full 0..360 deg level turn: MUST have ZERO horizon drift! */
        for (int h = 0; h < 360; h += 45) {
            float q_turn[4], q_box_turn[4];
            euler_to_quat(0.0f, 0.0f, (float)h, q_turn);
            sim_box_from_aircraft(q_turn, q_b2a, NULL, q_box_turn, NULL);
            pk_imu_mount_align_feed_attitude(&st, t_us + 40000LL + h * 1000LL,
                                             q_box_turn, NULL, &r, &p, &y);
            check_ang("360 turn level -> roll == 0",  r, 0.0f, 0.3f);
            check_ang("360 turn level -> pitch == 0", p, 0.0f, 0.3f);
            check_ang("360 turn level -> yaw == h",   y, (float)h, 1.0f);
        }
    }
}

/* Test 2: Taildragger cruise Level trim preserves locked nose yaw! */
static void test_cruise_level_preserves_yaw(void)
{
    printf("Scenario 2: Cruise Level trim preserves locked nose yaw\n");
    pk_imu_mount_align_t st;
    pk_imu_mount_align_init(&st);
    int64_t t_us = 1000000LL;

    /* Box mounted on left window (-45 deg), ground 3-point attitude +10 deg nose-up. */
    float q_b2a[4];
    euler_to_quat(-5.0f, +12.0f, -45.0f, q_b2a);

    float q_ground[4], q_box[4];
    euler_to_quat(0.0f, +10.0f, 60.0f, q_ground);
    sim_box_from_aircraft(q_ground, q_b2a, NULL, q_box, NULL);
    pk_imu_mount_align_feed_attitude(&st, t_us, q_box, NULL, NULL, NULL, NULL);
    check_true("ground level", pk_imu_mount_align_level_now(&st));

    /* Takeoff roll locks nose direction (-45 deg). */
    check_true("takeoff roll locks",
               run_straight_accel(&st, &t_us, q_b2a, 60.0f, 10.0f, 0.0f,
                                  2.8f, 2.5f, 0.0f, 500000LL));

    /* Now in level cruise (true pitch = 0 deg, 10 deg lower than ground 3-point).
     * Pilot holds Level for 1 s to zero cruise pitch. */
    float q_cruise[4];
    euler_to_quat(0.0f, 0.0f, 180.0f, q_cruise);
    sim_box_from_aircraft(q_cruise, q_b2a, NULL, q_box, NULL);
    t_us += 100000LL;
    pk_imu_mount_align_feed_attitude(&st, t_us, q_box, NULL, NULL, NULL, NULL);
    check_true("cruise level", pk_imu_mount_align_level_now(&st));

    /* Verify nose-down -15 deg in cruise STILL reads pure pitch -15, roll 0! */
    float q_dive[4], r, p, y;
    euler_to_quat(0.0f, -15.0f, 180.0f, q_dive);
    sim_box_from_aircraft(q_dive, q_b2a, NULL, q_box, NULL);
    pk_imu_mount_align_feed_attitude(&st, t_us + 20000LL, q_box, NULL, &r, &p, &y);
    check_ang("post-cruise-level dive roll == 0",    r,   0.0f, 0.5f);
    check_ang("post-cruise-level dive pitch == -15", p, -15.0f, 0.5f);
    check_ang("post-cruise-level dive yaw == 180",   y, 180.0f, 1.0f);
}

/* Test 3: Negative / adversarial cases MUST be rejected (no false lock!). */
static void test_adversarial_rejections(void)
{
    printf("Scenario 3: Adversarial rejection (braking, turns, shaking, wind shear)\n");
    float q_b2a[4];
    euler_to_quat(0.0f, 0.0f, -45.0f, q_b2a);

    /* 3a: Hard braking (30 kt -> 5 kt, accel = -3.0 m/s^2) MUST NOT lock! */
    {
        pk_imu_mount_align_t st;
        pk_imu_mount_align_init(&st);
        int64_t t_us = 1000000LL;
        bool locked = run_straight_accel(&st, &t_us, q_b2a, 90.0f, 0.0f, 0.0f,
                                         -3.0f, 2.5f, 30.0f, 500000LL);
        pk_imu_mount_status_t ms;
        pk_imu_mount_align_status(&st, &ms);
        check_true("3a: braking rejected (return false)", !locked);
        check_true("3a: braking rejected (yaw_locked false)", !ms.yaw_locked);
    }

    /* 3b: Accelerating while turning right (yaw_rate = 10 deg/s) MUST NOT lock! */
    {
        pk_imu_mount_align_t st;
        pk_imu_mount_align_init(&st);
        int64_t t_us = 1000000LL;
        bool locked = false;
        pk_imu_mount_align_feed_ground_motion(&st, t_us, true, 5.0f, true, 90.0f);
        for (int i = 0; i < 150; ++i) {
            t_us += 20000LL;
            float hdg = 90.0f + (float)i * 0.2f; /* 10 deg/s turn */
            float q_ac[4], q_box[4], a_box[3];
            euler_to_quat(0.0f, 0.0f, hdg, q_ac);
            const float a_ac[3] = { 2.5f, 2.0f, 0.0f }; /* forward + centripetal */
            sim_box_from_aircraft(q_ac, q_b2a, a_ac, q_box, a_box);
            pk_imu_mount_align_feed_attitude(&st, t_us, q_box, NULL, NULL, NULL, NULL);
            if (pk_imu_mount_align_feed_accel(&st, t_us, a_box, NULL)) locked = true;
            if (i % 50 == 49) {
                float gs = 5.0f + (float)(i + 1) * 0.02f * 2.5f * MPS_TO_KT;
                if (pk_imu_mount_align_feed_ground_motion(&st, t_us, true, gs, true, hdg)) {
                    locked = true;
                }
            }
        }
        pk_imu_mount_status_t ms;
        pk_imu_mount_align_status(&st, &ms);
        check_true("3b: turning accel rejected", !locked && !ms.yaw_locked);
    }

    /* 3c: Handheld shaking / walking (oscillating accel + low GS) MUST NOT lock! */
    {
        pk_imu_mount_align_t st;
        pk_imu_mount_align_init(&st);
        int64_t t_us = 1000000LL;
        bool locked = false;
        pk_imu_mount_align_feed_ground_motion(&st, t_us, true, 2.0f, false, 0.0f);
        for (int i = 0; i < 200; ++i) {
            t_us += 20000LL;
            float q_ac[4], q_box[4], a_box[3];
            euler_to_quat(0.0f, 0.0f, 0.0f, q_ac);
            float phase = (float)i * 0.4f;
            const float a_ac[3] = { 3.0f * sinf(phase), 2.0f * cosf(phase), 0.0f };
            sim_box_from_aircraft(q_ac, q_b2a, a_ac, q_box, a_box);
            pk_imu_mount_align_feed_attitude(&st, t_us, q_box, NULL, NULL, NULL, NULL);
            if (pk_imu_mount_align_feed_accel(&st, t_us, a_box, NULL)) locked = true;
            if (i % 50 == 49) {
                if (pk_imu_mount_align_feed_ground_motion(&st, t_us, true, 3.0f, false, 0.0f)) {
                    locked = true;
                }
            }
        }
        pk_imu_mount_status_t ms;
        pk_imu_mount_align_status(&st, &ms);
        check_true("3c: handheld shaking rejected", !locked && !ms.yaw_locked);
    }

    /* 3d: Wind shear GPS speed jump (+12 kt) with tiny IMU accel (0.9 m/s^2 for
     * 1.3 s = 1.17 m/s << 6.17 m/s GPS jump -> ratio 0.19 < 0.45) MUST NOT lock! */
    {
        pk_imu_mount_align_t st;
        pk_imu_mount_align_init(&st);
        int64_t t_us = 1000000LL;
        bool locked = false;
        float q_ac[4], q_box[4], a_box[3];
        euler_to_quat(0.0f, 0.0f, 0.0f, q_ac);
        pk_imu_mount_align_feed_ground_motion(&st, t_us, true, 50.0f, true, 0.0f);
        for (int i = 0; i < 70; ++i) {
            t_us += 20000LL;
            const float a_ac[3] = { 0.9f, 0.0f, 0.0f };
            sim_box_from_aircraft(q_ac, q_b2a, a_ac, q_box, a_box);
            pk_imu_mount_align_feed_attitude(&st, t_us, q_box, NULL, NULL, NULL, NULL);
            if (pk_imu_mount_align_feed_accel(&st, t_us, a_box, NULL)) locked = true;
        }
        t_us += 100000LL;
        if (pk_imu_mount_align_feed_ground_motion(&st, t_us, true, 65.0f, true, 0.0f)) {
            locked = true;
        }
        pk_imu_mount_status_t ms;
        pk_imu_mount_align_status(&st, &ms);
        check_true("3d: wind-shear dv mismatch rejected", !locked && !ms.yaw_locked);
    }
}

/* Test 4: Moving box from left window (-45 deg) to right window (+45 deg)
 * without resetting -> re-locks cleanly! */
static void test_window_relock(void)
{
    printf("Scenario 4: Moving from left window (-45) to right window (+45)\n");
    pk_imu_mount_align_t st;
    pk_imu_mount_align_init(&st);
    int64_t t_us = 1000000LL;

    float q_left[4], q_right[4];
    euler_to_quat(0.0f, 0.0f, -45.0f, q_left);
    euler_to_quat(0.0f, 0.0f, +45.0f, q_right);

    check_true("initial left lock",
               run_straight_accel(&st, &t_us, q_left, 0.0f, 0.0f, 0.0f,
                                  2.5f, 2.5f, 0.0f, 500000LL));
    pk_imu_mount_status_t ms;
    pk_imu_mount_align_status(&st, &ms);
    check_ang("locked at -45 deg", ms.mount_yaw_deg, -45.0f, 1.0f);

    /* Move box to right window (+45 deg) and do a strong runway takeoff roll. */
    t_us += 5000000LL;
    check_true("strong takeoff re-locks to right window",
               run_straight_accel(&st, &t_us, q_right, 90.0f, 0.0f, 0.0f,
                                  2.8f, 3.0f, 0.0f, 500000LL));
    pk_imu_mount_align_status(&st, &ms);
    check_ang("re-locked at +45 deg", ms.mount_yaw_deg, +45.0f, 1.0f);
}

/* Test 5: Shared 1-second press-and-hold Level button state machine. */
static void test_level_hold_state_machine(void)
{
    printf("Scenario 5: 1-second press-and-hold Level button guard\n");
    pk_level_hold_t h = {0};

    /* 5a: Short tap (250 ms) MUST NOT commit, MUST return SHORT_TAP hint! */
    pk_level_hold_down(&h, 1000);
    check_num("progress at 0 ms", pk_level_hold_progress(&h, 1000), 0.0f, 0.001f);
    check_true("tick at 250 ms -> PROGRESS",
               pk_level_hold_tick(&h, 1250, true) == PK_LEVEL_HOLD_PROGRESS);
    check_num("progress at 250 ms", pk_level_hold_progress(&h, 1250), 0.25f, 0.001f);
    check_true("release at 250 ms -> SHORT_TAP hint",
               pk_level_hold_up(&h) == PK_LEVEL_HOLD_SHORT_TAP);
    check_true("idle after short tap", !pk_level_hold_animating(&h, 1260));

    /* 5b: Drag off button at 600 ms -> CANCELLED, no commit, no hint on up! */
    pk_level_hold_down(&h, 2000);
    check_true("tick at 500 ms inside -> PROGRESS",
               pk_level_hold_tick(&h, 2500, true) == PK_LEVEL_HOLD_PROGRESS);
    check_true("tick at 600 ms outside -> CANCELLED",
               pk_level_hold_tick(&h, 2600, false) == PK_LEVEL_HOLD_CANCELLED);
    check_true("up after cancel -> NONE",
               pk_level_hold_up(&h) == PK_LEVEL_HOLD_NONE);

    /* 5c: Full 1000 ms hold -> COMMIT exactly once, flash 350 ms, up -> NONE! */
    pk_level_hold_down(&h, 5000);
    check_true("tick at 999 ms -> PROGRESS",
               pk_level_hold_tick(&h, 5999, true) == PK_LEVEL_HOLD_PROGRESS);
    check_true("tick at 1000 ms -> COMMIT",
               pk_level_hold_tick(&h, 6000, true) == PK_LEVEL_HOLD_COMMIT);
    check_true("second tick at 1050 ms -> NONE (no double commit)",
               pk_level_hold_tick(&h, 6050, true) == PK_LEVEL_HOLD_NONE);
    check_true("flashing at 1050 ms", pk_level_hold_flashing(&h, 6050));
    check_true("not flashing after 350 ms", !pk_level_hold_flashing(&h, 6351));
    check_true("up after commit -> NONE (no hint)",
               pk_level_hold_up(&h) == PK_LEVEL_HOLD_NONE);
}

int main(void)
{
    test_side_window_auto_align();
    test_cruise_level_preserves_yaw();
    test_adversarial_rejections();
    test_window_relock();
    test_level_hold_state_machine();

    printf("\nChecks: %d, Failures: %d\n", g_checks, g_fail);
    if (g_fail) {
        printf("TEST FAILED\n");
        return 1;
    }
    printf("TEST PASSED\n");
    return 0;
}
