/*
 * rssi_dma.h — RP2040 250 kS/s ADC+DMA continuous ring sampler for 1090 RSSI.
 *
 * Replaces 100 us blind software polling (which missed sparse 64/120 us Mode-S
 * bursts) with a zero-IRQ hardware ring DMA capturing ADC1 (AD8313 VOUT) every
 * 4 us into a 512-sample (1024 B) SRAM ring.
 *
 * Pure accumulator (`rssi_window_acc_t`) is host-testable without Pico SDK:
 *   - Window peak (mV): true max across all 4 us samples in the 1 s window
 *   - Window noise floor (mV): minimum of 64-sample (256 us) block averages,
 *     which rejects both single-sample ADC glitches and 64/120 us Mode-S bursts.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RSSI_DMA_RING_SAMPLES   512u
#define RSSI_DMA_RING_BYTES     (RSSI_DMA_RING_SAMPLES * sizeof(uint16_t))
#define RSSI_DMA_RING_BITS      10u  /* 2^10 = 1024 bytes */
#define RSSI_DMA_SAMPLE_HZ      250000u
#define RSSI_DMA_FLOOR_BLK_LEN  64u  /* 64 samples @ 250 kS/s = 256 us */

typedef struct {
    uint16_t win_peak_code;
    bool     win_have_sample;
    uint16_t win_floor_code;
    bool     win_have_floor;
    uint32_t blk_sum;
    uint16_t blk_cnt;
} rssi_window_acc_t;

void rssi_window_acc_reset(rssi_window_acc_t *a);

/* Feed a contiguous batch of raw 12-bit ADC samples (masked to 0x0FFF).
 * Returns the batch peak in mV (or -1 if n == 0). */
int  rssi_window_acc_feed(rssi_window_acc_t *a, const uint16_t *samples, size_t n);

/* Consume 1 Hz window peak & noise floor in mV (and reset window state).
 * Outputs -1 for either field when no valid samples/blocks arrived. */
void rssi_window_acc_take_mv(rssi_window_acc_t *a, int *out_peak_mv, int *out_floor_mv);

static inline int rssi_adc_code_to_mv(uint16_t code)
{
    return (int)(((uint32_t)(code & 0x0FFFu) * 3300u) >> 12);
}

#ifndef PK_HOST_TEST

/* Claim 1 DMA channel (zero IRQ) and start continuous 250 kS/s capture on ADC1.
 * Must be called on core0 AFTER threshold_ctl_init() and edge_cap_start(). */
void rssi_dma_start(void);

/* Temporarily pause ADC+DMA around 1 Hz VBUS / LEVEL_BIAS / CDC 'H' reads.
 * Safe to nest or call when not started. */
void rssi_dma_pause(void);
void rssi_dma_resume(void);

/* Drain newly written DMA samples on core0, update 1 Hz peak/floor accumulator,
 * and stamp active edge_cap block RSSI bins for per-packet 1090 RSSI. */
void rssi_dma_poll(void);

/* Take 1 Hz peak_mv and floor_mv (-1 when unavailable). */
void rssi_dma_take_window_mv(int *out_peak_mv, int *out_floor_mv);

#endif /* !PK_HOST_TEST */
