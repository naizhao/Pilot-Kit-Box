/* V4.13 capability-gated GNSS control. All multibyte fields are little endian.
 * Electrical thresholds belong to the RP policy, not this wire contract. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#define ADSB_LINK_MSG_GNSS_FRONT_REQ   0x22
#define ADSB_LINK_MSG_GNSS_FRONT_STATE 0x23
#define ADSB_LINK_MSG_GNSS_FRONT_CAP   0x24
/* Protocol 2 / hardware 1 described the J8 active-antenna prototype.
 * CA-G01 changes the physical internal-path contract: do not cross-confirm it. */
#define GNSS_FRONT_PROTOCOL 3u
#define GNSS_FRONT_HW_V413 2u
#define GNSS_FRONT_CAP_LEN 6u /* protocol, hardware, RP boot cookie u32le */
#define GNSS_FRONT_REQ_LEN 10u
#define GNSS_FRONT_STATE_LEN 24u
#define GNSS_SOURCE_EXTERNAL 0u
#define GNSS_SOURCE_INTERNAL 1u
#define GNSS_MODE_AUTO 0u
#define GNSS_MODE_ACTIVE 1u
#define GNSS_MODE_PASSIVE 2u

typedef enum {
    GNSS_FRONT_IDLE, GNSS_FRONT_PROBING, GNSS_FRONT_ACTIVE,
    GNSS_FRONT_PASSIVE, GNSS_FRONT_OPEN_PASSIVE, GNSS_FRONT_OVERCURRENT,
    GNSS_FRONT_NO_SAMPLE, GNSS_FRONT_LINK_LOST
} gnss_front_status_t;
typedef struct {
    uint32_t session, operation;
    uint8_t source, mode;
} gnss_front_request_t;
typedef struct {
    gnss_front_request_t request;
    uint32_t generation, sample_ms, current_ua;
    gnss_front_status_t status;
    bool bias, lna, valid, active_load, internal_bias;
    uint8_t actual_source; /* physical selection, independent of request intent */
} gnss_front_state_t;
static inline uint32_t gnss_read32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1]<<8) | ((uint32_t)p[2]<<16) | ((uint32_t)p[3]<<24);
}
static inline void gnss_write32(uint8_t *p, uint32_t v) {
    for(unsigned i=0;i<4;i++) p[i]=(uint8_t)(v>>(8*i));
}
static inline bool gnss_request_valid(const gnss_front_request_t *r) {
    return r && r->session && r->operation && r->source<=GNSS_SOURCE_INTERNAL && r->mode<=GNSS_MODE_PASSIVE;
}
static inline bool gnss_request_equal(const gnss_front_request_t *a,const gnss_front_request_t *b) {
    return a->session==b->session && a->operation==b->operation && a->source==b->source && a->mode==b->mode;
}
static inline bool gnss_request_decode(gnss_front_request_t *r,const uint8_t *p,size_t n) {
    if(!r || !p || n!=GNSS_FRONT_REQ_LEN) return false;
    gnss_front_request_t x={gnss_read32(p),gnss_read32(p+4),p[8],p[9]};
    if(!gnss_request_valid(&x)) return false;
    *r=x; return true;
}
static inline void gnss_request_encode(uint8_t p[GNSS_FRONT_REQ_LEN],const gnss_front_request_t *r) {
    gnss_write32(p,r->session); gnss_write32(p+4,r->operation); p[8]=r->source; p[9]=r->mode;
}
static inline void gnss_state_encode(uint8_t p[GNSS_FRONT_STATE_LEN],const gnss_front_state_t *s) {
    gnss_request_encode(p,&s->request);
    p[10]=(uint8_t)s->status; p[11]=(s->bias?1:0)|(s->lna?2:0)|(s->valid?4:0)|(s->active_load?8:0)|
        (s->internal_bias?16:0)|(s->actual_source==GNSS_SOURCE_INTERNAL?32:0);
    gnss_write32(p+12,s->generation); gnss_write32(p+16,s->sample_ms); gnss_write32(p+20,s->current_ua);
}
/* Validate the physical contract, not just enum ranges. A contradictory report
 * must not replace a previously confirmed state or manufacture load evidence. */
static inline bool gnss_state_valid(const gnss_front_state_t *s) {
    if(!s || s->request.source>GNSS_SOURCE_INTERNAL || s->request.mode>GNSS_MODE_PASSIVE ||
       s->actual_source>GNSS_SOURCE_INTERNAL || (unsigned)s->status>GNSS_FRONT_LINK_LOST) return false;
    if(s->internal_bias || (s->active_load && !s->valid)) return false;
    if(s->actual_source==GNSS_SOURCE_INTERNAL)
        return s->request.source==GNSS_SOURCE_INTERNAL && s->status==GNSS_FRONT_PASSIVE &&
            !s->bias && s->lna && !s->valid && !s->active_load &&
            !s->current_ua && !s->sample_ms;
    if(s->actual_source!=GNSS_SOURCE_EXTERNAL || s->internal_bias) return false;
    switch(s->status) {
    case GNSS_FRONT_PROBING:
    case GNSS_FRONT_ACTIVE:
        return s->request.source==GNSS_SOURCE_EXTERNAL && s->bias && !s->lna &&
            (s->status!=GNSS_FRONT_ACTIVE || s->valid);
    case GNSS_FRONT_PASSIVE:
    case GNSS_FRONT_OPEN_PASSIVE:
        return s->request.source==GNSS_SOURCE_EXTERNAL && !s->bias && s->lna && !s->valid;
    default:
        return !s->bias && !s->lna && !s->valid;
    }
}
static inline bool gnss_state_decode(gnss_front_state_t *s,const uint8_t *p,size_t n) {
    if(!s || !p || n!=GNSS_FRONT_STATE_LEN || p[8]>1 || p[9]>2 || p[10]>GNSS_FRONT_LINK_LOST || (p[11]&~63u)) return false;
    gnss_front_state_t x={.request={gnss_read32(p),gnss_read32(p+4),p[8],p[9]},
        .generation=gnss_read32(p+12),.sample_ms=gnss_read32(p+16),.current_ua=gnss_read32(p+20),
        .status=(gnss_front_status_t)p[10],.bias=(p[11]&1)!=0,.lna=(p[11]&2)!=0,.valid=(p[11]&4)!=0,.active_load=(p[11]&8)!=0,
        .internal_bias=(p[11]&16)!=0,.actual_source=(p[11]&32)?GNSS_SOURCE_INTERNAL:GNSS_SOURCE_EXTERNAL};
    if(!gnss_state_valid(&x)) return false;
    *s=x; return true;
}
