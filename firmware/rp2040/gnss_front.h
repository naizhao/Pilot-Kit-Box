#pragma once
#include "gnss_front_protocol.h"
/* Engineering starting points, not antenna/vendor guarantees. Bench calibration
 * is required for the complete current-sense chain and antenna inrush. */
#define GNSS_FRONT_ACTIVE_UA 2500u
#define GNSS_FRONT_OVERCURRENT_UA 40000u
#define GNSS_FRONT_BLANK_MS 100u
#define GNSS_FRONT_PROBE_MS 500u
#define GNSS_FRONT_SAMPLE_STALE_MS 200u
#define GNSS_FRONT_LEASE_MS 3000u
#define GNSS_FRONT_REPROBE_MS 30000u

typedef struct {
    gnss_front_state_t state;
    uint32_t changed_ms, lease_ms, last_sample_ms;
    unsigned high_count, low_count, over_count, attempts;
    bool have_sample;
} gnss_front_t;
void gnss_front_init(gnss_front_t *f);
bool gnss_front_request(gnss_front_t *f,const gnss_front_request_t *r,uint32_t now_ms);
/* Exactly one fresh settled ADC conversion per tick; false never means zero load. */
void gnss_front_tick(gnss_front_t *f,uint32_t now_ms,bool valid,uint32_t current_ua);

/* Latch safe outputs before cooperative scheduling is suspended for diagnostics. */
void gnss_front_suspend(gnss_front_t *f,uint32_t now_ms);
