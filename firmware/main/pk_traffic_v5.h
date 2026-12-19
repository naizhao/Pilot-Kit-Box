/*
 * pk_traffic_v5.h — Pilot Kit Box V5 Traffic Radar UX V3.0.
 *
 * Key upgrades over V4 traffic_page.c:
 *   - Bidirectional tap-to-select on BOTH radar aircraft and right traffic list
 *   - Context-aware right Target Inspector (Country flag + Airline badge +
 *     IATA/ICAO callsign + Type/Reg + live CPA/TA banner + 1-tap Show on Map)
 *   - Per-aircraft history trails + 60-second forward velocity trend vectors
 *   - Fast-breathing (~2.2 Hz) TA converging proximity warning ring & banner
 *   - Altitude filter (ALL / ±3000ft / ±1500ft) + extended 40 NM range
 *   - Fullscreen radar zoom (tap OUTSIDE radar ring OR tap top-right expand
 *     button) with right-edge vertical relative-altitude profile ribbon
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool  closing;       /* Target is converging toward ownship */
    bool  is_ta;         /* Traffic Advisory: closing + close CPA + low dAlt */
    float d_cpa_nm;      /* Predicted closest point of approach (NM) */
    float t_cpa_s;       /* Time to CPA (seconds, capped 0..180) */
} pk_traffic_cpa_t;

/* Pure host-testable CPA + TA proximity engine */
pk_traffic_cpa_t pk_traffic_calc_cpa(float dist_nm, float abs_brg_deg,
                                     bool own_vel_ok, float own_trk_deg, float own_gs_kt,
                                     bool tgt_vel_ok, float tgt_trk_deg, float tgt_gs_kt,
                                     bool rel_alt_ok, int rel_alt_ft, bool on_ground);

/* Fast-breathing (~2.2 Hz, 460 ms period) intensity 0..255 for TA alerts */
uint8_t pk_traffic_breath_alpha(int64_t now_us);

/* Clockwise radar sweep angle in degrees [0, 360), 0 = top, 4.0 s per rev */
float pk_traffic_sweep_angle_deg(int64_t now_us);

/* True if tap (x,y) lies outside the radar ring of radius rmax centered at (cx,cy) */
bool pk_traffic_is_outside_ring(int x, int y, int cx, int cy, int rmax);

#ifndef PK_TRAFFIC_V5_HOST_TEST

void pk_traffic_v5_render(uint16_t *fb);
bool pk_traffic_v5_touch(int x, int y);
void pk_traffic_v5_touch_up(void);
bool pk_traffic_v5_handle_back(void);

#endif /* !PK_TRAFFIC_V5_HOST_TEST */
