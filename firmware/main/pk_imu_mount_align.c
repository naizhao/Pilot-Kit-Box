/*
 * pk_imu_mount_align.c — 3D body-frame mounting calibration & forward-accel
 * auto-alignment implementation. See pk_imu_mount_align.h for geometry and
 * gate documentation.
 */
#include "pk_imu_mount_align.h"

#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define DEG2RAD ((float)M_PI / 180.0f)
#define RAD2DEG (180.0f / (float)M_PI)
#define KT_TO_MPS 0.5144444f

/* --- Pure quaternion / matrix helpers ----------------------------------- */

float pk_imu_wrap180(float deg)
{
    if (!isfinite(deg)) return 0.0f;
    deg = fmodf(deg + 180.0f, 360.0f);
    if (deg < 0.0f) deg += 360.0f;
    return deg - 180.0f;
}

void pk_imu_quat_mul(const float a[4], const float b[4], float out[4])
{
    const float aw = a[0], ax = a[1], ay = a[2], az = a[3];
    const float bw = b[0], bx = b[1], by = b[2], bz = b[3];
    out[0] = aw * bw - ax * bx - ay * by - az * bz;
    out[1] = aw * bx + ax * bw + ay * bz - az * by;
    out[2] = aw * by - ax * bz + ay * bw + az * bx;
    out[3] = aw * bz + ax * by - ay * bx + az * bw;
}

void pk_imu_quat_conj(const float q[4], float out[4])
{
    out[0] =  q[0];
    out[1] = -q[1];
    out[2] = -q[2];
    out[3] = -q[3];
}

void pk_imu_quat_norm(float q[4])
{
    const float n2 = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
    if (!isfinite(n2) || n2 < 1e-12f) {
        q[0] = 1.0f; q[1] = 0.0f; q[2] = 0.0f; q[3] = 0.0f;
        return;
    }
    const float inv = 1.0f / sqrtf(n2);
    q[0] *= inv; q[1] *= inv; q[2] *= inv; q[3] *= inv;
}

void pk_imu_quat_from_z_deg(float deg, float out[4])
{
    const float half = 0.5f * deg * DEG2RAD;
    out[0] = cosf(half);
    out[1] = 0.0f;
    out[2] = 0.0f;
    out[3] = sinf(half);
}

void pk_imu_quat_rotate_vec(const float q[4], const float v[3], float out[3])
{
    const float vp[4] = { 0.0f, v[0], v[1], v[2] };
    float qc[4], t[4], r[4];
    pk_imu_quat_conj(q, qc);
    pk_imu_quat_mul(q, vp, t);
    pk_imu_quat_mul(t, qc, r);
    out[0] = r[1];
    out[1] = r[2];
    out[2] = r[3];
}

void pk_imu_quat_rotate_vec_inv(const float q[4], const float v[3], float out[3])
{
    float qc[4];
    pk_imu_quat_conj(q, qc);
    pk_imu_quat_rotate_vec(qc, v, out);
}

void pk_imu_quat_to_euler(const float q[4],
                          float *roll_deg, float *pitch_deg, float *yaw_deg)
{
    const float qw = q[0], qi = q[1], qj = q[2], qk = q[3];

    const float sinr_cosp = 2.0f * (qw * qi + qj * qk);
    const float cosr_cosp = 1.0f - 2.0f * (qi * qi + qj * qj);
    if (roll_deg) *roll_deg = atan2f(sinr_cosp, cosr_cosp) * RAD2DEG;

    float sinp = 2.0f * (qw * qj - qk * qi);
    if (sinp >  1.0f) sinp =  1.0f;
    if (sinp < -1.0f) sinp = -1.0f;
    if (pitch_deg) *pitch_deg = asinf(sinp) * RAD2DEG;

    const float siny_cosp = 2.0f * (qw * qk + qi * qj);
    const float cosy_cosp = 1.0f - 2.0f * (qj * qj + qk * qk);
    float y = atan2f(siny_cosp, cosy_cosp) * RAD2DEG;
    if (y < 0.0f) y += 360.0f;
    if (yaw_deg) *yaw_deg = y;
}

