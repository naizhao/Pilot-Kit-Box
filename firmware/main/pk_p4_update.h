#pragma once
#include "pk_fw_manifest.h"
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    PK_P4_UPDATE_IDLE = 0,
    PK_P4_UPDATE_CHECKING,
    PK_P4_UPDATE_WRITING,
    PK_P4_UPDATE_READY,
    PK_P4_UPDATE_CANCELLED,
    PK_P4_UPDATE_ERROR,
    PK_P4_UPDATE_CONFIRM_REQUIRED,
    PK_P4_UPDATE_PREVIOUS_FAILURE
} pk_p4_update_state_t;
typedef struct {
    pk_p4_update_state_t state;
    uint32_t total, written;
    /* Stable diagnostic text; UI translates state rather than displaying paths.
     */
    char error[80];
} pk_p4_update_status_t;
bool pk_p4_update_init(void);
/* Explicit confirmation is mandatory for P4 replacement and retry of a failed
 * image. */
bool pk_p4_update_start(bool confirmed);
bool pk_p4_update_start_candidate(const pk_fw_manifest_entry_t *expected,
                                  bool confirmed);
void pk_p4_update_cancel(void);
void pk_p4_update_status(pk_p4_update_status_t *out);
void pk_p4_update_pre_unmount(void);
