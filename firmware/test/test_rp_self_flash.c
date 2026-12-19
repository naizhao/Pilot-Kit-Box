/* No hardware erase/program is ever executed by this host test.
 * cc -std=c11 -Wall -Wextra -Werror -O2 -DRP_SELF_FLASH_HOST_TEST \
 *   -I firmware/rp2040 -o /tmp/test_rp_self_flash \
 *   firmware/test/test_rp_self_flash.c firmware/rp2040/rp_self_flash.c \
 *   firmware/rp2040/cc13_bsl_proto.c && /tmp/test_rp_self_flash
 */
#include "rp_self_flash.h"
#include "cc13_bsl_proto.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
void rp_self_flash_test_prepare(void) {} /* No physical hardware in host mode. */
static void le32(uint8_t *p,uint32_t v) {for(unsigned i=0;i<4;i++)p[i]=(uint8_t)(v>>(8*i));}
static uint32_t boot_crc(const uint8_t *p) {
    uint32_t crc=0xffffffffu;
    for(unsigned i=0;i<252;i++) {crc^=(uint32_t)p[i]<<24;for(unsigned b=0;b<8;b++)crc=(crc<<1)^((crc&0x80000000u)?0x04c11db7u:0);}
    return crc;
}
int main(int argc,char **argv) {
    rp_self_flash_plan_t p;
    assert(rp_self_flash_plan(87052,2u*1024u*1024u,100000,0,&p)==RP_SELF_FLASH_OK);
    assert(p.logical_len==87052 && p.program_len==87296 && p.erase_len==90112);
    assert(rp_self_flash_plan(4096,8192,5000,0,&p)==RP_SELF_FLASH_OK && p.erase_len==4096 && p.program_len==4096);
    assert(rp_self_flash_plan(UINT32_MAX,UINT32_MAX,UINT32_MAX,0,&p)==RP_SELF_FLASH_ERR_SIZE);
    assert(rp_self_flash_plan(263,4096,4096,0,&p)==RP_SELF_FLASH_ERR_IMAGE);
    assert(rp_self_flash_plan(4097,4096,8192,0,&p)==RP_SELF_FLASH_ERR_SIZE);
    assert(rp_self_flash_plan(4097,8192,4096,0,&p)==RP_SELF_FLASH_ERR_RAM);
    uint8_t image[768];memset(image,0xff,sizeof image);memset(image,0,252);
    le32(image+252,boot_crc(image));le32(image+256,0x20042000);le32(image+260,0x10000121);
    const uint32_t logical=513,crc=cc13_bsl_crc32(image,sizeof image);
    rp_self_flash_t f={0};
    assert(rp_self_flash_begin(&f,logical,8192,2048,crc)==RP_SELF_FLASH_OK);
    assert(((uintptr_t)f.buffer&255u)==0);
    assert(rp_self_flash_feed(&f,1,image,1)==RP_SELF_FLASH_ERR_SEQUENCE);
    assert(rp_self_flash_feed(&f,0,image,256)==RP_SELF_FLASH_OK);
    assert(rp_self_flash_feed(&f,0,image,256)==RP_SELF_FLASH_OK); /* Identical retransmit is harmless. */
    uint8_t corrupt=1;assert(rp_self_flash_feed(&f,0,&corrupt,1)==RP_SELF_FLASH_ERR_SEQUENCE);
    assert(rp_self_flash_verify(&f)==RP_SELF_FLASH_ERR_INCOMPLETE);
    assert(rp_self_flash_feed(&f,256,image+256,logical-256)==RP_SELF_FLASH_OK);
    assert(rp_self_flash_verify(&f)==RP_SELF_FLASH_OK);
    for(unsigned i=logical;i<f.plan.program_len;i++)assert(f.buffer[i]==0xff);
    assert(rp_self_flash_execute(&f)==RP_SELF_FLASH_ERR_UNSUPPORTED);
    f.buffer[512]^=1;assert(rp_self_flash_verify(&f)==RP_SELF_FLASH_ERR_CRC);f.buffer[512]^=1;
    f.buffer[0]^=1;f.plan.crc32=cc13_bsl_crc32(f.buffer,f.plan.program_len);
    assert(rp_self_flash_verify(&f)==RP_SELF_FLASH_ERR_IMAGE);
    rp_self_flash_dispose(&f);assert(!f.buffer && !f.allocation && !f.received);
    le32(image+256,0x20000000); /* Invalid initial descending stack, even with matching CRC. */
    assert(rp_self_flash_begin(&f,logical,8192,2048,cc13_bsl_crc32(image,sizeof image))==RP_SELF_FLASH_OK);
    assert(rp_self_flash_feed(&f,0,image,logical)==RP_SELF_FLASH_OK);
    assert(rp_self_flash_verify(&f)==RP_SELF_FLASH_ERR_IMAGE);
    rp_self_flash_dispose(&f);
    if(argc==2) {
        FILE *fp=fopen(argv[1],"rb");assert(fp);assert(fseek(fp,0,SEEK_END)==0);
        long size=ftell(fp);assert(size>0 && (unsigned long)size<UINT32_MAX-4096u);rewind(fp);
        uint32_t physical=((uint32_t)size+255u)&~255u;
        uint8_t *actual=malloc(physical);assert(actual);memset(actual,0xff,physical);
        assert(fread(actual,1,(size_t)size,fp)==(size_t)size);fclose(fp);
        assert(rp_self_flash_begin(&f,(uint32_t)size,2u*1024u*1024u,physical+255u,
                                  cc13_bsl_crc32(actual,physical))==RP_SELF_FLASH_OK);
        assert(rp_self_flash_feed(&f,0,actual,(size_t)size)==RP_SELF_FLASH_OK);
        assert(rp_self_flash_verify(&f)==RP_SELF_FLASH_OK);
        rp_self_flash_dispose(&f);free(actual);
        puts("Actual RP bin metadata and padded CRC: PASS");
    }
    puts("RP RAM self-flash foundation: PASS");return 0;
}