/* Shepperd's numerically stable rotation-matrix -> unit quaternion (w,x,y,z). */
static void mat_to_quat(const float m[3][3], float q[4])
{
    const float tr = m[0][0] + m[1][1] + m[2][2];
    if (tr > 0.0f) {
        const float s = sqrtf(tr + 1.0f) * 2.0f;
        q[0] = 0.25f * s;
        q[1] = (m[2][1] - m[1][2]) / s;
        q[2] = (m[0][2] - m[2][0]) / s;
        q[3] = (m[1][0] - m[0][1]) / s;
    } else if (m[0][0] > m[1][1] && m[0][0] > m[2][2]) {
        const float s = sqrtf(1.0f + m[0][0] - m[1][1] - m[2][2]) * 2.0f;
        q[0] = (m[2][1] - m[1][2]) / s;
        q[1] = 0.25f * s;
        q[2] = (m[0][1] + m[1][0]) / s;
        q[3] = (m[0][2] + m[2][0]) / s;
    } else if (m[1][1] > m[2][2]) {
        const float s = sqrtf(1.0f + m[1][1] - m[0][0] - m[2][2]) * 2.0f;
        q[0] = (m[0][2] - m[2][0]) / s;
        q[1] = (m[0][1] + m[1][0]) / s;
        q[2] = 0.25f * s;
        q[3] = (m[1][2] + m[2][1]) / s;
    } else {
        const float s = sqrtf(1.0f + m[2][2] - m[0][0] - m[1][1]) * 2.0f;
        q[0] = (m[1][0] - m[0][1]) / s;
        q[1] = (m[0][2] + m[2][0]) / s;
        q[2] = (m[1][2] + m[2][1]) / s;
        q[3] = 0.25f * s;
    }
    pk_imu_quat_norm(q);
}

static void cross3(const float a[3], const float b[3], float out[3])
{
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}

static bool norm3(float v[3])
{
    const float n = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (!isfinite(n) || n < 1e-6f) return false;
    v[0] /= n; v[1] /= n; v[2] /= n;
    return true;
}

/* Compute singularity-free pure tilt-removal quaternion q_trim in aircraft
 * frame A so that q_ac · q_trim has roll=0, pitch=0, and identical heading. */
static void compute_level_trim_quat(const float q_ac[4], float q_trim[4])
{
    /* Earth Down (0,0,1) expressed in current aircraft frame A. */
    const float down_ned[3] = { 0.0f, 0.0f, 1.0f };
    float d_a[3];
    pk_imu_quat_rotate_vec_inv(q_ac, down_ned, d_a);
    if (!norm3(d_a)) {
        q_trim[0] = 1.0f; q_trim[1] = 0.0f; q_trim[2] = 0.0f; q_trim[3] = 0.0f;
        return;
    }

    /* Project current aircraft +X onto the horizontal plane perpendicular to
     * d_a. If near +/-90 deg pitch singularity, fall back to +/-Z. */
    float x_new[3] = {
        1.0f - d_a[0] * d_a[0],
        0.0f - d_a[0] * d_a[1],
        0.0f - d_a[0] * d_a[2],
    };
    if (!norm3(x_new)) {
        const float z_sign = (d_a[0] >= 0.0f) ? -1.0f : 1.0f;
        const float dot = z_sign * d_a[2];
        x_new[0] = 0.0f - dot * d_a[0];
        x_new[1] = 0.0f - dot * d_a[1];
        x_new[2] = z_sign - dot * d_a[2];
        if (!norm3(x_new)) {
            q_trim[0] = 1.0f; q_trim[1] = 0.0f; q_trim[2] = 0.0f; q_trim[3] = 0.0f;
            return;
        }
    }

    float y_new[3];
    cross3(d_a, x_new, y_new);
    if (!norm3(y_new)) {
        q_trim[0] = 1.0f; q_trim[1] = 0.0f; q_trim[2] = 0.0f; q_trim[3] = 0.0f;
        return;
    }

    float m[3][3] = {
        { x_new[0], y_new[0], d_a[0] },
        { x_new[1], y_new[1], d_a[1] },
        { x_new[2], y_new[2], d_a[2] },
    };
    mat_to_quat(m, q_trim);
}

