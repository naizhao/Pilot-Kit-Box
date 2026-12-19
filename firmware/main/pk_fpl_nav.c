/*
 * pk_fpl_nav.c — 1 Hz 飞行计划导航解算引擎（DTK/BRG/XTK/DIS/ETE/自动切腿）。
 *
 * 复用仓库既有的纯 C 数学模块：
 *   - geo.h       : geo_dist_brg() 大圆距离与真北初方位
 *   - mag_var.h   : pk_mag_var_lookup() 5° WMM 磁偏角双线性插值（东偏正、西偏负）
 * 零堆分配，无 ESP-IDF 强依赖，host 单测直编。
 */
#include "pk_fpl_nav.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "geo.h"
#include "mag_var.h"

#if defined(ESP_PLATFORM)
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
static portMUX_TYPE s_nav_mux = portMUX_INITIALIZER_UNLOCKED;
#define NAV_LOCK()   portENTER_CRITICAL(&s_nav_mux)
#define NAV_UNLOCK() portEXIT_CRITICAL(&s_nav_mux)
#else
#define NAV_LOCK()
#define NAV_UNLOCK()
#endif

#define EARTH_RADIUS_NM 3440.065
#define DEG2RAD(d) ((d) * (M_PI / 180.0))

static pk_fpl_nav_t s_latest;

static float wrap_360f(double deg)
{
    double v = fmod(deg, 360.0);
    if (v < 0.0) v += 360.0;
    if (v >= 360.0) v = 0.0;
    return (float)v;
}

static double wrap_180(double deg)
{
    double v = fmod(deg + 180.0, 360.0);
    if (v < 0.0) v += 360.0;
    return v - 180.0;
}

/* 球面横向偏航距 XTK（NM，右正左负）：
 * 从起点 A 沿大圆航迹 crs_ab_deg 飞向 B，当前位于 own，
 * xtk = asin(sin(d_a_own / R) * sin(brg_a_own - crs_ab)) * R。 */
static double compute_xtk_nm(double from_lat, double from_lon,
                             double to_lat, double to_lon,
                             double own_lat, double own_lon,
                             double *out_crs_true_deg)
{
    double leg_dist_nm = 0.0, crs_ab = 0.0;
    geo_dist_brg(from_lat, from_lon, to_lat, to_lon, &leg_dist_nm, &crs_ab);
    if (out_crs_true_deg) *out_crs_true_deg = crs_ab;

    if (leg_dist_nm < 1e-4) return 0.0;

    double d_from_own = 0.0, brg_from_own = 0.0;
    geo_dist_brg(from_lat, from_lon, own_lat, own_lon, &d_from_own, &brg_from_own);
    if (d_from_own < 1e-5) return 0.0;

    double s = sin(d_from_own / EARTH_RADIUS_NM) * sin(DEG2RAD(brg_from_own - crs_ab));
    if (s > 1.0) s = 1.0;
    if (s < -1.0) s = -1.0;
    return asin(s) * EARTH_RADIUS_NM;
}

static void init_invalid_nav(pk_fpl_nav_t *nav, const pk_fpl_summary_t *sum)
{
    memset(nav, 0, sizeof(*nav));
    nav->has_plan          = sum->has_plan;
    nav->direct_to         = sum->direct_to.active;
    nav->auto_seq_enabled  = sum->auto_seq_enabled;
    nav->leg_count         = sum->leg_count;
    nav->active_leg_idx    = sum->active_leg_idx;
    nav->revision          = sum->revision;
    nav->plan_crc32        = sum->plan_crc32;
    nav->cdi_full_scale_nm = PK_FPL_CDI_ENR_FULL_SCALE_NM;
    nav->dtk_d10           = PK_FPL_DTK_NONE;
    nav->xtk_nm_x100       = PK_FPL_XTK_NONE;
    nav->dis_nm_x10        = PK_FPL_DIS_NONE;
    nav->ete_sec           = PK_FPL_ETE_NONE;
}

