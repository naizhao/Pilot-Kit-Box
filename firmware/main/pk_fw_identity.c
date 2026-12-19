#include "pk_fw_identity.h"
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif
#if defined(CONFIG_PK_BOARD_PROFILE_V5)
#include "pk_fw_build_config.h"
const char pk_fw_identity[] = PK_FW_IDENTITY_TEXT;
pk_fw_version_t pk_fw_current_version(void) {
    return (pk_fw_version_t){PK_FW_BUILD_MAJOR, PK_FW_BUILD_MINOR,
                             PK_FW_BUILD_PATCH, PK_FW_BUILD_NUMBER};
}
pk_fw_semver_t pk_fw_min_p4_version(void) {
    return (pk_fw_semver_t){5, 0, 0};
}
#else
/* Old boards have no new upgrade capability, not a forged low version. */
const char pk_fw_identity[] = "";
pk_fw_version_t pk_fw_current_version(void) {
    return (pk_fw_version_t){0};
}
pk_fw_semver_t pk_fw_min_p4_version(void) {
    return (pk_fw_semver_t){0};
}
#endif
