#pragma once
#include "fw_update_protocol.h"
/* V5 identity and runtime versions use the same generated compile input. */
extern const char pk_fw_identity[];
pk_fw_version_t pk_fw_current_version(void);
pk_fw_semver_t pk_fw_min_p4_version(void);
