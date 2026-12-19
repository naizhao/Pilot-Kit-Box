/* One canonical V5 identity parser, shared by streaming P4 and buffered RP.
 * The prefix is encoded so the parser's own binary does not contain a second
 * apparent identity record. This is an identifier, not a security mechanism.
 */
#pragma once
#include "fw_update_protocol.h"
typedef struct {
    uint8_t component; /* P4=0, RP=1, CC13=2 */
    pk_fw_version_t version;
    pk_fw_semver_t min_p4;
} pk_fw_identity_record_t;
typedef struct {
    size_t prefix, used;
    unsigned count;
    bool capturing, invalid, format, overflow;
    char text[160];
    pk_fw_identity_record_t record;
} pk_fw_identity_scan_t;
static inline uint8_t pk_fw_identity_prefix_byte(size_t index) {
    static const uint8_t encoded[] = {0xa,  0x11, 0x5,  0x1c, 0xd,  0x5,
                                      0x13, 0x1e, 0x1f, 0x14, 0xe,  0x13,
                                      0xe,  0x3,  0x5,  0xc,  0x6b, 0x26};
    return encoded[index] ^ 0x5a;
}
/* Text excludes its terminating NUL. Only canonical, packageable build>0. */
static inline bool pk_fw_identity_parse(const char *text, size_t len,
                                        pk_fw_identity_record_t *out) {
    if (!text || !out || len < 18)
        return false;
    for (size_t i = 0; i < 18; i++)
        if ((uint8_t)text[i] != pk_fw_identity_prefix_byte(i))
            return false;
    size_t start[5], length[5], at = 18;
    for (unsigned field = 0; field < 5; field++) {
        start[field] = at;
        while (at < len && text[at] != '|') {
            if ((uint8_t)text[at] < 0x21 || (uint8_t)text[at] > 0x7e)
                return false;
            at++;
        }
        length[field] = at - start[field];
        if (!length[field] || (field < 4 ? (at == len) : (at != len)))
            return false;
        if (field < 4)
            at++;
    }
    pk_fw_identity_record_t r = {0};
    const char *role = text + start[0];
    size_t rolelen = length[0];
    if (rolelen == 2 && !memcmp(role, "p4", 2))
        r.component = 0;
    else if (rolelen == 6 && !memcmp(role, "rp2040", 6))
        r.component = 1;
    else if (rolelen == 7 && !memcmp(role, "cc1312r", 7))
        r.component = 2;
    else
        return false;
    if (length[1] != 2 || memcmp(text + start[1], "v5", 2))
        return false;
    pk_fw_semver_t v;
    if (!pk_fw_semver_parse(text + start[2], length[2], &v) ||
        !pk_fw_build_parse(text + start[3], length[3], &r.version.build) ||
        !pk_fw_semver_parse(text + start[4], length[4], &r.min_p4))
        return false;
    r.version.major = v.major;
    r.version.minor = v.minor;
    r.version.patch = v.patch;
    *out = r;
    return true;
}
static inline void pk_fw_identity_scan_init(pk_fw_identity_scan_t *s) {
    memset(s, 0, sizeof *s);
}
static inline void pk_fw_identity_scan_update(pk_fw_identity_scan_t *s,
                                              const void *data, size_t n) {
    const uint8_t *bytes = data;
    for (size_t i = 0; i < n; i++) {
        uint8_t byte = bytes[i];
        if (s->capturing) {
            if (byte == '%')
                s->format = true;
            if (s->used + 1 >= sizeof s->text) {
                s->overflow = true;
            } else {
                s->text[s->used++] = (char)byte;
            }
            if (!byte) {
                /* Bare magic/printf templates are code constants, not records.
                 */
                if (!s->format && s->used > 19) {
                    s->count++;
                    if (s->overflow ||
                        !pk_fw_identity_parse(s->text, s->used - 1, &s->record))
                        s->invalid = true;
                }
                s->capturing = false;
                s->used = 0;
            }
            continue;
        }
        if (byte == pk_fw_identity_prefix_byte(s->prefix))
            s->prefix++;
        else
            s->prefix = byte == pk_fw_identity_prefix_byte(0) ? 1 : 0;
        if (s->prefix == 18) {
            for (size_t j = 0; j < 18; j++)
                s->text[j] = (char)pk_fw_identity_prefix_byte(j);
            s->used = 18;
            s->capturing = true;
            s->format = false;
            s->overflow = false;
            s->prefix = 0;
        }
    }
}
static inline bool pk_fw_identity_scan_finish(const pk_fw_identity_scan_t *s,
                                              uint8_t component,
                                              const pk_fw_version_t *version,
                                              const pk_fw_semver_t *min_p4) {
    return !s->invalid && !s->capturing && s->count == 1 &&
           s->record.component == component &&
           pk_fw_version_compare(&s->record.version, version) == 0 &&
           pk_fw_semver_compare(&s->record.min_p4, min_p4) == 0;
}
static inline bool pk_fw_identity_find(const void *data, size_t n,
                                       uint8_t component,
                                       const pk_fw_version_t *version,
                                       const pk_fw_semver_t *min_p4) {
    pk_fw_identity_scan_t s;
    pk_fw_identity_scan_init(&s);
    pk_fw_identity_scan_update(&s, data, n);
    return pk_fw_identity_scan_finish(&s, component, version, min_p4);
}
