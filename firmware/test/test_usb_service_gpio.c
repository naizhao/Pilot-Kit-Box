/* Actual target GPIO helpers: mux high / default high-Z; RUN low then high-Z.
 * cc -std=c11 -Wall -Wextra -Werror -I firmware/test/host_stubs -I firmware/main -I firmware/components/adsb_link_codec -o /tmp/test_usb_service_gpio firmware/test/test_usb_service_gpio.c
 */
#define PK_USB_SERVICE_GPIO_HOST_TEST 1
#include "driver/gpio.h"
#include <assert.h>
#define GPIO_MODE_OUTPUT_OD 3
static gpio_config_t configs[8];static unsigned config_count,level_count,delay_us;
static int level_pin,level_value;static esp_err_t gpio_result;
static esp_err_t capture_gpio(const gpio_config_t *c){configs[config_count++]=*c;return gpio_result;}
static esp_err_t capture_level(int pin,int value){level_count++;level_pin=pin;level_value=value;return gpio_result;}
static void usb_platform_reset_delay(void){delay_us=10000;}
#define gpio_config capture_gpio
#define gpio_set_level capture_level
#define main usb_policy_test
#include "test_usb_service.c"
#undef main
int main(void){
    assert(usb_policy_test()==0);
    config_count=level_count=delay_us=0;assert(usb_gpio_mux(true));
    assert(level_pin==47&&level_value==1&&configs[0].mode==GPIO_MODE_OUTPUT&&configs[0].pin_bit_mask==(1ULL<<47));
    assert(usb_gpio_mux(false)&&configs[1].mode==GPIO_MODE_INPUT&&level_count==1);
    config_count=0;assert(usb_gpio_reset());
    assert(level_pin==48&&level_value==0&&delay_us==10000&&config_count==2);
    assert(configs[0].mode==GPIO_MODE_OUTPUT_OD&&configs[1].mode==GPIO_MODE_INPUT);
    for(unsigned i=0;i<2;i++)assert(configs[i].pin_bit_mask==(1ULL<<48)&&!configs[i].pull_up_en&&!configs[i].pull_down_en);
    gpio_result=ESP_FAIL;config_count=0;assert(!usb_gpio_reset());
    assert(config_count==1&&configs[0].mode==GPIO_MODE_INPUT); /* Release attempted even when initial write fails. */
    return 0;
}
