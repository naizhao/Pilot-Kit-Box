/* Host unit test for RP2040 250 kS/s ADC+DMA RSSI window accumulator & codec.
 *   cc -std=c11 -Wall -Wextra -Werror -O2 \
 *      -I firmware/rp2040 -I firmware/components/adsb_link_codec \
 *      -DPK_HOST_TEST -o /tmp/test_rssi_dma \
 *      firmware/test/test_rssi_dma.c firmware/rp2040/rssi_dma.c \
 *   && /tmp/test_rssi_dma
 */
#include "rssi_dma.h"
#include "adsb_link.h"

#include <stdio.h>
#include <stdint.h>

static int s_fail = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        s_fail++; \
    } \
} while (0)

static uint16_t mv_to_code(int mv)
{
    return (uint16_t)(((uint32_t)mv * 4096u + 1650u) / 3300u);
}

int main(void)
{
    rssi_window_acc_t acc;
    rssi_window_acc_reset(&acc);

    /* 1. Empty window reports -1/-1 */
    int peak = 0, floor_mv = 0;
    rssi_window_acc_take_mv(&acc, &peak, &floor_mv);
    CHECK(peak == -1 && floor_mv == -1, "empty window returns -1/-1");

    /* 2. Quiet baseline (1190 mV) + 120 us Mode-S burst (30 samples @ 1650 mV)
     *    + single-sample glitch (800 mV): peak catches 1650 mV, floor catches
     *    1190 mV without being pulled down by 1-sample glitch or raised by burst. */
    uint16_t samples[256];
    const uint16_t base_c = mv_to_code(1190);
    const uint16_t burst_c = mv_to_code(1650);
    const uint16_t glitch_c = mv_to_code(800);
    for (int i = 0; i < 256; ++i) samples[i] = base_c;
    samples[10] = glitch_c;                     /* single-sample low spike in block 0 */
    for (int i = 80; i < 110; ++i) samples[i] = burst_c; /* 120 us burst in block 1 */

    const int batch_pk = rssi_window_acc_feed(&acc, samples, 256);
    CHECK(batch_pk >= 1648 && batch_pk <= 1652, "batch peak captures 120us Mode-S burst");

    rssi_window_acc_take_mv(&acc, &peak, &floor_mv);
    CHECK(peak >= 1648 && peak <= 1652, "window peak captures 1650 mV");
    CHECK(floor_mv >= 1180 && floor_mv <= 1192, "window floor stays near 1190 mV quiet baseline");

    /* 3. Subsequent take on empty window returns -1/-1 (properly cleared) */
    rssi_window_acc_take_mv(&acc, &peak, &floor_mv);
    CHECK(peak == -1 && floor_mv == -1, "take resets window to empty");

    /* 4. Short batch (< 64 samples) still yields valid peak & floor fallback */
    uint16_t short_buf[8];
    for (int i = 0; i < 8; ++i) short_buf[i] = mv_to_code(500);
    short_buf[3] = mv_to_code(900);
    (void)rssi_window_acc_feed(&acc, short_buf, 8);
    rssi_window_acc_take_mv(&acc, &peak, &floor_mv);
    CHECK(peak >= 898 && peak <= 902, "short batch peak ~900 mV");
    CHECK(floor_mv >= 540 && floor_mv <= 560, "short batch fallback average ~550 mV");

    /* 5. MODES_RAW 0.5 dB/LSB (9 mV/LSB) byte encoding/decoding */
    CHECK(adsb_link_1090_mv_to_rssi_byte(-1) == ADSB_LINK_1090_RSSI_UNKNOWN, "neg -> 0xFF");
    CHECK(adsb_link_1090_rssi_byte_to_mv(ADSB_LINK_1090_RSSI_UNKNOWN) == -1, "0xFF -> -1");
    CHECK(adsb_link_1090_mv_to_rssi_byte(0) == 0u, "0 mV -> 0");
    CHECK(adsb_link_1090_mv_to_rssi_byte(1188) == 132u, "1188 mV -> 132 (66.0 dB)");
    CHECK(adsb_link_1090_rssi_byte_to_mv(132u) == 1188, "132 -> 1188 mV");
    CHECK(adsb_link_1090_mv_to_rssi_byte(3000) == 254u, ">2286 mV clamps to 254 (never 0xFF)");

    if (s_fail == 0) {
        printf("test_rssi_dma: ALL PASSED (0 fail)\n");
        return 0;
    }
    fprintf(stderr, "test_rssi_dma: %d FAILED\n", s_fail);
    return 1;
}
