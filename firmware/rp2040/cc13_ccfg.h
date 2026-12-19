#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#define CC13_SAFE_IMAGE_BYTES 0x58000u
#define CC13_CCFG_BASE 0x56000u
#define CC13_CCFG_BYTES 0x2000u
typedef struct {
    uint8_t bootloader_enable,backdoor_enable,pin_number,level;
} cc13_ccfg_expect_t;
bool cc13_ccfg_expect_valid(const cc13_ccfg_expect_t *expect);
bool cc13_ccfg_validate_sector(const uint8_t *sector,size_t n,const cc13_ccfg_expect_t *expect);
bool cc13_ccfg_validate_image(const uint8_t *image,size_t n,const cc13_ccfg_expect_t *expect);
