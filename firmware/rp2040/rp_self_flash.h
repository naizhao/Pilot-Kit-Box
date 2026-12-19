#pragma once
#include <stddef.h>
#include <stdint.h>
typedef enum {
    RP_SELF_FLASH_OK,RP_SELF_FLASH_ERR_SIZE,RP_SELF_FLASH_ERR_RAM,
    RP_SELF_FLASH_ERR_IMAGE,RP_SELF_FLASH_ERR_STATE,RP_SELF_FLASH_ERR_SEQUENCE,
    RP_SELF_FLASH_ERR_INCOMPLETE,RP_SELF_FLASH_ERR_CRC,RP_SELF_FLASH_ERR_UNSUPPORTED
} rp_self_flash_status_t;
typedef struct {
    uint32_t logical_len,program_len,erase_len,crc32;
} rp_self_flash_plan_t;
typedef struct {
    rp_self_flash_plan_t plan;
    void *allocation;
    uint8_t *buffer;
    uint32_t received;
} rp_self_flash_t;
/* RAM budget includes the maximum 255-byte alignment overhead. No image size is fixed. */
rp_self_flash_status_t rp_self_flash_plan(uint32_t logical_len,uint32_t flash_capacity,
    uint32_t ram_budget,uint32_t crc32,rp_self_flash_plan_t *out);
rp_self_flash_status_t rp_self_flash_begin(rp_self_flash_t *f,uint32_t logical_len,
    uint32_t flash_capacity,uint32_t ram_budget,uint32_t crc32);
rp_self_flash_status_t rp_self_flash_feed(rp_self_flash_t *f,uint32_t offset,const uint8_t *data,size_t n);
rp_self_flash_status_t rp_self_flash_verify(const rp_self_flash_t *f);
void rp_self_flash_dispose(rp_self_flash_t *f);
/* No caller is installed in the application in this foundation stage.
 * Errors return before flash is touched. Successful hardware execution never returns.
 * Wire identity/version/compatibility gates must precede this API at integration. */
rp_self_flash_status_t rp_self_flash_prepare_execution(const rp_self_flash_t *f);
rp_self_flash_status_t rp_self_flash_execute(rp_self_flash_t *f);
