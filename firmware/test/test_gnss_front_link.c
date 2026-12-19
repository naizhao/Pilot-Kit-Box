/* Production RP UART dispatcher + GPIO controller integration.
 * cc -std=c11 -Wall -Wextra -Werror -DPK_GNSS_FRONT_V413=1 \
 *   -I firmware/test/host_stubs -I firmware/rp2040 \
 *   -I firmware/components/adsb_link_codec -I firmware/components/rp_cc13xx_codec \
 *   -o /tmp/test_gnss_front_link firmware/test/test_gnss_front_link.c \
 *   firmware/rp2040/p4_link.c firmware/rp2040/gnss_front.c firmware/rp2040/rf_safety.c \
 *   firmware/components/adsb_link_codec/adsb_link_codec.c && /tmp/test_gnss_front_link
 */
#include "hardware/gpio.h"
#include "p4_link.h"
#include "board_pins.h"
#include "gnss_front_protocol.h"
#include "rf_safety.h"
#include "hardware/uart.h"
#include <stdio.h>
#include <string.h>
#include <assert.h>
static uint64_t now_us;
uint32_t get_rand_32(void) { static uint32_t boot=123;return ++boot; }
uint64_t time_us_64(void) { return now_us; }
void rssi_dma_pause(void) {}
void rssi_dma_resume(void) {}
static uint8_t rx[600]; static size_t rxn,rxpos;
static uint32_t pins, enabled;
static int caps, errors, ack;
static gnss_front_state_t reported;
#if PK_RF_FRONTEND_V5
static rf_v5_state_t rf_reported;
static uint32_t rf_boot;
static unsigned rf_caps,rf_reports;
static void (*test_extra_capture)(const adsb_link_msg_t *);
#endif
#if PK_RF_FRONTEND_V5
uint32_t save_and_disable_interrupts(void) {return 0;}
void restore_interrupts(uint32_t saved) {(void)saved;}
int gpio_get(unsigned p) {return !!(pins&(1u<<p));}
void gpio_set_irq_enabled_with_callback(unsigned p,uint32_t events,bool enabled,gpio_irq_callback_t cb) {(void)p;(void)events;(void)enabled;(void)cb;}
void gpio_set_irq_enabled(unsigned p,uint32_t events,bool enabled) {(void)p;(void)events;(void)enabled;}
void gpio_set_drive_strength(unsigned p,enum gpio_drive_strength s) {(void)p;(void)s;}
void gpio_disable_pulls(unsigned p) {(void)p;}
#endif
void gpio_init(unsigned p) {(void)p;}
void gpio_set_function(unsigned p,int f) {(void)p;(void)f;}
void gpio_set_dir(unsigned p,bool out) {if(out) enabled|=1u<<p;}
void gpio_put(unsigned p,bool v) {pins=(pins&~(1u<<p))|((uint32_t)v<<p);}
void gpio_put_masked(uint32_t mask,uint32_t v) {pins=(pins&~mask)|(v&mask);}
#if PK_RF_FRONTEND_V5
static unsigned fw_uart_flushes;
void uart_tx_wait_blocking(void *u) {(void)u;fw_uart_flushes++;}
#endif
void uart_init(void *u,unsigned baud) {(void)u;(void)baud;}
bool uart_is_readable(void *u) {(void)u;return rxpos<rxn;}
int uart_getc(void *u) {(void)u;return rx[rxpos++];}
static void capture(void *ctx,const adsb_link_msg_t *m) {
    (void)ctx;
#if PK_RF_FRONTEND_V5
    if(test_extra_capture) test_extra_capture(m);
    if(m->type==ADSB_LINK_MSG_RF_V5_CAP) {assert(rf_v5_cap_decode(&rf_boot,m->payload,m->payload_len));rf_caps++;}
    if(m->type==ADSB_LINK_MSG_RF_V5_STATE) {assert(rf_v5_state_decode(&rf_reported,m->payload,m->payload_len));rf_reports++;}
#endif
    if(m->type==ADSB_LINK_MSG_GNSS_FRONT_CAP) {assert(m->payload_len==GNSS_FRONT_CAP_LEN && m->payload[0]==GNSS_FRONT_PROTOCOL && m->payload[1]==GNSS_FRONT_HW_V413 && gnss_read32(m->payload+2)!=0);caps++;}
    if(m->type==ADSB_LINK_MSG_ERROR) errors++;
    if(m->type==ADSB_LINK_MSG_CONFIG_ACK) {assert(m->payload_len==2);ack=m->payload[0]*100+m->payload[1];}
    if(m->type==ADSB_LINK_MSG_GNSS_FRONT_STATE) assert(gnss_state_decode(&reported,m->payload,m->payload_len));
}
void uart_write_blocking(void *u,const uint8_t *p,size_t n) {
    (void)u;adsb_link_dec_t d;adsb_link_dec_init(&d,capture,NULL);adsb_link_dec_feed(&d,p,n);
}
static int current_ua=8000;
int threshold_ctl_read_gnss_current_ua(void) {return current_ua;}
void threshold_ctl_set_permille(int x) {(void)x;}
void p4_link_sweep_start_hook(void) {}
void p4_link_sweep_stop_hook(void) {}
static void send(uint8_t type,const uint8_t *p,size_t n) {
    rxn=adsb_link_encode(rx,sizeof rx,type,0,p,n);rxpos=0;p4_link_poll_rx();
}
static void advance(unsigned ms) {now_us=(uint64_t)ms*1000;p4_link_poll_rx();}
int main(void) {
    rf_safety_apply_boot_state();p4_link_init();p4_link_tick_health(NULL);
#if PK_RF_FRONTEND_V5
    assert(p4_link_ant_gnss()==RF_ANT_GNSS_ONBOARD);
    (void)rf_safety_apply_v5_front(1,0,0,0);
    assert(rf_safety_get_ant_gnss()==RF_ANT_GNSS_EXTERNAL);
    assert(p4_link_ant_gnss()==RF_ANT_GNSS_ONBOARD); /* CDC doesn't rewrite request cache. */
#endif
    gnss_front_request_t req={.session=19,.operation=1,.source=0,.mode=0};
    uint8_t pl[GNSS_FRONT_REQ_LEN];gnss_request_encode(pl,&req);
    send(ADSB_LINK_MSG_GNSS_FRONT_REQ,pl,sizeof pl);
#if PK_GNSS_FRONT_V413
    assert(caps==1 && errors==0);
    for(unsigned t=20;t<=300;t+=20) advance(t);
    assert(!(pins&(1u<<8)) && !(pins&(1u<<9)));
    assert(reported.request.operation==1 && reported.valid && reported.current_ua==8000);
    assert(reported.status==GNSS_FRONT_ACTIVE);
    /* A legacy CONFIG cannot control a new bias network. */
    const uint8_t legacy[]={1,ADSB_LINK_CFG_ANT_GNSS,1};send(ADSB_LINK_MSG_CONFIG_REQ,legacy,sizeof legacy);
    assert(ack==1 && !(pins&(1u<<8)));
    /* RX first after a blocked core must not erase the missed safety deadline. */
    now_us=3100000;send(ADSB_LINK_MSG_GNSS_FRONT_REQ,pl,sizeof pl);
    advance(3100); assert((pins&(1u<<8)) && reported.status==GNSS_FRONT_LINK_LOST);
    /* Renewing the old command cannot restart a fault/lost session. */
    send(ADSB_LINK_MSG_GNSS_FRONT_REQ,pl,sizeof pl);advance(3200);
    assert(pins&(1u<<8));
    req.operation++;gnss_request_encode(pl,&req);send(ADSB_LINK_MSG_GNSS_FRONT_REQ,pl,sizeof pl);
    assert(reported.request.operation==req.operation && reported.status==GNSS_FRONT_PROBING && !reported.valid);
    for(unsigned t=3220;t<=3380;t+=20) advance(t);
    assert(reported.status==GNSS_FRONT_ACTIVE && reported.valid);
    p4_link_gnss_debug_hold(true);
    assert(pins&(1u<<8)); /* Already off before entering any blocking body. */
    req.operation++;gnss_request_encode(pl,&req);
    send(ADSB_LINK_MSG_GNSS_FRONT_REQ,pl,sizeof pl);advance(3400);
    assert((pins&(1u<<8)) && reported.status==GNSS_FRONT_NO_SAMPLE);
    p4_link_gnss_debug_hold(false);advance(3400);
    assert(pins&(1u<<8)); /* Release is not automatic retry. */
    req.operation++;req.source=1;gnss_request_encode(pl,&req);send(ADSB_LINK_MSG_GNSS_FRONT_REQ,pl,sizeof pl);advance(3400);
    assert((pins&(1u<<8)) && (pins&(1u<<9)) && (pins&(1u<<6)));
    assert(reported.status==GNSS_FRONT_PASSIVE && !reported.valid);
    req.operation++;req.source=0;gnss_request_encode(pl,&req);send(ADSB_LINK_MSG_GNSS_FRONT_REQ,pl,sizeof pl);
    current_ua=60000;for(unsigned t=3420;t<=3600;t+=20) advance(t);
    assert((pins&(1u<<8)) && reported.status==GNSS_FRONT_OVERCURRENT);
#else
#if PK_RF_FRONTEND_V5
    assert(caps==0 && errors==1 && !(pins&((1u<<2)|(1u<<8))));
#else
    assert(caps==0 && errors==1 && !(enabled&((1u<<8)|(1u<<9))));
#endif
    const uint8_t legacy[]={1,ADSB_LINK_CFG_ANT_GNSS,1};send(ADSB_LINK_MSG_CONFIG_REQ,legacy,sizeof legacy);
#if PK_RF_FRONTEND_V5
    assert(ack==1 && (pins&(1u<<6)) && !(pins&((1u<<2)|(1u<<8))));
#else
    assert(ack==100 && (pins&(1u<<6)));
#endif
    advance(4000);
#endif
#if PK_GNSS_FRONT_V413
    req.operation++;req.source=GNSS_SOURCE_INTERNAL;
    gnss_request_encode(pl,&req);send(ADSB_LINK_MSG_GNSS_FRONT_REQ,pl,sizeof pl);
    assert(!reported.internal_bias && reported.actual_source==GNSS_SOURCE_INTERNAL);
    assert(!reported.bias && reported.lna && !reported.valid && !reported.active_load);
    assert(p4_link_ant_gnss()==1 && rf_safety_get_ant_gnss()==RF_ANT_GNSS_ONBOARD);
    advance(3620); /* Apparent external overcurrent cannot claim internal load/fault. */
    assert(reported.status==GNSS_FRONT_PASSIVE && !reported.valid);
    advance(6600);
    assert((pins&(1u<<7)) && !(pins&(1u<<6)) && (pins&(1u<<8)) && !(pins&(1u<<9)));
    assert(reported.status==GNSS_FRONT_LINK_LOST && !reported.internal_bias && reported.actual_source==GNSS_SOURCE_EXTERNAL);
    assert(reported.request.source==GNSS_SOURCE_INTERNAL && p4_link_ant_gnss()==0 && rf_safety_get_ant_gnss()==RF_ANT_GNSS_EXTERNAL);
    req.operation++;gnss_request_encode(pl,&req);send(ADSB_LINK_MSG_GNSS_FRONT_REQ,pl,sizeof pl);
    assert(!(pins&(1u<<7)) && !reported.internal_bias && reported.lna);
    p4_link_gnss_debug_hold(true);
    assert((pins&(1u<<7)) && (pins&(1u<<8)) && p4_link_ant_gnss()==0);
    advance(6620);
    assert(reported.status==GNSS_FRONT_NO_SAMPLE && !reported.internal_bias && reported.actual_source==GNSS_SOURCE_EXTERNAL);
    p4_link_gnss_debug_hold(false);
    send(ADSB_LINK_MSG_GNSS_FRONT_REQ,pl,sizeof pl);
    assert((pins&(1u<<7)) && reported.status==GNSS_FRONT_NO_SAMPLE);
    req.operation++;gnss_request_encode(pl,&req);send(ADSB_LINK_MSG_GNSS_FRONT_REQ,pl,sizeof pl);
    assert(!reported.internal_bias && reported.lna);
    now_us=8000000;send(ADSB_LINK_MSG_CONFIG_REQ,legacy,sizeof legacy);
    assert(ack==1 && !reported.internal_bias && reported.lna);
    now_us=9700000;send(ADSB_LINK_MSG_CONFIG_REQ,legacy,sizeof legacy);
    assert(reported.status==GNSS_FRONT_LINK_LOST && !reported.internal_bias &&
        (pins&(1u<<7)) && (pins&(1u<<8)));

#endif
    puts("GNSS RP link: PASS");
    return 0;
}
