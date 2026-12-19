/* Host unit test for pk_diag_v5 rolling sparkline ring buffer and RF RSSI helpers.
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I firmware/main \
 *      -DPK_DIAG_V5_HOST_TEST -o /tmp/test_pk_diag_v5 \
 *      firmware/test/test_pk_diag_v5.c && /tmp/test_pk_diag_v5
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef PK_DIAG_V5_HOST_TEST
#define PK_DIAG_V5_HOST_TEST
#endif
#include "../main/pk_diag_v5.c"

static int s_fail = 0;

#define EXPECT(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        s_fail++; \
    } \
} while (0)

int main(void)
{
    pk_diag_ring_t r;
    pk_diag_ring_reset(&r);
    EXPECT(pk_diag_ring_count(&r) == 0u, "initial count 0");

    int32_t lo = 0, hi = 0;
    pk_diag_ring_minmax(&r, 20, &lo, &hi);
    EXPECT(lo == 0 && hi == 20, "empty minmax fallback");

    /* Single point expands symmetrically by min_span */
    pk_diag_ring_push(&r, 350);
    EXPECT(pk_diag_ring_count(&r) == 1u, "count 1");
    EXPECT(pk_diag_ring_at(&r, 0u) == 350, "single sample value");
    pk_diag_ring_minmax(&r, 40, &lo, &hi);
    EXPECT(lo == 330 && hi == 370, "single point min_span padding");

    /* Wrap-around past PK_DIAG_RING_CAP (60 samples): push 1..100 */
    pk_diag_ring_reset(&r);
    for (int32_t i = 1; i <= 100; ++i) {
        pk_diag_ring_push(&r, i);
    }
    EXPECT(pk_diag_ring_count(&r) == PK_DIAG_RING_CAP, "capped at 60");
    EXPECT(pk_diag_ring_at(&r, 0u) == 41, "oldest retained sample is 41");
    EXPECT(pk_diag_ring_at(&r, PK_DIAG_RING_CAP - 1u) == 100, "newest sample is 100");
    pk_diag_ring_minmax(&r, 10, &lo, &hi);
    EXPECT(lo == 41 && hi == 100, "wrapped minmax 41..100");

    /* 1090 RSSI guard & formatter: no-sample sentinel, threshold leakage fault,
     * AD8313 floor saturation, and normal detector-input estimate. */
    char buf[40];
    int pct = -1;
    EXPECT(pk_diag_1090_rssi_format(0xFFFFFFFFu, 600u, buf, sizeof(buf), &pct) ==
               PK_DIAG_1090_RSSI_NO_SAMPLE,
           "0xFFFFFFFF sentinel classified as NO_SAMPLE");
    EXPECT(strcmp(buf, "N/A · TL 600") == 0 && pct == 0,
           "NO_SAMPLE formats as N/A with pct=0");

    EXPECT(pk_diag_1090_rssi_format(2547u, 1000u, buf, sizeof(buf), &pct) ==
               PK_DIAG_1090_RSSI_FAULT,
           ">2200mV threshold leakage flagged as FAULT");
    EXPECT(strcmp(buf, "ERR 2547mV · TL 1000") == 0 && pct == 0,
           "FAULT formats mV warning with pct=0");

    EXPECT(pk_diag_1090_rssi_format(0u, 600u, buf, sizeof(buf), &pct) ==
               PK_DIAG_1090_RSSI_FLOOR,
           "0mV classified as AD8313 saturation FLOOR");
    EXPECT(strcmp(buf, "<-92 dBm · TL 600") == 0 && pct > 0 && pct < 10,
           "FLOOR formats upper bound <-92 dBm on full -95..0 scale");

    EXPECT(pk_diag_1090_rssi_format(1250u, 600u, buf, sizeof(buf), &pct) ==
               PK_DIAG_1090_RSSI_OK,
           "1250mV classified as OK");
    EXPECT(strcmp(buf, "-25 dBm · TL 600") == 0 && pct >= 70 && pct <= 76,
           "1250mV formats -25 dBm (~73% on full -95..0 scale, not pegged at 100%)");

    /* 1090 peak + quiet noise floor formatting with SNR lift (legacy detector-input contract) */
    int fl_pct = -1;
    EXPECT(pk_diag_1090_rssi_format_ex(1368u, 1188u, 600u, buf, sizeof(buf), &pct, &fl_pct) ==
               PK_DIAG_1090_RSSI_OK,
           "1368mV peak / 1188mV floor classified as OK");
    EXPECT(strcmp(buf, "-18 dBm (+10) · TL 600") == 0 && fl_pct > 0 && fl_pct < pct,
           "shows +10 dB lift above floor with floor marker below peak");

    /* V5 1090 antenna-referred formatting (AMP=+33 dB, BYP=+14 dB) */
    EXPECT(pk_diag_1090_rssi_format_v5(1216u, 666u, 600u, 33, buf, sizeof(buf), &pct, &fl_pct) ==
               PK_DIAG_1090_RSSI_OK,
           "V5 AMP 1216mV peak / 666mV floor classified as OK");
    EXPECT(strcmp(buf, "-60 dBm (+31) · TL 600") == 0 && fl_pct >= 30 && fl_pct <= 45 && pct > fl_pct + 20,
           "V5 AMP subtracts +33dB gain (-60 dBm peak, +31 dB lift, bar not pegged)");
    EXPECT(pk_diag_1090_rssi_format_v5(1216u, 666u, 600u, 14, buf, sizeof(buf), &pct, &fl_pct) ==
               PK_DIAG_1090_RSSI_OK,
           "V5 BYP 1216mV peak / 666mV floor classified as OK");
    EXPECT(strcmp(buf, "-41 dBm (+31) · TL 600") == 0,
           "V5 BYP subtracts +14dB gain (-41 dBm peak, +31 dB lift unchanged)");

    /* 978 UAT idle noise floor formatting */
    pk_diag_uat_sub_format(20, 0x07u, (uint32_t)(int32_t)(int8_t)-108, buf, sizeof(buf));
    EXPECT(strcmp(buf, "NF -108 dBm") == 0, "valid UAT idle RSSI displays NF -108 dBm");

    pk_diag_uat_sub_format(20, 0x03u, (uint32_t)(int32_t)(int8_t)-108, buf, sizeof(buf));
    EXPECT(strcmp(buf, "RF 0x3") == 0, "invalid UAT RSSI flag falls back to RF flags");

    pk_diag_uat_sub_format(12, 0x07u, 0u, buf, sizeof(buf));
    EXPECT(strcmp(buf, "---") == 0, "short health array falls back to ---");

    if (s_fail == 0) {
        printf("test_pk_diag_v5: ALL PASSED (0 fail)\n");
        return 0;
    }
    fprintf(stderr, "test_pk_diag_v5: %d FAILED\n", s_fail);
    return 1;
}
