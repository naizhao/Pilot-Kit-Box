/* P4 V5 RF request matching. Saved intent is never an execution confirmation. */
#pragma once
#include "rf_v5_protocol.h"
#include <string.h>

typedef struct {
    bool capable, have_request, have_state, confirmed, have_generation;
    uint32_t boot, cap_ms, received_ms, generation_floor;
    rf_v5_request_t request;
    rf_v5_state_t state;
    uint8_t bias_guard_bits,recover_pending_bits;
} rf_v5_client_t;

static inline void rf_v5_client_reset(rf_v5_client_t *c) {
    uint32_t operation=c->request.operation;
    uint32_t boot=c->boot,floor=c->generation_floor;
    bool have_generation=c->have_generation;
    uint8_t guard=c->bias_guard_bits;
    memset(c,0,sizeof(*c));c->request.operation=operation;
    c->boot=boot;c->generation_floor=floor;c->have_generation=have_generation;
    c->bias_guard_bits=guard;
}
static inline bool rf_v5_client_capability(rf_v5_client_t *c,const uint8_t *p,size_t n,uint32_t now) {
    uint32_t boot;
    if(!rf_v5_cap_decode(&boot,p,n)) return false;
    bool changed=!c->capable || c->boot!=boot;
    if(changed) {
        bool new_boot=c->boot!=boot;
        rf_v5_client_reset(c);c->capable=true;c->boot=boot;
        if(new_boot) {c->have_generation=false;c->generation_floor=0;}
    }
    c->cap_ms=now;return changed;
}
static inline bool rf_v5_client_begin(rf_v5_client_t *c,uint32_t session,
                                      const rf_v5_config_t *config,uint8_t recover_mask) {
    if(!c->capable || !session || !rf_v5_config_valid(config) || (recover_mask&~3u)) return false;
    uint32_t operation=c->request.operation+1;
    if(!operation) operation=1;
    c->request=(rf_v5_request_t){.boot=c->boot,.session=session,.operation=operation,
        .config=*config,.recover_mask=recover_mask};
    c->have_request=true;c->have_state=false;c->confirmed=false;
    /* Authorization belongs only to this exact boot/session/operation. */
    c->recover_pending_bits=recover_mask;
    memset(&c->state,0,sizeof c->state);return true;
}
static inline bool rf_v5_client_expire(rf_v5_client_t *c,uint32_t now) {
    if(c->capable && (uint32_t)(now-c->cap_ms)>=RF_V5_LEASE_MS) {
        rf_v5_client_reset(c);return true;
    }
    if(!c->have_state || (uint32_t)(now-c->received_ms)<RF_V5_LEASE_MS) return false;
    c->have_state=false;c->confirmed=false;return true;
}
static inline void rf_v5_client_observe_guard(rf_v5_client_t *c,const rf_v5_state_t *s,bool matching) {
    uint8_t fault=s->latched_fault_bits|s->raw_fault_bits;
    c->bias_guard_bits|=fault;
    c->recover_pending_bits&=(uint8_t)~fault;
    if(matching) {
        uint8_t recovered=c->recover_pending_bits&s->sample_valid_bits&
            (uint8_t)~(fault|s->full_scale_bits);
        c->bias_guard_bits&=(uint8_t)~recovered;
        c->recover_pending_bits&=(uint8_t)~recovered;
    }
}
static inline bool rf_v5_client_accept(rf_v5_client_t *c,const rf_v5_state_t *s,uint32_t now) {
    (void)rf_v5_client_expire(c,now);
    if(!c->capable || !rf_v5_state_valid(s) || s->boot!=c->boot) return false;
    const uint32_t delta=s->generation-c->generation_floor;
    if(c->have_generation && (delta>0x7fffffffu ||
       (!delta && !s->session && c->have_request))) return false;
    if(!s->session && !s->operation) {
        rf_v5_client_observe_guard(c,s,false);
        c->have_request=false;c->confirmed=false;c->have_state=true;
        c->generation_floor=s->generation;c->have_generation=true;
        c->state=*s;c->received_ms=now;return true;
    }
    if(!c->have_request || s->session!=c->request.session || s->operation!=c->request.operation) return false;
    rf_v5_client_observe_guard(c,s,!c->have_generation || delta!=0);
    c->generation_floor=s->generation;c->have_generation=true;
    c->state=*s;c->have_state=true;c->received_ms=now;
    /* Bias may be protected/locked OFF while source and gain are applied.
     * Its actual EN/status are reported independently, never forged as ON. */
    c->confirmed=s->ready && s->source_bits==c->request.config.source_bits &&
        s->gain_bits==c->request.config.gain_bits;
    return true;
}
