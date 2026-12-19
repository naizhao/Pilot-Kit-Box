#pragma once
#include "fw_update_protocol.h"
#include <stdio.h>

#define PK_FW_COMPONENT_P4 0u
#define PK_FW_COMPONENT_RP 1u
#define PK_FW_COMPONENT_CC13 2u
#define PK_FW_MANIFEST_PATH "/sdcard/firmware/manifest.txt"
#define PK_FW_P4_PATH "/sdcard/update/firmware.bin"
#define PK_FW_RP_PATH "/sdcard/firmware/adsb1090.bin"
#define PK_FW_CC13_PATH "/sdcard/firmware/adsb978_cc13.bin"
typedef struct {
    uint8_t component;
    pk_fw_version_t version;
    pk_fw_semver_t min_p4;
    uint8_t sha256[32];
} pk_fw_manifest_entry_t;
typedef enum {
    PK_FW_MANIFEST_ENTRY,
    PK_FW_MANIFEST_SKIP,
    PK_FW_MANIFEST_INVALID,
    PK_FW_MANIFEST_NOT_FOUND
} pk_fw_manifest_result_t;

/* line excludes LF; a final CR is allowed. Only ASCII printable bytes, spaces
 * and tabs are accepted. Comments occupy the entire line after leading space.
 * All failed parses leave *out unchanged. No filenames with path separators. */
pk_fw_manifest_result_t pk_fw_manifest_parse_line(const char *line, size_t len,
                                                  pk_fw_manifest_entry_t *out);
/* Scans all lines, rejecting any unknown/duplicate/malformed entry, even after
 * the requested entry. Missing other components is a package consumer decision.
 */
pk_fw_manifest_result_t pk_fw_manifest_find(const char *text, size_t len,
                                            uint8_t component,
                                            pk_fw_manifest_entry_t *out);
/* Complete three-entry manifest, without an arbitrary line/text length limit.
 */
bool pk_fw_manifest_read_file(FILE *file, pk_fw_manifest_entry_t out[3]);
static inline bool pk_fw_manifest_entry_equal(const pk_fw_manifest_entry_t *a,
                                              const pk_fw_manifest_entry_t *b) {
    return a->component == b->component &&
           pk_fw_version_compare(&a->version, &b->version) == 0 &&
           pk_fw_semver_compare(&a->min_p4, &b->min_p4) == 0 &&
           !memcmp(a->sha256, b->sha256, 32);
}
