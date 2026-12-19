/*
 * rssi_dma.c — 250 kS/s ADC+DMA continuous ring sampler + pure window stats.
 */
#include "rssi_dma.h"

#include <string.h>

void rssi_window_acc_reset(rssi_window_acc_t *a)
{
    if (!a) return;
    memset(a, 0, sizeof(*a));
}

int rssi_window_acc_feed(rssi_window_acc_t *a, const uint16_t *samples, size_t n)
{
    if (!a || !samples || n == 0u) return -1;
    uint16_t batch_peak = 0u;
    for (size_t i = 0; i < n; ++i) {
        const uint16_t code = samples[i] & 0x0FFFu;
        if (code > batch_peak) batch_peak = code;
        if (!a->win_have_sample || code > a->win_peak_code) {
            a->win_peak_code = code;
            a->win_have_sample = true;
        }
        a->blk_sum += code;
        if (++a->blk_cnt >= RSSI_DMA_FLOOR_BLK_LEN) {
            const uint16_t blk_avg = (uint16_t)(a->blk_sum / RSSI_DMA_FLOOR_BLK_LEN);
            if (!a->win_have_floor || blk_avg < a->win_floor_code) {
                a->win_floor_code = blk_avg;
                a->win_have_floor = true;
            }
            a->blk_sum = 0u;
            a->blk_cnt = 0u;
        }
    }
    return rssi_adc_code_to_mv(batch_peak);
}

void rssi_window_acc_take_mv(rssi_window_acc_t *a, int *out_peak_mv, int *out_floor_mv)
{
    int peak = -1, floor_mv = -1;
    if (a && a->win_have_sample) {
        peak = rssi_adc_code_to_mv(a->win_peak_code);
        if (a->win_have_floor) {
            floor_mv = rssi_adc_code_to_mv(a->win_floor_code);
        } else if (a->blk_cnt > 0u) {
            floor_mv = rssi_adc_code_to_mv((uint16_t)(a->blk_sum / a->blk_cnt));
        }
    }
    if (a) {
        a->win_peak_code = 0u;
        a->win_have_sample = false;
        a->win_floor_code = 0u;
        a->win_have_floor = false;
        a->blk_sum = 0u;
        a->blk_cnt = 0u;
    }
    if (out_peak_mv) *out_peak_mv = peak;
    if (out_floor_mv) *out_floor_mv = floor_mv;
}

#ifndef PK_HOST_TEST

#include "pico/stdlib.h"
#include "hardware/adc.h"
#include "hardware/dma.h"
#include "board_pins.h"
#include "edge_cap.h"

#define RSSI_DMA_RELOAD_COUNT 0x0FFFFFFFu

static uint16_t s_ring[RSSI_DMA_RING_SAMPLES] __attribute__((aligned(RSSI_DMA_RING_BYTES)));
static uint s_dma_ch;
static bool s_started;
static bool s_running;
static uint32_t s_prev_rem;
static uint32_t s_rd_idx;
static rssi_window_acc_t s_acc;

/* Last observed edge_cap DMA cursor on core0 for bin stamping */
static bool     s_have_cursor;
static uint32_t s_prev_slot;
static uint32_t s_prev_edge;
static uint32_t s_prev_comp;

static void arm_dma_run(void)
{
    adc_select_input(PIN_ADC_RSSI - ADC_BASE_PIN);
    /* Settle S&H cap onto ADC1 after any VBUS / LEVEL_BIAS single-shot read */
    (void)adc_read();
    adc_fifo_drain();
    adc_fifo_setup(true,  /* write to FIFO */
                   true,  /* enable DMA DREQ */
                   1,     /* DREQ threshold = 1 sample */
                   false, /* no ERR bit */
                   false  /* keep full 12-bit */);
    /* 48 MHz / (191 + 1) = 250 kS/s (4 us per sample) */
    adc_set_clkdiv(191.0f);

    dma_channel_config c = dma_channel_get_default_config(s_dma_ch);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_16);
    channel_config_set_read_increment(&c, false);
    channel_config_set_write_increment(&c, true);
    channel_config_set_dreq(&c, DREQ_ADC);
    channel_config_set_ring(&c, true /* write ring */, RSSI_DMA_RING_BITS);
    channel_config_set_chain_to(&c, s_dma_ch); /* no chain */

    s_rd_idx = 0u;
    s_prev_rem = RSSI_DMA_RELOAD_COUNT;
    dma_channel_configure(s_dma_ch, &c,
                          s_ring,
                          &adc_hw->fifo,
                          RSSI_DMA_RELOAD_COUNT,
                          true);
    adc_run(true);
    s_running = true;
}

