#include "fw_transfer.h"
#include "cc13_bsl_proto.h"
#include "fw_build_identity.h"
#include <string.h>
static pk_fw_result_t rp_result(rp_self_flash_status_t r) {
    switch(r) {
    case RP_SELF_FLASH_OK:return PK_FW_OK;
    case RP_SELF_FLASH_ERR_RAM:return PK_FW_NO_MEMORY;
    case RP_SELF_FLASH_ERR_CRC:return PK_FW_CRC;
    case RP_SELF_FLASH_ERR_IMAGE:return PK_FW_INVALID;
    default:return PK_FW_IO;
    }
}
static uint32_t clock_now(fw_transfer_t *f,uint32_t fallback) {return f->ops.now_ms?f->ops.now_ms(f->ops.user):fallback;}
static void release(fw_transfer_t *f) {
    if(f->begin.target==PK_FW_TARGET_RP) rp_self_flash_dispose(&f->ram);
    else if(f->ops.cc_abort) f->ops.cc_abort(f->ops.user);
    f->active=false;f->execute_pending=false;f->awaiting_peer=false;
    if(f->ops.quiesce) f->ops.quiesce(f->ops.user,false);
}
static pk_fw_result_t failure(fw_transfer_t *f,pk_fw_result_t result) {
    f->status.stage=PK_FW_STAGE_ERROR;f->status.result=(uint8_t)result;release(f);return result;
}
static bool same_begin(const pk_fw_begin_t *a,const pk_fw_begin_t *b) {
    uint8_t x[PK_FW_BEGIN_LEN],y[PK_FW_BEGIN_LEN];
    return pk_fw_begin_encode(x,sizeof x,a) && pk_fw_begin_encode(y,sizeof y,b) && !memcmp(x,y,sizeof x);
}
static bool command_matches(const fw_transfer_t *f,const pk_fw_command_t *c) {
    return c && c->boot==f->status.boot && c->transfer==f->status.transfer && c->transfer;
}
static bool metadata_valid(const fw_transfer_t *f) {
    if(f->begin.target==PK_FW_TARGET_RP)
        return pk_fw_identity_find(f->ram.buffer,f->begin.logical,PK_FW_TARGET_RP,&f->begin.firmware,&f->begin.min_p4);
    return pk_fw_identity_scan_finish(&f->identity,PK_FW_TARGET_CC13,&f->begin.firmware,&f->begin.min_p4);
}
void fw_transfer_init(fw_transfer_t *f,uint32_t boot,uint32_t flash_capacity,uint32_t ram_budget,const fw_transfer_ops_t *ops) {
    memset(f,0,sizeof(*f));f->ops=*ops;f->flash_capacity=flash_capacity;f->ram_budget=ram_budget;
    f->status=(pk_fw_status_t){.boot=boot,.target=PK_FW_TARGET_RP,.stage=PK_FW_STAGE_IDLE};
}
pk_fw_result_t fw_transfer_begin(fw_transfer_t *f,const pk_fw_begin_t *b,uint32_t now_ms) {
    if(!pk_fw_begin_valid(b) || b->boot!=f->status.boot) return PK_FW_INVALID;
    if(b->transfer==f->status.transfer)
        return same_begin(&f->begin,b)?PK_FW_OK:PK_FW_SEQUENCE;
    if(f->active || f->execute_pending) return PK_FW_BUSY;
    const pk_fw_semver_t minimum={PK_FW_MIN_P4_MAJOR,PK_FW_MIN_P4_MINOR,PK_FW_MIN_P4_PATCH};
    const pk_fw_semver_t p4={b->p4.major,b->p4.minor,b->p4.patch};
    if(pk_fw_semver_compare(&b->min_p4,&minimum)<0 || pk_fw_semver_compare(&p4,&b->min_p4)<0) return PK_FW_INCOMPATIBLE;
    f->begin=*b;f->status=(pk_fw_status_t){.boot=b->boot,.transfer=b->transfer,.target=b->target,.stage=PK_FW_STAGE_RECEIVING};
    f->last_size=0;f->last_ms=now_ms;f->stream_crc=0xffffffffu;f->frozen=false;f->active=true;
    pk_fw_identity_scan_init(&f->identity);
    if(f->ops.quiesce) f->ops.quiesce(f->ops.user,true);
    pk_fw_result_t result;
    if(b->target==PK_FW_TARGET_RP)
        result=rp_result(rp_self_flash_begin(&f->ram,b->logical,f->flash_capacity,f->ram_budget,b->physical_crc));
    else result=f->ops.cc_begin?f->ops.cc_begin(f->ops.user,b):PK_FW_INVALID;
    if(result!=PK_FW_OK) return failure(f,result);
    f->status.stage=PK_FW_STAGE_RECEIVING;
    f->last_ms=clock_now(f,now_ms);return PK_FW_OK;
}
pk_fw_result_t fw_transfer_chunk(fw_transfer_t *f,const pk_fw_chunk_t *c,uint32_t now_ms) {
    if(!c || c->boot!=f->status.boot || c->transfer!=f->status.transfer) return PK_FW_INVALID;
    if(f->frozen || !f->active || (f->status.stage!=PK_FW_STAGE_RECEIVING && f->status.stage!=PK_FW_STAGE_READY)) return PK_FW_BUSY;
    if(!c->data || !c->size || c->size>PK_FW_CHUNK_MAX) return PK_FW_INVALID;
    if(c->offset==f->last_offset && c->size==f->last_size && f->last_size && !memcmp(c->data,f->last_data,c->size)) {
        f->last_ms=clock_now(f,now_ms);return PK_FW_OK;
    }
    if(c->offset!=f->status.received || c->offset>f->begin.logical || c->size>f->begin.logical-c->offset) return PK_FW_SEQUENCE;
    pk_fw_result_t result;
    if(f->begin.target==PK_FW_TARGET_RP)
        result=rp_result(rp_self_flash_feed(&f->ram,c->offset,c->data,c->size));
    else result=f->ops.cc_feed?f->ops.cc_feed(f->ops.user,c->data,c->size):PK_FW_INVALID;
    if(result!=PK_FW_OK) return failure(f,result);
    pk_fw_identity_scan_update(&f->identity,c->data,c->size);
    f->stream_crc=cc13_bsl_crc32_update(f->stream_crc,c->data,c->size);
    f->last_offset=c->offset;f->last_size=c->size;memcpy(f->last_data,c->data,c->size);
    f->status.received+=(uint32_t)c->size;
    if(f->begin.target==PK_FW_TARGET_CC13 && f->ops.cc_progress)
        f->ops.cc_progress(f->ops.user,&f->status.received,&f->status.programmed);
    f->last_ms=clock_now(f,now_ms);f->status.stage=PK_FW_STAGE_RECEIVING;
    if(f->status.received==f->begin.logical) {
        if(!metadata_valid(f)) return failure(f,PK_FW_INVALID);
        if(f->begin.target==PK_FW_TARGET_RP) result=rp_result(rp_self_flash_verify(&f->ram));
        else if(cc13_bsl_crc32_final(f->stream_crc)!=f->begin.physical_crc) result=PK_FW_CRC;
        else result=f->ops.cc_validate?f->ops.cc_validate(f->ops.user):PK_FW_INVALID;
        if(result!=PK_FW_OK) return failure(f,result);
        f->status.stage=PK_FW_STAGE_READY;
    }
    return PK_FW_OK;
}
pk_fw_result_t fw_transfer_commit(fw_transfer_t *f,const pk_fw_command_t *c,uint32_t now_ms) {
    if(!command_matches(f,c)) return PK_FW_INVALID;
    if(f->frozen || f->execute_pending) return PK_FW_BUSY;
    if(!f->active || f->status.stage!=PK_FW_STAGE_READY) return PK_FW_SEQUENCE;
    if(!metadata_valid(f)) return failure(f,PK_FW_INVALID);
    if(f->begin.target==PK_FW_TARGET_RP) {
        const pk_fw_result_t valid=rp_result(rp_self_flash_verify(&f->ram));
        if(valid!=PK_FW_OK) return failure(f,valid);
    }
    f->frozen=true;f->last_ms=clock_now(f,now_ms);f->status.stage=PK_FW_STAGE_VERIFYING;
    if(f->begin.target==PK_FW_TARGET_RP) {
        if(!f->ops.rp_prepare || !f->ops.rp_execute) return failure(f,PK_FW_INVALID);
        const pk_fw_result_t result=rp_result(f->ops.rp_prepare(f->ops.user,&f->ram));
        if(result!=PK_FW_OK) return failure(f,result);
    }
    f->execute_pending=true;return PK_FW_OK;
}
pk_fw_result_t fw_transfer_execute_pending(fw_transfer_t *f) {
    if(!f->execute_pending || !f->frozen) return PK_FW_SEQUENCE;
    f->execute_pending=false;
    if(f->begin.target==PK_FW_TARGET_RP) {
        if(!metadata_valid(f)) return failure(f,PK_FW_INVALID);
        const pk_fw_result_t valid=rp_result(rp_self_flash_verify(&f->ram));
        if(valid!=PK_FW_OK) return failure(f,valid);
        f->status.stage=PK_FW_STAGE_PROGRAMMING;
        /* Real success reboots; a callback that returns cannot claim COMPLETE. */
        pk_fw_result_t result=rp_result(f->ops.rp_execute(f->ops.user,&f->ram));
        return failure(f,result==PK_FW_OK?PK_FW_IO:result);
    }
    f->status.stage=PK_FW_STAGE_PROGRAMMING;
    const pk_fw_result_t result=f->ops.cc_finish?f->ops.cc_finish(f->ops.user):PK_FW_INVALID;
    if(f->ops.cc_progress) f->ops.cc_progress(f->ops.user,&f->status.received,&f->status.programmed);
    if(result!=PK_FW_OK) return failure(f,result);
    f->status.stage=PK_FW_STAGE_VERIFYING;f->last_ms=clock_now(f,f->last_ms);f->awaiting_peer=true;
    return PK_FW_OK; /* Target flash CRC is proven; fresh running-version HELLO is still required. */
}
pk_fw_result_t fw_transfer_confirm_peer(fw_transfer_t *f,const pk_fw_version_t *version) {
    if(!f->awaiting_peer || f->begin.target!=PK_FW_TARGET_CC13) return PK_FW_SEQUENCE;
    if(!version || pk_fw_version_compare(version,&f->begin.firmware)) return failure(f,PK_FW_VERIFY);
    f->status.stage=PK_FW_STAGE_COMPLETE;f->status.result=PK_FW_OK;f->active=false;f->awaiting_peer=false;
    if(f->ops.quiesce) f->ops.quiesce(f->ops.user,false);
    return PK_FW_OK;
}
pk_fw_result_t fw_transfer_abort(fw_transfer_t *f,const pk_fw_command_t *c) {
    if(!command_matches(f,c)) return PK_FW_INVALID;
    if(f->frozen) return PK_FW_BUSY;
    if(!f->active) return PK_FW_SEQUENCE;
    release(f);f->status.stage=PK_FW_STAGE_ABORTED;f->status.result=PK_FW_ABORTED;return PK_FW_OK;
}
void fw_transfer_tick(fw_transfer_t *f,uint32_t now_ms) {
    if(!f->active) return;
    if(f->awaiting_peer) {
        if((uint32_t)(now_ms-f->last_ms)>=PK_FW_OPERATION_TIMEOUT_MS+PK_FW_CHUNK_TIMEOUT_MS) (void)failure(f,PK_FW_TIMEOUT);
        return;
    }
    if(f->frozen) return;
    const uint32_t timeout=PK_FW_OPERATION_TIMEOUT_MS; /* Retain reception across sender CHUNK retries. */
    if((uint32_t)(now_ms-f->last_ms)>=timeout) (void)failure(f,PK_FW_TIMEOUT);
}
