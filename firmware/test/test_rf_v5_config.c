/* V5 durable intent does not rewrite old keys or store recover actions.
 * cc -std=c11 -Wall -Wextra -Werror -DPK_HOST_NVS_U8_EXTERNAL \
 *    -I firmware/test/host_stubs -I firmware/main -I firmware/components/adsb_link_codec \
 *    -o /tmp/test_rf_v5_config firmware/test/test_rf_v5_config.c \
 *    firmware/components/adsb_link_codec/adsb_link_codec.c
 */
#include <assert.h>
#include <string.h>
#include "nvs.h"
#include "config_antenna.h"
#include "gps.h"
static uint8_t stored[5];
static bool have_blob,write_fails;
static unsigned pushed,old_writes,blob_writes;
static bool have_old[3];
static uint8_t old[3];
static esp_err_t blob_error,old_error;
static esp_err_t rf_open_error,old_open_error;
static size_t stored_len=5;
static esp_err_t open_store(nvs_handle_t *out,const char *ns,nvs_open_mode_t mode)
{ assert(!strcmp(ns,"pk_rf_v5") || !strcmp(ns,"pk_ant"));bool rf=!strcmp(ns,"pk_rf_v5");
  if(mode==NVS_READONLY && (rf?rf_open_error:old_open_error))return rf?rf_open_error:old_open_error;
  *out=rf?1:2;return ESP_OK; }
static esp_err_t read_blob(nvs_handle_t h,const char *key,void *out,size_t *len)
{ assert(h==1 && !strcmp(key,"settings"));if(blob_error)return blob_error;if(!have_blob)return ESP_ERR_NVS_NOT_FOUND;
  assert(*len>=stored_len);memcpy(out,stored,stored_len);*len=stored_len;return ESP_OK; }
static esp_err_t write_blob(nvs_handle_t h,const char *key,const void *p,size_t len)
{ assert(h==1 && !strcmp(key,"settings") && len==5);if(write_fails)return ESP_FAIL;
  memcpy(stored,p,5);have_blob=true;blob_writes++;return ESP_OK; }
esp_err_t nvs_get_u8(nvs_handle_t h,const char *key,uint8_t *v)
{ assert(h==2);if(old_error)return old_error;
  const char *keys[]={"antgnss","ant1090","ant978"};
  for(unsigned i=0;i<3;i++)if(!strcmp(key,keys[i]) && have_old[i]) {*v=old[i];return ESP_OK;}
  return ESP_ERR_NVS_NOT_FOUND; }
esp_err_t nvs_set_u8(nvs_handle_t h,const char *key,uint8_t v)
{(void)h;(void)key;(void)v;old_writes++;return ESP_OK;}
void pk_adsb_link_push_config(void){pushed++;}
void pk_adsb_link_gnss_reapply(void){}
void pk_gps_antenna_switch_started(void){}
void pk_gps_antenna_source_confirmed(pk_gps_ant_source_t s){(void)s;}
#define nvs_get_blob read_blob
#define nvs_set_blob write_blob
#define nvs_open(ns,mode,out) open_store(out,ns,mode)
#define CONFIG_PK_BOARD_PROFILE_V5 1
#include "../main/config_antenna.c"
static pk_rf_v5_status_t radio;
void pk_adsb_rf_v5_status_get(pk_rf_v5_status_t *out) { *out=radio; }

