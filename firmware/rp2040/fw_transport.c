/* RP UART upgrade/service adapter. Physical execution is reachable only after
 * the same transfer controller used by host tests freezes a validated image. */
#include "fw_transport.h"
#include "fw_transfer.h"
#include "fw_build_identity.h"
#include "p4_link.h"
#include "rf_safety.h"
#include "cc13_bsl.h"
#include "board_pins.h"
#include "pico/stdlib.h"
#include <string.h>
#ifndef FW_TRANSPORT_HOST_TEST
#include "pico/bootrom.h"
#include "cjtag.h"
#else
extern uint32_t fw_transport_test_ram_budget(void);
extern rp_self_flash_status_t fw_transport_test_execute(rp_self_flash_t *);
extern void fw_transport_test_bootrom(void);
extern void fw_transport_test_debug_release(void);
#endif
static fw_transfer_t s_transfer;
static pk_fw_cap_t s_cap;
static pk_fw_service_request_t s_service_request;
static pk_fw_service_state_t s_service_state;
static uint32_t s_cap_ms,s_peer_generation,s_peer_floor;
static uint8_t s_last_status[PK_FW_STATUS_LEN];
static bool s_started,s_status_reported,s_wait_new_peer,s_rp_quiesced,s_debug_released;
static uint32_t now_ms(void *user) {(void)user;return (uint32_t)(time_us_64()/1000u);}
static void status_send(uint8_t type,bool force) {
    uint8_t p[PK_FW_STATUS_LEN];
    if(!pk_fw_status_encode(p,sizeof p,&s_transfer.status)) return;
    if(force || !s_status_reported || memcmp(p,s_last_status,sizeof p)) {
        p4_link_tx_message(type,p,sizeof p);memcpy(s_last_status,p,sizeof p);s_status_reported=true;
    }
}
static void cap_send(void) {
    uint8_t p[PK_FW_CAP_LEN];const size_t n=pk_fw_cap_encode(p,sizeof p,&s_cap);
    if(n) p4_link_tx_message(ADSB_LINK_MSG_FW_CAP,p,n);
    s_cap_ms=now_ms(NULL);
}
static pk_fw_result_t cc_result(cc13_bsl_result_t r) {
    switch(r) {
    case CC13_BSL_OK:return PK_FW_OK;
    case CC13_BSL_ERR_CRC:return PK_FW_CRC;
    case CC13_BSL_ERR_CCFG:return PK_FW_CCFG;
    case CC13_BSL_ERR_SIZE:return PK_FW_INVALID;
    case CC13_BSL_ERR_STATE:return PK_FW_BUSY;
    default:return PK_FW_IO;
    }
}
static void quiesce(void *user,bool on) {
    (void)user;p4_link_gnss_debug_hold(on || s_rp_quiesced || s_debug_released);
}
static void cc_progress_event(void *user,cc13_safe_io_phase_t phase) {
    (void)user;
    if(!s_transfer.active || s_transfer.begin.target!=PK_FW_TARGET_CC13) return;
    bool recovery;
    cc13_bsl_safe_progress(&s_transfer.status.received,&s_transfer.status.programmed,&recovery);
    (void)recovery;
    s_transfer.status.stage=phase==CC13_SAFE_IO_ERASING?PK_FW_STAGE_ERASING:
        phase==CC13_SAFE_IO_VERIFYING?PK_FW_STAGE_VERIFYING:PK_FW_STAGE_PROGRAMMING;
    status_send(ADSB_LINK_MSG_FW_STATUS,false); /* Only real phase/count changes. */
}
static pk_fw_result_t cc_begin(void *user,const pk_fw_begin_t *b) {
    (void)user;
    if(s_rp_quiesced || s_debug_released) return PK_FW_BUSY;
    s_wait_new_peer=true;s_peer_floor=s_peer_generation;s_cap.known_bits&=(uint8_t)~2u;
    memset(&s_cap.cc13,0,sizeof s_cap.cc13);
    const cc13_ccfg_expect_t expect={(uint8_t)(b->expected_bl>>24),(uint8_t)b->expected_bl,
        (uint8_t)(b->expected_bl>>8),(uint8_t)((b->expected_bl>>16)&1u)};
    return cc_result(cc13_bsl_begin_safe(b->logical,b->physical_crc,b->expected_ccfg_crc,&expect));
}
static pk_fw_result_t cc_feed(void *user,const uint8_t *p,size_t n) {(void)user;return cc_result(cc13_bsl_feed(p,n));}
static pk_fw_result_t cc_validate(void *user) {(void)user;return cc_result(cc13_bsl_validate_safe());}
static pk_fw_result_t cc_finish(void *user) {(void)user;return cc_result(cc13_bsl_finish_safe());}
static void cc_abort(void *user) {(void)user;cc13_bsl_abort();}
static void cc_progress(void *user,uint32_t *received,uint32_t *programmed) {
    (void)user;bool recovery;cc13_bsl_safe_progress(received,programmed,&recovery);
}
static rp_self_flash_status_t rp_prepare(void *user,const rp_self_flash_t *f) {
    (void)user;quiesce(NULL,true);
    const rp_self_flash_status_t r=rp_self_flash_prepare_execution(f);
    if(r==RP_SELF_FLASH_OK) s_rp_quiesced=true;
    return r;
}
/* The ELF gate permits this single prevalidated execution caller only. */
static rp_self_flash_status_t __attribute__((noinline)) fw_rp_execute(void *user,rp_self_flash_t *f) {
    (void)user;p4_link_tx_flush();
#ifdef FW_TRANSPORT_HOST_TEST
    return fw_transport_test_execute(f);
#else
    return rp_self_flash_execute(f);
#endif
}
static void service_send(void) {
    uint8_t p[PK_FW_SERVICE_STATE_LEN];const size_t n=pk_fw_service_state_encode(p,sizeof p,&s_service_state);
    if(n) p4_link_tx_message(ADSB_LINK_MSG_SERVICE_STATE,p,n);
}
static bool busy(void *user) {
    (void)user;return s_transfer.active || s_transfer.execute_pending || s_rp_quiesced || s_debug_released;
}
static void service_dispatch(const pk_fw_service_request_t *r) {
    if(r->boot!=s_cap.boot) {p4_link_send_error(2);return;}
    if(r->request==s_service_request.request && s_service_request.request) {
        if(r->action!=s_service_request.action) {p4_link_send_error(2);return;}
        service_send();return;
    }
    if(r->action!=PK_FW_SERVICE_QUERY && (s_transfer.active || s_transfer.execute_pending ||
       (cc13_bsl_active() && r->action!=PK_FW_SERVICE_RELEASE_DEBUG))) {p4_link_send_error(3);return;}
    s_service_request=*r;s_service_state=(pk_fw_service_state_t){r->boot,r->request,r->action,PK_FW_OK,PK_FW_SERVICE_ACCEPTED};
    if(r->action==PK_FW_SERVICE_QUERY) {
        s_service_state.state=PK_FW_SERVICE_COMPLETE;service_send();cap_send();return;
    }
    quiesce(NULL,true);service_send();p4_link_tx_flush();
    if(r->action==PK_FW_SERVICE_ENTER_BOOTROM) {
        s_rp_quiesced=true;
#ifdef FW_TRANSPORT_HOST_TEST
        fw_transport_test_bootrom();
#else
        reset_usb_boot(0,0);
#endif
        /* A returning fake cannot claim it entered a different ROM boot. */
        s_service_state.state=PK_FW_SERVICE_ERROR;s_service_state.result=PK_FW_IO;service_send();
    } else if(r->action==PK_FW_SERVICE_RELEASE_DEBUG) {
        if(!s_debug_released) {
#ifdef FW_TRANSPORT_HOST_TEST
            fw_transport_test_debug_release();
#else
            cjtag_release_bus();
#endif
        }
        s_debug_released=true;s_cap.known_bits&=(uint8_t)~2u;memset(&s_cap.cc13,0,sizeof s_cap.cc13);
        s_service_state.state=PK_FW_SERVICE_COMPLETE;service_send();
    }
}
static void on_message(void *user,const adsb_link_msg_t *m) {
    (void)user;fw_transport_poll();
    const uint32_t now=now_ms(NULL);pk_fw_result_t r;
    switch(m->type) {
    case ADSB_LINK_MSG_FW_BEGIN: {
        pk_fw_begin_t b;if(!pk_fw_begin_decode(&b,m->payload,m->payload_len)) {p4_link_send_error(2);return;}
        if(b.boot!=s_cap.boot) {p4_link_send_error(2);return;}
        if(s_debug_released || (s_rp_quiesced && b.target!=PK_FW_TARGET_RP) ||
           (cc13_bsl_active() && b.target==PK_FW_TARGET_RP)) {p4_link_send_error(3);return;}
        r=fw_transfer_begin(&s_transfer,&b,now);
        if(r!=PK_FW_OK && (s_transfer.status.transfer!=b.transfer || s_transfer.status.stage!=PK_FW_STAGE_ERROR || s_transfer.status.result!=(uint8_t)r)) {p4_link_send_error(3);return;}
        status_send(ADSB_LINK_MSG_FW_ACK,true);return;
    }
    case ADSB_LINK_MSG_FW_CHUNK: {
        pk_fw_chunk_t c;if(!pk_fw_chunk_decode(&c,m->payload,m->payload_len)) {p4_link_send_error(2);return;}
        r=fw_transfer_chunk(&s_transfer,&c,now);
        if(r!=PK_FW_OK && (c.boot!=s_cap.boot || c.transfer!=s_transfer.status.transfer || r==PK_FW_SEQUENCE || r==PK_FW_BUSY)) {p4_link_send_error(3);return;}
        status_send(ADSB_LINK_MSG_FW_ACK,true);return;
    }
    case ADSB_LINK_MSG_FW_COMMIT:
    case ADSB_LINK_MSG_FW_ABORT:
    case ADSB_LINK_MSG_FW_STATUS_REQ: {
        pk_fw_command_t c;if(!pk_fw_command_decode(&c,m->payload,m->payload_len)) {p4_link_send_error(2);return;}
        if(c.boot!=s_cap.boot || c.transfer!=s_transfer.status.transfer) {p4_link_send_error(3);return;}
        if(m->type==ADSB_LINK_MSG_FW_STATUS_REQ) {status_send(ADSB_LINK_MSG_FW_STATUS,true);return;}
        if((m->type==ADSB_LINK_MSG_FW_COMMIT && s_transfer.frozen) ||
           (m->type==ADSB_LINK_MSG_FW_ABORT && s_transfer.status.stage==PK_FW_STAGE_ABORTED)) {
            status_send(ADSB_LINK_MSG_FW_ACK,true);return; /* Cached result, never repeat destructive work. */
        }
        if(m->type==ADSB_LINK_MSG_FW_ABORT) r=fw_transfer_abort(&s_transfer,&c);
        else r=fw_transfer_commit(&s_transfer,&c,now);
        if(r!=PK_FW_OK) {p4_link_send_error(3);return;}
        status_send(ADSB_LINK_MSG_FW_ACK,true);
        if(m->type==ADSB_LINK_MSG_FW_COMMIT) {
            p4_link_tx_flush();(void)fw_transfer_execute_pending(&s_transfer);
            status_send(ADSB_LINK_MSG_FW_STATUS,true);
        }
        return;
    }
    case ADSB_LINK_MSG_SERVICE_REQ: {
        pk_fw_service_request_t request;
        if(!pk_fw_service_request_decode(&request,m->payload,m->payload_len)) {p4_link_send_error(2);return;}
        service_dispatch(&request);return;
    }
    default:p4_link_send_error(2);return;
    }
}
static void poll_callback(void *user) {(void)user;fw_transport_poll();}
bool fw_transport_start(void) {
    rf_v5_state_t rf;p4_link_rf_v5_status_get(&rf);
    if(!rf.boot || (s_started && rf.boot==s_cap.boot)) return false;
#ifdef FW_TRANSPORT_HOST_TEST
    const uint32_t budget=fw_transport_test_ram_budget(),flash_capacity=2u*1024u*1024u;
#else
    extern char __HeapLimit,__bss_end__;
    const uintptr_t end=(uintptr_t)&__HeapLimit,start=(uintptr_t)&__bss_end__;
    if(end<=start || end-start>UINT32_MAX) return false;
    const uint32_t budget=(uint32_t)(end-start),flash_capacity=PICO_FLASH_SIZE_BYTES;
#endif
    const fw_transfer_ops_t ops={NULL,now_ms,quiesce,cc_begin,cc_feed,cc_validate,cc_finish,cc_abort,cc_progress,rp_prepare,fw_rp_execute};
    fw_transfer_init(&s_transfer,rf.boot,flash_capacity,budget,&ops);
    s_cap=(pk_fw_cap_t){.boot=rf.boot,.rp={PK_RP_FW_MAJOR,PK_RP_FW_MINOR,PK_RP_FW_PATCH,PK_FW_BUILD_NUMBER},
        .known_bits=1,.chunk_max=PK_FW_CHUNK_MAX,.caps=PK_FW_CAP_CC_SAFE|PK_FW_CAP_BOOTROM|PK_FW_CAP_DEBUG_RELEASE};
    if(budget>255u) s_cap.rp_max_logical=((budget-255u)/256u)*256u;
    if(s_cap.rp_max_logical>flash_capacity) s_cap.rp_max_logical=flash_capacity;
    if(s_cap.rp_max_logical>=264u) s_cap.caps|=PK_FW_CAP_RP_SELF;
    memset(&s_service_request,0,sizeof s_service_request);memset(&s_service_state,0,sizeof s_service_state);
    s_rp_quiesced=s_debug_released=s_wait_new_peer=s_status_reported=false;s_peer_generation=s_peer_floor=0;
    cc13_bsl_safe_set_progress(cc_progress_event,NULL);
    p4_link_register_fw_service(on_message,poll_callback,busy,NULL);s_started=true;cap_send();return true;
}
void fw_transport_poll(void) {
    if(!s_started) return;
    fw_transfer_tick(&s_transfer,now_ms(NULL));
    if(s_transfer.status.transfer) status_send(ADSB_LINK_MSG_FW_STATUS,false);
    if((uint32_t)(now_ms(NULL)-s_cap_ms)>=1000u) cap_send();
}
void fw_transport_peer(const rp_cc13xx_hello_t *hello,bool linked,uint32_t generation) {
    if(!s_started) return;
    s_peer_generation=generation;
    if(!linked || !hello || s_debug_released || cc13_bsl_active()) {
        s_cap.known_bits&=(uint8_t)~2u;memset(&s_cap.cc13,0,sizeof s_cap.cc13);return;
    }
    if(s_wait_new_peer) {
        const uint32_t diff=generation-s_peer_floor;
        if(!generation || !diff || diff>=UINT32_C(0x80000000)) return;
        s_wait_new_peer=false;
    }
    if(!hello->has_build) {s_cap.known_bits&=(uint8_t)~2u;memset(&s_cap.cc13,0,sizeof s_cap.cc13);return;}
    s_cap.cc13=(pk_fw_version_t){hello->fw_ver_major,hello->fw_ver_minor,hello->fw_ver_patch,hello->fw_build};s_cap.known_bits|=2u;
    if(s_transfer.awaiting_peer) {(void)fw_transfer_confirm_peer(&s_transfer,&s_cap.cc13);status_send(ADSB_LINK_MSG_FW_STATUS,true);}
}
