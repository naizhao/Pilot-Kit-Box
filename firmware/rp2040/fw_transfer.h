#pragma once
#include "fw_update_protocol.h"
#include "fw_identity.h"
#include "rp_self_flash.h"
typedef struct {
    void *user;
    uint32_t (*now_ms)(void *);
    void (*quiesce)(void *,bool);
    pk_fw_result_t (*cc_begin)(void *,const pk_fw_begin_t *);
    pk_fw_result_t (*cc_feed)(void *,const uint8_t *,size_t);
    pk_fw_result_t (*cc_validate)(void *);
    pk_fw_result_t (*cc_finish)(void *);
    void (*cc_abort)(void *);
    void (*cc_progress)(void *,uint32_t *,uint32_t *);
    rp_self_flash_status_t (*rp_prepare)(void *,const rp_self_flash_t *);
    rp_self_flash_status_t (*rp_execute)(void *,rp_self_flash_t *);
} fw_transfer_ops_t;
typedef struct {
    fw_transfer_ops_t ops;
    pk_fw_begin_t begin;
    pk_fw_status_t status;
    rp_self_flash_t ram;
    pk_fw_identity_scan_t identity;
    uint32_t flash_capacity,ram_budget,last_ms,stream_crc,last_offset;
    uint8_t last_data[PK_FW_CHUNK_MAX];
    size_t last_size;
    bool active,execute_pending,frozen,awaiting_peer;
} fw_transfer_t;
void fw_transfer_init(fw_transfer_t *f,uint32_t boot,uint32_t flash_capacity,uint32_t ram_budget,const fw_transfer_ops_t *ops);
pk_fw_result_t fw_transfer_begin(fw_transfer_t *f,const pk_fw_begin_t *b,uint32_t now_ms);
pk_fw_result_t fw_transfer_chunk(fw_transfer_t *f,const pk_fw_chunk_t *c,uint32_t now_ms);
pk_fw_result_t fw_transfer_commit(fw_transfer_t *f,const pk_fw_command_t *c,uint32_t now_ms);
pk_fw_result_t fw_transfer_execute_pending(fw_transfer_t *f);
pk_fw_result_t fw_transfer_abort(fw_transfer_t *f,const pk_fw_command_t *c);
pk_fw_result_t fw_transfer_confirm_peer(fw_transfer_t *f,const pk_fw_version_t *version);
void fw_transfer_tick(fw_transfer_t *f,uint32_t now_ms);
