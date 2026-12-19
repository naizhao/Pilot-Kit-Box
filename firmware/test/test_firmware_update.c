/* Production coordinator with actual SHA, files and framed reply codecs.
 * cc -std=c11 -Wall -Wextra -Werror -I firmware/main -I firmware/components/adsb_link_codec -o /tmp/test_firmware_update firmware/test/test_firmware_update.c firmware/main/pk_fw_manifest.c -lz
 */
#define PK_FIRMWARE_UPDATE_HOST_TEST 1
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <CommonCrypto/CommonDigest.h>
#include <zlib.h>
#include "pk_firmware_update_internal.h"
#include "pk_boot_health.h"
typedef CC_SHA256_CTX fw_hash_t;
static uint32_t now_ms,gen=1;
static bool mounted=true,lease,drop_chunks,wrong_reboot,commit_silent,duplicate_progress;
static bool stale_cc_cap,remove_on_wait,format_on_chunk,unmount_pending,remove_before_commit;
static unsigned open_files,completed_unmounts;
static bool health_valid=true;
static unsigned begins,chunks,commits,aborts;
static uint8_t rp_image[1033],cc_image[PK_FW_CC13_IMAGE_LEN];
static char manifest[1024];
static pk_fw_cap_t fakecap;
static pk_fw_begin_t fakebegin;
static uint32_t fake_received,last_cap_ms;
static uint32_t fw_platform_ms(void){return now_ms;}
static uint32_t fw_platform_id(void){return 123;}
static bool fw_platform_supported(void){return true;}
static bool fw_platform_acquire(void){lease=mounted;return lease;}
static void fw_platform_release(void){
    assert(!open_files);lease=false;
    if(remove_before_commit){mounted=false;gen++;unmount_pending=true;remove_before_commit=false;}
    if(unmount_pending){pk_firmware_update_cancel();unmount_pending=false;completed_unmounts++;}
}
static uint32_t fw_platform_generation(void){return gen;}
static bool fw_platform_available(uint32_t generation){return mounted&&gen==generation;}
static bool fw_platform_scan(void){return false;}
static bool fw_platform_hold(bool enabled){(void)enabled;return true;}
static bool fw_platform_safe(void){return true;}
static bool fw_platform_spawn(void){return true;}
static FILE *fw_platform_open(uint8_t component){
    FILE *f=tmpfile();assert(f);
    open_files++;
    if(component==255)fwrite(manifest,1,strlen(manifest),f);
    else if(component==1)fwrite(rp_image,1,sizeof rp_image,f);
    else if(component==2)fwrite(cc_image,1,sizeof cc_image,f);
    else fputc(0,f);
    rewind(f);return f;
}
static bool fw_platform_hash_start(fw_hash_t *h){return CC_SHA256_Init(h)==1;}
static bool fw_platform_hash_add(fw_hash_t *h,const void *p,size_t n){return CC_SHA256_Update(h,p,(CC_LONG)n)==1;}
static bool fw_platform_hash_end(fw_hash_t *h,uint8_t out[32]){return CC_SHA256_Final(out,h)==1;}
static void fw_platform_hash_abort(fw_hash_t *h){(void)h;}
static void fake_cap(void){uint8_t p[PK_FW_CAP_LEN];assert(pk_fw_cap_encode(p,sizeof p,&fakecap));pk_firmware_update_receive(ADSB_LINK_MSG_FW_CAP,p,sizeof p);last_cap_ms=now_ms;}
static void fake_status(uint8_t type,uint8_t stage,uint32_t received,uint32_t programmed){
    pk_fw_status_t status={fakebegin.boot,fakebegin.transfer,fakebegin.target,stage,PK_FW_OK,received,programmed};
    uint8_t p[PK_FW_STATUS_LEN];assert(pk_fw_status_encode(p,sizeof p,&status));pk_firmware_update_receive(type,p,sizeof p);
}
static bool fw_platform_send(uint8_t type,const uint8_t *p,size_t n){
    if(type==ADSB_LINK_MSG_FW_BEGIN){
        begins++;assert(pk_fw_begin_decode(&fakebegin,p,n));
        if(fakebegin.target==1) {
            uint8_t physical[1280];memset(physical,0xff,sizeof physical);memcpy(physical,rp_image,sizeof rp_image);
            assert(fakebegin.logical==sizeof rp_image&&fakebegin.physical==sizeof physical);
            assert(fakebegin.physical_crc==(uint32_t)crc32(0,physical,sizeof physical));
        } else {
            assert(fakebegin.physical_crc==(uint32_t)crc32(0,cc_image,sizeof cc_image));
            assert(fakebegin.expected_ccfg_crc==(uint32_t)crc32(0,cc_image+0x56000,0x2000));
            assert(fakebegin.expected_bl==0xc5010dc5&&!fakebegin.expected_image);
        }
        fake_received=0;fake_status(ADSB_LINK_MSG_FW_ACK,PK_FW_STAGE_RECEIVING,0,0);
    }
    if(type==ADSB_LINK_MSG_FW_CHUNK){
        if(format_on_chunk){mounted=false;unmount_pending=true;}
        chunks++;pk_fw_chunk_t chunk;assert(pk_fw_chunk_decode(&chunk,p,n));
        assert(!memcmp(chunk.data,(fakebegin.target==1?rp_image:cc_image)+chunk.offset,chunk.size));
        if(!drop_chunks){fake_received=chunk.offset+(uint32_t)chunk.size;uint32_t programmed=fakebegin.target==2?fake_received:0;if(programmed>0x56000)programmed=0x56000;
            fake_status(ADSB_LINK_MSG_FW_ACK,fake_received==fakebegin.logical?PK_FW_STAGE_READY:PK_FW_STAGE_RECEIVING,fake_received,programmed);}
    }
    if(type==ADSB_LINK_MSG_FW_COMMIT){
        commits++;
        if(!commit_silent){if(fakebegin.target==1){fakecap.boot++;fakecap.rp=fakebegin.firmware;if(wrong_reboot)fakecap.rp.build++;fake_cap();}
            else {fake_status(ADSB_LINK_MSG_FW_STATUS,PK_FW_STAGE_COMPLETE,fakebegin.logical,fakebegin.physical);fakecap.cc13=fakebegin.firmware;}}
    }
    if(type==ADSB_LINK_MSG_FW_ABORT)aborts++;
    return true;
}
static void fw_platform_wait(void){
    now_ms+=10;if(now_ms-last_cap_ms>=1000&&!(stale_cc_cap&&commits))fake_cap();
    if(remove_on_wait&&lease){assert(open_files);mounted=false;gen++;unmount_pending=true;remove_on_wait=false;}
    if(duplicate_progress&&commits)fake_status(ADSB_LINK_MSG_FW_STATUS,PK_FW_STAGE_READY,fakebegin.logical,0x56000);
}
pk_fw_version_t pk_fw_current_version(void){return (pk_fw_version_t){5,0,0,1};}
pk_boot_health_state_t pk_boot_health_status(void){return health_valid?PK_BOOT_HEALTH_VALID:PK_BOOT_HEALTH_WAITING;}
static int tracked_close(FILE *file){assert(open_files);open_files--;return fclose(file);}
#define fclose tracked_close
#include "../main/pk_firmware_update.c"
#undef fclose
static void hexhash(const uint8_t *p,size_t n,char hex[65]){uint8_t hash[32];CC_SHA256(p,(CC_LONG)n,hash);for(unsigned i=0;i<32;i++)snprintf(hex+2*i,3,"%02x",hash[i]);}
static void reset(void){
    now_ms=0;mounted=true;lease=false;drop_chunks=wrong_reboot=commit_silent=duplicate_progress=false;health_valid=true;
    stale_cc_cap=remove_on_wait=format_on_chunk=unmount_pending=remove_before_commit=false;open_files=completed_unmounts=0;
    begins=chunks=commits=aborts=0;memset(s_fw_attempted,0,sizeof s_fw_attempted);s_fw_owner=0;s_fw_queued=false;
    s_fw_status=(pk_firmware_update_status_t){0};s_fw_status_seq=0;s_fw_cancel=false;
    fakecap=(pk_fw_cap_t){.boot=42,.rp={0,1,0,1},.cc13={0,2,0,1},.known_bits=3,.rp_max_logical=200000,.chunk_max=128,.caps=3};
    memset(rp_image,0xa5,sizeof rp_image);memset(cc_image,0xff,sizeof cc_image);
    strcpy((char *)rp_image+400,"PK_FW_IDENTITY_V1|rp2040|v5|0.1.0|2|5.0.0");
    strcpy((char *)cc_image+400,"PK_FW_IDENTITY_V1|cc1312r|v5|0.2.0|2|5.0.0");
    pk_fw_write32(cc_image+0x57fd8,0xc5010dc5);pk_fw_write32(cc_image+0x57fec,0);
    char rp[65],cc[65];hexhash(rp_image,sizeof rp_image,rp);hexhash(cc_image,sizeof cc_image,cc);
    snprintf(manifest,sizeof manifest,"firmware.bin 5.0.0 1 5.0.0 %s\nadsb1090.bin 0.1.0 2 5.0.0 %s\nadsb978_cc13.bin 0.2.0 2 5.0.0 %s\n",rp,rp,cc);
    fake_cap();assert(pk_firmware_update_init());
}
int main(void){
    reset();assert(pk_firmware_update_start(1,false));fw_tick();assert(s_fw_status.state==PK_FIRMWARE_COMPLETE&&commits==1&&!lease);
    reset();assert(pk_firmware_update_start(2,false));fw_tick();assert(s_fw_status.state==PK_FIRMWARE_COMPLETE&&s_fw_status.programmed==0x58000);
    reset();fakecap.known_bits=1;memset(&fakecap.cc13,0,sizeof fakecap.cc13);fake_cap();drop_chunks=true;assert(pk_firmware_update_start(1,false));fw_tick();assert(chunks==3&&aborts==1&&commits==0&&s_fw_status.state==PK_FIRMWARE_ERROR);
    unsigned previous=begins;fw_tick();assert(!s_fw_queued&&begins==previous); /* same failed hash never automatically restarts RP */
    pk_fw_manifest_entry_t retry;assert(pk_firmware_update_candidate(1,&retry));
    assert(pk_firmware_update_start_candidate(1,&retry,true));drop_chunks=false;fw_tick();assert(s_fw_status.state==PK_FIRMWARE_COMPLETE);
    reset();wrong_reboot=true;assert(pk_firmware_update_start(1,false));fw_tick();assert(s_fw_status.state==PK_FIRMWARE_ERROR);
    reset();commit_silent=duplicate_progress=true;assert(pk_firmware_update_start(2,false));fw_tick();assert(s_fw_status.state==PK_FIRMWARE_ERROR);
    reset();health_valid=false;assert(!pk_firmware_update_start(1,false));fw_tick();assert(!s_fw_queued&&!begins);
    reset();now_ms=3000;assert(!pk_firmware_update_capability(NULL)&&!pk_firmware_update_start(1,false));
    fake_status(ADSB_LINK_MSG_FW_STATUS,PK_FW_STAGE_IDLE,0,0);assert(!pk_firmware_update_capability(NULL));
    reset();assert(pk_firmware_update_candidate(1,&retry));assert(pk_firmware_update_start_candidate(1,&retry,true));
    char *changed=strstr(manifest,"adsb1090.bin 0.1.0 2");assert(changed);changed[strlen("adsb1090.bin 0.1.0 ")]='3';
    fw_tick();assert(!begins&&!commits);
    for(unsigned field=0;field<4;field++) {
        reset();assert(pk_firmware_update_candidate(1,&retry));
        if(field==0)retry.version.patch++;
        if(field==1)retry.version.build++;
        if(field==2)retry.min_p4.patch++;
        if(field==3)retry.sha256[0]^=1;
        assert(pk_firmware_update_start_candidate(1,&retry,true));fw_tick();assert(!begins&&!commits);
    }
    reset();fakecap.cc13.build=2;fake_cap();stale_cc_cap=true;
    assert(pk_firmware_update_candidate(2,&retry));assert(pk_firmware_update_start_candidate(2,&retry,true));
    fw_tick();assert(commits==1&&s_fw_status.state==PK_FIRMWARE_ERROR&&s_fw_status.programmed==0x58000);
    reset();remove_on_wait=true;assert(pk_firmware_update_start(1,false));fw_tick();assert(!begins&&!commits&&!open_files&&!lease&&completed_unmounts==1);
    reset();format_on_chunk=true;assert(pk_firmware_update_start(1,false));fw_tick();assert(!commits&&aborts==1&&!open_files&&!lease&&completed_unmounts==1);
    reset();remove_before_commit=true;assert(pk_firmware_update_start(1,false));fw_tick();assert(!commits&&!open_files&&!lease&&completed_unmounts==1);
    return 0;
}
