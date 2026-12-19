/* Independent 978 antenna selector capability. Bias is always OFF in this revision. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#define ADSB_LINK_MSG_UAT_FRONT_CAP 0x25
#define ADSB_LINK_MSG_UAT_FRONT_REQ 0x26
#define ADSB_LINK_MSG_UAT_FRONT_STATE 0x27
#define UAT_FRONT_PROTOCOL 1u
#define UAT_FRONT_HW_V413 1u
#define UAT_FRONT_CAP_LEN 6u
#define UAT_FRONT_REQ_LEN 9u
#define UAT_FRONT_STATE_LEN 10u
#define UAT_SOURCE_INTERNAL 0u
#define UAT_SOURCE_EXTERNAL 1u
static inline uint32_t uat_front_read32(const uint8_t *p) {
 return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}
static inline void uat_front_write32(uint8_t *p,uint32_t v) {
 for(unsigned i=0;i<4;i++) p[i]=(uint8_t)(v>>(8*i));
}
static inline bool uat_front_request_valid(const uint8_t *p,size_t n,uint32_t boot) {
 return p && n==UAT_FRONT_REQ_LEN && boot && uat_front_read32(p)==boot &&
  uat_front_read32(p+4) && p[8]<=UAT_SOURCE_EXTERNAL;
}