/* Rotate aircraft nose azimuth by +delta_fwd_deg around EARTH vertical without
 * disturbing the current tilt (works identically whether Level was pressed
 * before or after auto-alignment).
 *
 * Derivation:
 *   q_ac = q_z(psi) · q_tilt
 *   q_corr = conj(q_tilt) · q_z(delta_fwd) · q_tilt
 *   q_ac_new = q_ac · q_corr = q_z(psi + delta_fwd) · q_tilt
 */
static void apply_earth_vertical_yaw_correction(pk_imu_mount_align_t *st,
                                                float delta_fwd_deg)
{
    float q_delta_z[4];
    pk_imu_quat_from_z_deg(delta_fwd_deg, q_delta_z);

    if (!st->have_att) {
        float next[4];
        pk_imu_quat_mul(st->q_mount, q_delta_z, next);
        pk_imu_quat_norm(next);
        memcpy(st->q_mount, next, sizeof(next));
    } else {
        float q_neg_psi[4], q_tilt[4], q_tilt_c[4], tmp[4], q_corr[4], next[4];
        pk_imu_quat_from_z_deg(-st->last_yaw_deg, q_neg_psi);
        pk_imu_quat_mul(q_neg_psi, st->last_q_ac, q_tilt);
        pk_imu_quat_norm(q_tilt);
        pk_imu_quat_conj(q_tilt, q_tilt_c);
        pk_imu_quat_mul(q_tilt_c, q_delta_z, tmp);
        pk_imu_quat_mul(tmp, q_tilt, q_corr);
        pk_imu_quat_mul(st->q_mount, q_corr, next);
        pk_imu_quat_norm(next);
        memcpy(st->q_mount, next, sizeof(next));

        /* Refresh cached aircraft attitude & yaw immediately. */
        pk_imu_quat_mul(st->last_q_box, st->q_mount, st->last_q_ac);
        pk_imu_quat_norm(st->last_q_ac);
        pk_imu_quat_to_euler(st->last_q_ac, NULL, NULL, &st->last_yaw_deg);
    }

    st->mount_yaw_deg = pk_imu_wrap180(st->mount_yaw_deg - delta_fwd_deg);
}

/* --- Episode helpers ---------------------------------------------------- */

static void episode_reset(pk_imu_mount_align_t *st)
{
    st->ep_state = PK_IMU_ALIGN_EP_IDLE;
    st->ep_start_us = 0;
    st->ep_end_us = 0;
    st->ep_sum_x = 0.0f;
    st->ep_sum_y = 0.0f;
    st->ep_sum_mag = 0.0f;
    st->ep_dur_s = 0.0f;
    st->ep_track_start_valid = false;
}

/* Find the GPS sample closest to target_us (not newer than target_us + 400 ms,
 * and not older than 3 s). */
static bool lookup_gs_near(const pk_imu_mount_align_t *st,
                           int64_t target_us,
                           pk_imu_align_gs_sample_t *out)
{
    if (st->gs_count == 0) return false;
    bool found = false;
    int64_t best_abs = INT64_MAX;
    pk_imu_align_gs_sample_t best = {0};

    for (uint8_t i = 0; i < st->gs_count; ++i) {
        const pk_imu_align_gs_sample_t *s = &st->gs_ring[i];
        const int64_t diff = s->ts_us - target_us;
        if (diff > 400000LL || diff < -3000000LL) continue;
        const int64_t ad = diff < 0 ? -diff : diff;
        if (ad < best_abs) {
            best_abs = ad;
            best = *s;
            found = true;
        }
    }
    if (found && out) *out = best;
    return found;
}

