#include "rf_v5.h"
#include "gnss_front.h" /* Existing detection intervals, not V4.13 path policy. */
#include <string.h>
static uint8_t mode(const rf_v5_t *f,unsigned i) { return i?f->request.config.bias1090:f->request.config.bias_gnss; }
static uint16_t age(const rf_v5_inputs_t *in,unsigned i) {
    const uint32_t ms=in->now_ms-in->sample_ms[i];return (uint16_t)(ms>UINT16_MAX?UINT16_MAX:ms);
}
static bool fresh(const rf_v5_inputs_t *in,unsigned i) {
    const uint8_t bit=(uint8_t)(1u<<i);
    return (in->sample_valid_bits&bit) && !(in->full_scale_bits&bit) &&
        (uint32_t)(in->now_ms-in->sample_ms[i])<GNSS_FRONT_SAMPLE_STALE_MS;
}
static void latch(rf_v5_t *f,unsigned i,uint8_t reason) {
    f->state.latched_fault_bits|=(uint8_t)(1u<<i);f->fault_status[i]=reason;
    f->state.bias_en_bits&=(uint8_t)~(1u<<i);
}
void rf_v5_init(rf_v5_t *f,uint32_t boot,const rf_v5_policy_t *policy,uint32_t now_ms) {
    memset(f,0,sizeof(*f));f->state.boot=boot;f->state.generation=1;
    f->policy=*policy;f->startup_ms=now_ms;
}
void rf_v5_tick(rf_v5_t *f,const rf_v5_inputs_t *in) {
    rf_v5_state_t before=f->state;
    f->state.ready=(uint32_t)(in->now_ms-f->startup_ms)>=f->policy.startup_ms;
    f->state.raw_fault_bits=in->raw_fault_bits&3u;
    f->state.sample_valid_bits=0;f->state.full_scale_bits=in->full_scale_bits&3u;
    f->state.sample_age_gnss_ms=age(in,0);f->state.sample_age1090_ms=age(in,1);
    f->state.current_gnss_ua=in->current_ua[0];f->state.bus_gnss_mv=in->bus_mv[0];
    f->state.current1090_ua=in->current_ua[1];f->state.bus1090_mv=in->bus_mv[1];
    for(unsigned i=0;i<2;i++) {
        const uint8_t bit=(uint8_t)(1u<<i);
        if(fresh(in,i)) f->state.sample_valid_bits|=bit;
        if((in->raw_fault_bits|in->hardware_latched_bits)&bit)
            latch(f,i,RF_V5_STATUS_HW_FAULT);
    }
    if(f->request.operation && (uint32_t)(in->now_ms-f->lease_ms)>=RF_V5_LEASE_MS) f->expired=true;
    if(f->expired) {f->state.session=0;f->state.operation=0;}
    /* An expired lease keeps bias off until a new operation. Electrical faults stay latched. */
    f->state.source_bits=f->state.ready?f->request.config.source_bits:0;
    f->state.gain_bits=f->state.ready?f->request.config.gain_bits:0;
    uint8_t statuses[2];
    for(unsigned i=0;i<2;i++) {
        const uint8_t bit=(uint8_t)(1u<<i),m=mode(f,i);
        uint8_t status=RF_V5_STATUS_OFF;
        bool enable=false;
        if(!(f->state.source_bits&bit)) status=RF_V5_STATUS_OFF;
        else if(f->state.latched_fault_bits&bit) status=f->fault_status[i];
        else if(f->expired) status=RF_V5_STATUS_LINK_LOST;
        else if(m==RF_V5_BIAS_EXTERNAL) status=RF_V5_STATUS_EXTERNAL;
        else if(m==RF_V5_BIAS_OFF) status=RF_V5_STATUS_OFF;
        else if(f->suspended) { latch(f,i,RF_V5_STATUS_NO_SAMPLE);status=RF_V5_STATUS_NO_SAMPLE; }
        else if(!fresh(in,i)) { latch(f,i,RF_V5_STATUS_NO_SAMPLE);status=RF_V5_STATUS_NO_SAMPLE; }
        else {
            status=i?before.status1090:before.status_gnss;
            if(status==RF_V5_STATUS_OPEN && (uint32_t)(in->now_ms-f->open_ms[i])<GNSS_FRONT_REPROBE_MS) {
                /* Only healthy open AUTO paths may reprobe; no latch is cleared. */
            } else {
                if(!(before.bias_en_bits&bit)) {
                    f->classification_ms[i]=f->probe_ms[i]=in->now_ms;f->over_count[i]=f->low_count[i]=f->high_count[i]=0;
                    f->have_sample[i]=false;
                }
                status=RF_V5_STATUS_PROBING;enable=true;
                const uint32_t elapsed=in->now_ms-f->probe_ms[i];
                if(elapsed>=GNSS_FRONT_BLANK_MS && (!f->have_sample[i] || f->last_sample_ms[i]!=in->sample_ms[i])) {
                    f->have_sample[i]=true;f->last_sample_ms[i]=in->sample_ms[i];
                    const int32_t current=in->current_ua[i];
#if PK_J6_DIAG_30MS
                    unsigned previous_over=f->over_count[i];
#endif
                    f->over_count[i]=current>=0 && (uint32_t)current>=f->policy.overcurrent_ua[i]?f->over_count[i]+1:0;
                    f->high_count[i]=current>=(int32_t)GNSS_FRONT_ACTIVE_UA?f->high_count[i]+1:0;
                    f->low_count[i]=current<(int32_t)GNSS_FRONT_ACTIVE_UA?f->low_count[i]+1:0;
                    bool trip=f->over_count[i]>=2;
                    if(i==1) {
                        rf_v5_trip_sample_t sample={in->sample_ms[i],current,in->bus_mv[i]};
                        if(f->over_count[i]==1) f->j6_pending=sample;
#if PK_J6_DIAG_30MS
                        trip=f->over_count[i]>=2 && (uint32_t)(sample.ms-f->j6_pending.ms)>=30u;
                        if(previous_over && !f->over_count[i]) {
                            f->j6_relief[0]=f->j6_pending;
                            f->j6_relief[1]=sample;
                            f->j6_relief_count++;
                        }
#endif
                        if(trip) {
                            f->j6_trip[0]=f->j6_pending;
                            f->j6_trip[1]=sample;
                            f->j6_trip_count++;
                        }
                    }
                    if(trip) { latch(f,i,RF_V5_STATUS_OVERCURRENT);status=RF_V5_STATUS_OVERCURRENT;enable=false; }
                    else if(f->over_count[i]) { status=RF_V5_STATUS_PROBING;f->high_count[i]=f->low_count[i]=0; }
                    else if(m==RF_V5_BIAS_AUTO && f->low_count[i]>=3) { status=RF_V5_STATUS_OPEN;enable=false;f->open_ms[i]=in->now_ms; }
                    else if(m==RF_V5_BIAS_BOARD || f->high_count[i]>=3) status=RF_V5_STATUS_POWERED;
                } else if(before.bias_en_bits&bit && (i?before.status1090:before.status_gnss)==RF_V5_STATUS_POWERED)
                    status=RF_V5_STATUS_POWERED;
                /* Reclassification after POWERED needs its own deadline. Keep
                 * the original enable timestamp for startup blanking only. */
                if ((i?before.status1090:before.status_gnss)==RF_V5_STATUS_POWERED &&
                    status==RF_V5_STATUS_PROBING) f->classification_ms[i]=in->now_ms;
                if(enable && status==RF_V5_STATUS_PROBING &&
                   (uint32_t)(in->now_ms-f->classification_ms[i])>=GNSS_FRONT_PROBE_MS) {
                    latch(f,i,RF_V5_STATUS_NO_SAMPLE);status=RF_V5_STATUS_NO_SAMPLE;enable=false;
                }
            }
        }
        if(enable) f->state.bias_en_bits|=bit;else f->state.bias_en_bits&=(uint8_t)~bit;
        statuses[i]=status;
    }
    f->state.status_gnss=statuses[0];f->state.status1090=statuses[1];
    if(memcmp(&before,&f->state,sizeof(before))) { if(++f->state.generation==0) f->state.generation=1; }
}
bool rf_v5_request(rf_v5_t *f,const rf_v5_request_t *r,const rf_v5_inputs_t *in) {
    if(!rf_v5_request_valid(r) || r->boot!=f->state.boot) return false;
    rf_v5_tick(f,in); /* Late heartbeats cannot erase a deadline or fault. */
    if(r->session==f->request.session && r->operation==f->request.operation) {
        if(!rf_v5_config_equal(&r->config,&f->request.config) || r->recover_mask!=f->request.recover_mask) return false;
        f->lease_ms=in->now_ms;return true;
    }
    if(f->request.session && r->session==f->request.session &&
       (uint32_t)(r->operation-f->request.operation)>=UINT32_C(0x80000000)) return false;
    if(f->request.session && r->session!=f->request.session) {
        if(!f->expired || r->session==f->retired_session) return false;
    }
    for(unsigned i=0;i<2;i++) if(r->recover_mask&(1u<<i)) {
        if((in->raw_fault_bits&(1u<<i)) || !fresh(in,i) ||
           (in->current_ua[i]>=0 && (uint32_t)in->current_ua[i]>=f->policy.overcurrent_ua[i])) return false;
    }
    if(f->request.session && r->session!=f->request.session) f->retired_session=f->request.session;
    f->request=*r;f->lease_ms=in->now_ms;f->expired=false;f->suspended=false;
    f->state.session=r->session;f->state.operation=r->operation;
    f->state.latched_fault_bits&=(uint8_t)~r->recover_mask;
    f->recover_pending=r->recover_mask;
    f->state.bias_en_bits=0;
    f->state.status_gnss=f->state.status1090=RF_V5_STATUS_OFF;
    /* Hardware sticky bits can only be cleared by the corresponding apply;
     * the pure request recovery has already checked raw fault and fresh samples. */
    rf_v5_inputs_t recovered=*in;recovered.hardware_latched_bits&=(uint8_t)~r->recover_mask;
    rf_v5_tick(f,&recovered);return true;
}
void rf_v5_suspend(rf_v5_t *f,const rf_v5_inputs_t *in) {
    f->suspended=true;rf_v5_tick(f,in);
}
