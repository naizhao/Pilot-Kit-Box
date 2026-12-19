/* P4 matching policy; no hardware inference from old protocol versions/tags. */
#pragma once
#include "gnss_front_protocol.h"
#include <string.h>
#define GNSS_CLIENT_EPOCH 1u
#define GNSS_CLIENT_READY 2u
#define GNSS_CLIENT_STALE_MS 2000u
typedef struct {
    bool capable, have_state, confirmed;
    gnss_front_request_t request;
    gnss_front_state_t state;
    uint32_t received_ms;
} gnss_front_client_t;
static inline bool gnss_client_begin(gnss_front_client_t *c,uint32_t session,uint8_t source,uint8_t mode) {
    if(!c->capable || !session || source>1 || mode>2) return false;
    uint32_t operation=c->request.operation+1;
    if(!operation) operation=1;
    c->request=(gnss_front_request_t){session,operation,source,mode};
    c->confirmed=false; c->have_state=false;
    return true;
}
static inline bool gnss_client_matches(const gnss_front_client_t *c,const gnss_front_state_t *s) {
    if(!gnss_state_valid(s) || !c->capable || !gnss_request_equal(&c->request,&s->request)) return false;
    /* Generation is monotonic within an operation, modulo 2^32. Retain this
     * floor after telemetry expires so a late old probe cannot revive samples. */
    if(gnss_request_equal(&c->state.request,&c->request) &&
       (uint32_t)(s->generation-c->state.generation)>0x7fffffffu) return false;
    return true;
}
static inline unsigned gnss_client_accept(gnss_front_client_t *c,const gnss_front_state_t *s,uint32_t now) {
    if(!gnss_client_matches(c,s)) return 0;
    bool changed=!c->have_state || c->state.generation!=s->generation;
    const bool internal=s->request.source==GNSS_SOURCE_INTERNAL;
    /* Internal CA-G01 requires amplification, never J2 bias/current evidence. */
    bool ready=s->actual_source==s->request.source && (internal
        ? (s->status==GNSS_FRONT_PASSIVE && !s->internal_bias && !s->bias && s->lna && !s->valid && !s->active_load)
        : (!s->internal_bias && ((s->status==GNSS_FRONT_ACTIVE && s->bias && !s->lna && s->valid) ||
            ((s->status==GNSS_FRONT_PASSIVE || s->status==GNSS_FRONT_OPEN_PASSIVE) && !s->bias && s->lna))));
    /* A RP reboot can reuse generation 1. Leaving a ready state still invalidates
     * all RF evidence, even if its new counter happens to match the old one. */
    if(c->confirmed && !ready) changed=true;
    unsigned result=changed?GNSS_CLIENT_EPOCH:0;
    if(ready && (!c->confirmed || changed)) result|=GNSS_CLIENT_READY;
    c->state=*s; c->have_state=true; c->confirmed=ready; c->received_ms=now;
    return result;
}
static inline bool gnss_client_expire(gnss_front_client_t *c,uint32_t now) {
    if(!c->have_state || (uint32_t)(now-c->received_ms)<GNSS_CLIENT_STALE_MS) return false;
    c->have_state=false; c->confirmed=false; return true;
}
