/* Real configuration store: old keys/defaults survive, new source/mode is one snapshot.
 * cc -std=c11 -Wall -Wextra -Werror -DPK_HOST_NVS_U8_EXTERNAL -I firmware/test/host_stubs -I firmware/main \
 *   -I firmware/components/adsb_link_codec -o /tmp/test_uat_front_config \
 *   firmware/test/test_uat_front_config.c firmware/main/config_antenna.c \
 *   firmware/components/adsb_link_codec/adsb_link_codec.c && /tmp/test_uat_front_config
 */
#include <stddef.h>
#include "config_antenna.h"
#include "gps.h"
#include "adsb_link.h"
#include "nvs.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>
static uint8_t old_source,mode,uat;static bool have_mode;
static int pushed,reapplied;
esp_err_t nvs_get_u8(nvs_handle_t h,const char *key,uint8_t *v) {
    (void)h;
    if(!strcmp(key,"antgnss")) {*v=old_source;return ESP_OK;}
    if(!strcmp(key,"ant978")) {*v=uat;return ESP_OK;}
    if(!strcmp(key,"gnssmode") && have_mode) {*v=mode;return ESP_OK;}
    return ESP_ERR_NVS_NOT_FOUND;
}
esp_err_t nvs_set_u8(nvs_handle_t h,const char *key,uint8_t v) {
    (void)h;
    if(!strcmp(key,"antgnss")) old_source=v;
    if(!strcmp(key,"ant978")) uat=v;
    if(!strcmp(key,"gnssmode")) {mode=v;have_mode=true;}
    return ESP_OK;
}
void pk_adsb_link_push_config(void) {pushed++;}
void pk_adsb_link_gnss_reapply(void) {reapplied++;}
void pk_gps_antenna_switch_started(void) {}
void pk_gps_antenna_source_confirmed(pk_gps_ant_source_t s) {(void)s;}
int main(void) {
    pk_config_antenna_load();assert(pk_ant_978_get()==PK_ANT_978_ONBOARD);
    pk_ant_978_set(PK_ANT_978_EXTERNAL);
    assert(uat==1 && pk_ant_978_get()==PK_ANT_978_EXTERNAL && pushed==1);
    pk_config_antenna_load();assert(pk_ant_978_get()==PK_ANT_978_EXTERNAL);
    pk_ant_978_set((pk_ant_978_t)2);assert(uat==1 && pushed==1);
    uat=255;pk_config_antenna_load();assert(pk_ant_978_get()==PK_ANT_978_ONBOARD);
    uint8_t p[20];size_t n=pk_antenna_build_config_payload(p,sizeof p);
    adsb_link_cfg_item_t items[3];uint8_t count=0;
    assert(adsb_link_config_decode(p,n,items,3,&count) && count==3);
    assert(items[0].key==ADSB_LINK_CFG_ANT_1090 && items[1].key==ADSB_LINK_CFG_ANT_GNSS);
    puts("978 config: PASS");
}