static bool try_commit_episode(pk_imu_mount_align_t *st,
                               int64_t now_us,
                               bool allow_early)
{
    const float vec_dv = sqrtf(st->ep_sum_x * st->ep_sum_x +
                               st->ep_sum_y * st->ep_sum_y);
    if (st->ep_dur_s < PK_IMU_ALIGN_MIN_DUR_S ||
        vec_dv < PK_IMU_ALIGN_MIN_IMU_DV_MPS ||
        st->ep_sum_mag < 1e-3f) {
        return false;
    }

    const float coherence = vec_dv / st->ep_sum_mag;
    if (coherence < PK_IMU_ALIGN_MIN_COHERENCE) {
        if (!allow_early) episode_reset(st);
        return false;
    }

    if (!st->last_gs_valid || (now_us - st->last_gs_us) > 2500000LL) {
        return false;
    }

    /* Require GPS sample taken after episode started so we measure real speed gain. */
    if (st->last_gs_us <= st->ep_start_us) {
        return false;
    }

    const float dgs_kt = st->last_gs_kt - st->ep_gs_start_kt;
    const float min_dgs = allow_early ? PK_IMU_ALIGN_EARLY_COMMIT_DGS_KT
                                      : PK_IMU_ALIGN_MIN_GPS_DGS_KT;
    if (dgs_kt < min_dgs || st->last_gs_kt < PK_IMU_ALIGN_MIN_GPS_END_KT) {
        return false;
    }

    if (allow_early && st->ep_dur_s < PK_IMU_ALIGN_EARLY_COMMIT_DUR_S) {
        return false;
    }

    /* GPS track straightness gate (once speed is high enough for reliable track). */
    if (st->ep_track_start_valid && st->last_track_valid) {
        const float dtrk = fabsf(pk_imu_wrap180(st->last_track_deg - st->ep_track_start_deg));
        if (dtrk > PK_IMU_ALIGN_MAX_TRACK_DRIFT_DEG) {
            episode_reset(st);
            return false;
        }
    }

    /* Cross-check integrated IMU speed gain vs GPS groundspeed gain. */
    const float gps_dv_mps = dgs_kt * KT_TO_MPS;
    const float ratio = vec_dv / gps_dv_mps;
    if (ratio < PK_IMU_ALIGN_MIN_DV_RATIO || ratio > PK_IMU_ALIGN_MAX_DV_RATIO) {
        if (!allow_early) episode_reset(st);
        return false;
    }

    const float delta_fwd_deg = atan2f(st->ep_sum_y, st->ep_sum_x) * RAD2DEG;
    bool committed = false;

    if (!st->yaw_locked) {
        apply_earth_vertical_yaw_correction(st, delta_fwd_deg);
        st->yaw_locked = true;
        st->align_count++;
        st->align_seq++;
        st->pending_relock = false;
        committed = true;
    } else if (fabsf(delta_fwd_deg) <= PK_IMU_ALIGN_REFINE_MAX_DEG) {
        /* Gentle convergence when already locked. */
        apply_earth_vertical_yaw_correction(st, delta_fwd_deg * PK_IMU_ALIGN_REFINE_GAIN);
        st->align_count++;
        st->align_seq++;
        st->pending_relock = false;
        committed = true;
    } else {
        /* Large shift (>15 deg) after prior lock: accept immediately on a very
         * strong takeoff roll, or after 2 consistent clean runs within 120 s. */
        const bool strong = (dgs_kt >= PK_IMU_ALIGN_STRONG_DGS_KT) &&
                            (coherence >= PK_IMU_ALIGN_STRONG_COHERENCE) &&
                            (vec_dv >= PK_IMU_ALIGN_STRONG_DV_MPS);
        if (strong) {
            apply_earth_vertical_yaw_correction(st, delta_fwd_deg);
            st->align_count++;
            st->align_seq++;
            st->pending_relock = false;
            committed = true;
        } else if (st->pending_relock &&
                   (now_us - st->pending_relock_us) <= PK_IMU_ALIGN_RELOCK_WINDOW_US &&
                   fabsf(pk_imu_wrap180(delta_fwd_deg - st->pending_relock_deg)) <=
                       PK_IMU_ALIGN_RELOCK_AGREE_DEG) {
            const float avg = pk_imu_wrap180(
                st->pending_relock_deg +
                0.5f * pk_imu_wrap180(delta_fwd_deg - st->pending_relock_deg));
            apply_earth_vertical_yaw_correction(st, avg);
            st->align_count++;
            st->align_seq++;
            st->pending_relock = false;
            committed = true;
        } else {
            st->pending_relock = true;
            st->pending_relock_us = now_us;
            st->pending_relock_deg = delta_fwd_deg;
        }
    }

    episode_reset(st);
    return committed;
}

