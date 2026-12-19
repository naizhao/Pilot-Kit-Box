/* V5 matching, restart/lease invalidation and separate intent/actual state.
 * cc -std=c11 -Wall -Wextra -Werror -I firmware/main -I firmware/components/adsb_link_codec \
 *    -o /tmp/test_rf_v5_client firmware/test/test_rf_v5_client.c
 */
#include <assert.h>
#include "rf_v5_client.h"

int main(void)
{
    rf_v5_client_t c={0};
    const uint8_t cap[]={1,5,42,0,0,0};
    rf_v5_config_t config={.source_bits=3,.gain_bits=5,.bias_gnss=RF_V5_BIAS_BOARD,.bias1090=RF_V5_BIAS_EXTERNAL};
    assert(!rf_v5_client_begin(&c,123,&config,0));
    assert(rf_v5_client_capability(&c,cap,sizeof cap,100));
    assert(rf_v5_client_begin(&c,123,&config,0));
    assert(c.request.session==123 && c.request.operation!=0 && c.request.boot==42);
    rf_v5_state_t s={.boot=42,.session=123,.operation=c.request.operation,.generation=1,
        .source_bits=3,.gain_bits=5,.status_gnss=RF_V5_STATUS_HW_FAULT,
        .status1090=RF_V5_STATUS_EXTERNAL,.latched_fault_bits=1,.ready=1};
    assert(rf_v5_client_accept(&c,&s,200) && c.have_state && c.confirmed);
    assert(c.state.latched_fault_bits==1 && c.request.config.bias_gnss==RF_V5_BIAS_BOARD);
    s.generation=2;s.gain_bits=0;
    assert(rf_v5_client_accept(&c,&s,300) && !c.confirmed);
    s.generation=1;s.gain_bits=5;
    assert(!rf_v5_client_accept(&c,&s,400));
    s.generation=3;s.session=124;assert(!rf_v5_client_accept(&c,&s,400));
    s.session=123;s.operation++;assert(!rf_v5_client_accept(&c,&s,400));
    s.operation=c.request.operation;s.boot=43;assert(!rf_v5_client_accept(&c,&s,400));
    s.boot=42;s.ready=0;assert(rf_v5_client_accept(&c,&s,400) && !c.confirmed);
    s.ready=1;s.generation=4;assert(rf_v5_client_accept(&c,&s,500) && c.confirmed);
    assert(rf_v5_client_expire(&c,3100) && !c.capable && !c.have_request && !c.have_state && !c.confirmed);
    s.generation=3;assert(!rf_v5_client_accept(&c,&s,3101));
    assert(c.have_generation && c.generation_floor==4); /* do not erase floor with capability */
    assert(rf_v5_client_capability(&c,cap,sizeof cap,3501));
    uint32_t op=c.request.operation;
    assert(rf_v5_client_begin(&c,123,&config,1) && c.request.operation!=op);
    assert(c.request.recover_mask==1);
    s.operation=c.request.operation;s.generation=5;
    assert(rf_v5_client_accept(&c,&s,3600));
    s.session=0;s.operation=0;s.generation=6;
    assert(rf_v5_client_accept(&c,&s,3700) && !c.have_request && !c.confirmed);
    assert(c.state.latched_fault_bits==1);
    assert(rf_v5_client_begin(&c,123,&config,0) && c.request.operation!=op);
    assert(!rf_v5_client_accept(&c,&s,3750) && c.have_request); /* repeated old op=0 */
    s.generation=5;assert(!rf_v5_client_accept(&c,&s,3751));
    rf_v5_client_reset(&c);
    assert(rf_v5_client_capability(&c,cap,sizeof cap,3760));
    assert(rf_v5_client_begin(&c,123,&config,0));
    assert(!rf_v5_client_accept(&c,&s,3761)); /* HELLO cannot erase same-boot floor */
    uint8_t cap2[]={1,5,43,0,0,0};
    assert(rf_v5_client_capability(&c,cap2,sizeof cap2,3800));
    assert(!c.have_state && !c.have_request && !c.confirmed && c.boot==43);
    assert(!c.have_generation); /* only a new RP boot resets the floor */
    assert(rf_v5_client_begin(&c,124,&config,0));
    s.boot=43;s.session=123;s.operation=c.request.operation;
    assert(!rf_v5_client_accept(&c,&s,3900));
    rf_v5_client_t fresh={0};
    assert(rf_v5_client_capability(&fresh,cap,sizeof cap,0));
    assert(rf_v5_client_begin(&fresh,123,&config,0));
    s.boot=42;s.session=123;s.operation=fresh.request.operation;
    for(unsigned i=1;i<=3;i++) {
        s.generation=i;
        assert(rf_v5_client_accept(&fresh,&s,i==3?2999:i*1000));
    }
    s.generation=4;
    assert(!rf_v5_client_accept(&fresh,&s,3000) && !fresh.capable && fresh.generation_floor==3);
    return 0;
}
