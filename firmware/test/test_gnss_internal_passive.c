/* CA-G01: real state machine, wire/client contract and GPIO outputs.
 * cc -std=c11 -Wall -Wextra -Werror -DPK_GNSS_FRONT_V413=1 \
 *   -I firmware/main -I firmware/rp2040 -I firmware/components/adsb_link_codec \
 *   -I firmware/test/host_stubs -o /tmp/test_gnss_internal_passive \
 *   firmware/test/test_gnss_internal_passive.c firmware/rp2040/gnss_front.c \
 *   firmware/rp2040/rf_safety.c && /tmp/test_gnss_internal_passive
 */
#include "gnss_front.h"
#include "gnss_front_client.h"
#include "rf_safety.h"
#include "board_pins.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint32_t pins;
void gpio_init(unsigned p) { (void)p; }
void gpio_set_dir(unsigned p, bool out) { (void)p; (void)out; }
void gpio_put(unsigned p, bool on) {
    pins=(pins&~(1u<<p))|((uint32_t)on<<p);
}
void gpio_put_masked(uint32_t mask, uint32_t value) {
    /* External power must be off before either RF selection changes. */
    assert(pins&(1u<<PIN_GNSS_BIAS_N));
    pins=(pins&~mask)|(value&mask);
    assert(((pins>>PIN_GNSS_SEL_A)&1)!=((pins>>PIN_GNSS_SEL_B)&1));
}
static gnss_front_state_t passive(void) {
    return (gnss_front_state_t){
        .request={17,1,GNSS_SOURCE_INTERNAL,GNSS_MODE_ACTIVE},
        .generation=1,.status=GNSS_FRONT_PASSIVE,
        .actual_source=GNSS_SOURCE_INTERNAL,.lna=true
    };
}
static void state_machine(void) {
    for (unsigned mode=0;mode<=2;mode++) {
        gnss_front_t f;
        gnss_front_init(&f);
        gnss_front_request_t r={17,1,GNSS_SOURCE_INTERNAL,(uint8_t)mode};
        assert(gnss_front_request(&f,&r,100));
        assert(f.state.status==GNSS_FRONT_PASSIVE && f.state.lna);
        assert(f.state.actual_source==GNSS_SOURCE_INTERNAL);
        assert(!f.state.bias && !f.state.internal_bias && !f.attempts);
        gnss_front_tick(&f,250,true,60000);
        gnss_front_tick(&f,270,true,60000);
        assert(f.state.status==GNSS_FRONT_PASSIVE && !f.state.valid);
        assert(!f.state.active_load && !f.state.current_ua && !f.state.sample_ms);
        gnss_front_tick(&f,3100,false,0);
        assert(f.state.status==GNSS_FRONT_LINK_LOST && !f.state.lna && !f.state.bias);
        assert(f.state.actual_source==GNSS_SOURCE_EXTERNAL);
        assert(gnss_front_request(&f,&r,3120));
        assert(f.state.status==GNSS_FRONT_LINK_LOST);
        r.operation++;
        assert(gnss_front_request(&f,&r,3140));
        assert(f.state.status==GNSS_FRONT_PASSIVE && f.state.lna);
        gnss_front_suspend(&f,3160);
        assert(f.state.status==GNSS_FRONT_NO_SAMPLE && !f.state.lna && !f.state.bias);
        r.operation++; r.source=GNSS_SOURCE_EXTERNAL; r.mode=GNSS_MODE_ACTIVE;
        assert(gnss_front_request(&f,&r,3200));
        assert(f.state.bias && !f.state.lna && f.state.status==GNSS_FRONT_PROBING);
        gnss_front_tick(&f,3320,true,60000);
        gnss_front_tick(&f,3340,true,60000);
        assert(f.state.status==GNSS_FRONT_OVERCURRENT && !f.state.bias);
    }
}
static void wire_contract(void) {
    gnss_front_state_t s=passive(), decoded;
    uint8_t payload[GNSS_FRONT_STATE_LEN];
    assert(gnss_state_valid(&s));
    gnss_state_encode(payload,&s);
    assert(gnss_state_decode(&decoded,payload,sizeof payload));
    assert(decoded.actual_source==GNSS_SOURCE_INTERNAL && decoded.lna && !decoded.internal_bias);
    s.internal_bias=true; assert(!gnss_state_valid(&s));
    s=passive(); s.bias=true; assert(!gnss_state_valid(&s));
    s=passive(); s.lna=false; assert(!gnss_state_valid(&s));
    s=passive(); s.valid=true; assert(!gnss_state_valid(&s));
    s=passive(); s.active_load=true; assert(!gnss_state_valid(&s));
    s=passive(); s.current_ua=123; assert(!gnss_state_valid(&s));
    s=passive(); s.sample_ms=123; assert(!gnss_state_valid(&s));
    s=passive(); s.status=GNSS_FRONT_ACTIVE; assert(!gnss_state_valid(&s));
    s=passive(); s.request.source=GNSS_SOURCE_EXTERNAL; assert(!gnss_state_valid(&s));
}
static void client_confirmation(void) {
    gnss_front_client_t c={.capable=true};
    gnss_front_state_t s=passive();
    assert(gnss_client_begin(&c,17,GNSS_SOURCE_INTERNAL,GNSS_MODE_ACTIVE));
    assert(gnss_client_accept(&c,&s,100)&GNSS_CLIENT_READY);
    assert(c.confirmed);
    s.internal_bias=true;
    assert(!gnss_client_accept(&c,&s,120));
    assert(c.confirmed && !c.state.internal_bias);
    assert(gnss_client_expire(&c,2100) && !c.confirmed);
}
static void gpio_outputs(void) {
    rf_safety_apply_boot_state();
    assert((pins&(1u<<8)) && !(pins&(1u<<9)));
    /* Reject accidental external bias even if the caller passes it. */
    rf_safety_apply_gnss_front(true,true,false);
    assert((pins&(1u<<8)) && (pins&(1u<<9)));
    assert((pins&(1u<<6)) && !(pins&(1u<<7)));
    rf_safety_apply_gnss_front(false,true,false);
    assert(!(pins&(1u<<8)) && !(pins&(1u<<9)));
    assert(!(pins&(1u<<6)) && (pins&(1u<<7)));
    rf_safety_apply_gnss_front(false,false,true);
    assert((pins&(1u<<8)) && (pins&(1u<<9)));
    rf_safety_apply_gnss_front(false,false,false);
    assert((pins&(1u<<8)) && !(pins&(1u<<9)));
}
int main(int argc,char **argv) {
    if(argc==1 || !strcmp(argv[1],"state")) state_machine();
    if(argc==1 || !strcmp(argv[1],"wire")) wire_contract();
    if(argc==1 || !strcmp(argv[1],"client")) client_confirmation();
    if(argc==1 || !strcmp(argv[1],"gpio")) gpio_outputs();
    puts("GNSS CA-G01 internal passive: PASS");
}
