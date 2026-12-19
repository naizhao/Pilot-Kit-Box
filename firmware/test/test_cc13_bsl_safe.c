/* Same safe engine used by the ROM adapter; no physical target is touched.
 * cc -std=c11 -Wall -Wextra -Werror -O2 -I firmware/rp2040 \
 *   -o /tmp/test_cc13_bsl_safe firmware/test/test_cc13_bsl_safe.c \
 *   firmware/rp2040/cc13_bsl_safe.c firmware/rp2040/cc13_ccfg.c \
 *   firmware/rp2040/cc13_bsl_proto.c && /tmp/test_cc13_bsl_safe
 */
#include "cc13_bsl_safe.h"
#include "cc13_bsl_proto.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct {
    uint8_t flash[CC13_SAFE_IMAGE_BYTES];
    uint32_t address,remaining,program_calls,ccfg_program_calls,crc_calls;
    unsigned resets,holds,releases,connects,erases,sector_erases;
    int fail_program,corrupt_prefix_crc,corrupt_full_crc,fail_sector;
    bool prefix_verified;
} model_t;
static cc13_bsl_result_t connect(void *p) {((model_t *)p)->connects++;return CC13_BSL_OK;}
static cc13_bsl_result_t bank(void *p) {model_t *m=p;m->erases++;m->prefix_verified=false;memset(m->flash,255,sizeof m->flash);return CC13_BSL_OK;}
static cc13_bsl_result_t download(void *p,uint32_t a,uint32_t n) {model_t *m=p;assert(a+n<=sizeof m->flash);m->address=a;m->remaining=n;return CC13_BSL_OK;}
static cc13_bsl_result_t program(void *p,const uint8_t *b,size_t n) {
    model_t *m=p;assert(n<=252 && !(n&3u) && n<=m->remaining);m->program_calls++;
    if(m->address>=CC13_CCFG_BASE) {assert(m->prefix_verified);m->ccfg_program_calls++;}
    if(m->fail_program && m->program_calls==(unsigned)m->fail_program) return CC13_BSL_ERR_PROGRAM;
    for(size_t i=0;i<n;i++)m->flash[m->address+i]&=b[i];
    m->address+=(uint32_t)n;m->remaining-=(uint32_t)n;return CC13_BSL_OK;
}
static cc13_bsl_result_t crc(void *p,uint32_t a,uint32_t n,uint32_t *out) {
    model_t *m=p;assert(a==0);m->crc_calls++;*out=cc13_bsl_crc32(m->flash,n);
    if(n==CC13_CCFG_BASE) {assert(m->ccfg_program_calls==0);m->prefix_verified=true;if(m->corrupt_prefix_crc)(*out)^=1;}
    else {assert(n==sizeof m->flash && m->sector_erases==1);if(m->corrupt_full_crc)(*out)^=1;}
    return CC13_BSL_OK;
}
static cc13_bsl_result_t sector(void *p,uint32_t a) {model_t *m=p;assert(a==CC13_CCFG_BASE && m->prefix_verified);m->sector_erases++;if(m->fail_sector)return CC13_BSL_ERR_ERASE;memset(m->flash+a,255,CC13_CCFG_BYTES);return CC13_BSL_OK;}
static cc13_bsl_result_t reset(void *p) {model_t *m=p;assert(m->crc_calls==2);m->resets++;return CC13_BSL_OK;}
static void release(void *p) {((model_t *)p)->releases++;}
static void hold(void *p) {((model_t *)p)->holds++;}
static void le32(uint8_t *p,uint32_t v) {for(unsigned i=0;i<4;i++)p[i]=(uint8_t)(v>>(8*i));}
int main(void) {
    uint8_t *image=malloc(CC13_SAFE_IMAGE_BYTES);assert(image);memset(image,0x5a,CC13_SAFE_IMAGE_BYTES);
    le32(image+0x57fd8,0xc5ff0dc5);le32(image+0x57fec,0);
    const cc13_ccfg_expect_t expect={0xc5,0xc5,13,1};
    assert(cc13_ccfg_validate_image(image,CC13_SAFE_IMAGE_BYTES,&expect));
    const uint32_t offsets[]={0x57fd8,0x57fd9,0x57fda,0x57fdb,0x57fec};
    for(unsigned i=0;i<5;i++) {image[offsets[i]]^=1;assert(!cc13_ccfg_validate_image(image,CC13_SAFE_IMAGE_BYTES,&expect));image[offsets[i]]^=1;}
    assert(!cc13_ccfg_validate_image(image,CC13_SAFE_IMAGE_BYTES-4,&expect));
    const uint32_t whole=cc13_bsl_crc32(image,CC13_SAFE_IMAGE_BYTES),cfg_crc=cc13_bsl_crc32(image+CC13_CCFG_BASE,CC13_CCFG_BYTES);
    model_t *m=calloc(1,sizeof(*m));cc13_safe_t *s=calloc(1,sizeof(*s));assert(m&&s);
    cc13_safe_ops_t ops={m,connect,bank,download,program,crc,sector,reset,release,hold};
    assert(cc13_safe_begin(s,&ops,CC13_SAFE_IMAGE_BYTES,whole,cfg_crc,&expect)==CC13_BSL_OK);
    assert(cc13_safe_feed(s,image,CC13_SAFE_IMAGE_BYTES)==CC13_BSL_OK);
    assert(s->received==CC13_SAFE_IMAGE_BYTES && s->programmed==CC13_CCFG_BASE && m->ccfg_program_calls==0);
    assert(cc13_safe_finish(s)==CC13_BSL_OK && !s->active && !s->recovery_required);
    assert(s->programmed==CC13_SAFE_IMAGE_BYTES && m->resets==1 && m->releases==1 && !memcmp(m->flash,image,CC13_SAFE_IMAGE_BYTES));
    /* No CCFG commit on bad full-stream CRC or corrupted programmed prefix. */
    memset(m,0,sizeof(*m));assert(cc13_safe_begin(s,&ops,CC13_SAFE_IMAGE_BYTES,whole^1u,cfg_crc,&expect)==CC13_BSL_OK);
    assert(cc13_safe_feed(s,image,CC13_SAFE_IMAGE_BYTES)==CC13_BSL_OK);
    assert(cc13_safe_finish(s)==CC13_BSL_ERR_CRC && !m->ccfg_program_calls && !m->resets && m->holds);
    for(unsigned which=0;which<2;which++) {
        memset(m,0,sizeof(*m));const uint32_t at=which?0x57fec:0x57fd8;image[at]^=1;
        assert(cc13_safe_begin(s,&ops,CC13_SAFE_IMAGE_BYTES,cc13_bsl_crc32(image,CC13_SAFE_IMAGE_BYTES),
            cc13_bsl_crc32(image+CC13_CCFG_BASE,CC13_CCFG_BYTES),&expect)==CC13_BSL_OK);
        assert(cc13_safe_feed(s,image,CC13_SAFE_IMAGE_BYTES)==CC13_BSL_OK);
        assert(cc13_safe_finish(s)==CC13_BSL_ERR_CCFG && !m->ccfg_program_calls && !m->sector_erases && !m->resets);
        image[at]^=1;
    }
    assert(cc13_bsl_response_wait_bytes(CC13_BSL_CMD_SECTOR_ERASE)==62500u);
    memset(m,0,sizeof(*m));m->corrupt_prefix_crc=1;
    assert(cc13_safe_begin(s,&ops,CC13_SAFE_IMAGE_BYTES,whole,cfg_crc,&expect)==CC13_BSL_OK);
    assert(cc13_safe_feed(s,image,CC13_SAFE_IMAGE_BYTES)==CC13_BSL_OK);
    assert(cc13_safe_finish(s)==CC13_BSL_ERR_CRC && !m->ccfg_program_calls && !m->sector_erases && !m->resets);
    /* Every CCFG programming cut stays in ROM recovery and never resets app. */
    const unsigned prefix_calls=(CC13_CCFG_BASE+251u)/252u,ccfg_calls=(CC13_CCFG_BYTES+251u)/252u;
    for(unsigned cut=1;cut<=ccfg_calls;cut++) {
        memset(m,0,sizeof(*m));m->fail_program=(int)(prefix_calls+cut);
        assert(cc13_safe_begin(s,&ops,CC13_SAFE_IMAGE_BYTES,whole,cfg_crc,&expect)==CC13_BSL_OK);
        assert(cc13_safe_feed(s,image,CC13_SAFE_IMAGE_BYTES)==CC13_BSL_OK);
        assert(cc13_safe_finish(s)==CC13_BSL_ERR_PROGRAM && s->recovery_required && !m->resets && m->holds);
        unsigned releases=m->releases;cc13_safe_abort(s);assert(m->releases==releases && !m->resets);
    }
    memset(m,0,sizeof(*m));m->corrupt_full_crc=1;
    assert(cc13_safe_begin(s,&ops,CC13_SAFE_IMAGE_BYTES,whole,cfg_crc,&expect)==CC13_BSL_OK);
    assert(cc13_safe_feed(s,image,CC13_SAFE_IMAGE_BYTES)==CC13_BSL_OK);
    assert(cc13_safe_finish(s)==CC13_BSL_ERR_CRC && s->recovery_required && !m->resets && m->holds);
    free(s);free(m);free(image);puts("CC13 deferred CCFG model: PASS");return 0;
}
