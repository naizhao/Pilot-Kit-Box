/* P4 operation matching, restart, and stale-state policy (real client).
 * cc -std=c11 -Wall -Wextra -Werror -I firmware/main \
 *   -I firmware/components/adsb_link_codec -o /tmp/test_gnss_front_client \
 *   firmware/test/test_gnss_front_client.c && /tmp/test_gnss_front_client
 */
#include "gnss_front_client.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
    gnss_front_client_t c={0};
    assert(!gnss_client_begin(&c,23,0,0)); /* no capability, no controls */
    c.capable=true;
    assert(gnss_client_begin(&c,23,0,0));
    gnss_front_state_t s={.request=c.request,.generation=1,.status=GNSS_FRONT_PROBING,.bias=true};
    assert(gnss_client_accept(&c,&s,100)==GNSS_CLIENT_EPOCH);
    assert(!c.confirmed);
    s.status=GNSS_FRONT_ACTIVE;s.current_ua=8000;s.valid=true;s.sample_ms=123;
    assert(gnss_client_accept(&c,&s,200)==GNSS_CLIENT_READY);
    assert(c.confirmed);
    assert(gnss_client_accept(&c,&s,250)==0); /* repeated report doesn't clear fix */
    s.generation++;s.status=GNSS_FRONT_OPEN_PASSIVE;s.bias=false;s.lna=true;s.valid=false;
    assert(gnss_client_accept(&c,&s,300)==(GNSS_CLIENT_EPOCH|GNSS_CLIENT_READY));
    assert(c.confirmed);
    gnss_front_state_t delayed=s;
    delayed.generation=1;delayed.status=GNSS_FRONT_ACTIVE;delayed.bias=true;delayed.lna=false;delayed.valid=true;
    assert(gnss_client_accept(&c,&delayed,350)==0 && c.state.generation==2);
    assert(gnss_client_begin(&c,23,0,2)); /* same source, mode invalidates */
    assert(!c.confirmed);
    assert(gnss_client_accept(&c,&s,400)==0 && !c.have_state); /* stale op */
    s.request=c.request;s.status=GNSS_FRONT_PASSIVE;
    assert(gnss_client_accept(&c,&s,500)==(GNSS_CLIENT_EPOCH|GNSS_CLIENT_READY));
    assert(gnss_client_expire(&c,2600) && !c.confirmed && !c.have_state);
    /* RP reboot cannot revive earlier samples; idle op0 prompts resend only. */
    s.request.operation=0;s.status=GNSS_FRONT_IDLE;
    assert(gnss_client_accept(&c,&s,2700)==0);
    /* New P4 session reuses operation 1 safely, rejecting old-session states. */
    gnss_front_client_t fresh={.capable=true};
    assert(gnss_client_begin(&fresh,24,0,0));s.request=c.request;
    assert(gnss_client_accept(&fresh,&s,2800)==0);
    /* Fault has priority and cannot leave the GPS source confirmed. */
    s.request=fresh.request;s.generation=3;s.status=GNSS_FRONT_OVERCURRENT;s.lna=false;
    assert(gnss_client_accept(&fresh,&s,2900)==GNSS_CLIENT_EPOCH);
    assert(!fresh.confirmed);
    assert(gnss_client_begin(&fresh,24,GNSS_SOURCE_INTERNAL,GNSS_MODE_AUTO));
    s=(gnss_front_state_t){.request=fresh.request,.status=GNSS_FRONT_PASSIVE,.generation=4,
        .actual_source=GNSS_SOURCE_INTERNAL,.lna=true};
    assert(gnss_client_accept(&fresh,&s,3000)==(GNSS_CLIENT_EPOCH|GNSS_CLIENT_READY));
    assert(fresh.confirmed && !fresh.state.valid && !fresh.state.active_load);
    gnss_front_state_t bad=s;bad.internal_bias=true;
    assert(gnss_client_accept(&fresh,&bad,3010)==0 && fresh.confirmed);
    uint8_t wire[GNSS_FRONT_STATE_LEN];gnss_state_encode(wire,&bad);
    gnss_front_state_t decoded;
    assert(!gnss_state_decode(&decoded,wire,sizeof wire));
    gnss_state_encode(wire,&s);
    assert(wire[11]==34 && gnss_state_decode(&decoded,wire,sizeof wire));
    assert(decoded.actual_source==GNSS_SOURCE_INTERNAL && !decoded.internal_bias && decoded.lna && !decoded.valid);
    for(unsigned bit=0;bit<8;bit++) {
        gnss_state_encode(wire,&s);wire[11]^=(uint8_t)(1u<<bit);
        assert(!gnss_state_decode(&decoded,wire,sizeof wire));
    }
    bad=s;bad.valid=true;assert(gnss_client_accept(&fresh,&bad,3020)==0 && fresh.confirmed);
    bad=s;bad.status=GNSS_FRONT_ACTIVE;assert(gnss_client_accept(&fresh,&bad,3030)==0 && fresh.confirmed);
    /* Both electrical-fault and lease states must report the actual powered-off J2 selection. */
    s.status=GNSS_FRONT_LINK_LOST;s.lna=false;s.internal_bias=false;s.actual_source=GNSS_SOURCE_EXTERNAL;s.generation++;
    assert(gnss_client_accept(&fresh,&s,3040)==GNSS_CLIENT_EPOCH && !fresh.confirmed);
    puts("GNSS P4 client: PASS");
}
