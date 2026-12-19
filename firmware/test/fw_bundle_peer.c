/* Test-only boundary: actual transfer controller + existing CC ROM flash model.
 * No physical GPIO, SSI or RP flash executor is called. */
#define main cc_safe_existing_model_test
#include "test_cc13_bsl_safe.c"
#undef main
#include "fw_bundle_peer.h"
#include "fw_transfer.h"
#include <setjmp.h>
static model_t device;
static cc13_safe_t safe;
static fw_transfer_t transfer;
static pk_fw_cap_t cap;
static bundle_reply_fn send_reply;
static bool drop_ack, bad_crc;
static unsigned duplicates, commits, begins;
static uint32_t clock_ms;
static uint8_t *rp_flash;
static size_t rp_flash_len;
static jmp_buf reboot;
void rp_self_flash_test_prepare(void) {}
static pk_fw_result_t mapped(cc13_bsl_result_t r) {return r==CC13_BSL_OK?PK_FW_OK:r==CC13_BSL_ERR_CRC?PK_FW_CRC:PK_FW_IO;}
static pk_fw_result_t cc_begin(void *u,const pk_fw_begin_t *b) {
    (void)u;const cc13_ccfg_expect_t expected={0xc5,0xc5,13,1};
    const cc13_safe_ops_t ops={&device,connect,bank,download,program,crc,sector,reset,release,hold};
    return mapped(cc13_safe_begin(&safe,&ops,b->logical,b->physical_crc,b->expected_ccfg_crc,&expected));
}
static pk_fw_result_t cc_feed(void *u,const uint8_t *p,size_t n) {(void)u;return mapped(cc13_safe_feed(&safe,p,n));}
static pk_fw_result_t cc_validate(void *u) {(void)u;return mapped(cc13_safe_validate(&safe));}
static pk_fw_result_t cc_finish(void *u) {(void)u;return mapped(cc13_safe_finish(&safe));}
static void cc_abort(void *u) {(void)u;cc13_safe_abort(&safe);}
static void cc_progress(void *u,uint32_t *r,uint32_t *p) {(void)u;*r=safe.received;*p=safe.programmed;}
static rp_self_flash_status_t rp_prepare(void *u,const rp_self_flash_t *f) {(void)u;return rp_self_flash_prepare_execution(f);}
static rp_self_flash_status_t rp_execute(void *u,rp_self_flash_t *f) {
    (void)u;assert(rp_self_flash_verify(f)==RP_SELF_FLASH_OK);
    rp_flash_len=f->plan.program_len;rp_flash=malloc(rp_flash_len);assert(rp_flash);
    memcpy(rp_flash,f->buffer,rp_flash_len);assert(cc13_bsl_crc32(rp_flash,rp_flash_len)==f->plan.crc32);
    /* A modeled reboot escapes rather than returning fake success to old XIP. */
    cap.boot++;cap.rp=transfer.begin.firmware;longjmp(reboot,1);
}
void bundle_peer_init(bundle_reply_fn reply) {
    if(transfer.ram.buffer)rp_self_flash_dispose(&transfer.ram);
    free(rp_flash);rp_flash=NULL;rp_flash_len=0;
    memset(&device,0,sizeof device);memset(&safe,0,sizeof safe);
    drop_ack=bad_crc=false;duplicates=commits=begins=clock_ms=0;send_reply=reply;
    const fw_transfer_ops_t ops={.cc_begin=cc_begin,.cc_feed=cc_feed,.cc_validate=cc_validate,
        .cc_finish=cc_finish,.cc_abort=cc_abort,.cc_progress=cc_progress,.rp_prepare=rp_prepare,.rp_execute=rp_execute};
    fw_transfer_init(&transfer,42,2u*1024u*1024u,220000,&ops);
    cap=(pk_fw_cap_t){.boot=42,.rp={0,1,0,0},.cc13={0,2,0,0},.known_bits=3,.rp_max_logical=219648,.chunk_max=128,.caps=3};
}
void bundle_peer_cap(void) {uint8_t p[PK_FW_CAP_LEN];assert(pk_fw_cap_encode(p,sizeof p,&cap));send_reply(ADSB_LINK_MSG_FW_CAP,p,sizeof p);}
static void status(uint8_t type) {uint8_t p[PK_FW_STATUS_LEN];assert(pk_fw_status_encode(p,sizeof p,&transfer.status));send_reply(type,p,sizeof p);}
bool bundle_peer_send(uint8_t type,const uint8_t *p,size_t n) {
    pk_fw_result_t result=PK_FW_INVALID;
    if(type==ADSB_LINK_MSG_FW_BEGIN) {
        pk_fw_begin_t b;assert(pk_fw_begin_decode(&b,p,n));begins++;
        if(bad_crc)b.physical_crc^=1;
        result=fw_transfer_begin(&transfer,&b,clock_ms);
    } else if(type==ADSB_LINK_MSG_FW_CHUNK) {
        pk_fw_chunk_t c;assert(pk_fw_chunk_decode(&c,p,n));
        const uint32_t before=transfer.status.received;const unsigned writes=device.program_calls;
        result=fw_transfer_chunk(&transfer,&c,clock_ms);
        if(result==PK_FW_OK&&transfer.status.received==before) {duplicates++;assert(writes==device.program_calls);}
        if(result==PK_FW_OK&&transfer.status.stage==PK_FW_STAGE_READY&&c.boot==cap.boot&&transfer.begin.target==2) {
            assert(safe.received==CC13_SAFE_IMAGE_BYTES&&safe.programmed==CC13_CCFG_BASE);
            assert(!device.ccfg_program_calls&&!device.resets);
        }
        if(drop_ack&&result==PK_FW_OK) {drop_ack=false;return true;}
    } else if(type==ADSB_LINK_MSG_FW_COMMIT) {
        pk_fw_command_t c;assert(pk_fw_command_decode(&c,p,n));commits++;
        result=fw_transfer_commit(&transfer,&c,clock_ms);assert(result==PK_FW_OK);
        status(ADSB_LINK_MSG_FW_ACK);
        if(transfer.begin.target==1) {
            if(!setjmp(reboot)) (void)fw_transfer_execute_pending(&transfer);
            assert(rp_flash);bundle_peer_cap();return true;
        }
        assert(fw_transfer_execute_pending(&transfer)==PK_FW_OK);
        assert(transfer.awaiting_peer&&device.resets==1&&device.releases==1);
        cap.cc13=transfer.begin.firmware;
        /* New HELLO is modeled here; real SPI-generation gating has its own dispatcher test. */
        assert(fw_transfer_confirm_peer(&transfer,&cap.cc13)==PK_FW_OK);
        status(ADSB_LINK_MSG_FW_STATUS);return true;
    } else if(type==ADSB_LINK_MSG_FW_ABORT) {
        pk_fw_command_t c;assert(pk_fw_command_decode(&c,p,n));result=fw_transfer_abort(&transfer,&c);
    } else return false;
    if(result!=PK_FW_OK) {transfer.status.result=result;transfer.status.stage=PK_FW_STAGE_ERROR;}
    status(ADSB_LINK_MSG_FW_ACK);return true;
}
void bundle_peer_drop_chunk_ack(void) {drop_ack=true;}
void bundle_peer_corrupt_crc(void) {bad_crc=true;}
void bundle_peer_assert_image(uint8_t target,const uint8_t *data,size_t n) {
    if(target==1) {assert(rp_flash_len>=n&&!memcmp(rp_flash,data,n));for(size_t i=n;i<rp_flash_len;i++)assert(rp_flash[i]==255);}
    else {assert(n==sizeof device.flash&&!memcmp(device.flash,data,n));assert(device.ccfg_program_calls&&device.crc_calls==2);}
}
unsigned bundle_peer_duplicate_chunks(void) {return duplicates;}
unsigned bundle_peer_commits(void) {return commits;}
unsigned bundle_peer_begins(void) {return begins;}

void bundle_peer_tick(uint32_t now_ms) {clock_ms=now_ms;fw_transfer_tick(&transfer,clock_ms);}
