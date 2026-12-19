/* GNSS front-end policy: real RP controller, no peripheral mocks.
 * cc -std=c11 -Wall -Wextra -Werror -I firmware/rp2040 \
 *   -I firmware/components/adsb_link_codec -o /tmp/test_gnss_front \
 *   firmware/test/test_gnss_front.c firmware/rp2040/gnss_front.c \
 *   && /tmp/test_gnss_front
 */
#include "gnss_front.h"
#include <assert.h>
#include <stdio.h>
#include <limits.h>
static gnss_front_t f;
static gnss_front_request_t req = { .session=17, .operation=1,
    .source=GNSS_SOURCE_EXTERNAL, .mode=GNSS_MODE_AUTO };
static void start(void) { gnss_front_init(&f); assert(!f.state.bias);
    assert(gnss_front_request(&f, &req, 100)); }
static void samples(unsigned begin, unsigned end, unsigned ua) {
    for(unsigned t=begin;t<=end;t+=20) gnss_front_tick(&f,t,true,ua);
}
int main(void) {
    start(); assert(f.state.status==GNSS_FRONT_PROBING && f.state.bias);
    samples(120,260,8000);
    assert(f.state.status==GNSS_FRONT_ACTIVE && !f.state.lna);
    assert(f.state.valid && f.state.current_ua==8000);
    /* Long-running active current must not briefly lose classification on wrap. */
    f.high_count=UINT_MAX;
    gnss_front_tick(&f,280,true,8000);
    assert(f.state.active_load);
    uint32_t generation=f.state.generation;
    assert(gnss_front_request(&f,&req,300));
    assert(f.state.generation==generation); /* lease renewal, not restart */
    samples(300,360,0);
    assert(f.state.status==GNSS_FRONT_OPEN_PASSIVE && !f.state.bias && f.state.lna);
    assert(!f.state.valid); /* discarded reading from the old biased path */
    gnss_front_tick(&f,5360,false,0); /* no lease: stop before retry */
    assert(f.state.status==GNSS_FRONT_LINK_LOST && !f.state.bias);

    start(); samples(120,260,1000);
    assert(f.state.status==GNSS_FRONT_OPEN_PASSIVE && !f.state.bias);
    for(unsigned t=300;t<65000;t+=20) {
        if(t%500==0) assert(gnss_front_request(&f,&req,t));
        gnss_front_tick(&f,t,true,0);
    }
    assert(f.attempts==3 && !f.state.bias);
    assert(f.state.status==GNSS_FRONT_OPEN_PASSIVE);

    start(); samples(120,180,60000); /* startup blanking */
    assert(f.state.bias);
    samples(200,240,60000);
    assert(f.state.status==GNSS_FRONT_OVERCURRENT && !f.state.bias);
    assert(gnss_front_request(&f,&req,500));
    assert(f.state.status==GNSS_FRONT_OVERCURRENT); /* same op cannot clear fault */

    start(); gnss_front_tick(&f,600,false,0);
    assert(f.state.status==GNSS_FRONT_NO_SAMPLE && !f.state.bias);
    start(); samples(120,260,8000); gnss_front_tick(&f,480,false,0);
    assert(f.state.status==GNSS_FRONT_NO_SAMPLE && !f.state.bias);

    req.operation++; req.mode=GNSS_MODE_PASSIVE; start();
    assert(!f.state.bias && f.state.lna && f.state.status==GNSS_FRONT_PASSIVE);
    req.mode=GNSS_MODE_ACTIVE; start(); samples(120,260,0);
    assert(f.state.status==GNSS_FRONT_ACTIVE && f.state.bias && !f.state.lna);
    req.source=GNSS_SOURCE_INTERNAL; start();
    assert(!f.state.bias && f.state.lna && f.state.status==GNSS_FRONT_PASSIVE);
    assert(!f.state.internal_bias && f.state.actual_source==GNSS_SOURCE_INTERNAL);
    /* ADC3 is the external branch only, even if it reports an apparent fault. */
    samples(120,600,60000);
    assert(f.state.status==GNSS_FRONT_PASSIVE && !f.state.valid && !f.state.active_load);
    assert(f.state.current_ua==0 && f.state.sample_ms==0);
    gnss_front_tick(&f,3100,false,0);
    assert(f.state.status==GNSS_FRONT_LINK_LOST && !f.state.bias && !f.state.lna);
    assert(!f.state.internal_bias && f.state.actual_source==GNSS_SOURCE_EXTERNAL && f.state.request.source==GNSS_SOURCE_INTERNAL);
    for(unsigned mode=0;mode<=2;mode++) {
        req.mode=(uint8_t)mode;start();
        assert(f.state.status==GNSS_FRONT_PASSIVE && f.state.lna && !f.state.valid);
    }
    req.source=9; assert(!gnss_front_request(&f,&req,100));

    req.source=GNSS_SOURCE_EXTERNAL; req.mode=GNSS_MODE_AUTO;
    start(); samples(120,260,8000);
    assert(gnss_front_request(&f,&req,5000));
    assert(f.state.status==GNSS_FRONT_LINK_LOST && !f.state.bias);
    start(); samples(120,260,8000);
    gnss_front_tick(&f,500,true,8000);
    assert(f.state.status==GNSS_FRONT_NO_SAMPLE && !f.state.bias);
    /* An expired lease must not demote an electrical fault into auto-retry. */
    start(); samples(200,240,60000);
    gnss_front_tick(&f,5000,false,0);
    assert(f.state.status==GNSS_FRONT_OVERCURRENT && !f.state.bias);

    /* RP reboot + P4 reboot: commands reapply after init; session separates ids. */
    req.source=GNSS_SOURCE_EXTERNAL; req.mode=GNSS_MODE_AUTO; req.operation=9;
    start(); samples(120,260,8000); gnss_front_init(&f);
    assert(gnss_front_request(&f,&req,1000) && f.state.status==GNSS_FRONT_PROBING);
    req.session++; req.operation=1;
    assert(gnss_front_request(&f,&req,1100) && !f.state.valid);
    /* Timer wrap and a fresh operation invalidate previous samples. */
    req.operation++;
    assert(gnss_front_request(&f,&req,UINT32_MAX-49));
    gnss_front_tick(&f,60,true,8000); gnss_front_tick(&f,80,true,8000);
    gnss_front_tick(&f,100,true,8000);
    assert(f.state.status==GNSS_FRONT_ACTIVE);
    puts("GNSS controller: PASS");
}
