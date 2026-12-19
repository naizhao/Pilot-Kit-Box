#pragma once
#include "cc13_bsl.h"
#include "cc13_ccfg.h"
typedef struct {
    void *user;
    cc13_bsl_result_t (*connect)(void *);
    cc13_bsl_result_t (*bank_erase)(void *);
    cc13_bsl_result_t (*download)(void *,uint32_t,uint32_t);
    cc13_bsl_result_t (*program)(void *,const uint8_t *,size_t);
    cc13_bsl_result_t (*crc)(void *,uint32_t,uint32_t,uint32_t *);
    cc13_bsl_result_t (*sector_erase)(void *,uint32_t);
    cc13_bsl_result_t (*reset)(void *);
    void (*release)(void *);
    void (*hold)(void *);
} cc13_safe_ops_t;
typedef struct {
    cc13_safe_ops_t ops;
    cc13_ccfg_expect_t expect;
    uint32_t received,programmed,expected_crc,expected_ccfg_crc,stream_crc,noncfg_crc;
    bool active,flash_touched,commit_started,recovery_required;
    uint8_t ccfg[CC13_CCFG_BYTES];
} cc13_safe_t;
cc13_bsl_result_t cc13_safe_begin(cc13_safe_t *s,const cc13_safe_ops_t *ops,
    uint32_t len,uint32_t crc,uint32_t ccfg_crc,const cc13_ccfg_expect_t *expect);
cc13_bsl_result_t cc13_safe_feed(cc13_safe_t *s,const uint8_t *data,size_t n);
cc13_bsl_result_t cc13_safe_validate(const cc13_safe_t *s);
cc13_bsl_result_t cc13_safe_finish(cc13_safe_t *s);
void cc13_safe_abort(cc13_safe_t *s);
