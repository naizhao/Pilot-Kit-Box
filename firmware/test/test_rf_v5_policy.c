/* Pure V5 policy uses synthetic explicit limits; no production defaults inferred.
 * cc -std=c11 -Wall -Wextra -Werror -O2 \
 *   -I firmware/rp2040 -I firmware/components/adsb_link_codec \
 *   -o /tmp/test_rf_v5_policy firmware/test/test_rf_v5_policy.c \
 *   firmware/rp2040/rf_v5.c && /tmp/test_rf_v5_policy
 */
#include "rf_v5.h"
#include <assert.h>
#include <stdio.h>
static void fresh(rf_v5_inputs_t *in,uint32_t ms,int32_t current) {
    in->now_ms=ms;in->sample_ms[0]=in->sample_ms[1]=ms;
    in->sample_valid_bits=3;in->current_ua[0]=in->current_ua[1]=current;
}
int main(void) {
    rf_v5_t f;rf_v5_policy_t p={.startup_ms=75,.overcurrent_ua={90000,90000}};
    rf_v5_inputs_t in={0};fresh(&in,0,5000);
    rf_v5_init(&f,123,&p,0);
    rf_v5_request_t r={.boot=123,.session=5,.operation=1,
        .config={.source_bits=3,.gain_bits=5,.bias_gnss=RF_V5_BIAS_BOARD,.bias1090=RF_V5_BIAS_EXTERNAL}};
    assert(rf_v5_request(&f,&r,&in));
    assert(!f.state.ready && !f.state.gain_bits && !f.state.bias_en_bits);
    fresh(&in,75,5000);rf_v5_tick(&f,&in);
    assert(f.state.ready && f.state.gain_bits==5 && f.state.source_bits==3);
    assert(f.state.bias_en_bits==1 && f.state.status1090==RF_V5_STATUS_EXTERNAL);
    fresh(&in,175,100000);rf_v5_tick(&f,&in);
    fresh(&in,195,100000);rf_v5_tick(&f,&in);
    assert(f.state.bias_en_bits==0 && f.state.latched_fault_bits==1 && f.state.status_gnss==RF_V5_STATUS_OVERCURRENT);
    assert(f.state.gain_bits==5 && f.state.source_bits==3);
    fresh(&in,215,0);assert(rf_v5_request(&f,&r,&in));assert(f.state.latched_fault_bits==1);
    r.operation++;r.recover_mask=1;in.raw_fault_bits=1;
    assert(!rf_v5_request(&f,&r,&in));
    in.raw_fault_bits=0;in.sample_valid_bits=0;
    assert(!rf_v5_request(&f,&r,&in));
    fresh(&in,235,0);assert(rf_v5_request(&f,&r,&in));
    assert(f.state.latched_fault_bits==0 && f.state.bias_en_bits==1 && f.recover_pending==1);
    assert(rf_v5_request(&f,&r,&in)); /* repeated recovery must not act twice */
    in.raw_fault_bits=1;fresh(&in,240,0);rf_v5_tick(&f,&in);
    assert(f.state.latched_fault_bits==1 && !f.state.bias_en_bits);
    in.raw_fault_bits=0;fresh(&in,250,0);assert(rf_v5_request(&f,&r,&in));
    assert(f.state.latched_fault_bits==1);
    r.operation++;r.recover_mask=1;r.config.bias_gnss=RF_V5_BIAS_AUTO;
    assert(rf_v5_request(&f,&r,&in));
    for(unsigned t=350;t<=390;t+=20) {fresh(&in,t,0);rf_v5_tick(&f,&in);}
    assert(f.state.status_gnss==RF_V5_STATUS_OPEN && !f.state.bias_en_bits);
    fresh(&in,3390,0);rf_v5_tick(&f,&in);
    assert(f.state.status_gnss==RF_V5_STATUS_LINK_LOST && !f.state.bias_en_bits && f.state.gain_bits==5);
    assert(rf_v5_request(&f,&r,&in));assert(!f.state.bias_en_bits); /* late heartbeat doesn't revive */
    r.operation++;r.recover_mask=0;r.config.source_bits=0;r.config.gain_bits=7;
    assert(rf_v5_request(&f,&r,&in));
    assert(!f.state.bias_en_bits && f.state.status_gnss==RF_V5_STATUS_OFF && f.state.gain_bits==7);
    assert(rf_v5_state_valid(&f.state));
    rf_v5_init(&f,123,&p,0);fresh(&in,100,0);in.raw_fault_bits=0;
    r.operation=1;r.recover_mask=0;r.config.source_bits=3;r.config.bias_gnss=RF_V5_BIAS_BOARD;
    assert(rf_v5_request(&f,&r,&in));
    in.now_ms=300;rf_v5_tick(&f,&in);
    assert(f.state.status_gnss==RF_V5_STATUS_NO_SAMPLE && !f.state.bias_en_bits);
    fresh(&in,310,0);assert(rf_v5_request(&f,&r,&in));
    assert(f.state.latched_fault_bits==1 && !f.state.bias_en_bits);
    r.operation++;r.recover_mask=1;assert(rf_v5_request(&f,&r,&in));
    assert(f.state.bias_en_bits==1);
    rf_v5_suspend(&f,&in);assert(!f.state.bias_en_bits && f.state.latched_fault_bits==1);
    rf_v5_init(&f,123,&p,0);fresh(&in,100,0);
    r.operation=1;r.recover_mask=0;r.config.bias_gnss=RF_V5_BIAS_AUTO;
    assert(rf_v5_request(&f,&r,&in));
    for(unsigned t=200;t<=240;t+=20) {fresh(&in,t,-80);rf_v5_tick(&f,&in);}
    assert(f.state.status_gnss==RF_V5_STATUS_OPEN);
    for(unsigned t=1000;t<=30000;t+=1000) {fresh(&in,t,0);assert(rf_v5_request(&f,&r,&in));assert(!f.state.bias_en_bits);}
    fresh(&in,30240,0);assert(rf_v5_request(&f,&r,&in));
    assert(f.state.status_gnss==RF_V5_STATUS_PROBING && f.state.bias_en_bits==1);
    assert(f.state.gain_bits==7); /* Zero/negative current never changes gain. */
    rf_v5_request_t prior=r;prior.operation--;
    assert(!rf_v5_request(&f,&prior,&in));
    rf_v5_request_t next=r;next.session=99;next.operation=1;
    assert(!rf_v5_request(&f,&next,&in));
    fresh(&in,34000,0);rf_v5_tick(&f,&in);
    assert(!f.state.operation && !f.state.session && !f.state.latched_fault_bits);
    next.recover_mask=0;assert(rf_v5_request(&f,&next,&in));
    assert(f.state.bias_en_bits==1);
    fresh(&in,38000,0);rf_v5_tick(&f,&in);
    r.operation++;r.recover_mask=1;assert(!rf_v5_request(&f,&r,&in));
    /* A settled load crossing the limit must be classified by the next
     * conversion, even after the original startup probe has finished. */
    rf_v5_init(&f,123,&p,0);fresh(&in,100,5000);
    r.session=5;r.operation=1;r.recover_mask=0;
    assert(rf_v5_request(&f,&r,&in));
    for(unsigned t=200;t<=800;t+=20) {fresh(&in,t,5000);rf_v5_tick(&f,&in);}
    assert(f.state.status_gnss==RF_V5_STATUS_POWERED);
    fresh(&in,820,100000);rf_v5_tick(&f,&in);
    assert(f.state.status_gnss==RF_V5_STATUS_PROBING && f.state.bias_en_bits==1);
    fresh(&in,840,100000);rf_v5_tick(&f,&in);
    assert(f.state.status_gnss==RF_V5_STATUS_OVERCURRENT && !f.state.bias_en_bits);
    r.config.bias1090=RF_V5_BIAS_AUTO;
    rf_v5_init(&f,123,&p,0);fresh(&in,100,5000);
    assert(rf_v5_request(&f,&r,&in));
    fresh(&in,220,95000);in.bus_mv[1]=3100;rf_v5_tick(&f,&in);
    rf_v5_tick(&f,&in);
    assert(!f.j6_trip_count);
    fresh(&in,240,105000);in.bus_mv[1]=2900;rf_v5_tick(&f,&in);
#if PK_J6_DIAG_30MS
    assert(f.state.bias_en_bits==2 && !f.j6_trip_count);
    fresh(&in,249,1000);rf_v5_tick(&f,&in);
    assert(f.j6_relief_count==1 && f.j6_relief[0].ms==220 && f.j6_relief[1].ms==249);
    fresh(&in,260,95000);rf_v5_tick(&f,&in);
    fresh(&in,289,105000);rf_v5_tick(&f,&in);
    assert(f.state.bias_en_bits==2 && !f.j6_trip_count);
    fresh(&in,290,105000);rf_v5_tick(&f,&in);
    assert(f.state.status1090==RF_V5_STATUS_OVERCURRENT && f.j6_trip_count==1);
    assert(f.j6_trip[0].ms==260 && f.j6_trip[1].ms==290);
    rf_v5_policy_t real_limits={.startup_ms=100,.overcurrent_ua={120000,210000}};
    rf_v5_init(&f,123,&real_limits,0);fresh(&in,100,5000);
    assert(rf_v5_request(&f,&r,&in));
    for(unsigned t=200;t<=260;t+=4) {fresh(&in,t,138000);rf_v5_tick(&f,&in);}
    assert(f.state.status_gnss==RF_V5_STATUS_OVERCURRENT);
    assert(f.state.status1090==RF_V5_STATUS_POWERED && f.state.bias_en_bits==2);
    for(unsigned t=262;t<=300;t+=2) {fresh(&in,t,203000);rf_v5_tick(&f,&in);}
    assert(f.state.status1090==RF_V5_STATUS_POWERED && !f.j6_trip_count);
    fresh(&in,310,209999);rf_v5_tick(&f,&in);
    fresh(&in,314,210000);rf_v5_tick(&f,&in);
    fresh(&in,343,211000);rf_v5_tick(&f,&in);
    assert(f.state.bias_en_bits==2);
    fresh(&in,344,211000);rf_v5_tick(&f,&in);
    assert(f.state.status1090==RF_V5_STATUS_OVERCURRENT && !f.state.bias_en_bits);
    rf_v5_t interrupted;
    for(unsigned hw=0;hw<2;hw++) {
        rf_v5_init(&interrupted,123,&p,0);fresh(&in,100,5000);
        assert(rf_v5_request(&interrupted,&r,&in));
        fresh(&in,220,95000);rf_v5_tick(&interrupted,&in);
        fresh(&in,221,95000);
        if(hw) in.raw_fault_bits=2;else in.sample_valid_bits=1;
        rf_v5_tick(&interrupted,&in);
        assert(!(interrupted.state.bias_en_bits&2));
        assert(interrupted.state.status1090==(hw?RF_V5_STATUS_HW_FAULT:RF_V5_STATUS_NO_SAMPLE));
    }
#else
    fresh(&in,260,0);rf_v5_tick(&f,&in);
    assert(f.j6_trip_count==1 && f.j6_trip[0].ms==220 && f.j6_trip[1].ms==240);
    assert(f.j6_trip[0].ua==95000 && f.j6_trip[1].ua==105000);
    assert(f.j6_trip[0].mv==3100 && f.j6_trip[1].mv==2900);
#endif
    puts("V5 RF policy: PASS");return 0;
}
