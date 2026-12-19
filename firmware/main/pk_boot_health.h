#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    PK_BOOT_HEALTH_NOT_STARTED = 0,
    PK_BOOT_HEALTH_WAITING,
    PK_BOOT_HEALTH_VALID,
    PK_BOOT_HEALTH_FAILED
} pk_boot_health_state_t;
enum {
    PK_BOOT_HEALTH_DISPLAY = 1,
    PK_BOOT_HEALTH_UI = 2,
    PK_BOOT_HEALTH_TASKS = 4
};
/* Only an actual PENDING_VERIFY image is subject to the 60-second deadline. */
bool pk_boot_health_start(void);
void pk_boot_health_note(uint32_t mask, bool success);
pk_boot_health_state_t pk_boot_health_status(void);
