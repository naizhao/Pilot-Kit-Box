/* Real configuration store: old keys/defaults survive, new source/mode is one snapshot.
 * cc -std=c11 -Wall -Wextra -Werror -DPK_HOST_NVS_U8_EXTERNAL -I firmware/test/host_stubs -I firmware/main \
 *   -I firmware/components/adsb_link_codec -o /tmp/test_gnss_front_config \
 *   firmware/test/test_gnss_front_config.c firmware/main/config_antenna.c \
 *   firmware/components/adsb_link_codec/adsb_link_codec.c && /tmp/test_gnss_front_config
 */
#include <stddef.h>
#include "config_antenna.h"
#include "gps.h"
#include "adsb_link.h"
#include "nvs.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>
static uint8_t old_source,mode;static bool have_mode;
static int pushed,reapplied;
esp_err_t nvs_get_u8(nvs_handle_t h,const char *key,uint8_t *v) {
    (void)h;
    if(!strcmp(key,"antgnss")) {*v=old_source;return ESP_OK;}
    if(!strcmp(key,"gnssmode") && have_mode) {*v=mode;return ESP_OK;}
    return ESP_ERR_NVS_NOT_FOUND;
}
esp_err_t nvs_set_u8(nvs_handle_t h,const char *key,uint8_t v) {
    (void)h;
    if(!strcmp(key,"antgnss")) old_source=v;
    if(!strcmp(key,"gnssmode")) {mode=v;have_mode=true;}
    return ESP_OK;
}
void pk_adsb_link_push_config(void) {pushed++;}
void pk_adsb_link_gnss_reapply(void) {reapplied++;}
void pk_gps_antenna_switch_started(void) {}
void pk_gps_antenna_source_confirmed(pk_gps_ant_source_t s) {(void)s;}
int main(void) {
    old_source=1;pk_config_antenna_load();
    assert(pk_ant_gnss_get()==PK_ANT_GNSS_ONBOARD && pk_ant_gnss_mode_get()==PK_GNSS_AUTO);
    pk_ant_gnss_selection_set(PK_ANT_GNSS_EXTERNAL,PK_GNSS_PASSIVE);
    uint8_t source,m;pk_ant_gnss_request_get(&source,&m);
    assert(source==0 && m==2 && old_source==0 && mode==2 && pushed==1 && reapplied==1);
    pk_config_antenna_load();assert(pk_ant_gnss_mode_get()==PK_GNSS_PASSIVE);
    pk_ant_gnss_set(PK_ANT_GNSS_ONBOARD);
    assert(pk_ant_gnss_mode_get()==PK_GNSS_PASSIVE); /* retained external preference */
    pk_ant_gnss_selection_set(PK_ANT_GNSS_EXTERNAL,(pk_gnss_mode_t)9);
    assert(pk_ant_gnss_get()==PK_ANT_GNSS_ONBOARD);
    mode=255;pk_config_antenna_load();assert(pk_ant_gnss_mode_get()==PK_GNSS_AUTO);
    uint8_t p[20];size_t n=pk_antenna_build_config_payload(p,sizeof p);
    adsb_link_cfg_item_t items[3];uint8_t count=0;
    assert(adsb_link_config_decode(p,n,items,3,&count) && count==3);
    assert(items[1].key==ADSB_LINK_CFG_ANT_GNSS && items[1].val==1); /* legacy wire unchanged */
    puts("GNSS config: PASS");
}
