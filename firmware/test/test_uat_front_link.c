/* Production RP UART dispatcher + GPIO controller integration.
 * cc -std=c11 -Wall -Wextra -Werror -DPK_GNSS_FRONT_V413=1 -DPK_UAT_FRONT_V413=1 \
 *   -I firmware/test/host_stubs -I firmware/rp2040 \
 *   -I firmware/components/adsb_link_codec -I firmware/components/rp_cc13xx_codec \
 *   -o /tmp/test_uat_front_link firmware/test/test_uat_front_link.c \
 *   firmware/rp2040/p4_link.c firmware/rp2040/gnss_front.c firmware/rp2040/rf_safety.c \
 *   firmware/components/adsb_link_codec/adsb_link_codec.c && /tmp/test_uat_front_link
 */
#include "p4_link.h"
#include "board_pins.h"
#include "gnss_front_protocol.h"
#include "rf_safety.h"
#include "hardware/uart.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static uint32_t pins, enabled;
static unsigned uat_pair_writes;
void rssi_dma_pause(void) {}
void rssi_dma_resume(void) {}
static uint8_t rx[600]; static size_t rxn,rxpos;
static unsigned caps,errors,states; static uint32_t boot,operation; static uint8_t actual;
static uint64_t now_us=1000000;
uint64_t time_us_64(void) {return now_us;}
uint32_t get_rand_32(void) {return 12345;}
void gpio_init(unsigned p) {(void)p;}
void gpio_set_function(unsigned p,int f) {(void)p;(void)f;}
void gpio_set_dir(unsigned p,bool out) {if(out) enabled|=1u<<p;}
void gpio_put(unsigned p,bool v) {pins=(pins&~(1u<<p))|((uint32_t)v<<p);}
void gpio_put_masked(uint32_t m,uint32_t v) {
 const uint32_t pair=(1u<<20)|(1u<<21);
 if(m&pair) {
  assert((m&pair)==pair && (pins&(1u<<3)));
  assert(!!(v&(1u<<20))!=!!(v&(1u<<21)));uat_pair_writes++;
 }
 pins=(pins&~m)|(v&m);
}
void uart_init(void *u,unsigned b) {(void)u;(void)b;}
bool uart_is_readable(void *u) {(void)u;return rxpos<rxn;}
int uart_getc(void *u) {(void)u;return rx[rxpos++];}
static void capture(void *ctx,const adsb_link_msg_t *m) {
 (void)ctx;
 if(m->type==0x25) {assert(m->payload_len==6 && m->payload[0]==1 && m->payload[1]==1);boot=gnss_read32(m->payload+2);assert(boot);caps++;}
 if(m->type==ADSB_LINK_MSG_ERROR) errors++;
 if(m->type==0x27) {assert(m->payload_len==10 && gnss_read32(m->payload)==boot);operation=gnss_read32(m->payload+4);actual=m->payload[8];assert(actual<=1 && m->payload[9]==0);states++;}
}
void uart_write_blocking(void *u,const uint8_t *p,size_t n) {(void)u;adsb_link_dec_t d;adsb_link_dec_init(&d,capture,NULL);adsb_link_dec_feed(&d,p,n);}
int threshold_ctl_read_gnss_current_ua(void) {return 0;}
void threshold_ctl_set_permille(int x) {(void)x;}
void p4_link_sweep_start_hook(void) {}
void p4_link_sweep_stop_hook(void) {}
static void send(uint8_t type,const uint8_t *p,size_t n) {rxn=adsb_link_encode(rx,sizeof rx,type,0,p,n);rxpos=0;p4_link_poll_rx();}
int main(void) {
 rf_safety_apply_boot_state();p4_link_init();p4_link_tick_health(NULL);
#if PK_UAT_FRONT_V413
 assert(caps==1); /* RED: old dispatcher has no explicit 978 capability. */
 assert((enabled&((1u<<20)|(1u<<21)))==((1u<<20)|(1u<<21)));
 assert((pins&(1u<<20)) && !(pins&(1u<<21)) && (pins&(1u<<3)));
 for(unsigned a=0;a<2;a++) for(unsigned u=0;u<2;u++) {
  uint8_t cfg[]={1,ADSB_LINK_CFG_ANT_1090,(uint8_t)a};send(ADSB_LINK_MSG_CONFIG_REQ,cfg,sizeof cfg);
  uint8_t req[9];gnss_write32(req,boot);gnss_write32(req+4,10+a*2+u);req[8]=u;send(0x26,req,sizeof req);
  assert(operation==10+a*2+u && actual==u && states>0);
  assert(!!(pins&(1u<<20))==!u && !!(pins&(1u<<21))==u && (pins&(1u<<3)));
  assert(!!(pins&(1u<<4))==!a && !!(pins&(1u<<5))==a);
 }
 assert(uat_pair_writes>=5);
 uint32_t before=pins;unsigned old_states=states;
 uint8_t bad[9];gnss_write32(bad,boot+1);gnss_write32(bad+4,15);bad[8]=0;send(0x26,bad,sizeof bad);
 assert(errors==1 && states==old_states && pins==before);
 gnss_write32(bad,boot);bad[8]=2;send(0x26,bad,sizeof bad);
 assert(errors==2 && states==old_states && pins==before);
 /* Loss of valid selector requests returns to the defined internal port. */
 now_us+=3100000;p4_link_poll_rx();
 assert(actual==0 && operation==0 && (pins&(1u<<20)) && !(pins&(1u<<21)) && (pins&(1u<<3)));
 /* Repeating the expired operation must not hide the missed deadline. */
 uint8_t expired[9];gnss_write32(expired,boot);gnss_write32(expired+4,13);expired[8]=1;
 send(0x26,expired,sizeof expired);assert(actual==0 && operation==0);
 gnss_write32(expired+4,20);send(0x26,expired,sizeof expired);
 assert(actual==1 && operation==20 && !(pins&(1u<<20)) && (pins&(1u<<21)));
 /* Same id with different content is rejected, and cannot renew the lease. */
 expired[8]=0;send(0x26,expired,sizeof expired);assert(errors==3 && actual==1);
 /* RX after a blocked core must evaluate the old deadline first. */
 now_us+=3100000;expired[8]=1;send(0x26,expired,sizeof expired);
 assert(actual==0 && operation==0);

#else
 assert(caps==0 && !(enabled&((1u<<20)|(1u<<21))));
 assert(rf_safety_get_ant_978()==RF_ANT_978_EXTERNAL);
 assert(!rf_safety_set_ant_978(RF_ANT_978_ONBOARD));
 uint8_t req[9]={1,0,0,0,1,0,0,0,1};send(0x26,req,sizeof req);
 assert(errors==1 && states==0 && !(enabled&((1u<<20)|(1u<<21))));
#endif
 puts("978 source RP dispatcher: PASS");
}
