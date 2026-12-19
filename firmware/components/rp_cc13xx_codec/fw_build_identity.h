/* One source for runtime versions and retained candidate identity strings.
 * Build 0 is development, not an automatically installable package candidate. */
#pragma once
#include <stdint.h>
#ifndef PK_FW_BUILD_NUMBER
#define PK_FW_BUILD_NUMBER 0
#endif
_Static_assert((uint64_t)(PK_FW_BUILD_NUMBER)<=UINT32_MAX,"firmware build must be uint32");
#define PK_RP_FW_MAJOR 0
#define PK_RP_FW_MINOR 1
#define PK_RP_FW_PATCH 0
#define PK_CC13_FW_MAJOR 0
#define PK_CC13_FW_MINOR 2
#define PK_CC13_FW_PATCH 0
#define PK_FW_MIN_P4_MAJOR 5
#define PK_FW_MIN_P4_MINOR 0
#define PK_FW_MIN_P4_PATCH 0
#define PK_FW_STRINGIFY_INNER(x) #x
#define PK_FW_STRINGIFY(x) PK_FW_STRINGIFY_INNER(x)
#define PK_FW_MIN_P4_STRING PK_FW_STRINGIFY(PK_FW_MIN_P4_MAJOR) "." PK_FW_STRINGIFY(PK_FW_MIN_P4_MINOR) "." PK_FW_STRINGIFY(PK_FW_MIN_P4_PATCH)
#define PK_RP_FW_IDENTITY "PK_FW_IDENTITY_V1|rp2040|v5|" \
    PK_FW_STRINGIFY(PK_RP_FW_MAJOR) "." PK_FW_STRINGIFY(PK_RP_FW_MINOR) "." \
    PK_FW_STRINGIFY(PK_RP_FW_PATCH) "|" PK_FW_STRINGIFY(PK_FW_BUILD_NUMBER) "|" PK_FW_MIN_P4_STRING
#define PK_CC13_FW_IDENTITY "PK_FW_IDENTITY_V1|cc1312r|v5|" \
    PK_FW_STRINGIFY(PK_CC13_FW_MAJOR) "." PK_FW_STRINGIFY(PK_CC13_FW_MINOR) "." \
    PK_FW_STRINGIFY(PK_CC13_FW_PATCH) "|" PK_FW_STRINGIFY(PK_FW_BUILD_NUMBER) "|" PK_FW_MIN_P4_STRING