int main(void)
{
    assert(!strcmp(pk_ant_1090_health_name(false,false),"UNKNOWN"));
    assert(!strcmp(pk_ant_1090_health_name(true,false),"ONBOARD-IFA"));
    assert(!strcmp(pk_ant_1090_health_name(true,true),"EXT-J6"));
    pk_ant_gnss_status_t antenna;
    pk_ant_gnss_status_get(&antenna);
    assert(antenna.requested == PK_ANT_GNSS_UNKNOWN && !antenna.actual_known);
    radio.requested_known=true;
    for (unsigned ext=0; ext<=1; ext++) {
        radio.requested.source_bits=ext ? RF_V5_GNSS_BIT : RF_V5_1090_BIT;
        radio.state.source_bits=radio.requested.source_bits;
        radio.applied=false;
        pk_ant_gnss_status_get(&antenna);
        assert(antenna.requested==(ext ? PK_ANT_GNSS_EXTERNAL : PK_ANT_GNSS_ONBOARD));
        assert(!antenna.actual_known);
        radio.applied=true;
        pk_ant_gnss_status_get(&antenna);
        assert(antenna.actual_known && antenna.actual==antenna.requested);
    }
    rf_v5_config_t out={7,7,3,3};
    pk_rf_v5_config_load();assert(pk_rf_v5_config_get(&out));
    assert(out.source_bits==0 && out.gain_bits==7 && out.bias_gnss==1 && out.bias1090==1);
    assert(blob_writes==1 && pushed==1 && old_writes==0);
    /* A true old key is migrated; absent GNSS must not use the old getter's
     * external default, and GNSS's wire enum is opposite to the new bitmap. */
    have_blob=false;have_old[0]=have_old[1]=have_old[2]=true;old[0]=0;old[1]=old[2]=1;
    pk_rf_v5_config_load();assert(pk_rf_v5_config_get(&out) && out.source_bits==7);
    have_blob=false;old[0]=1;old[1]=old[2]=0;
    pk_rf_v5_config_load();assert(pk_rf_v5_config_get(&out) && out.source_bits==0);
    unsigned saves=blob_writes, pushes=pushed;
    rf_v5_config_t config={3,5,RF_V5_BIAS_AUTO,RF_V5_BIAS_EXTERNAL};
    assert(pk_rf_v5_config_set(&config) && pushed==pushes+1 && old_writes==0);
    assert(stored[0]==1 && stored[1]==3 && stored[2]==5 && stored[3]==1 && stored[4]==3);
    pk_rf_v5_config_load();assert(pk_rf_v5_config_get(&out) && rf_v5_config_equal(&out,&config));
    assert(blob_writes==saves+1); /* existing V5 overrides are never rewritten */
    config=(rf_v5_config_t){3,0,RF_V5_BIAS_OFF,RF_V5_BIAS_OFF};
    assert(pk_rf_v5_config_set(&config));pk_rf_v5_config_load();
    assert(pk_rf_v5_config_get(&out) && out.gain_bits==0 && !out.bias_gnss && !out.bias1090);
    pushes=pushed;
    write_fails=true;rf_v5_config_t changed=config;changed.gain_bits=0;
    assert(!pk_rf_v5_config_set(&changed));
    assert(pk_rf_v5_config_get(&out) && !out.gain_bits && pushed==pushes);
    write_fails=false;changed.source_bits=8;assert(!pk_rf_v5_config_set(&changed));
    stored[0]=9;pk_rf_v5_config_load();assert(!pk_rf_v5_config_get(&out));
    stored[0]=1;stored[2]=8;pk_rf_v5_config_load();assert(!pk_rf_v5_config_get(&out));
    saves=blob_writes;blob_error=ESP_FAIL;pk_rf_v5_config_load();assert(!pk_rf_v5_config_get(&out));
    assert(blob_writes==saves);blob_error=ESP_OK;
    have_blob=false;old_error=ESP_FAIL;pk_rf_v5_config_load();assert(!pk_rf_v5_config_get(&out));
    assert(blob_writes==saves);old_error=ESP_OK;
    old[0]=7;pk_rf_v5_config_load();assert(!pk_rf_v5_config_get(&out) && blob_writes==saves);
    old[0]=1;write_fails=true;pk_rf_v5_config_load();assert(!pk_rf_v5_config_get(&out));
    write_fails=false;rf_open_error=ESP_FAIL;pk_rf_v5_config_load();assert(!pk_rf_v5_config_get(&out));
    rf_open_error=ESP_ERR_NVS_NOT_FOUND;old_open_error=ESP_ERR_NVS_NOT_FOUND;
    pk_rf_v5_config_load();assert(pk_rf_v5_config_get(&out) && out.source_bits==0 && out.gain_bits==7 && out.bias_gnss==1 && out.bias1090==1);
    rf_open_error=old_open_error=ESP_OK;saves=blob_writes;
    stored_len=4;pk_rf_v5_config_load();assert(!pk_rf_v5_config_get(&out) && blob_writes==saves);
    stored_len=5;have_blob=false;old_open_error=ESP_FAIL;
    pk_rf_v5_config_load();assert(!pk_rf_v5_config_get(&out) && blob_writes==saves);
    return 0;
}
