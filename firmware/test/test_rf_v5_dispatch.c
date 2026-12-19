/* Real V5 UART frames, policy, GPIO apply and state reports with injected policy.
 * cc -std=c11 -Wall -Wextra -Werror -DPK_RF_FRONTEND_V5=1 \
 *   -I firmware/test/host_stubs -I firmware/rp2040 \
 *   -I firmware/components/adsb_link_codec -I firmware/components/rp_cc13xx_codec \
 *   -o /tmp/test_rf_v5_dispatch firmware/test/test_rf_v5_dispatch.c \
 *   firmware/rp2040/p4_link.c firmware/rp2040/gnss_front.c firmware/rp2040/rf_safety.c \
 *   firmware/rp2040/rf_v5.c firmware/components/adsb_link_codec/adsb_link_codec.c && /tmp/test_rf_v5_dispatch
 */
#define _POSIX_C_SOURCE 200809L
#include <unistd.h>
#define main old_gnss_main
#include "test_gnss_front_link.c"
#undef main
static void rf_send(const rf_v5_request_t *r) {
    uint8_t payload[RF_V5_REQ_LEN];assert(rf_v5_request_encode(payload,sizeof payload,r));
    send(ADSB_LINK_MSG_RF_V5_REQ,payload,sizeof payload);
}
static void rf_sample(unsigned ms) {
    now_us=(uint64_t)ms*1000u;
    const ina3221_sample_t sample={.sample_ms=ms,.valid=true,
        .j2={.current_ua=5000,.bus_mv=3300},.j6={.current_ua=6000,.bus_mv=3296}};
    p4_link_rf_v5_tick(&sample,INA3221_VALID);
}
int main(void) {
    pins=(1u<<9)|(1u<<29);rf_safety_apply_boot_state();p4_link_init();
    const rf_v5_policy_t policy={.startup_ms=75,.overcurrent_ua={90000,90000}};
    p4_link_rf_v5_start(&policy);p4_link_tick_health(NULL);
    assert(rf_caps==1 && rf_reports==1 && !rf_reported.session && !rf_reported.ready);
    rf_sample(0);
    rf_v5_request_t r={.boot=rf_boot,.session=5,.operation=1,
        .config={.source_bits=3,.gain_bits=7,.bias_gnss=RF_V5_BIAS_BOARD,.bias1090=RF_V5_BIAS_EXTERNAL}};
    rf_send(&r);assert(p4_link_ant_1090()==1 && p4_link_ant_gnss()==0);
    assert(rf_reported.session==5 && rf_reported.operation==1 && !rf_reported.ready);
    rf_sample(75);assert(rf_reported.ready && rf_reported.gain_bits==7 && rf_reported.bias_en_bits==1);
    assert((pins&(1u<<8)) && !(pins&(1u<<2)));
    const unsigned reports_before_idle=rf_reports;
    for(unsigned i=0;i<100;i++) p4_link_gnss_debug_hold(false);
    assert(rf_reports==reports_before_idle); /* Idle control loops must not flood UART. */
    pins&=~(1u<<9);rf_sample(90);
    assert(rf_reported.latched_fault_bits==1 && rf_reported.bias_en_bits==0 && rf_reported.status_gnss==RF_V5_STATUS_HW_FAULT);
    pins|=1u<<9;rf_sample(100);rf_send(&r);assert(rf_reported.latched_fault_bits==1);
    r.operation++;r.recover_mask=1;rf_send(&r);
    assert(!rf_reported.latched_fault_bits && rf_reported.bias_en_bits==1);
    rf_v5_request_t old=r;old.operation=1;old.recover_mask=0;int previous_errors=errors;rf_send(&old);
    assert(errors==previous_errors+1 && rf_reported.operation==2);
    r.session=6;r.operation=1;r.recover_mask=0;previous_errors=errors;rf_send(&r);
    assert(errors==previous_errors+1); /* New P4 waits for old session lease. */
    pins&=~(1u<<29);rf_sample(120);pins|=1u<<29;
    rf_sample(3100);assert(!rf_reported.bias_en_bits && rf_reported.latched_fault_bits==2);
    assert(rf_reported.status_gnss==RF_V5_STATUS_LINK_LOST);
    r.config.bias1090=RF_V5_BIAS_AUTO;rf_send(&r);
    assert(rf_reported.session==6 && rf_reported.bias_en_bits==1);
    assert(rf_reported.status1090==RF_V5_STATUS_HW_FAULT && rf_reported.latched_fault_bits==2);
    old.operation=3;previous_errors=errors;rf_send(&old);
    assert(errors==previous_errors+1); /* Retired session cannot replay recovery. */
    p4_link_gnss_debug_hold(true);rf_sample(3120);
    assert(!rf_reported.bias_en_bits && rf_reported.status_gnss==RF_V5_STATUS_NO_SAMPLE);
    p4_link_gnss_debug_hold(false);rf_send(&r);assert(!rf_reported.bias_en_bits);
    r.operation++;r.recover_mask=1;rf_send(&r);assert(rf_reported.bias_en_bits==1);
    ina3221_sample_t invalid={0};p4_link_rf_v5_tick(&invalid,INA3221_IO_ERROR);
    assert(rf_reported.status_gnss==RF_V5_STATUS_NO_SAMPLE && !rf_reported.bias_en_bits && !rf_reported.sample_valid_bits);
    /* Samples collected long after the trip cannot displace the fault window. */
    for(unsigned t=3200;t<3500;t++) rf_sample(t);
    FILE *capture=tmpfile();assert(capture);
    fflush(stdout);
    int original=dup(STDOUT_FILENO);assert(original>=0);
    assert(dup2(fileno(capture),STDOUT_FILENO)>=0);
    rf_j6_fault_dump();
    fflush(stdout);
    assert(dup2(original,STDOUT_FILENO)>=0);
    close(original);
    rewind(capture);
    char line[256];bool header=false,trip_row=false;unsigned rows=0;
    while(fgets(line,sizeof line,capture)) {
        if(strstr(line,"J6 trace reason=4 ") && strstr(line,"post=8")) header=true;
        if(strstr(line,"J6 row ")) {
            rows++;
            assert(!strstr(line,"ms=3499 "));
            if(strstr(line,"ms=120 ua=6000 mv=3296 valid=1 en=0 fault=1")) trip_row=true;
        }
    }
    fclose(capture);
    assert(header && trip_row && rows>8);
    puts("V5 UART dispatch: PASS");return 0;
}