void rssi_dma_start(void)
{
    if (s_started) return;
    rssi_window_acc_reset(&s_acc);
    s_have_cursor = false;
    s_dma_ch = dma_claim_unused_channel(true);
    s_started = true;
    arm_dma_run();
}

void rssi_dma_pause(void)
{
    if (!s_started || !s_running) return;
    /* Drain whatever was captured right before pausing so we don't drop it. */
    rssi_dma_poll();
    adc_run(false);
    dma_channel_abort(s_dma_ch);
    adc_fifo_drain();
    adc_fifo_setup(false, false, 1, false, false);
    adc_set_clkdiv(0.0f);
    s_running = false;
}

void rssi_dma_resume(void)
{
    if (!s_started || s_running) return;
    s_have_cursor = false;
    arm_dma_run();
}

void rssi_dma_poll(void)
{
    if (!s_started || !s_running) return;

    const uint32_t rem = dma_hw->ch[s_dma_ch].transfer_count;
    if (rem == s_prev_rem) return;

    const uint32_t n_new = s_prev_rem - rem;
    s_prev_rem = rem;

    uint32_t cur_slot = 0u, cur_edge = 0u, cur_comp = 0u;
    const bool cur_ok = edge_cap_active_cursor(&cur_slot, &cur_edge, &cur_comp);

    bool overflow = false;
    uint32_t count = n_new;
    if (count > RSSI_DMA_RING_SAMPLES) {
        overflow = true;
        /* Ring wrapped while core0 was stalled; scan only latest full ring */
        const uint32_t wr = (s_rd_idx + n_new) & (RSSI_DMA_RING_SAMPLES - 1u);
        s_rd_idx = wr;
        count = RSSI_DMA_RING_SAMPLES;
    }

    /* Scan up to two contiguous slices around the ring wrap boundary. */
    const uint32_t first = RSSI_DMA_RING_SAMPLES - s_rd_idx;
    const uint32_t n1 = (count < first) ? count : first;
    const uint32_t n2 = count - n1;

    int p1 = rssi_window_acc_feed(&s_acc, &s_ring[s_rd_idx], n1);
    int p2 = (n2 > 0u) ? rssi_window_acc_feed(&s_acc, &s_ring[0], n2) : -1;
    s_rd_idx = (s_rd_idx + count) & (RSSI_DMA_RING_SAMPLES - 1u);

    const int batch_peak_mv = (p2 > p1) ? p2 : p1;

    /* Stamp per-block edge bins for per-packet 1090 RSSI when we didn't lose
     * ADC samples across a long stall. */
    if (!overflow && batch_peak_mv >= 0 && cur_ok) {
        const uint16_t mv = (uint16_t)batch_peak_mv;
        if (s_have_cursor) {
            if (cur_comp == s_prev_comp && cur_slot == s_prev_slot) {
                if (cur_edge >= s_prev_edge) {
                    edge_cap_stamp_rssi(cur_slot, s_prev_edge, cur_edge, mv);
                }
            } else if ((uint32_t)(cur_comp - s_prev_comp) == 1u) {
                /* Crossed one block boundary between polls */
                edge_cap_stamp_rssi(s_prev_slot, s_prev_edge,
                                    EDGE_CAP_Q_BLOCK_ITEMS - 1u, mv);
                edge_cap_stamp_rssi(cur_slot, 0u, cur_edge, mv);
            } else {
                /* Multiple blocks completed; only current active edge is fresh */
                edge_cap_stamp_rssi(cur_slot, cur_edge, cur_edge, mv);
            }
        } else {
            edge_cap_stamp_rssi(cur_slot, cur_edge, cur_edge, mv);
        }
    }

    if (cur_ok) {
        s_have_cursor = true;
        s_prev_slot = cur_slot;
        s_prev_edge = cur_edge;
        s_prev_comp = cur_comp;
    }

    /* Defensive reload if someone didn't pause/resume for hours */
    if (rem < 65536u) {
        rssi_dma_pause();
        rssi_dma_resume();
    }
}

void rssi_dma_take_window_mv(int *out_peak_mv, int *out_floor_mv)
{
    rssi_dma_poll();
    rssi_window_acc_take_mv(&s_acc, out_peak_mv, out_floor_mv);
}

#endif /* !PK_HOST_TEST */
