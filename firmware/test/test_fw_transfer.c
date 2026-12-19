/* Same transfer controller, shared metadata parser and RAM foundation as RP.
 * cc -std=c11 -Wall -Wextra -Werror -O2 -DRP_SELF_FLASH_HOST_TEST \
 *   -I firmware/rp2040 -I firmware/components/adsb_link_codec -I firmware/components/rp_cc13xx_codec \
 *   -o /tmp/test_fw_transfer firmware/test/test_fw_transfer.c \
 *   firmware/rp2040/fw_transfer.c firmware/rp2040/rp_self_flash.c \
 *   firmware/rp2040/cc13_bsl_proto.c && /tmp/test_fw_transfer
 */
#include "fw_transfer.h"
#include "cc13_bsl_proto.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static unsigned executions,prepares,quiesced;
void rp_self_flash_test_prepare(void) {prepares++;}
static void quiesce(void *u,bool on) {(void)u;if(on)quiesced++;}
static rp_self_flash_status_t prepare(void *u,const rp_self_flash_t *f) {(void)u;return rp_self_flash_prepare_execution(f);}
static rp_self_flash_status_t execute(void *u,rp_self_flash_t *f) {(void)u;(void)f;executions++;return RP_SELF_FLASH_ERR_UNSUPPORTED;}
static void le32(uint8_t *p,uint32_t v) {for(unsigned i=0;i<4;i++)p[i]=(uint8_t)(v>>(8*i));}
static uint32_t boot_crc(const uint8_t *p) {uint32_t c=0xffffffff;for(unsigned i=0;i<252;i++){c^=(uint32_t)p[i]<<24;for(unsigned b=0;b<8;b++)c=(c<<1)^((c&0x80000000)?0x04c11db7:0);}return c;}
int main(void) {
    fw_transfer_t f;fw_transfer_ops_t ops={.quiesce=quiesce,.rp_prepare=prepare,.rp_execute=execute};
    fw_transfer_init(&f,123,2u*1024u*1024u,150000,&ops);
    uint8_t image[768];memset(image,255,sizeof image);memset(image,0,252);le32(image+252,boot_crc(image));
    le32(image+256,0x20042000);le32(image+260,0x10000121);
    const char identity[]="PK_FW_IDENTITY_V1|rp2040|v5|0.1.0|1|5.0.0";
    memcpy(image+300,identity,sizeof identity);
    pk_fw_begin_t b={.boot=123,.transfer=5,.p4={5,0,0,1},.target=PK_FW_TARGET_RP,
        .logical=513,.physical=768,.physical_crc=cc13_bsl_crc32(image,sizeof image),
        .firmware={0,1,0,1},.min_p4={5,0,0}};
    assert(fw_transfer_begin(&f,&b,0)==PK_FW_OK && f.status.stage==PK_FW_STAGE_RECEIVING);
    assert(fw_transfer_begin(&f,&b,1)==PK_FW_OK); /* No second allocation/reset. */
    pk_fw_command_t cmd={123,5};assert(fw_transfer_commit(&f,&cmd,1)==PK_FW_SEQUENCE);
    for(unsigned off=0;off<b.logical;off+=128) {
        unsigned n=b.logical-off<128?b.logical-off:128;
        pk_fw_chunk_t chunk={123,5,off,image+off,n};assert(fw_transfer_chunk(&f,&chunk,off)==PK_FW_OK);
        assert(fw_transfer_chunk(&f,&chunk,off)==PK_FW_OK); /* in-flight=1 retry */
    }
    assert(f.status.stage==PK_FW_STAGE_READY && !f.status.programmed && !executions);
    pk_fw_command_t wrong={124,5};assert(fw_transfer_commit(&f,&wrong,520)==PK_FW_INVALID && !executions);
    assert(fw_transfer_commit(&f,&cmd,520)==PK_FW_OK && f.execute_pending);
    assert(fw_transfer_commit(&f,&cmd,521)==PK_FW_BUSY && !executions);
    assert(fw_transfer_execute_pending(&f)==PK_FW_IO && executions==1 && prepares==1);
    assert(f.status.stage==PK_FW_STAGE_ERROR); /* A returning host fake cannot manufacture successful reboot. */
    assert(fw_transfer_execute_pending(&f)==PK_FW_SEQUENCE && executions==1);
    b.transfer++;b.physical_crc^=1;assert(fw_transfer_begin(&f,&b,600)==PK_FW_OK);
    pk_fw_chunk_t full={123,b.transfer,0,image,128};
    for(unsigned off=0;off<b.logical;off+=128) {full.offset=off;full.data=image+off;full.size=b.logical-off<128?b.logical-off:128;fw_transfer_chunk(&f,&full,600+off);}
    assert(f.status.stage==PK_FW_STAGE_ERROR && executions==1 && !f.execute_pending);
    b.transfer++;b.physical_crc^=1;assert(fw_transfer_begin(&f,&b,1500)==PK_FW_OK);
    fw_transfer_tick(&f,2000);assert(f.active && f.status.stage==PK_FW_STAGE_RECEIVING);
    fw_transfer_tick(&f,6499);assert(f.active);
    fw_transfer_tick(&f,6500);assert(f.status.result==PK_FW_TIMEOUT && !f.active && !f.ram.buffer);
    full.boot=123;full.transfer=b.transfer;full.offset=0;full.data=image;full.size=128;
    cmd.boot=123;cmd.transfer=b.transfer;
    assert(fw_transfer_chunk(&f,&full,6501)==PK_FW_BUSY);
    assert(fw_transfer_commit(&f,&cmd,6501)==PK_FW_SEQUENCE && !f.execute_pending);
    b.transfer++;assert(fw_transfer_begin(&f,&b,6600)==PK_FW_OK);
    assert(fw_transfer_chunk(&f,&full,6601)==PK_FW_INVALID);
    assert(fw_transfer_commit(&f,&cmd,6601)==PK_FW_INVALID && !f.execute_pending);
    cmd.transfer=b.transfer;
    assert(fw_transfer_abort(&f,&cmd)==PK_FW_OK && !f.ram.buffer && executions==1);
    puts("RP transfer gating: PASS");
    return 0;
}
