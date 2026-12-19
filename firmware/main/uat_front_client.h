/* P4 selector state: persisted intent is not an acknowledgement. */
#pragma once
#include "uat_front_protocol.h"
#include <string.h>
#define UAT_CLIENT_STALE_MS 2000u
typedef struct {
 bool capable,confirmed,have_request;
 uint32_t boot,operation,received_ms;
 uint8_t requested,actual;
} uat_front_client_t;
static inline void uat_client_reset(uat_front_client_t *c) {
 uint32_t operation=c->operation;
 memset(c,0,sizeof(*c));c->operation=operation;
}
static inline bool uat_client_capability(uat_front_client_t *c,const uint8_t *p,size_t n) {
 if(!p || n!=UAT_FRONT_CAP_LEN || p[0]!=UAT_FRONT_PROTOCOL ||
    p[1]!=UAT_FRONT_HW_V413 || !uat_front_read32(p+2)) return false;
 bool changed=!c->capable || c->boot!=uat_front_read32(p+2);
 if(changed) {uat_client_reset(c);c->boot=uat_front_read32(p+2);c->capable=true;}
 return changed;
}
static inline bool uat_client_request(uat_front_client_t *c,uint8_t source,uint8_t out[UAT_FRONT_REQ_LEN]) {
 if(!c->capable || source>UAT_SOURCE_EXTERNAL) return false;
 if(!c->have_request || source!=c->requested) {
  if(!++c->operation) c->operation=1;
  c->requested=source;c->have_request=true;c->confirmed=false;
 }
 uat_front_write32(out,c->boot);uat_front_write32(out+4,c->operation);out[8]=c->requested;
 return true;
}
static inline bool uat_client_accept(uat_front_client_t *c,const uint8_t *p,size_t n,uint32_t now) {
 /* operation=0 is the RP's explicit boot/lease-loss internal default, never
  * confirmation of a requested operation. Recovery must use a fresh id. */
 if(c->capable && p && n==UAT_FRONT_STATE_LEN && uat_front_read32(p)==c->boot &&
    !uat_front_read32(p+4) && p[8]==UAT_SOURCE_INTERNAL && p[9]==0) {
  c->confirmed=false;c->have_request=false;c->actual=UAT_SOURCE_INTERNAL;return false;
 }
 if(!c->capable || !c->have_request || !p || n!=UAT_FRONT_STATE_LEN ||
    uat_front_read32(p)!=c->boot || uat_front_read32(p+4)!=c->operation ||
    p[8]!=c->requested || p[9]!=0) return false;
 c->actual=p[8];c->confirmed=true;c->received_ms=now;return true;
}
static inline bool uat_client_expire(uat_front_client_t *c,uint32_t now) {
 if(!c->confirmed || (uint32_t)(now-c->received_ms)<UAT_CLIENT_STALE_MS) return false;
 c->confirmed=false;return true;
}
