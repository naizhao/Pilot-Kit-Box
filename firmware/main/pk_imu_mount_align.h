/*
 * pk_imu_mount_align.h — 3D body-frame mounting calibration & forward-accel
 * auto-alignment for Pilot-Kit-Box AHRS.
 *
 * Pure C11 (no ESP-IDF / FreeRTOS dependencies) so host unit tests exercise
 * the exact production quaternion math and auto-alignment state machine.
 *
 * Coordinate convention (aerospace NED, matching imu_task.c):
 *   +X = forward (nose), +Y = right wing, +Z = down (belly)
 *   roll  = rotation about +X (right-wing-down +)
 *   pitch = rotation about +Y (nose-up +)
 *   yaw   = rotation about +Z (clockwise-from-above +, 0=North, 90=East)
 *
 * Mounting model (RIGHT-multiply in body frame, NOT left-multiply):
 *   q_aircraft_to_ned(t) = q_box_to_ned(t) · q_mount
 *
 * where q_mount = q_{aircraft -> box} is the constant 3D rigid rotation from
 * aircraft body axes to nominal box axes:
 *   - Eliminates horizon drift during 0..360 deg heading turns even when the
 *     box is suction-mounted tilted on a glareshield or side window.
 *   - Aligns roll, pitch, magnetic heading (HSI / GDL90), and aircraft-frame
 *     linear acceleration simultaneously from one consistent SO(3) transform.
 *   - Decouples manual "Level" (pure aircraft pitch/roll zeroing) from
 *     automatic forward-direction yaw alignment (pure Earth-vertical yaw
 *     correction), so leveling in cruise never destroys a locked nose yaw
 *     and auto-align works regardless of whether Level was pressed before or
 *     after accelerating.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* --- Auto-alignment thresholds (exposed for unit tests & diagnostics) --- */
#define PK_IMU_ALIGN_MIN_ACCEL_MPS2        0.80f   /* entry threshold */
#define PK_IMU_ALIGN_CONT_ACCEL_MPS2       0.50f   /* continuation hysteresis */
#define PK_IMU_ALIGN_MAX_ACCEL_MPS2       15.00f   /* impact spike reject */
#define PK_IMU_ALIGN_MIN_DUR_S             1.20f   /* min straight accel duration */
#define PK_IMU_ALIGN_MAX_DUR_S             4.50f   /* cap before liftoff rotation */
#define PK_IMU_ALIGN_MIN_IMU_DV_MPS        2.20f   /* min integrated |dv| */
#define PK_IMU_ALIGN_MIN_GPS_DGS_KT        6.00f   /* min positive GPS speed gain */
#define PK_IMU_ALIGN_MIN_GPS_END_KT       10.00f   /* min end speed (rejects walk) */
#define PK_IMU_ALIGN_EARLY_COMMIT_DUR_S    2.00f   /* commit live on long roll */
#define PK_IMU_ALIGN_EARLY_COMMIT_DGS_KT   8.00f
#define PK_IMU_ALIGN_MIN_COHERENCE         0.92f   /* |sum a| / sum |a| */
#define PK_IMU_ALIGN_MAX_YAW_RATE_DPS      2.50f   /* straight-line gyro gate */
#define PK_IMU_ALIGN_MAX_TILT_RATE_DPS     5.00f   /* reject handling/rotation */
#define PK_IMU_ALIGN_MAX_YAW_DRIFT_DEG     5.00f   /* max heading drift in window */
#define PK_IMU_ALIGN_MAX_CENTRIPETAL_RATIO 0.08f   /* v*|wz| / |a_h| */
#define PK_IMU_ALIGN_MAX_TRACK_DRIFT_DEG   8.00f   /* max GPS track change */
#define PK_IMU_ALIGN_MIN_DV_RATIO          0.45f   /* imu_dv / gps_dv lower bound */
#define PK_IMU_ALIGN_MAX_DV_RATIO          2.00f   /* imu_dv / gps_dv upper bound */
#define PK_IMU_ALIGN_GPS_WAIT_US       1600000LL   /* grace for 1 Hz GPS lag */
#define PK_IMU_ALIGN_REFINE_MAX_DEG       15.00f   /* small residual refine band */
#define PK_IMU_ALIGN_REFINE_GAIN           0.25f   /* gentle smoothing weight */
#define PK_IMU_ALIGN_RELOCK_AGREE_DEG     12.00f   /* 2-run agreement for big shift */
#define PK_IMU_ALIGN_RELOCK_WINDOW_US  120000000LL /* 120 s between 2 relock runs */
#define PK_IMU_ALIGN_STRONG_DGS_KT        12.00f   /* single-run takeoff override */
#define PK_IMU_ALIGN_STRONG_DV_MPS         5.50f
#define PK_IMU_ALIGN_STRONG_COHERENCE      0.95f

#define PK_IMU_ALIGN_GS_RING_CAP           8

typedef struct {
    int64_t ts_us;
    float   gs_kt;
    bool    track_valid;
    float   track_deg;
} pk_imu_align_gs_sample_t;

typedef enum {
    PK_IMU_ALIGN_EP_IDLE = 0,
    PK_IMU_ALIGN_EP_ACCUM,
    PK_IMU_ALIGN_EP_WAIT_GPS,
} pk_imu_align_ep_state_t;

