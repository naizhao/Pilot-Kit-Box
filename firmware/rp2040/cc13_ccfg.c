#include "cc13_ccfg.h"
static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}
bool cc13_ccfg_expect_valid(const cc13_ccfg_expect_t *e) {
    return e && e->bootloader_enable==0xc5 && e->backdoor_enable==0xc5 &&
        e->pin_number==13 && e->level==1;
}
bool cc13_ccfg_validate_sector(const uint8_t *sector,size_t n,const cc13_ccfg_expect_t *e) {
    if(!sector || n!=CC13_CCFG_BYTES || !cc13_ccfg_expect_valid(e)) return false;
    const uint32_t bl=le32(sector+0x1fd8);
    /* TI SDK hw_ccfg.h CCFG_O_IMAGE_VALID_CONF=0x1FEC; current firmware
     * startup_files/ccfg.c selects vector base 0. Never rewrite this metadata. */
    return (bl>>24)==e->bootloader_enable && (bl&255u)==e->backdoor_enable &&
        ((bl>>8)&255u)==e->pin_number && ((bl>>16)&1u)==e->level &&
        le32(sector+0x1fec)==0;
}
bool cc13_ccfg_validate_image(const uint8_t *image,size_t n,const cc13_ccfg_expect_t *e) {
    return image && n==CC13_SAFE_IMAGE_BYTES &&
        cc13_ccfg_validate_sector(image+CC13_CCFG_BASE,CC13_CCFG_BYTES,e);
}
