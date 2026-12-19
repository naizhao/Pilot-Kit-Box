/* Actual cc13_bsl.c public APIs, injected at ROM-command and physical-pin boundaries.
 * cc -std=c11 -Wall -Wextra -Werror -O2 -DCC13_BSL_HOST_TEST -DPK_RF_FRONTEND_V5=1 \
 *   -I firmware/test/host_stubs -I firmware/rp2040 -I firmware/components/rp_cc13xx_codec \
 *   -o /tmp/test_cc13_bsl_adapter firmware/test/test_cc13_bsl_adapter.c \
 *   firmware/rp2040/cc13_bsl.c firmware/rp2040/cc13_bsl_safe.c \
 *   firmware/rp2040/cc13_ccfg.c firmware/rp2040/cc13_bsl_proto.c && /tmp/test_cc13_bsl_adapter
 */
#include "cc13_bsl.h"
#include "cc13_bsl_proto.h"
#include "board_pins.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static uint8_t flash[CC13_FLASH_BYTES],image[CC13_FLASH_BYTES],pending[4];
static uint32_t address,remaining,download_address[4],download_len[4];
static unsigned takes,resets,app_resets,releases,downloads,cfg_writes,sector_erases,prefix_crcs,full_crcs;
static uint32_t chip=0x30828000;
static int fail_command,fail_after_command,fail_status;
static bool corrupt_prefix,corrupt_full;
void cc13_bsl_test_take(void) {takes++;}
void cc13_bsl_test_reset(bool high,unsigned ms) {assert(high && ms==80);resets++;}
cc13_bsl_result_t cc13_bsl_test_command(uint8_t cmd,const uint8_t *data,size_t n,bool only_ack) {
    (void)only_ack;
    if(cmd==fail_command) {fail_command=0;return CC13_BSL_ERR_LINK;}
    switch(cmd) {
    case CC13_BSL_CMD_PING: assert(!n);break;
    case CC13_BSL_CMD_GET_CHIP_ID:cc13_bsl_put_be32(pending,chip);break;
    case CC13_BSL_CMD_BANK_ERASE:memset(flash,255,sizeof flash);break;
    case CC13_BSL_CMD_DOWNLOAD:
        assert(n==8 && downloads<4);address=cc13_bsl_get_be32(data);remaining=cc13_bsl_get_be32(data+4);
        download_address[downloads]=address;download_len[downloads++]=remaining;assert(address+remaining<=sizeof flash);break;
    case CC13_BSL_CMD_SEND_DATA:
        assert(n<=252 && !(n&3u) && n<=remaining);
        if(address>=CC13_CCFG_BASE) {assert(prefix_crcs && sector_erases);cfg_writes++;}
        for(size_t i=0;i<n;i++)flash[address+i]&=data[i];address+=(uint32_t)n;remaining-=(uint32_t)n;break;
    case CC13_BSL_CMD_CRC32: {
        assert(n==12 && cc13_bsl_get_be32(data)==0 && cc13_bsl_get_be32(data+8)==0);
        uint32_t len=cc13_bsl_get_be32(data+4),crc=cc13_bsl_crc32(flash,len);
        if(len==CC13_CCFG_BASE) {prefix_crcs++;assert(!cfg_writes);if(corrupt_prefix)crc^=1;}
        else {full_crcs++;assert(len==sizeof flash && cfg_writes);if(corrupt_full)crc^=1;}
        cc13_bsl_put_be32(pending,crc);break;
    }
    case CC13_BSL_CMD_SECTOR_ERASE:
        assert(n==4 && cc13_bsl_get_be32(data)==CC13_CCFG_BASE && prefix_crcs);sector_erases++;
        memset(flash+CC13_CCFG_BASE,255,CC13_CCFG_BYTES);break;
    case CC13_BSL_CMD_RESET:app_resets++;break;
    default:assert(false);
    }
    if(cmd==fail_after_command) {fail_after_command=0;return CC13_BSL_ERR_LINK;} /* Operation happened; ACK was lost. */
    return CC13_BSL_OK;
}
int cc13_bsl_test_receive(uint8_t *out,size_t cap) {assert(cap>=4);memcpy(out,pending,4);return 4;}
int cc13_bsl_test_status(void) {if(fail_status) {fail_status=0;return CC13_BSL_RET_FLASH_FAIL;}return CC13_BSL_RET_SUCCESS;}
void spim_hw_init(void) {releases++;}
void gpio_set_dir(unsigned p,bool out) {(void)out;assert(p==PIN_SUBG_SYNC);}
void gpio_pull_down(unsigned p) {assert(p==PIN_SUBG_SYNC);}
void gpio_put(unsigned p,bool on) {assert(p==PIN_SUBG_SYNC && !on);}
void sleep_ms(unsigned ms) {assert(ms==1);}
uint64_t time_us_64(void) {return 0;}
static void le32(uint8_t *p,uint32_t v) {for(unsigned i=0;i<4;i++)p[i]=(uint8_t)(v>>(8*i));}
static void clear_counts(void) {takes=resets=app_resets=releases=downloads=cfg_writes=sector_erases=prefix_crcs=full_crcs=0;corrupt_prefix=corrupt_full=false;}
int main(void) {
    memset(image,0xa5,sizeof image);le32(image+0x57fd8,0xc5ff0dc5);le32(image+0x57fec,0);
    cc13_ccfg_expect_t e={0xc5,0xc5,13,1};uint32_t whole=cc13_bsl_crc32(image,sizeof image),cfg=cc13_bsl_crc32(image+CC13_CCFG_BASE,CC13_CCFG_BYTES);
    assert(cc13_bsl_begin_safe(sizeof image,whole,cfg,&e)==CC13_BSL_OK);
    assert(takes==1 && resets==1 && downloads==1 && download_address[0]==0 && download_len[0]==CC13_CCFG_BASE);
    assert(cc13_bsl_feed(image,sizeof image)==CC13_BSL_OK);
    uint32_t received,programmed;bool recovery;
    cc13_bsl_safe_progress(&received,&programmed,&recovery);
    assert(received==sizeof image && programmed==CC13_CCFG_BASE && !recovery && !cfg_writes);
    assert(cc13_bsl_finish_safe()==CC13_BSL_OK);
    assert(downloads==2 && download_address[1]==CC13_CCFG_BASE && download_len[1]==CC13_CCFG_BYTES);
    assert(prefix_crcs==1 && full_crcs==1 && app_resets==1 && releases==1 && !cc13_bsl_active());
    /* First uncertain erase starts without any old recovery latch to hide a bug. */
    clear_counts();fail_after_command=CC13_BSL_CMD_BANK_ERASE;
    assert(cc13_bsl_begin_safe(sizeof image,whole,cfg,&e)==CC13_BSL_ERR_LINK);
    assert(cc13_bsl_active() && !app_resets && !releases && flash[0]==255);
    cc13_bsl_safe_progress(&received,&programmed,&recovery);assert(recovery);
    /* A failed CCFG commit must hold ROM and re-BEGIN must not reset that ROM. */
    clear_counts();assert(cc13_bsl_begin_safe(sizeof image,whole,cfg,&e)==CC13_BSL_OK);
    assert(cc13_bsl_feed(image,sizeof image)==CC13_BSL_OK);fail_command=CC13_BSL_CMD_SECTOR_ERASE;
    assert(cc13_bsl_finish_safe()==CC13_BSL_ERR_LINK);
    cc13_bsl_safe_progress(&received,&programmed,&recovery);assert(recovery && cc13_bsl_active() && !app_resets && !releases);
    unsigned resets_before=resets,takes_before=takes;cc13_bsl_abort();assert(!releases && !app_resets);
    assert(cc13_bsl_begin_safe(sizeof image,whole,cfg,&e)==CC13_BSL_OK);
    assert(resets==resets_before && takes==takes_before);
    assert(cc13_bsl_feed(image,sizeof image)==CC13_BSL_OK);corrupt_full=true;
    assert(cc13_bsl_finish_safe()==CC13_BSL_ERR_CRC && !app_resets && !releases);
    /* Wrong target and failed reconnect cannot release an untrusted image. */
    chip=0;assert(cc13_bsl_begin_safe(sizeof image,whole,cfg,&e)==CC13_BSL_ERR_TARGET);
    assert(!releases && !app_resets && resets==resets_before);
    chip=0x30828000;
    const int uncertain[]={CC13_BSL_CMD_BANK_ERASE,CC13_BSL_CMD_DOWNLOAD,CC13_BSL_CMD_SEND_DATA};
    for(unsigned i=0;i<3;i++) {
        clear_counts();fail_after_command=uncertain[i];
        cc13_bsl_result_t r=cc13_bsl_begin_safe(sizeof image,whole,cfg,&e);
        if(uncertain[i]==CC13_BSL_CMD_SEND_DATA) {assert(r==CC13_BSL_OK);r=cc13_bsl_feed(image,128);assert(flash[0]==image[0]);}
        assert(r==CC13_BSL_ERR_LINK && cc13_bsl_active() && !app_resets && !releases);
        cc13_bsl_safe_progress(&received,&programmed,&recovery);assert(recovery);
    }
    clear_counts();fail_status=1;
    assert(cc13_bsl_begin_safe(sizeof image,whole,cfg,&e)==CC13_BSL_ERR_ERASE);
    assert(cc13_bsl_active() && !app_resets && !releases && flash[0]==255);
    puts("CC13 real safe adapter: PASS");return 0;
}
