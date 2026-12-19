/*
 * pk_diag_v5.h — Pilot Kit Box V5 Visual Diagnostics UX V3.0.
 *
 * 6 cleanly separated top-capsule subsystems (reclaiming 200 px sidebar width):
 *   0: POWER  — SY6970 telemetry, dual-axis charge/discharge curve, NTC window
 *   1: GNSS   — Fix/HDOP/Antenna KPIs, multi-constellation SNR spectrum bars
 *   2: RF     — 1090ES/978 UAT 60s RX sparkline + Airband RSSI/Noise/Glitch/VU
 *   3: IMU    — Live BNO085 mini artificial horizon + BMP388 baro trend & V/S
 *   4: SYS    — Internal DMA RAM & PSRAM bars, ESP32-P4 SoC 60s thermal curve
 *   5: STOR   — MicroSD capacity bar, Aero DB breakdown, 8-cell window grid
 *
 * All major charts/curves/spectra/horizon support tap-to-zoom fullscreen view
 * (tap anywhere to close). Rolling 60s sparklines live purely in RAM.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PK_DIAG_RING_CAP 60u

typedef struct {
    int32_t  vals[PK_DIAG_RING_CAP];
    uint16_t head;
    uint16_t count;
} pk_diag_ring_t;

/* Pure in-memory rolling ring helpers (host-testable with PK_DIAG_V5_HOST_TEST) */
void     pk_diag_ring_reset(pk_diag_ring_t *r);
void     pk_diag_ring_push(pk_diag_ring_t *r, int32_t v);
uint16_t pk_diag_ring_count(const pk_diag_ring_t *r);
int32_t  pk_diag_ring_at(const pk_diag_ring_t *r, uint16_t idx);
void     pk_diag_ring_minmax(const pk_diag_ring_t *r, int32_t min_span,
                             int32_t *out_min, int32_t *out_max);

/* Pure RF RSSI formatting/guard helpers (host-testable with PK_DIAG_V5_HOST_TEST) */
#define PK_DIAG_1090_RSSI_MAX_VALID_MV 2200u

typedef enum {
    PK_DIAG_1090_RSSI_OK = 0,
    PK_DIAG_1090_RSSI_FLOOR,
    PK_DIAG_1090_RSSI_NO_SAMPLE,
    PK_DIAG_1090_RSSI_FAULT,
} pk_diag_1090_rssi_kind_t;

pk_diag_1090_rssi_kind_t pk_diag_1090_rssi_format(uint32_t rssi_mv,
                                                  uint32_t tl_permille,
                                                  char *out, size_t cap,
                                                  int *out_pct);
pk_diag_1090_rssi_kind_t pk_diag_1090_rssi_format_ex(uint32_t peak_mv,
                                                     uint32_t floor_mv,
                                                     uint32_t tl_permille,
                                                     char *out, size_t cap,
                                                     int *out_pct,
                                                     int *out_floor_pct);
pk_diag_1090_rssi_kind_t pk_diag_1090_rssi_format_v5(uint32_t peak_mv,
                                                     uint32_t floor_mv,
                                                     uint32_t tl_permille,
                                                     int gain_offset_db,
                                                     char *out, size_t cap,
                                                     int *out_pct,
                                                     int *out_floor_pct);
void pk_diag_uat_sub_format(int n_rp, uint32_t rf_flags,
                            uint32_t idle_rssi_u32,
                            char *out, size_t cap);

#ifndef PK_DIAG_V5_HOST_TEST

/* 1 Hz lightweight in-RAM telemetry sampler (safe to call from pfd 1 Hz loop) */
void pk_diag_v5_tick(int64_t now_us);

/* Main V5 Diagnostics render & touch interface */
void pk_diag_v5_render(uint16_t *fb);
bool pk_diag_v5_touch(int x, int y);
void pk_diag_v5_select_tab(int tab);
bool pk_diag_v5_in_detail(void);
void pk_diag_v5_leave_detail(void);

#endif /* !PK_DIAG_V5_HOST_TEST */
