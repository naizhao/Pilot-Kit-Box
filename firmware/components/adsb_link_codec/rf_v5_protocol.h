/* V5.3 direct-RP RF control. Independent of the frozen V4.13 frontends.
 * Fixed-width little-endian payloads; never serialize C struct padding. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ADSB_LINK_MSG_RF_V5_CAP   0x28
#define ADSB_LINK_MSG_RF_V5_REQ   0x29
#define ADSB_LINK_MSG_RF_V5_STATE 0x2a
#define RF_V5_PROTOCOL 1u
#define RF_V5_HARDWARE 5u
#define RF_V5_CAP_LEN 6u
#define RF_V5_REQ_LEN 17u
#define RF_V5_STATE_LEN 46u
#define RF_V5_LEASE_MS 3000u
#define RF_V5_GNSS_BIT 1u
#define RF_V5_1090_BIT 2u
#define RF_V5_978_BIT 4u

typedef enum {
    RF_V5_BIAS_OFF=0, RF_V5_BIAS_AUTO=1,
    RF_V5_BIAS_BOARD=2, RF_V5_BIAS_EXTERNAL=3
} rf_v5_bias_mode_t;
typedef enum {
    RF_V5_STATUS_OFF=0, RF_V5_STATUS_PROBING=1, RF_V5_STATUS_POWERED=2,
    RF_V5_STATUS_OPEN=3, RF_V5_STATUS_HW_FAULT=4, RF_V5_STATUS_OVERCURRENT=5,
    RF_V5_STATUS_NO_SAMPLE=6, RF_V5_STATUS_LINK_LOST=7,
    RF_V5_STATUS_EXTERNAL=8, RF_V5_STATUS_STARTUP=9
} rf_v5_bias_status_t;

typedef struct {
    uint8_t source_bits, gain_bits, bias_gnss, bias1090;
} rf_v5_config_t;
typedef struct {
    uint32_t boot, session, operation;
    rf_v5_config_t config;
    uint8_t recover_mask;
} rf_v5_request_t;
typedef struct {
    uint32_t boot, session, operation, generation;
    uint8_t source_bits, gain_bits, bias_en_bits, latched_fault_bits;
    uint8_t raw_fault_bits, sample_valid_bits, full_scale_bits, ready;
    uint8_t status_gnss, status1090;
    uint16_t sample_age_gnss_ms, sample_age1090_ms;
    int32_t current_gnss_ua, bus_gnss_mv, current1090_ua, bus1090_mv;
} rf_v5_state_t;

static inline uint32_t rf_v5_read32(const uint8_t *p) {
    return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}
static inline void rf_v5_write32(uint8_t *p,uint32_t v) {
    for(unsigned i=0;i<4;i++) p[i]=(uint8_t)(v>>(8*i));
}
static inline int32_t rf_v5_read_signed32(const uint8_t *p) {
    uint32_t u=rf_v5_read32(p);
    return (int32_t)(u<=INT32_MAX ? (int64_t)u : (int64_t)u-INT64_C(4294967296));
}
static inline bool rf_v5_config_valid(const rf_v5_config_t *c) {
    return c && !(c->source_bits&~7u) && !(c->gain_bits&~7u) &&
        c->bias_gnss<=RF_V5_BIAS_EXTERNAL && c->bias1090<=RF_V5_BIAS_EXTERNAL;
}
static inline bool rf_v5_config_equal(const rf_v5_config_t *a,const rf_v5_config_t *b) {
    return a && b && a->source_bits==b->source_bits && a->gain_bits==b->gain_bits &&
        a->bias_gnss==b->bias_gnss && a->bias1090==b->bias1090;
}
static inline bool rf_v5_cap_decode(uint32_t *boot,const uint8_t *p,size_t n) {
    if(!boot || !p || n!=RF_V5_CAP_LEN || p[0]!=RF_V5_PROTOCOL ||
       p[1]!=RF_V5_HARDWARE || !rf_v5_read32(p+2)) return false;
    *boot=rf_v5_read32(p+2);return true;
}
static inline bool rf_v5_request_valid(const rf_v5_request_t *r) {
    return r && r->boot && r->session && r->operation && rf_v5_config_valid(&r->config) && !(r->recover_mask&~3u);
}
static inline bool rf_v5_request_encode(uint8_t *p,size_t cap,const rf_v5_request_t *r) {
    if(!p || cap<RF_V5_REQ_LEN || !rf_v5_request_valid(r)) return false;
    rf_v5_write32(p,r->boot);rf_v5_write32(p+4,r->session);rf_v5_write32(p+8,r->operation);
    p[12]=r->config.source_bits;p[13]=r->config.gain_bits;p[14]=r->config.bias_gnss;
    p[15]=r->config.bias1090;p[16]=r->recover_mask;return true;
}
static inline bool rf_v5_request_decode(rf_v5_request_t *r,const uint8_t *p,size_t n) {
    if(!r || !p || n!=RF_V5_REQ_LEN) return false;
    rf_v5_request_t x={.boot=rf_v5_read32(p),.session=rf_v5_read32(p+4),.operation=rf_v5_read32(p+8),
        .config={p[12],p[13],p[14],p[15]},.recover_mask=p[16]};
    if(!rf_v5_request_valid(&x)) return false;
    *r=x;return true;
}
static inline bool rf_v5_state_valid(const rf_v5_state_t *s) {
    if(!s || !s->boot || !s->generation || (!s->session)!=(!s->operation) ||
       (s->source_bits&~7u) || (s->gain_bits&~7u) || (s->bias_en_bits&~3u) ||
       (s->latched_fault_bits&~3u) || (s->raw_fault_bits&~3u) ||
       (s->sample_valid_bits&~3u) || (s->full_scale_bits&~3u) || s->ready>1 ||
       s->status_gnss>RF_V5_STATUS_STARTUP || s->status1090>RF_V5_STATUS_STARTUP) return false;
    if(s->bias_en_bits & (~s->source_bits|s->latched_fault_bits|s->raw_fault_bits)) return false;
    const uint8_t status[2]={s->status_gnss,s->status1090};
    for(unsigned i=0;i<2;i++) {
        const uint8_t bit=(uint8_t)(1u<<i);
        if(!(s->source_bits&bit) && status[i]!=RF_V5_STATUS_OFF) return false;
        if((s->bias_en_bits&bit) && status[i]!=RF_V5_STATUS_PROBING && status[i]!=RF_V5_STATUS_POWERED) return false;
    }
    return true;
}
static inline bool rf_v5_state_encode(uint8_t *p,size_t cap,const rf_v5_state_t *s) {
    if(!p || cap<RF_V5_STATE_LEN || !rf_v5_state_valid(s)) return false;
    rf_v5_write32(p,s->boot);rf_v5_write32(p+4,s->session);rf_v5_write32(p+8,s->operation);rf_v5_write32(p+12,s->generation);
    p[16]=s->source_bits;p[17]=s->gain_bits;p[18]=s->bias_en_bits;p[19]=s->latched_fault_bits;
    p[20]=s->raw_fault_bits;p[21]=s->sample_valid_bits;p[22]=s->full_scale_bits;p[23]=s->ready;
    p[24]=s->status_gnss;p[25]=s->status1090;
    p[26]=(uint8_t)s->sample_age_gnss_ms;p[27]=(uint8_t)(s->sample_age_gnss_ms>>8);
    p[28]=(uint8_t)s->sample_age1090_ms;p[29]=(uint8_t)(s->sample_age1090_ms>>8);
    rf_v5_write32(p+30,(uint32_t)s->current_gnss_ua);rf_v5_write32(p+34,(uint32_t)s->bus_gnss_mv);
    rf_v5_write32(p+38,(uint32_t)s->current1090_ua);rf_v5_write32(p+42,(uint32_t)s->bus1090_mv);return true;
}
static inline bool rf_v5_state_decode(rf_v5_state_t *s,const uint8_t *p,size_t n) {
    if(!s || !p || n!=RF_V5_STATE_LEN) return false;
    rf_v5_state_t x={.boot=rf_v5_read32(p),.session=rf_v5_read32(p+4),.operation=rf_v5_read32(p+8),.generation=rf_v5_read32(p+12),
        .source_bits=p[16],.gain_bits=p[17],.bias_en_bits=p[18],.latched_fault_bits=p[19],.raw_fault_bits=p[20],
        .sample_valid_bits=p[21],.full_scale_bits=p[22],.ready=p[23],.status_gnss=p[24],.status1090=p[25],
        .sample_age_gnss_ms=(uint16_t)(p[26]|((uint16_t)p[27]<<8)),.sample_age1090_ms=(uint16_t)(p[28]|((uint16_t)p[29]<<8)),
        .current_gnss_ua=rf_v5_read_signed32(p+30),.bus_gnss_mv=rf_v5_read_signed32(p+34),
        .current1090_ua=rf_v5_read_signed32(p+38),.bus1090_mv=rf_v5_read_signed32(p+42)};
    if(!rf_v5_state_valid(&x)) return false;
    *s=x;return true;
}
