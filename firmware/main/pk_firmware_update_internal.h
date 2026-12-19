#pragma once
#include "pk_firmware_update.h"
enum {
    PK_UPDATE_OWNER_P4 = 1,
    PK_UPDATE_OWNER_CHILD = 2,
    PK_UPDATE_OWNER_USB = 3
};
bool pk_firmware_update_claim(uint8_t owner);
void pk_firmware_update_release(uint8_t owner);
bool pk_firmware_update_capability(pk_fw_cap_t *out);
void pk_firmware_update_receive(uint8_t type, const uint8_t *data, size_t len);
bool pk_firmware_update_service_send(uint8_t action, uint32_t request);
bool pk_firmware_update_service_result(uint32_t request,
                                       pk_fw_service_state_t *out);
