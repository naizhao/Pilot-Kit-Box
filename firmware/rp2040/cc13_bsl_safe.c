#include "cc13_bsl_safe.h"
#include "cc13_bsl_proto.h"
#include <string.h>
static cc13_bsl_result_t fail(cc13_safe_t *s,cc13_bsl_result_t result) {
    s->active=false;
    if(s->flash_touched || s->recovery_required) {s->recovery_required=true;s->ops.hold(s->ops.user);}
    else s->ops.release(s->ops.user);
    return result;
}
cc13_bsl_result_t cc13_safe_begin(cc13_safe_t *s,const cc13_safe_ops_t *ops,
    uint32_t len,uint32_t crc,uint32_t ccfg_crc,const cc13_ccfg_expect_t *expect) {
    if(!s || !ops || s->active || !ops->connect || !ops->bank_erase || !ops->download ||
       !ops->program || !ops->crc || !ops->sector_erase || !ops->reset || !ops->release || !ops->hold)
        return CC13_BSL_ERR_STATE;
    if(len!=CC13_SAFE_IMAGE_BYTES) return CC13_BSL_ERR_SIZE;
    if(!cc13_ccfg_expect_valid(expect)) return CC13_BSL_ERR_CCFG;
    const bool recovering=s->recovery_required;
    memset(s,0,sizeof(*s));s->recovery_required=recovering;s->ops=*ops;s->expect=*expect;s->expected_crc=crc;s->expected_ccfg_crc=ccfg_crc;
    s->stream_crc=s->noncfg_crc=0xffffffffu;memset(s->ccfg,0xff,sizeof s->ccfg);
    cc13_bsl_result_t r=s->ops.connect(s->ops.user);if(r!=CC13_BSL_OK) return fail(s,r);
    s->flash_touched=true; /* Failed BANK_ERASE may already have modified CCFG. */
    r=s->ops.bank_erase(s->ops.user);if(r!=CC13_BSL_OK) return fail(s,r);
    r=s->ops.download(s->ops.user,0,CC13_CCFG_BASE);if(r!=CC13_BSL_OK) return fail(s,r);
    s->active=true;return CC13_BSL_OK;
}
cc13_bsl_result_t cc13_safe_feed(cc13_safe_t *s,const uint8_t *data,size_t n) {
    if(!s || !s->active || !data || !n) return CC13_BSL_ERR_STATE;
    if(n>CC13_SAFE_IMAGE_BYTES-s->received || (n&3u)) return CC13_BSL_ERR_SIZE;
    s->stream_crc=cc13_bsl_crc32_update(s->stream_crc,data,n);
    while(n && s->received<CC13_CCFG_BASE) {
        size_t take=n<CC13_BSL_MAX_DATA?n:CC13_BSL_MAX_DATA;
        if(take>CC13_CCFG_BASE-s->received) take=CC13_CCFG_BASE-s->received;
        const cc13_bsl_result_t r=s->ops.program(s->ops.user,data,take);
        if(r!=CC13_BSL_OK) return fail(s,r);
        s->noncfg_crc=cc13_bsl_crc32_update(s->noncfg_crc,data,take);
        s->received+=(uint32_t)take;s->programmed+=(uint32_t)take;data+=take;n-=take;
    }
    if(n) {memcpy(s->ccfg+(s->received-CC13_CCFG_BASE),data,n);s->received+=(uint32_t)n;}
    /* CCFG ACK is accepted/staged only: received advances while programmed stays at BASE. */
    return CC13_BSL_OK;
}
cc13_bsl_result_t cc13_safe_validate(const cc13_safe_t *s) {
    if(!s || !s->active) return CC13_BSL_ERR_STATE;
    if(s->received!=CC13_SAFE_IMAGE_BYTES) return CC13_BSL_ERR_SIZE;
    if(cc13_bsl_crc32_final(s->stream_crc)!=s->expected_crc ||
       cc13_bsl_crc32(s->ccfg,sizeof s->ccfg)!=s->expected_ccfg_crc) return CC13_BSL_ERR_CRC;
    if(!cc13_ccfg_validate_sector(s->ccfg,sizeof s->ccfg,&s->expect)) return CC13_BSL_ERR_CCFG;
    return CC13_BSL_OK;
}
cc13_bsl_result_t cc13_safe_finish(cc13_safe_t *s) {
    if(!s || !s->active) return CC13_BSL_ERR_STATE;
    const cc13_bsl_result_t validation=cc13_safe_validate(s);
    if(validation!=CC13_BSL_OK) return s?fail(s,validation):validation;
    uint32_t crc;
    cc13_bsl_result_t r=s->ops.crc(s->ops.user,0,CC13_CCFG_BASE,&crc);
    if(r!=CC13_BSL_OK) return fail(s,r);
    if(crc!=cc13_bsl_crc32_final(s->noncfg_crc)) return fail(s,CC13_BSL_ERR_CRC);
    s->commit_started=true;
    r=s->ops.sector_erase(s->ops.user,CC13_CCFG_BASE);if(r!=CC13_BSL_OK) return fail(s,r);
    r=s->ops.download(s->ops.user,CC13_CCFG_BASE,CC13_CCFG_BYTES);if(r!=CC13_BSL_OK) return fail(s,r);
    for(size_t offset=0;offset<sizeof s->ccfg;) {
        const size_t left=sizeof s->ccfg-offset,take=left<CC13_BSL_MAX_DATA?left:CC13_BSL_MAX_DATA;
        r=s->ops.program(s->ops.user,s->ccfg+offset,take);if(r!=CC13_BSL_OK) return fail(s,r);
        offset+=take;s->programmed+=(uint32_t)take;
    }
    r=s->ops.crc(s->ops.user,0,CC13_SAFE_IMAGE_BYTES,&crc);if(r!=CC13_BSL_OK) return fail(s,r);
    if(crc!=s->expected_crc) return fail(s,CC13_BSL_ERR_CRC);
    r=s->ops.reset(s->ops.user);if(r!=CC13_BSL_OK) return fail(s,r);
    s->active=false;s->recovery_required=false;s->ops.release(s->ops.user);return CC13_BSL_OK;
}
void cc13_safe_abort(cc13_safe_t *s) {
    if(s && s->ops.hold && s->ops.release) (void)fail(s,CC13_BSL_ERR_STATE);
}
