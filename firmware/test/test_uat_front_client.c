/* Capability and exact operation confirmation; GNSS capability cannot enable 978.
 * cc -std=c11 -Wall -Wextra -Werror -I firmware/main -I firmware/components/adsb_link_codec \
 * -o /tmp/test_uat_front_client firmware/test/test_uat_front_client.c && /tmp/test_uat_front_client
 */
#include "uat_front_client.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
 uat_front_client_t c={0};uint8_t req[9];
 assert(!uat_client_request(&c,1,req));
 uint8_t cap[]={1,1,23,0,0,0};assert(uat_client_capability(&c,cap,sizeof cap));
 assert(c.capable && !c.confirmed && uat_client_request(&c,1,req));
 assert(uat_front_read32(req)==23 && uat_front_read32(req+4)==1 && req[8]==1);
 uint8_t state[10];for(unsigned i=0;i<9;i++) state[i]=req[i];state[9]=0;
 state[0]++;assert(!uat_client_accept(&c,state,10,99));state[0]--;
 state[4]++;assert(!uat_client_accept(&c,state,10,99));state[4]--;
 state[8]=0;assert(!uat_client_accept(&c,state,10,99));state[8]=1;
 assert(uat_client_accept(&c,state,10,100) && c.confirmed && c.actual==1);
 assert(!uat_client_capability(&c,cap,sizeof cap) && c.confirmed);
 uint8_t fallback[10]={0};uat_front_write32(fallback,c.boot);
 assert(!uat_client_accept(&c,fallback,10,101) && !c.confirmed && !c.have_request);
 assert(uat_client_request(&c,1,req));
 for(unsigned i=0;i<9;i++) state[i]=req[i];
 assert(uat_client_accept(&c,state,10,102));

 assert(uat_client_request(&c,0,req) && !c.confirmed);
 assert(!uat_client_accept(&c,state,10,110)); /* previous selection cannot confirm new request */
 for(unsigned i=0;i<9;i++) state[i]=req[i];state[9]=1;
 assert(!uat_client_accept(&c,state,10,120)); /* power-on state is impossible */
 state[9]=0;assert(uat_client_accept(&c,state,10,120));
 assert(uat_client_expire(&c,2120) && !c.confirmed);
 cap[2]++;assert(uat_client_capability(&c,cap,sizeof cap));
 assert(!uat_client_accept(&c,state,10,2200)); /* old RP epoch */
 assert(uat_client_request(&c,1,req) && uat_front_read32(req)==24);
 uint8_t bad[]={2,1,24,0,0,0};assert(!uat_client_capability(&c,bad,sizeof bad));
 puts("978 source client: PASS");
}
