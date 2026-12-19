/* Real RF GPIO implementation: legal simultaneous selects, independent bias.
 * cc -std=c11 -Wall -Wextra -Werror -DPK_GNSS_FRONT_V413=1 \
 *   -I firmware/rp2040 -I firmware/test/host_stubs \
 *   -o /tmp/test_gnss_front_gpio firmware/test/test_gnss_front_gpio.c \
 *   firmware/rp2040/rf_safety.c && /tmp/test_gnss_front_gpio
 */
#include "rf_safety.h"
#include "board_pins.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
static uint32_t levels, enabled;
static int paired;
void gpio_init(unsigned p) { (void)p; }
void gpio_put(unsigned p, bool on) {
    if(p==PIN_GNSS_BIAS_N && !on) assert((levels&(1u<<PIN_GNSS_SEL_B)) && !(levels&(1u<<PIN_GNSS_LNA_EN)));
    levels=(levels&~(1u<<p))|((uint32_t)on<<p);
}
void gpio_set_dir(unsigned p,bool out) {
    if(p==PIN_GNSS_BIAS_N) assert(levels&(1u<<p));
    if(out) enabled|=1u<<p;
}
void gpio_put_masked(uint32_t mask,uint32_t value) {
    assert(levels&(1u<<PIN_GNSS_BIAS_N));
    levels=(levels&~mask)|(value&mask);
    assert(((levels>>6)&1)!=((levels>>7)&1)); paired++;
}
int main(void) {
    rf_safety_apply_boot_state();
    assert((enabled&(1u<<8)) && (enabled&(1u<<9)));
    assert(levels&(1u<<8));
    rf_safety_apply_gnss_front(true,false,true);
    assert((levels&(1u<<6)) && !(levels&(1u<<7)) && (levels&(1u<<9)) && (levels&(1u<<8)));
    rf_safety_apply_gnss_front(false,true,false);
    assert(!(levels&(1u<<8)) && !(levels&(1u<<9)));
    rf_safety_apply_gnss_front(false,false,true);
    assert((levels&(1u<<8)) && (levels&(1u<<9)) && paired==3);
    puts("GNSS GPIO: PASS");
}
