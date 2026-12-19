/* V5.3 actual GPIO semantics: safe transient only, not complete RF operation.
 * cc -std=c11 -Wall -Wextra -Werror -O2 -DPK_RF_FRONTEND_V5=1 \
 *    -I firmware/test/host_stubs -I firmware/rp2040 \
 *    -I firmware/components/adsb_link_codec \
 *    -o /tmp/test_rf_safety_v5 firmware/test/test_rf_safety_v5.c \
 *    firmware/rp2040/rf_safety.c && /tmp/test_rf_safety_v5
 */
#include "pico/stdlib.h"
#include "board_pins.h"
#include "rf_safety.h"
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
static int fail, seq, init_at[30], put_at[30], drive_at[30], out_at[30];
static bool level[30], input[30], pulls_disabled[30];
static uint32_t written;
static gpio_irq_callback_t irq;
static bool interrupts_disabled,inject_fault,pending_irq;
uint32_t save_and_disable_interrupts(void) { assert(!interrupts_disabled);interrupts_disabled=true;return 0; }
void restore_interrupts(uint32_t saved) { (void)saved;interrupts_disabled=false;if(pending_irq) {pending_irq=false;irq(9,GPIO_IRQ_EDGE_FALL);} }
uint64_t time_us_64(void) { return 0; }
int gpio_get(unsigned p) { return level[p]; }
void gpio_set_irq_enabled_with_callback(unsigned p,uint32_t events,bool enabled,gpio_irq_callback_t cb) { assert(p==29 && events==GPIO_IRQ_EDGE_FALL && enabled);irq=cb; }
void gpio_set_irq_enabled(unsigned p,uint32_t events,bool enabled) { assert(p==9 && events==GPIO_IRQ_EDGE_FALL && enabled); }

#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n",__LINE__,#x); fail++; } } while(0)
void gpio_init(unsigned p) { init_at[p]=++seq; }
void gpio_put(unsigned p,bool v) { level[p]=v;put_at[p]=++seq;written|=1u<<p; }
void gpio_set_dir(unsigned p,bool out) { if(out) out_at[p]=++seq; else input[p]=true; }
void gpio_set_drive_strength(unsigned p,enum gpio_drive_strength s) { CHECK(s==GPIO_DRIVE_STRENGTH_12MA);drive_at[p]=++seq; }
void gpio_disable_pulls(unsigned p) { pulls_disabled[p]=true; }
void gpio_put_masked(uint32_t mask,uint32_t value) {
    if(mask&((1u<<2)|(1u<<8))) {
        CHECK(interrupts_disabled);
        if(inject_fault) {inject_fault=false;level[9]=false;pending_irq=true;}
    }
    for(unsigned p=0;p<30;p++)if(mask&(1u<<p))gpio_put(p,(value>>p)&1u);
}
int main(void)
{
    CHECK(PK_GNSS_FRONT_V413==0 && PK_UAT_FRONT_V413==0);
    level[9]=level[29]=true;
    rf_safety_apply_boot_state();
    const unsigned commands[]={4,5,6,7,20,21};
    for(unsigned i=0;i<6;i++) { unsigned p=commands[i];CHECK(init_at[p]);CHECK(!level[p]);CHECK(put_at[p]<out_at[p]);CHECK(drive_at[p]>0 && drive_at[p]<out_at[p]); }
    CHECK(!level[2] && !level[8] && out_at[2] && out_at[8]);
    CHECK(put_at[2]<out_at[2] && put_at[8]<out_at[8]);
    CHECK(input[9] && input[29] && pulls_disabled[9] && pulls_disabled[29]);
    CHECK(!init_at[3] && !(written&(1u<<3)));
    CHECK(rf_safety_get_ant_gnss()==RF_ANT_GNSS_ONBOARD);
    CHECK(rf_safety_get_ant_978()==RF_ANT_978_ONBOARD);
    for(int external=0;external<2;external++) {
        uint8_t source=external?7u:0u;written=0;
        CHECK(rf_safety_apply_v5_front(source,0,0,0)==0);
        CHECK(level[4]==(bool)external && level[6]==(bool)external && level[20]==(bool)external);
        CHECK(!level[5] && !level[7] && !level[21]);
    }
    written=0;rf_safety_set_ant_1090(RF_ANT_1090_ONBOARD);rf_safety_set_ant_gnss(RF_ANT_GNSS_ONBOARD);
    CHECK(!rf_safety_set_ant_978(RF_ANT_978_ONBOARD) && written==0);
    written=0;rf_safety_apply_gnss_front(true,true,true);
    CHECK(written==0 && !level[2] && !level[8]);
    CHECK(!rf_safety_set_ant_978((rf_ant_978_t)7));
    CHECK(rf_safety_apply_v5_front(3,7,3,0)==3);
    CHECK(level[2] && level[8] && level[4] && level[6] && level[5] && level[7] && level[21]);
    level[29]=false;irq(29,GPIO_IRQ_EDGE_FALL);
    CHECK(!level[2] && level[8] && rf_safety_v5_fault_mask()==2);
    CHECK(rf_safety_apply_v5_front(3,7,3,2)==1); /* Cannot recover while FAULT is low. */
    level[29]=true;
    CHECK(rf_safety_apply_v5_front(3,7,3,0)==1); /* Never auto-clear sticky fault. */
    CHECK(rf_safety_apply_v5_front(3,7,3,2)==3);
    level[9]=false;irq(9,GPIO_IRQ_EDGE_FALL);
    CHECK(!level[8] && level[2] && rf_safety_v5_raw_fault_mask()==1);
    CHECK(rf_safety_apply_v5_front(0,7,3,0)==0); /* Internal source cannot power bias. */
    level[9]=level[29]=true;CHECK(rf_safety_apply_v5_front(0,0,0,3)==0);
    inject_fault=true;
    CHECK(rf_safety_apply_v5_front(3,7,3,0)==2); /* Fault arriving inside EN critical section wins. */
    CHECK(!level[8] && level[2] && rf_safety_v5_fault_mask()==1 && !interrupts_disabled);
    level[29]=false;rf_safety_apply_boot_state();
    CHECK(!level[2] && !level[8] && rf_safety_v5_fault_mask()==3); /* Already-low fault at init. */
    printf("V5 RF GPIO %s\n",fail?"FAIL":"OK");return fail?EXIT_FAILURE:EXIT_SUCCESS;
}
