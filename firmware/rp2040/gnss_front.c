#include "gnss_front.h"
#include <string.h>
static void transition(gnss_front_t *f,gnss_front_status_t status,uint32_t now) {
    f->state.status=status; f->changed_ms=now;
    const bool internal=f->state.request.source==GNSS_SOURCE_INTERNAL;
    /* CA-G01 has no bias feed. Safe states retain the external/off position. */
    f->state.internal_bias=false;
    f->state.actual_source=internal && status==GNSS_FRONT_PASSIVE
        ? GNSS_SOURCE_INTERNAL : GNSS_SOURCE_EXTERNAL;
    f->state.bias=!internal && (status==GNSS_FRONT_PROBING || status==GNSS_FRONT_ACTIVE);
    f->state.lna=status==GNSS_FRONT_PASSIVE || status==GNSS_FRONT_OPEN_PASSIVE;
    f->state.valid=false; f->state.active_load=false; f->state.current_ua=0; f->state.sample_ms=0;
    f->have_sample=false;
    f->high_count=f->low_count=f->over_count=0;
    f->state.generation++;
    if(status==GNSS_FRONT_PROBING) f->attempts++;
}
void gnss_front_init(gnss_front_t *f) {
    memset(f,0,sizeof(*f));
    /* RF remains unconfirmed until an atomic operation arrives; bias off. */
}
bool gnss_front_request(gnss_front_t *f,const gnss_front_request_t *r,uint32_t now) {
    if(!gnss_request_valid(r)) return false;
    if(gnss_request_equal(&f->state.request,r)) {
        gnss_front_tick(f,now,false,0); /* Deadlines precede a late renewal. */
        f->lease_ms=now; /* repeated heartbeat never resets a fault or probe */
        return true;
    }
    /* Same operation id cannot be silently reused for a different action. */
    if(f->state.request.session==r->session && f->state.request.operation==r->operation) return false;
    f->state.request=*r; f->lease_ms=now; f->attempts=0;
    transition(f,r->source==GNSS_SOURCE_INTERNAL ? GNSS_FRONT_PASSIVE :
        (r->mode==GNSS_MODE_PASSIVE ? GNSS_FRONT_PASSIVE : GNSS_FRONT_PROBING),now);
    return true;
}
void gnss_front_tick(gnss_front_t *f,uint32_t now,bool valid,uint32_t ua) {
    if(!f->state.request.operation) return;
    /* Electrical/sampling faults remain latched even across link loss. */
    if(f->state.status==GNSS_FRONT_OVERCURRENT || f->state.status==GNSS_FRONT_NO_SAMPLE) return;
    if((uint32_t)(now-f->lease_ms)>=GNSS_FRONT_LEASE_MS) {
        if(f->state.status!=GNSS_FRONT_LINK_LOST) transition(f,GNSS_FRONT_LINK_LOST,now);
        return;
    }
    if(f->state.status==GNSS_FRONT_OPEN_PASSIVE) {
        /* Normal OPEN is not an electrical fault. Two short probes per minute
         * permit later insertion; each is bounded by PROBE_MS. Faults never retry. */
        if(f->state.request.mode==GNSS_MODE_AUTO && (uint32_t)(now-f->changed_ms)>=GNSS_FRONT_REPROBE_MS)
            transition(f,GNSS_FRONT_PROBING,now);
        return;
    }
    if(!f->state.bias) return;
    uint32_t age=(uint32_t)(now-f->changed_ms);
    if(age<GNSS_FRONT_BLANK_MS) return;
    /* A fresh conversion cannot retroactively cover a missed sampling interval. */
    if((f->have_sample && (uint32_t)(now-f->last_sample_ms)>=GNSS_FRONT_SAMPLE_STALE_MS) ||
       (f->state.status==GNSS_FRONT_PROBING && age>=GNSS_FRONT_PROBE_MS)) {
        transition(f,GNSS_FRONT_NO_SAMPLE,now); return;
    }
    if(valid) {
        f->state.current_ua=ua; f->state.sample_ms=now; f->state.valid=true;
        f->last_sample_ms=now; f->have_sample=true;
        f->over_count=ua>=GNSS_FRONT_OVERCURRENT_UA?(f->over_count<2?f->over_count+1:2):0;
        if(f->over_count>=2) { transition(f,GNSS_FRONT_OVERCURRENT,now); return; }
        /* Over-limit samples cannot simultaneously establish a healthy load. */
        if(ua>=GNSS_FRONT_OVERCURRENT_UA) { f->state.active_load=false; return; }
        f->high_count=ua>=GNSS_FRONT_ACTIVE_UA?(f->high_count<3?f->high_count+1:3):0;
        f->low_count=ua<GNSS_FRONT_ACTIVE_UA?(f->low_count<3?f->low_count+1:3):0;
        f->state.active_load=f->high_count>=3;
        if(f->low_count>=3 && f->state.request.mode==GNSS_MODE_AUTO) { transition(f,GNSS_FRONT_OPEN_PASSIVE,now); return; }
        if((f->high_count>=3 || f->state.request.mode==GNSS_MODE_ACTIVE) && f->state.status==GNSS_FRONT_PROBING) {
            /* Bias/path unchanged: retain the just-established valid measurement. */
            f->state.status=GNSS_FRONT_ACTIVE;
        }
    } else if(f->have_sample && (uint32_t)(now-f->last_sample_ms)>=GNSS_FRONT_SAMPLE_STALE_MS) {
        transition(f,GNSS_FRONT_NO_SAMPLE,now); return;
    }
    if(f->state.status==GNSS_FRONT_PROBING && age>=GNSS_FRONT_PROBE_MS)
        transition(f,GNSS_FRONT_NO_SAMPLE,now);
}

void gnss_front_suspend(gnss_front_t *f,uint32_t now) {
    if(f->state.status!=GNSS_FRONT_OVERCURRENT && f->state.status!=GNSS_FRONT_NO_SAMPLE)
        transition(f,GNSS_FRONT_NO_SAMPLE,now);
}