static void solve_target(const pk_fpl_summary_t *sum,
                         const pk_fpl_nav_input_t *in,
                         pk_fpl_nav_t *nav,
                         bool *out_should_seq)
{
    *out_should_seq = false;
    init_invalid_nav(nav, sum);

    if (!sum->has_plan && !sum->direct_to.active) return;

    double to_lat = 0.0, to_lon = 0.0;
    double from_lat = 0.0, from_lon = 0.0;
    bool   have_from = false;
    bool   fly_over = false;
    uint16_t leg_dtk_d10 = PK_FPL_DTK_NONE;

    if (sum->direct_to.active) {
        to_lat = sum->direct_to.to_lat;
        to_lon = sum->direct_to.to_lon;
        have_from = sum->direct_to.from_valid;
        from_lat = sum->direct_to.from_lat;
        from_lon = sum->direct_to.from_lon;
        memcpy(nav->active_ident, sum->direct_to.ident, sizeof(nav->active_ident));
        snprintf(nav->from_ident, sizeof(nav->from_ident), "PPOS");
        nav->active_phase = PK_FPL_PHASE_USER;
        nav->is_approach  = false;
    } else {
        pk_fpl_leg_t cur = {0};
        if (!pk_fpl_store_get_leg(sum->active_leg_idx, &cur)) return;
        to_lat = (double)cur.lat_e7 / 1e7;
        to_lon = (double)cur.lon_e7 / 1e7;
        memcpy(nav->active_ident, cur.ident, sizeof(nav->active_ident));
        nav->active_phase = cur.leg_phase;
        nav->is_approach  = (cur.leg_phase == PK_FPL_PHASE_IAP);
        fly_over          = (cur.flags & PK_FPL_LEG_FLAG_FLY_OVER) != 0;
        leg_dtk_d10       = cur.dtk_d10;

        if (sum->active_leg_idx > 0) {
            pk_fpl_leg_t prev = {0};
            if (pk_fpl_store_get_leg((uint16_t)(sum->active_leg_idx - 1u), &prev)) {
                from_lat  = (double)prev.lat_e7 / 1e7;
                from_lon  = (double)prev.lon_e7 / 1e7;
                have_from = true;
                memcpy(nav->from_ident, prev.ident, sizeof(nav->from_ident));
            }
        }
    }

    nav->cdi_full_scale_nm = nav->is_approach
                           ? PK_FPL_CDI_IAP_FULL_SCALE_NM
                           : PK_FPL_CDI_ENR_FULL_SCALE_NM;

    if (!in || !in->pos_valid) return;

    double dis_nm = 0.0, brg_true = 0.0;
    geo_dist_brg(in->lat_deg, in->lon_deg, to_lat, to_lon, &dis_nm, &brg_true);

    double dtk_true = brg_true;
    double xtk_nm = 0.0;
    if (have_from) {
        xtk_nm = compute_xtk_nm(from_lat, from_lon, to_lat, to_lon,
                                in->lat_deg, in->lon_deg, &dtk_true);
    }

    /* 磁偏角：东偏+ 西偏-；Mag = True - Var */
    const double mag_var = (double)pk_mag_var_lookup(in->lat_deg, in->lon_deg);
    const float brg_mag = wrap_360f(brg_true - mag_var);
    float dtk_mag;
    if (leg_dtk_d10 != PK_FPL_DTK_NONE && leg_dtk_d10 < 3600u && !sum->direct_to.active) {
        dtk_mag = (float)leg_dtk_d10 / 10.0f;
    } else {
        dtk_mag = wrap_360f(dtk_true - mag_var);
    }

    /* 自动切腿判定（仅在非 Direct-To、开启 auto_seq 且存在下一腿时） */
    if (!sum->direct_to.active && sum->auto_seq_enabled &&
        sum->has_plan && (uint32_t)sum->active_leg_idx + 1u < (uint32_t)sum->leg_count) {
        bool passed_plane = false;
        if (have_from) {
            /* 若本机到目标点方位与航段方向夹角 > 90°，则已飞过目标点垂面 */
            double diff = fabs(wrap_180(brg_true - dtk_true));
            if (diff > 90.0 && dis_nm <= (double)PK_FPL_NAV_PASSAGE_MAX_NM &&
                fabs(xtk_nm) <= (double)PK_FPL_NAV_PASSAGE_MAX_NM) {
                passed_plane = true;
            }
        }
        if (fly_over) {
            if (dis_nm <= (double)PK_FPL_NAV_FLYOVER_CLOSE_NM ||
                (dis_nm <= (double)PK_FPL_NAV_ARRIVAL_NM && passed_plane)) {
                *out_should_seq = true;
            }
        } else {
            if (dis_nm <= (double)PK_FPL_NAV_ARRIVAL_NM || passed_plane) {
                *out_should_seq = true;
            }
        }
    }

    /* 总剩余距离 = 当前腿剩余 + 后续各腿距离之和 */
    double cum_dis = dis_nm;
    if (!sum->direct_to.active && sum->has_plan) {
        double prev_lat = to_lat, prev_lon = to_lon;
        for (uint16_t i = (uint16_t)(sum->active_leg_idx + 1u); i < sum->leg_count; ++i) {
            pk_fpl_leg_t nxt = {0};
            if (!pk_fpl_store_get_leg(i, &nxt)) break;
            if (nxt.dist_nm_x10 > 0u) {
                cum_dis += (double)nxt.dist_nm_x10 / 10.0;
            } else {
                double seg = 0.0;
                double nlat = (double)nxt.lat_e7 / 1e7;
                double nlon = (double)nxt.lon_e7 / 1e7;
                geo_dist_brg(prev_lat, prev_lon, nlat, nlon, &seg, NULL);
                cum_dis += seg;
            }
            prev_lat = (double)nxt.lat_e7 / 1e7;
            prev_lon = (double)nxt.lon_e7 / 1e7;
        }
    }

    nav->nav_valid   = true;
    nav->dtk_mag_deg = dtk_mag;
    nav->brg_mag_deg = brg_mag;
    nav->xtk_nm      = (float)xtk_nm;
    nav->dis_nm      = (float)dis_nm;
    nav->cum_dis_nm  = (float)cum_dis;

    long dtk_q = lround((double)dtk_mag * 10.0) % 3600L;
    if (dtk_q < 0) dtk_q += 3600L;
    nav->dtk_d10 = (uint16_t)dtk_q;

    long xtk_q = lround(xtk_nm * 100.0);
    if (xtk_q > 32767L) xtk_q = 32767L;
    if (xtk_q < -32767L) xtk_q = -32767L;
    nav->xtk_nm_x100 = (int16_t)xtk_q;

    long dis_q = lround(dis_nm * 10.0);
    if (dis_q < 0) dis_q = 0;
    if (dis_q > 65534L) dis_q = 65534L;
    nav->dis_nm_x10 = (uint16_t)dis_q;

    /* 地速 < 15 kt 返回无效哨兵 0xFFFF（Spec §5.1） */
    if (in->gs_valid && in->gs_kt >= PK_FPL_NAV_MIN_GS_KT) {
        double sec = (dis_nm / (double)in->gs_kt) * 3600.0;
        if (sec < 0.0) sec = 0.0;
        if (sec > 65534.0) sec = 65534.0;
        nav->ete_sec = (uint16_t)lround(sec);
    } else {
        nav->ete_sec = PK_FPL_ETE_NONE;
    }
}

