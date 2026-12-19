#pragma once
#include "rf_v5_protocol.h"
typedef struct { uint32_t startup_ms,overcurrent_ua[2]; /* GNSS, 1090 */ } rf_v5_policy_t;
typedef struct {
    uint32_t now_ms,sample_ms[2];
    uint8_t raw_fault_bits,hardware_latched_bits,sample_valid_bits,full_scale_bits;
    int32_t current_ua[2],bus_mv[2];
} rf_v5_inputs_t;
typedef struct { uint32_t ms; int32_t ua,mv; } rf_v5_trip_sample_t;
typedef struct {
    rf_v5_trip_sample_t j6_pending,j6_trip[2];
    uint32_t j6_trip_count;
#if PK_J6_DIAG_30MS
    rf_v5_trip_sample_t j6_relief[2];
    uint32_t j6_relief_count;
#endif
    rf_v5_state_t state;
    rf_v5_request_t request;
    rf_v5_policy_t policy;
    uint32_t retired_session,startup_ms,lease_ms,probe_ms[2],classification_ms[2],open_ms[2],last_sample_ms[2];
    unsigned over_count[2],low_count[2],high_count[2];
    uint8_t fault_status[2],recover_pending;
    bool have_sample[2],expired,suspended;
} rf_v5_t;
void rf_v5_init(rf_v5_t *f,uint32_t boot,const rf_v5_policy_t *policy,uint32_t now_ms);
bool rf_v5_request(rf_v5_t *f,const rf_v5_request_t *r,const rf_v5_inputs_t *in);
void rf_v5_tick(rf_v5_t *f,const rf_v5_inputs_t *in);
void rf_v5_suspend(rf_v5_t *f,const rf_v5_inputs_t *in);