/* --- Public API --------------------------------------------------------- */

void pk_imu_mount_align_init(pk_imu_mount_align_t *st)
{
    if (!st) return;
    memset(st, 0, sizeof(*st));
    st->q_mount[0] = 1.0f;
    st->last_q_box[0] = 1.0f;
    st->last_q_ac[0] = 1.0f;
}

bool pk_imu_mount_align_load(pk_imu_mount_align_t *st,
                             const float q_mount[4],
                             bool yaw_locked,
                             float mount_yaw_deg,
                             uint32_t align_count)
{
    if (!st || !q_mount) return false;
    const float n2 = q_mount[0] * q_mount[0] + q_mount[1] * q_mount[1] +
                     q_mount[2] * q_mount[2] + q_mount[3] * q_mount[3];
    if (!isfinite(n2) || n2 < 0.8f || n2 > 1.2f || !isfinite(mount_yaw_deg)) {
        return false;
    }
    memcpy(st->q_mount, q_mount, sizeof(st->q_mount));
    pk_imu_quat_norm(st->q_mount);
    st->yaw_locked = yaw_locked;
    st->mount_yaw_deg = pk_imu_wrap180(mount_yaw_deg);
    st->align_count = align_count;
    st->pending_relock = false;
    episode_reset(st);
    return true;
}

void pk_imu_mount_align_export(const pk_imu_mount_align_t *st,
                               float q_mount_out[4],
                               bool *yaw_locked_out,
                               float *mount_yaw_deg_out,
                               uint32_t *align_count_out)
{
    if (!st) return;
    if (q_mount_out) memcpy(q_mount_out, st->q_mount, sizeof(st->q_mount));
    if (yaw_locked_out) *yaw_locked_out = st->yaw_locked;
    if (mount_yaw_deg_out) *mount_yaw_deg_out = st->mount_yaw_deg;
    if (align_count_out) *align_count_out = st->align_count;
}

void pk_imu_mount_align_status(const pk_imu_mount_align_t *st,
                               pk_imu_mount_status_t *out)
{
    if (!st || !out) return;
    out->yaw_locked    = st->yaw_locked;
    out->mount_yaw_deg = st->mount_yaw_deg;
    out->align_count   = st->align_count;
    out->align_seq     = st->align_seq;
}

