/*
 * test_imu_tare.c — host-side verification for the right-multiply Level/Tare
 * pipeline in pk_imu_mount_align.c (replaces the legacy left-multiply tare
 * that drifted on heading turns).
 *
 * Build & run:
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I firmware/main \
 *      -o /tmp/test_imu_tare firmware/test/test_imu_tare.c \
 *      firmware/main/pk_imu_mount_align.c -lm && /tmp/test_imu_tare
 */

#include "pk_imu_mount_align.h"

#include <math.h>
#include <stdbool.h>
#include <stdio.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static void euler_to_quat(float roll_deg, float pitch_deg, float yaw_deg, float q[4])
{
    float r = roll_deg  * (float)M_PI / 180.0f;
    float p = pitch_deg * (float)M_PI / 180.0f;
    float y = yaw_deg   * (float)M_PI / 180.0f;
    float cr = cosf(r * 0.5f), sr = sinf(r * 0.5f);
    float cp = cosf(p * 0.5f), sp = sinf(p * 0.5f);
    float cy = cosf(y * 0.5f), sy = sinf(y * 0.5f);
    q[0] = cr * cp * cy + sr * sp * sy;
    q[1] = sr * cp * cy - cr * sp * sy;
    q[2] = cr * sp * cy + sr * cp * sy;
    q[3] = cr * cp * sy - sr * sp * cy;
    pk_imu_quat_norm(q);
}

static int g_fail = 0;
static void check(const char *what, float got, float want, float tol)
{
    float d = pk_imu_wrap180(got - want);
    bool ok = fabsf(d) <= tol;
    printf("  [%s] %-40s got=%8.3f want=%8.3f tol=%.2f\n",
           ok ? "PASS" : "FAIL", what, got, want, tol);
    if (!ok) g_fail++;
}

int main(void)
{
    /* Aircraft tared while pointing 120 deg with tilted mount (pitch +8, roll -5). */
    const float HDG0 = 120.0f, PITCH0 = 8.0f, ROLL0 = -5.0f;
    float q_b2a[4], q_ac0[4], q_box0[4];
    euler_to_quat(ROLL0, PITCH0, 0.0f, q_b2a);
    euler_to_quat(0.0f, 0.0f, HDG0, q_ac0);
    pk_imu_quat_mul(q_ac0, q_b2a, q_box0);

    pk_imu_mount_align_t st;
    pk_imu_mount_align_init(&st);

    float r, p, y;
    pk_imu_mount_align_feed_attitude(&st, 1000000LL, q_box0, NULL, &r, &p, &y);
    printf("Before Level (tilted mount):\n");
    check("roll",  r, ROLL0,  0.05f);
    check("pitch", p, PITCH0, 0.05f);
    check("yaw",   y, HDG0,   0.05f);

    /* Level now: horizon zeros AND compass stays at 120 deg. */
    pk_imu_mount_align_level_now(&st);
    pk_imu_mount_align_feed_attitude(&st, 1020000LL, q_box0, NULL, &r, &p, &y);
    printf("\nAfter Level — horizon caged and compass intact:\n");
    check("roll==0",      r, 0.0f, 0.01f);
    check("pitch==0",     p, 0.0f, 0.01f);
    check("yaw==heading", y, HDG0, 0.05f);

    /* Heading changes 120 -> 150 -> 300 while wings-level:
     * With right-multiply mount, roll & pitch stay EXACTLY 0 (no turn drift!). */
    const float hdgs[] = { 150.0f, 210.0f, 300.0f, 15.0f };
    for (size_t i = 0; i < sizeof(hdgs) / sizeof(hdgs[0]); ++i) {
        float q_ac1[4], q_box1[4];
        euler_to_quat(0.0f, 0.0f, hdgs[i], q_ac1);
        pk_imu_quat_mul(q_ac1, q_b2a, q_box1);
        pk_imu_mount_align_feed_attitude(&st, 1040000LL + (int64_t)i * 20000LL,
                                         q_box1, NULL, &r, &p, &y);
        printf("\nAfter heading -> %.0f deg (level):\n", hdgs[i]);
        check("roll stays 0",  r, 0.0f,    0.05f);
        check("pitch stays 0", p, 0.0f,    0.05f);
        check("yaw tracks",    y, hdgs[i], 0.05f);
    }

    printf("\n%s (%d failure%s)\n", g_fail ? "TEST FAILED" : "TEST PASSED",
           g_fail, g_fail == 1 ? "" : "s");
    return g_fail ? 1 : 0;
}
