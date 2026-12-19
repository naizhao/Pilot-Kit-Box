#pragma once
#include "fw_update_protocol.h"
#include "pk_fw_manifest.h"
#include <stdbool.h>
#include <stdint.h>
typedef enum {
    PK_FIRMWARE_IDLE = 0,
    PK_FIRMWARE_CHECKING,
    PK_FIRMWARE_RECEIVING,
    PK_FIRMWARE_COMMITTING,
    PK_FIRMWARE_WAIT_REBOOT,
    PK_FIRMWARE_COMPLETE,
    PK_FIRMWARE_CANCELLED,
    PK_FIRMWARE_ERROR,
    PK_FIRMWARE_CONFIRM_REQUIRED
} pk_firmware_update_state_t;
typedef struct {
    pk_firmware_update_state_t state;
    uint8_t target;
    uint32_t received, programmed, total;
    bool capability_valid;
    uint8_t known_bits;
    pk_fw_version_t rp_version, cc_version;
    char error[80];
} pk_firmware_update_status_t;
bool pk_firmware_update_init(void);
/* RP/CC targets use PK_FW_TARGET_*. Downgrades require confirmed=true. */
bool pk_firmware_update_start(uint8_t target, bool confirmed);
bool pk_firmware_update_start_candidate(uint8_t target,
                                        const pk_fw_manifest_entry_t *expected,
                                        bool confirmed);
void pk_firmware_update_cancel(void);
void pk_firmware_update_status(pk_firmware_update_status_t *out);
/* Read-only SD snapshot; false means no trustworthy complete manifest entry. */
bool pk_firmware_update_candidate(uint8_t component,
                                  pk_fw_manifest_entry_t *out);
