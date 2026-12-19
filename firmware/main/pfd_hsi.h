/*
 * pfd_hsi.h — bottom HSI half-rose with HDG box + aircraft symbol.
 *
 * Layout (spec §3): y ∈ [138, 240), full 320 wide. Half-rose has its
 * virtual center at (160, 240) radius 70 — the bottom half is hidden
 * below the screen, giving the cropped G1000 look. The top of the
 * visible arc shows the current heading; the rose rotates with yaw.
 *
 * The HDG box (74×24 white-bordered scale-3 digits) sits centered
 * above the rose at y ∈ [138, 162).
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>

typedef struct {
    bool     imu_valid;
    float    yaw_deg;

    /* Flight plan / Direct-To CDI & DTK overlay (Spec §5.5).
     * Zero-initialized means no active flight plan. */
    bool     fpl_active;        /* has_plan || direct_to */
    bool     fpl_nav_valid;     /* GNSS fix valid */
    bool     fpl_direct_to;
    bool     fpl_is_approach;   /* IAP: ±0.3 NM full scale; ENR: ±2.0 NM */
    float    fpl_dtk_mag_deg;   /* magnetic desired track 0..360 */
    float    fpl_xtk_nm;        /* cross-track error NM (right positive) */
    float    fpl_dis_nm;        /* distance to active waypoint NM */
    uint16_t fpl_ete_sec;       /* seconds, 0xFFFF = invalid (< 15 kt) */
    char     fpl_ident[9];      /* active waypoint ident */
} pk_pfd_hsi_t;

/* PFD 左侧空档（速度带下沿 298 与左下信息框上沿 382 之间）紧凑导航卡坐标 */
#define PFD_FPL_BOX_X0  6
#define PFD_FPL_BOX_X1  246
#define PFD_FPL_BOX_Y0  306
#define PFD_FPL_BOX_Y1  374

void pk_pfd_hsi_render(uint16_t *fb, const pk_pfd_hsi_t *h);