void pk_imu_mount_align_feed_attitude(pk_imu_mount_align_t *st,
                                      int64_t now_us,
                                      const float q_box[4],
                                      float q_ac_out[4],
                                      float *roll_deg,
                                      float *pitch_deg,
                                      float *yaw_deg)
{
    if (!st || !q_box) return;

    float q_ac[4];
    pk_imu_quat_mul(q_box, st->q_mount, q_ac);
    pk_imu_quat_norm(q_ac);

    float r = 0.0f, p = 0.0f, y = 0.0f;
    pk_imu_quat_to_euler(q_ac, &r, &p, &y);

    /* Estimate world-vertical yaw rate and horizontal tilt rate from
     * consecutive box quaternions (no extra SH-2 gyro stream needed). */
    if (st->have_att && now_us > st->last_att_us) {
        const float dt = (float)(now_us - st->last_att_us) * 1e-6f;
        if (dt >= 0.002f && dt <= 0.25f) {
            /* q_world_delta = q_box_now · conj(q_box_prev) expresses the
             * incremental rotation vector directly in Earth NED axes! */
            float prev_c[4], dq[4];
            pk_imu_quat_conj(st->last_q_box, prev_c);
            pk_imu_quat_mul(q_box, prev_c, dq);
            float w = dq[0], vx = dq[1], vy = dq[2], vz = dq[3];
            if (w < 0.0f) { w = -w; vx = -vx; vy = -vy; vz = -vz; }
            if (w > 1.0f) w = 1.0f;
            const float vnorm = sqrtf(vx * vx + vy * vy + vz * vz);
            float wx = 0.0f, wy = 0.0f, wz = 0.0f;
            if (vnorm > 1e-6f) {
                const float ang_deg = 2.0f * atan2f(vnorm, w) * RAD2DEG;
                const float scale = (ang_deg / dt) / vnorm;
                wx = vx * scale;
                wy = vy * scale;
                wz = vz * scale;
            }
            const float tilt_rate = sqrtf(wx * wx + wy * wy);
            const float alpha = 0.35f;
            st->yaw_rate_dps  = st->yaw_rate_dps  * (1.0f - alpha) + wz * alpha;
            st->tilt_rate_dps = st->tilt_rate_dps * (1.0f - alpha) + tilt_rate * alpha;
        }
    }

    st->have_att = true;
    st->last_att_us = now_us;
    memcpy(st->last_q_box, q_box, sizeof(st->last_q_box));
    memcpy(st->last_q_ac, q_ac, sizeof(st->last_q_ac));
    st->last_yaw_deg = y;

    if (q_ac_out) memcpy(q_ac_out, q_ac, sizeof(q_ac));
    if (roll_deg)  *roll_deg  = r;
    if (pitch_deg) *pitch_deg = p;
    if (yaw_deg)   *yaw_deg   = y;
}