void pk_fpl_nav_step(const pk_fpl_nav_input_t *in, pk_fpl_nav_t *out)
{
    pk_fpl_summary_t sum;
    pk_fpl_store_get_summary(&sum);

    pk_fpl_nav_t nav;
    bool should_seq = false;
    solve_target(&sum, in, &nav, &should_seq);

    if (should_seq) {
        uint16_t next_idx = (uint16_t)(sum.active_leg_idx + 1u);
        if (pk_fpl_store_set_active_leg(next_idx) == PK_FPL_RES_OK) {
            pk_fpl_store_get_summary(&sum);
            bool dummy = false;
            solve_target(&sum, in, &nav, &dummy);
            nav.auto_sequenced = true;
        }
    }

    NAV_LOCK();
    s_latest = nav;
    NAV_UNLOCK();

    if (out) *out = nav;
}

void pk_fpl_nav_get(pk_fpl_nav_t *out)
{
    if (!out) return;
    NAV_LOCK();
    *out = s_latest;
    NAV_UNLOCK();
}

void pk_fpl_nav_reset(void)
{
    NAV_LOCK();
    memset(&s_latest, 0, sizeof(s_latest));
    s_latest.cdi_full_scale_nm = PK_FPL_CDI_ENR_FULL_SCALE_NM;
    s_latest.dtk_d10           = PK_FPL_DTK_NONE;
    s_latest.xtk_nm_x100       = PK_FPL_XTK_NONE;
    s_latest.dis_nm_x10        = PK_FPL_DIS_NONE;
    s_latest.ete_sec           = PK_FPL_ETE_NONE;
    NAV_UNLOCK();
}