typedef struct {
    /* Persisted mounting transform q_mount = q_{aircraft -> box} in (w,x,y,z). */
    float    q_mount[4];
    bool     yaw_locked;
    /* Box horizontal yaw relative to aircraft nose (deg, [-180, +180]):
     *   -45 deg = box mounted on left window facing inward (box front 45 deg left of nose)
     *   +45 deg = box mounted on right window facing inward (box front 45 deg right of nose)
     *     0 deg = box mounted square facing forward. */
    float    mount_yaw_deg;
    uint32_t align_count;
    uint32_t align_seq;

    /* Latest live attitude & derived angular rates (100 Hz). */
    bool     have_att;
    int64_t  last_att_us;
    float    last_q_box[4];
    float    last_q_ac[4];
    float    last_yaw_deg;
    float    yaw_rate_dps;
    float    tilt_rate_dps;

    /* Latest live accel timestamp (50 Hz). */
    int64_t  last_accel_us;

    /* Recent 1 Hz GPS / own-ship ground-motion ring buffer. */
    pk_imu_align_gs_sample_t gs_ring[PK_IMU_ALIGN_GS_RING_CAP];
    uint8_t  gs_head;
    uint8_t  gs_count;
    int64_t  last_gs_us;
    float    last_gs_kt;
    bool     last_gs_valid;
    bool     last_track_valid;
    float    last_track_deg;

    /* Active candidate straight-acceleration episode. */
    pk_imu_align_ep_state_t ep_state;
    int64_t  ep_start_us;
    int64_t  ep_end_us;
    float    ep_start_yaw_deg;
    float    ep_gs_start_kt;
    bool     ep_track_start_valid;
    float    ep_track_start_deg;
    float    ep_sum_x;
    float    ep_sum_y;
    float    ep_sum_mag;
    float    ep_dur_s;

    /* Two-run confirmation buffer for large re-locks when already locked. */
    bool     pending_relock;
    int64_t  pending_relock_us;
    float    pending_relock_deg;
} pk_imu_mount_align_t;

typedef struct {
    bool     yaw_locked;
    float    mount_yaw_deg;   /* -180..+180; negative = left window, positive = right window */
    uint32_t align_count;
    uint32_t align_seq;       /* increments each time auto-align updates q_mount */
} pk_imu_mount_status_t;

/* --- Pure quaternion / Euler helpers (shared with imu_task.c & tests) --- */
void pk_imu_quat_mul(const float a[4], const float b[4], float out[4]);
void pk_imu_quat_conj(const float q[4], float out[4]);
void pk_imu_quat_norm(float q[4]);
void pk_imu_quat_from_z_deg(float deg, float out[4]);
void pk_imu_quat_rotate_vec(const float q[4], const float v[3], float out[3]);
void pk_imu_quat_rotate_vec_inv(const float q[4], const float v[3], float out[3]);
void pk_imu_quat_to_euler(const float q[4],
                          float *roll_deg, float *pitch_deg, float *yaw_deg);
float pk_imu_wrap180(float deg);

/* --- Mount & auto-alignment lifecycle ---------------------------------- */

/* Reset everything to identity mount, unlocked yaw, idle estimator. */
void pk_imu_mount_align_init(pk_imu_mount_align_t *st);

/* Restore persisted mount state (validates unit norm; rejects corrupt input). */
bool pk_imu_mount_align_load(pk_imu_mount_align_t *st,
                             const float q_mount[4],
                             bool yaw_locked,
                             float mount_yaw_deg,
                             uint32_t align_count);

/* Export persisted mount state for NVS storage. */
void pk_imu_mount_align_export(const pk_imu_mount_align_t *st,
                               float q_mount_out[4],
                               bool *yaw_locked_out,
                               float *mount_yaw_deg_out,
                               uint32_t *align_count_out);

/* Read human-readable mount / alignment status. */
void pk_imu_mount_align_status(const pk_imu_mount_align_t *st,
                               pk_imu_mount_status_t *out);

/* Apply q_mount to post-sandwich box attitude q_box -> aircraft attitude q_ac,
 * and update angular-rate tracking for the straight-line gate. */
void pk_imu_mount_align_feed_attitude(pk_imu_mount_align_t *st,
                                      int64_t now_us,
                                      const float q_box[4],
                                      float q_ac_out[4],
                                      float *roll_deg,
                                      float *pitch_deg,
                                      float *yaw_deg);

/* Rotate box-frame linear acceleration to aircraft frame using q_mount, and
 * feed the forward-direction auto-alignment estimator.
 * Returns true if this sample triggered a new forward-yaw alignment commit. */
bool pk_imu_mount_align_feed_accel(pk_imu_mount_align_t *st,
                                   int64_t now_us,
                                   const float accel_box[3],
                                   float accel_ac_out[3]);

/* Feed 1 Hz (or higher) GPS / own-ship groundspeed & track.
 * Returns true if this update confirmed and committed a waiting episode. */
bool pk_imu_mount_align_feed_ground_motion(pk_imu_mount_align_t *st,
                                           int64_t now_us,
                                           bool gs_valid,
                                           float gs_kt,
                                           bool track_valid,
                                           float track_deg);

/* "Level" (manual pilot tare): zero aircraft-frame pitch & roll at the latest
 * attitude while preserving heading and any locked forward yaw offset.
 * Returns false if no valid attitude has been fed yet. */
bool pk_imu_mount_align_level_now(pk_imu_mount_align_t *st);

/* Clear forward-yaw lock back to 0 deg (rotates mount back by +mount_yaw_deg
 * around Earth vertical while preserving pitch/roll level). */
void pk_imu_mount_align_reset_yaw(pk_imu_mount_align_t *st);

#ifdef __cplusplus
}
#endif