bool pk_imu_mount_align_feed_accel(pk_imu_mount_align_t *st,
                                   int64_t now_us,
                                   const float accel_box[3],
                                   float accel_ac_out[3])
{
    if (!st || !accel_box) return false;

    /* Always rotate linear acceleration from box frame -> aligned aircraft frame. */
    float a_ac[3];
    pk_imu_quat_rotate_vec_inv(st->q_mount, accel_box, a_ac);
    if (accel_ac_out) {
        accel_ac_out[0] = a_ac[0];
        accel_ac_out[1] = a_ac[1];
        accel_ac_out[2] = a_ac[2];
    }

    const int64_t prev_us = st->last_accel_us;
    st->last_accel_us = now_us;

    if (!st->have_att || (now_us - st->last_att_us) > 200000LL) {
        if (st->ep_state == PK_IMU_ALIGN_EP_ACCUM) episode_reset(st);
        return false;
    }

    /* Handle wait-for-GPS timeout even between GPS ticks. */
    if (st->ep_state == PK_IMU_ALIGN_EP_WAIT_GPS) {
        if ((now_us - st->ep_end_us) > PK_IMU_ALIGN_GPS_WAIT_US) {
            episode_reset(st);
        }
        return false;
    }

    /* Project box linear acceleration into true Earth NED, then rotate by
     * -last_yaw_deg to obtain Earth-horizontal acceleration in current
     * estimated aircraft heading frame H. */
    float a_ned[3];
    pk_imu_quat_rotate_vec(st->last_q_box, accel_box, a_ned);
    const float psi_rad = st->last_yaw_deg * DEG2RAD;
    const float c = cosf(psi_rad);
    const float s = sinf(psi_rad);
    const float ax_h =  c * a_ned[0] + s * a_ned[1];
    const float ay_h = -s * a_ned[0] + c * a_ned[1];
    const float a_mag = sqrtf(ax_h * ax_h + ay_h * ay_h);

    const float dt = (prev_us > 0 && now_us > prev_us)
                         ? (float)(now_us - prev_us) * 1e-6f
                         : 0.02f;
    const float dt_clamped = (dt < 0.002f) ? 0.002f : (dt > 0.10f ? 0.10f : dt);

    const float abs_wz = fabsf(st->yaw_rate_dps);
    const float speed_mps = st->last_gs_valid ? (st->last_gs_kt * KT_TO_MPS) : 0.0f;
    const float centrip = speed_mps * (abs_wz * DEG2RAD);
    const bool straight_ok =
        (abs_wz < PK_IMU_ALIGN_MAX_YAW_RATE_DPS) &&
        (st->tilt_rate_dps < PK_IMU_ALIGN_MAX_TILT_RATE_DPS) &&
        (a_mag < 1e-3f || centrip < PK_IMU_ALIGN_MAX_CENTRIPETAL_RATIO * a_mag);

    if (st->ep_state == PK_IMU_ALIGN_EP_IDLE) {
        if (!straight_ok) return false;
        if (a_mag < PK_IMU_ALIGN_MIN_ACCEL_MPS2 || a_mag > PK_IMU_ALIGN_MAX_ACCEL_MPS2) {
            return false;
        }
        pk_imu_align_gs_sample_t gs0;
        if (!lookup_gs_near(st, now_us, &gs0)) return false;

        st->ep_state = PK_IMU_ALIGN_EP_ACCUM;
        st->ep_start_us = now_us;
        st->ep_end_us = now_us;
        st->ep_start_yaw_deg = st->last_yaw_deg;
        st->ep_gs_start_kt = gs0.gs_kt;
        st->ep_track_start_valid = gs0.track_valid && (gs0.gs_kt >= 5.0f);
        st->ep_track_start_deg = gs0.track_deg;
        st->ep_sum_x = ax_h * dt_clamped;
        st->ep_sum_y = ay_h * dt_clamped;
        st->ep_sum_mag = a_mag * dt_clamped;
        st->ep_dur_s = dt_clamped;
        return false;
    }

    /* PK_IMU_ALIGN_EP_ACCUM */
    const float yaw_drift = fabsf(pk_imu_wrap180(st->last_yaw_deg - st->ep_start_yaw_deg));
    if (!straight_ok || yaw_drift > PK_IMU_ALIGN_MAX_YAW_DRIFT_DEG ||
        a_mag > PK_IMU_ALIGN_MAX_ACCEL_MPS2) {
        episode_reset(st);
        return false;
    }

    if (a_mag >= PK_IMU_ALIGN_CONT_ACCEL_MPS2) {
        st->ep_sum_x   += ax_h * dt_clamped;
        st->ep_sum_y   += ay_h * dt_clamped;
        st->ep_sum_mag += a_mag * dt_clamped;
        st->ep_dur_s   += dt_clamped;
        st->ep_end_us   = now_us;

        /* Latch initial reliable GPS track once groundspeed crosses 5 kt. */
        if (!st->ep_track_start_valid && st->last_gs_valid &&
            st->last_track_valid && st->last_gs_kt >= 5.0f) {
            st->ep_track_start_valid = true;
            st->ep_track_start_deg = st->last_track_deg;
        }

        if (try_commit_episode(st, now_us, /*allow_early=*/true)) {
            return true;
        }
        if (st->ep_dur_s >= PK_IMU_ALIGN_MAX_DUR_S) {
            st->ep_state = PK_IMU_ALIGN_EP_WAIT_GPS;
            return try_commit_episode(st, now_us, /*allow_early=*/false);
        }
        return false;
    }

    /* Acceleration ended: either enter WAIT_GPS for delayed 1 Hz fix or drop. */
    const float vec_dv = sqrtf(st->ep_sum_x * st->ep_sum_x +
                               st->ep_sum_y * st->ep_sum_y);
    if (st->ep_dur_s >= PK_IMU_ALIGN_MIN_DUR_S &&
        vec_dv >= PK_IMU_ALIGN_MIN_IMU_DV_MPS) {
        st->ep_state = PK_IMU_ALIGN_EP_WAIT_GPS;
        st->ep_end_us = now_us;
        return try_commit_episode(st, now_us, /*allow_early=*/false);
    }

    episode_reset(st);
    return false;
}

