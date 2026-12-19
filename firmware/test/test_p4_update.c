/* P4 OTA: real file I/O, SHA256, two passes and production update control flow.
 * cc -std=c11 -Wall -Wextra -Werror -I firmware/main -I firmware/components/adsb_link_codec -o /tmp/test_p4_update firmware/test/test_p4_update.c firmware/main/pk_fw_manifest.c
 */
#define PK_P4_UPDATE_HOST_TEST 1
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <CommonCrypto/CommonDigest.h>
#include "pk_fw_identity.h"
#include "pk_fw_manifest.h"
#include "pk_p4_update.h"
#include "pk_boot_health.h"
typedef struct {uint32_t address,size;} update_partition_t;
typedef CC_SHA256_CTX update_hash_t;
static update_partition_t slot={0x610000,8192},bad={0x610000,8192};
static uint8_t image[8192],flash_bytes[8192];
static size_t image_len=sizeof image;
static bool mounted=true,acquired=false,bad_present=false,spawn_ok=true,header_ok=true;
static bool write_fail=false,end_fail=false,boot_fail=false,cancel_on_write=false,mutate_on_begin=false;
static bool remove_on_yield,format_on_write,remove_on_end,unmount_pending;
static unsigned open_files,completed_unmounts;
static int begin_calls,write_calls,end_calls,abort_calls,boot_calls,reboot_calls;
static uint32_t gen=1;
static size_t flash_at;
static char manifest[1024];
static const char pk_board_build_identity[]="PK_BOARD_PROFILE=v5";
static FILE *opened_candidate;
static bool update_platform_hash_start(update_hash_t *h){return CC_SHA256_Init(h)==1;}
static bool update_platform_hash_add(update_hash_t *h,const void *p,size_t n){return CC_SHA256_Update(h,p,(CC_LONG)n)==1;}
static bool update_platform_hash_end(update_hash_t *h,uint8_t out[32]){return CC_SHA256_Final(out,h)==1;}
static void update_platform_hash_abort(update_hash_t *h){(void)h;}
static bool update_platform_acquire(void){acquired=mounted;return acquired;}
static void update_platform_release(void){
    assert(open_files==0);acquired=false;
    if(unmount_pending){pk_p4_update_pre_unmount();completed_unmounts++;unmount_pending=false;}
}
static bool update_platform_available(uint32_t generation){return mounted&&generation==gen;}
static uint32_t update_platform_generation(void){return gen;}
static bool update_platform_supported(void){return true;}
static bool update_platform_claim(void){return true;}
static void update_platform_unclaim(void){}
static bool update_platform_scan(void){return false;}
static const update_partition_t *update_platform_slot(void){return &slot;}
static const update_partition_t *update_platform_bad(void){return bad_present?&bad:NULL;}
static bool update_platform_read(const update_partition_t *p,uint32_t at,void *data,size_t n){
    (void)p;if(at+n>sizeof flash_bytes)return false;memcpy(data,flash_bytes+at,n);return true;
}
static FILE *update_platform_open(uint8_t component){
    FILE *f=tmpfile();if(!f)return NULL;
    open_files++;
    if(component==255)fwrite(manifest,1,strlen(manifest),f);
    else if(component==0)fwrite(image,1,image_len,f);
    else fputc(0,f);
    rewind(f);if(component==0)opened_candidate=f;return f;
}
static bool update_platform_header(const uint8_t *p,size_t n,const pk_fw_manifest_entry_t *entry){
    (void)entry;return header_ok&&n>=288&&p[0]==0xe9;
}
static bool update_platform_begin(const update_partition_t *p,size_t n){
    (void)p;(void)n;begin_calls++;flash_at=0;
    if(mutate_on_begin) {
        long at=ftell(opened_candidate);assert(fseek(opened_candidate,400,SEEK_SET)==0);
        fputc(image[400]^1,opened_candidate);fflush(opened_candidate);
        assert(fseek(opened_candidate,at,SEEK_SET)==0);
    }
    return true;
}
static bool update_platform_write(const void *p,size_t n);
static bool update_platform_end(void){end_calls++;if(remove_on_end){mounted=false;gen++;unmount_pending=true;}return !end_fail;}
static void update_platform_abort(void){abort_calls++;}
static bool update_platform_set_boot(const update_partition_t *p){(void)p;boot_calls++;return !boot_fail;}
static void update_platform_reboot(void){reboot_calls++;}
static bool update_platform_spawn(void){return spawn_ok;}
static void update_platform_yield(void){
    if(remove_on_yield){assert(acquired&&open_files);mounted=false;gen++;unmount_pending=true;remove_on_yield=false;}
}
pk_fw_version_t pk_fw_current_version(void){return (pk_fw_version_t){5,0,0,1};}
pk_boot_health_state_t pk_boot_health_status(void){return PK_BOOT_HEALTH_VALID;}
static int tracked_close(FILE *file){assert(open_files);open_files--;return fclose(file);}
#define fclose tracked_close
#include "../main/pk_p4_update.c"
#undef fclose
static bool update_platform_write(const void *p,size_t n){
    write_calls++;
    if(format_on_write){assert(acquired&&open_files);mounted=false;unmount_pending=true;}
    if(cancel_on_write)pk_p4_update_cancel();
    if(write_fail)return false;
    memcpy(flash_bytes+flash_at,p,n);flash_at+=n;return true;
}
static void reset(void){
    mounted=true;gen=1;bad_present=false;spawn_ok=header_ok=true;
    write_fail=end_fail=boot_fail=cancel_on_write=mutate_on_begin=false;
    remove_on_yield=format_on_write=remove_on_end=unmount_pending=false;open_files=completed_unmounts=0;
    begin_calls=write_calls=end_calls=abort_calls=boot_calls=reboot_calls=0;
    memset(image,0xa5,sizeof image);image[0]=0xe9;image_len=sizeof image;slot.size=8192;
    memcpy(image+400,"PK_BOARD_PROFILE=v5",20);
    strcpy((char *)image+600,"PK_FW_IDENTITY_V1|p4|v5|5.0.1|2|5.0.0");
    uint8_t hash[32];CC_SHA256(image,(CC_LONG)image_len,hash);
    char hex[65];for(unsigned i=0;i<32;i++)snprintf(hex+2*i,3,"%02x",hash[i]);
    snprintf(manifest,sizeof manifest,"firmware.bin 5.0.1 2 5.0.0 %s\nadsb1090.bin 0.1.0 1 5.0.0 %s\nadsb978_cc13.bin 0.2.0 1 5.0.0 %s\n",hex,hex,hex);
    assert(pk_p4_update_init());
}
static bool start_confirmed(void){
    FILE *f=update_platform_open(255);pk_fw_manifest_entry_t entries[3];
    bool ok=pk_fw_manifest_read_file(f,entries);tracked_close(f);assert(ok);
    return pk_p4_update_start_candidate(&entries[0],true);
}
static void run(bool confirmed){assert(confirmed?start_confirmed():pk_p4_update_start(false));update_run();}
int main(void){
    reset();run(false);assert(!begin_calls&&!boot_calls);
    assert(s_update_status.state==PK_P4_UPDATE_CONFIRM_REQUIRED);
    reset();run(true);assert(begin_calls==1&&boot_calls==1&&reboot_calls==1&&!acquired);
    assert(memcmp(image,flash_bytes,sizeof image)==0);
    reset();manifest[70]='z';run(false);assert(!begin_calls&&!boot_calls);
    reset();header_ok=false;run(true);assert(!begin_calls);
    reset();slot.size=8191;run(true);assert(!begin_calls);
    reset();bad_present=true;memcpy(flash_bytes,image,sizeof image);run(false);
    assert(s_update_status.state==PK_P4_UPDATE_PREVIOUS_FAILURE&&!begin_calls);
    assert(start_confirmed());update_run();assert(boot_calls==1);
    reset();write_fail=true;run(true);assert(abort_calls==1&&!boot_calls);
    reset();end_fail=true;run(true);assert(end_calls==1&&!boot_calls);
    reset();cancel_on_write=true;run(true);assert(!boot_calls&&abort_calls==1);
    reset();mutate_on_begin=true;run(true);assert(!boot_calls&&abort_calls==1);
    reset();mounted=false;run(true);assert(!begin_calls&&!acquired);
    reset();spawn_ok=false;assert(!start_confirmed());assert(!begin_calls);
    reset();assert(start_confirmed());manifest[15]='2';update_run();assert(!begin_calls&&!boot_calls);
    reset();assert(!pk_p4_update_start(true));
    for(unsigned field=0;field<4;field++) {
        reset();FILE *f=update_platform_open(255);pk_fw_manifest_entry_t entries[3];
        assert(pk_fw_manifest_read_file(f,entries));tracked_close(f);
        if(field==0)entries[0].version.patch++;
        if(field==1)entries[0].version.build++;
        if(field==2)entries[0].min_p4.patch++;
        if(field==3)entries[0].sha256[0]^=1;
        assert(pk_p4_update_start_candidate(&entries[0],true));
        /* The worker reads a different, otherwise valid entry after enqueue. */
        update_run();assert(!begin_calls&&!boot_calls&&!open_files&&!acquired);
    }
    reset();remove_on_yield=true;run(true);assert(!boot_calls&&!open_files&&!acquired&&completed_unmounts==1);
    reset();format_on_write=true;run(true);assert(!boot_calls&&abort_calls==1&&completed_unmounts==1&&!open_files&&!acquired);
    reset();remove_on_end=true;run(true);assert(!boot_calls&&completed_unmounts==1&&!open_files&&!acquired);
    return 0;
}
