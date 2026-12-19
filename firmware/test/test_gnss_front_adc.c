/* Same ADC owner must discard the previous channel before current measurement.
 * cc -std=c11 -Wall -Wextra -Werror -DPK_GNSS_FRONT_V413=1 \
 *   -I firmware/rp2040 -I firmware/test/host_stubs -o /tmp/test_gnss_front_adc \
 *   firmware/test/test_gnss_front_adc.c firmware/rp2040/threshold_ctl.c \
 *   && /tmp/test_gnss_front_adc
 */
#define main original_threshold_tests
#include "test_threshold_ctl.c"
#undef main
#include <assert.h>
int main(void) {
    s_truth[0]=4000;s_truth[3]=397; /* 397 codes = 7.996mA */
    (void)threshold_ctl_read_level_mv();
    int before=s_reads;
    assert(threshold_ctl_read_gnss_current_ua()==397*82500/4096);
    assert(s_sel==3 && s_reads==before+2);
    s_truth[3]=4095;
    assert(threshold_ctl_read_gnss_current_ua()>80000); /* saturation isn't zero */
    (void)threshold_ctl_read_level_mv();
    s_truth[3]=0;
    assert(threshold_ctl_read_gnss_current_ua()==0);
    puts("GNSS current ADC: PASS");
}