bool pk_imu_mount_align_feed_ground_motion(pk_imu_mount_align_t *st,
                                           int64_t now_us,
                                           bool gs_valid,
                                           float gs_kt,
                                           bool track_valid,
                                           float track_deg)
{
    if (!st) return false;
    if (!gs_valid || !isfinite(gs_kt) || gs_kt < 0.0f) {
        st->last_gs_valid = false;
        st->last_track_valid = false;
        return false;
    }

    st->last_gs_us = now_us;
    st->last_gs_kt = gs_kt;
    st->last_gs_valid = true;
    st->last_track_valid = track_valid && isfinite(track_deg);
    st->last_track_deg = st->last_track_valid ? track_deg : 0.0f;

    /* Push into ring (replace last slot if same timestamp to avoid flooding). */
    const pk_imu_align_gs_sample_t sample = {
        .ts_us = now_us,
        .gs_kt = gs_kt,
        .track_valid = st->last_track_valid,
        .track_deg = st->last_track_deg,
    };
    const uint8_t prev_idx = (uint8_t)((st->gs_head + PK_IMU_ALIGN_GS_RING_CAP - 1) %
                                       PK_IMU_ALIGN_GS_RING_CAP);
    if (st->gs_count > 0 && (now_us - st->gs_ring[prev_idx].ts_us) < 200000LL) {
        st->gs_ring[prev_idx] = sample;
    } else {
        st->gs_ring[st->gs_head] = sample;
        st->gs_head = (uint8_t)((st->gs_head + 1) % PK_IMU_ALIGN_GS_RING_CAP);
        if (st->gs_count < PK_IMU_ALIGN_GS_RING_CAP) st->gs_count++;
    }

    if (st->ep_state == PK_IMU_ALIGN_EP_ACCUM) {
        if (!st->ep_track_start_valid && st->last_track_valid && gs_kt >= 5.0f) {
            st->ep_track_start_valid = true;
            st->ep_track_start_deg = st->last_track_deg;
        }
        return try_commit_episode(st, now_us, /*allow_early=*/true);
    }

    if (st->ep_state == PK_IMU_ALIGN_EP_WAIT_GPS) {
        if ((now_us - st->ep_end_us) > PK_IMU_ALIGN_GPS_WAIT_US) {
            episode_reset(st);
            return false;
        }
        return try_commit_episode(st, now_us, /*allow_early=*/false);
    }

    return false;
}

bool pk_imu_mount_align_level_now(pk_imu_mount_align_t *st)
{
    if (!st || !st->have_att) return false;

    float q_trim[4], next[4];
    compute_level_trim_quat(st->last_q_ac, q_trim);
    pk_imu_quat_mul(st->q_mount, q_trim, next);
    pk_imu_quat_norm(next);
    memcpy(st->q_mount, next, sizeof(next));

    /* Refresh cached aircraft attitude so immediate subsequent reads see 0/0. */
    pk_imu_quat_mul(st->last_q_box, st->q_mount, st->last_q_ac);
    pk_imu_quat_norm(st->last_q_ac);
    pk_imu_quat_to_euler(st->last_q_ac, NULL, NULL, &st->last_yaw_deg);
    return true;
}

void pk_imu_mount_align_reset_yaw(pk_imu_mount_align_t *st)
{
    if (!st) return;
    if (fabsf(st->mount_yaw_deg) > 1e-3f) {
        apply_earth_vertical_yaw_correction(st, st->mount_yaw_deg);
    }
    st->mount_yaw_deg = 0.0f;
    st->yaw_locked = false;
    st->align_count = 0;
    st->pending_relock = false;
    episode_reset(st);
}
