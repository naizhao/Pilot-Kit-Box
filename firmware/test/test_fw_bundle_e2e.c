/* Cross-end offline bundle test: actual P4 coordinator/manifest/SHA/identity,
 * wire codecs, RP transfer + RAM validation, existing CC13 deferred-CCFG model.
 * Physical flash executor, SPI HELLO and P4 RTOS are modeled, not exercised.
 * Optional argv[1]: staged SD root containing update/ and firmware/.
 * cc -std=c11 -Wall -Wextra -Werror -O2 -DRP_SELF_FLASH_HOST_TEST \
 *   -I firmware/main -I firmware/rp2040 -I firmware/test \
 *   -I firmware/components/adsb_link_codec -I firmware/components/rp_cc13xx_codec \
 *   -o /tmp/test_fw_bundle_e2e firmware/test/test_fw_bundle_e2e.c firmware/test/fw_bundle_peer.c \
 *   firmware/main/pk_fw_manifest.c firmware/rp2040/fw_transfer.c firmware/rp2040/rp_self_flash.c \
 *   firmware/rp2040/cc13_bsl_safe.c firmware/rp2040/cc13_ccfg.c firmware/rp2040/cc13_bsl_proto.c
 */
#define PK_FIRMWARE_UPDATE_HOST_TEST 1
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <CommonCrypto/CommonDigest.h>
#include "pk_firmware_update_internal.h"
#include "pk_boot_health.h"
#include "fw_identity.h"
#include "fw_bundle_peer.h"
typedef CC_SHA256_CTX fw_hash_t;
static const char *stage;
static uint8_t *images[3];static size_t lengths[3];
static char fixture_manifest[1024];
static uint32_t ms,last_cap;
static bool leased,corrupt_file;
static uint8_t current_target;
static pk_fw_manifest_entry_t entries[3];
static uint32_t fw_platform_ms(void){return ms;}
static uint32_t fw_platform_id(void){return 123;}
static bool fw_platform_supported(void){return true;}
static bool fw_platform_acquire(void){assert(!leased);leased=true;return true;}
static void fw_platform_release(void){assert(leased);leased=false;}
static uint32_t fw_platform_generation(void){return 1;}
static bool fw_platform_available(uint32_t generation){return generation==1;}
static bool fw_platform_scan(void){return false;}
static bool fw_platform_hold(bool enabled){(void)enabled;return true;}
static bool fw_platform_safe(void){return true;}
static bool fw_platform_spawn(void){return true;}
static FILE *fw_platform_open(uint8_t component){
    if(component!=255&&corrupt_file&&component==current_target){
        FILE *f=tmpfile();assert(f);assert(fwrite(images[component],1,lengths[component],f)==lengths[component]);
        assert(!fseek(f,600,SEEK_SET));assert(fputc(images[component][600]^1,f)!=EOF);rewind(f);return f;
    }
    if(stage){char path[4096];const char *name=component==255?"firmware/manifest.txt":component==0?"update/firmware.bin":component==1?"firmware/adsb1090.bin":"firmware/adsb978_cc13.bin";
        assert(snprintf(path,sizeof path,"%s/%s",stage,name)<(int)sizeof path);return fopen(path,"rb");}
    FILE *f=tmpfile();assert(f);
    if(component==255)assert(fwrite(fixture_manifest,1,strlen(fixture_manifest),f)==strlen(fixture_manifest));
    else assert(fwrite(images[component],1,lengths[component],f)==lengths[component]);
    rewind(f);return f;
}
static bool fw_platform_hash_start(fw_hash_t *h){return CC_SHA256_Init(h)==1;}
static bool fw_platform_hash_add(fw_hash_t *h,const void *p,size_t n){return CC_SHA256_Update(h,p,(CC_LONG)n)==1;}
static bool fw_platform_hash_end(fw_hash_t *h,uint8_t out[32]){return CC_SHA256_Final(out,h)==1;}
static void fw_platform_hash_abort(fw_hash_t *h){(void)h;}
static bool fw_platform_send(uint8_t type,const uint8_t *p,size_t n){return bundle_peer_send(type,p,n);}
static void fw_platform_wait(void){ms+=10;bundle_peer_tick(ms);if(ms-last_cap>=1000){bundle_peer_cap();last_cap=ms;}}
pk_fw_version_t pk_fw_current_version(void){return entries[0].version;}
pk_boot_health_state_t pk_boot_health_status(void){return PK_BOOT_HEALTH_VALID;}
#include "../main/pk_firmware_update.c"
static void reply(uint8_t type,const uint8_t *p,size_t n){pk_firmware_update_receive(type,p,n);}
static void write32(uint8_t *p,uint32_t v){pk_fw_write32(p,v);}
static uint32_t boot_crc(const uint8_t *p){uint32_t c=UINT32_MAX;for(unsigned i=0;i<252;i++){c^=(uint32_t)p[i]<<24;for(unsigned b=0;b<8;b++)c=(c<<1)^((c&0x80000000)?0x04c11db7:0);}return c;}
static void fixtures(void){
    lengths[0]=1024;lengths[1]=1025;lengths[2]=0x58000;
    const char *roles[]={"p4","rp2040","cc1312r"};const char *versions[]={"5.0.0","0.1.0","0.2.0"};
    const char *names[]={"firmware.bin","adsb1090.bin","adsb978_cc13.bin"};size_t used=0;
    for(unsigned i=0;i<3;i++){
        images[i]=malloc(lengths[i]);assert(images[i]);memset(images[i],255,lengths[i]);
        assert(snprintf((char *)images[i]+400,120,"PK_FW_IDENTITY_V1|%s|v5|%s|1|5.0.0",roles[i],versions[i])>0);
        if(i==1){memset(images[i],0,252);write32(images[i]+252,boot_crc(images[i]));write32(images[i]+256,0x20042000);write32(images[i]+260,0x10000121);}
        if(i==2){write32(images[i]+0x57fd8,0xc5ff0dc5);write32(images[i]+0x57fec,0);}
        uint8_t hash[32];char hex[65];CC_SHA256(images[i],(CC_LONG)lengths[i],hash);for(unsigned j=0;j<32;j++)snprintf(hex+2*j,3,"%02x",hash[j]);
        int n=snprintf(fixture_manifest+used,sizeof fixture_manifest-used,"%s %s 1 5.0.0 %s\n",names[i],versions[i],hex);assert(n>0);used+=(size_t)n;
    }
}
static void load_bundle(void){
    FILE *f=fw_platform_open(255);assert(f&&pk_fw_manifest_read_file(f,entries));fclose(f);
    for(unsigned i=0;i<3;i++){
        f=fw_platform_open(i);assert(f);assert(!fseek(f,0,SEEK_END));long length=ftell(f);assert(length>600);rewind(f);
        uint8_t *bytes=malloc((size_t)length);assert(bytes&&fread(bytes,1,(size_t)length,f)==(size_t)length);assert(fgetc(f)==EOF&&!ferror(f));fclose(f);
        uint8_t hash[32];CC_SHA256(bytes,(CC_LONG)length,hash);assert(!memcmp(hash,entries[i].sha256,32));
        assert(pk_fw_identity_find(bytes,(size_t)length,i,&entries[i].version,&entries[i].min_p4));
        free(images[i]);images[i]=bytes;lengths[i]=(size_t)length;
    }
}
static bool scenario(uint8_t target,bool bad_sha,bool bad_crc,bool lost_ack){
    fprintf(stderr,"case target=%u SHA=%u CRC=%u lostACK=%u\n",target,bad_sha,bad_crc,lost_ack);
    ms=last_cap=0;leased=false;corrupt_file=bad_sha;current_target=target;
    memset(s_fw_attempted,0,sizeof s_fw_attempted);s_fw_owner=0;s_fw_queued=false;s_fw_cancel=false;s_fw_have_cap=false;s_fw_initialized=false;
    bundle_peer_init(reply);bundle_peer_cap();assert(pk_firmware_update_init());
    if(bad_crc)bundle_peer_corrupt_crc();
    if(lost_ack)bundle_peer_drop_chunk_ack();
    assert(pk_firmware_update_start_candidate(target,&entries[target],true));fw_tick();
    assert(!leased);
    if(bad_sha){assert(s_fw_status.state==PK_FIRMWARE_ERROR&&!bundle_peer_begins()&&!bundle_peer_commits());}
    else if(bad_crc){assert(s_fw_status.state==PK_FIRMWARE_ERROR&&!bundle_peer_commits());}
    else {if(s_fw_status.state!=PK_FIRMWARE_COMPLETE)fprintf(stderr,"target %u: %s\n",target,s_fw_status.error);if(s_fw_status.state!=PK_FIRMWARE_COMPLETE)return false;bundle_peer_assert_image(target,images[target],lengths[target]);assert(bundle_peer_commits()==1);if(lost_ack)assert(bundle_peer_duplicate_chunks()==1);}
    return true;
}
int main(int argc,char **argv){
    assert(argc<=2);if(argc==2)stage=argv[1];else fixtures();load_bundle();
    unsigned failed=0;
    for(uint8_t target=1;target<=2;target++){
        failed+=!scenario(target,false,false,false);failed+=!scenario(target,true,false,false);
        failed+=!scenario(target,false,true,false);failed+=!scenario(target,false,false,true);
    }
    for(unsigned i=0;i<3;i++)free(images[i]);
    if(failed){fprintf(stderr,"FAIL: %u cross-end cases\n",failed);return 1;}
    puts("PASS: bundle→P4 coordinator→wire→RP transfer/CCFG model; SHA/CRC/retry cases");return 0;
}
