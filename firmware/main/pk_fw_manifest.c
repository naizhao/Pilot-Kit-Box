#include "pk_fw_manifest.h"
#include <stdlib.h>
#include <string.h>

static bool space(char c) {
    return c == ' ' || c == '\t';
}
static int hex(char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}
pk_fw_manifest_result_t pk_fw_manifest_parse_line(const char *line, size_t len,
                                                  pk_fw_manifest_entry_t *out) {
    if (!line || !out)
        return PK_FW_MANIFEST_INVALID;
    if (len && line[len - 1] == '\r')
        len--;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)line[i];
        if ((c < 32 && c != '\t') || c > 126)
            return PK_FW_MANIFEST_INVALID;
    }
    size_t at = 0;
    while (at < len && space(line[at]))
        at++;
    if (at == len || line[at] == '#')
        return PK_FW_MANIFEST_SKIP;
    const char *fields[5];
    size_t lengths[5];
    for (unsigned i = 0; i < 5; i++) {
        size_t start = at;
        while (at < len && !space(line[at]))
            at++;
        if (start == at)
            return PK_FW_MANIFEST_INVALID;
        fields[i] = line + start;
        lengths[i] = at - start;
        while (at < len && space(line[at]))
            at++;
    }
    if (at != len)
        return PK_FW_MANIFEST_INVALID;
    const char *names[] = {"firmware.bin", "adsb1090.bin", "adsb978_cc13.bin"};
    pk_fw_manifest_entry_t entry = {0};
    bool found = false;
    for (unsigned i = 0; i < 3; i++) {
        if (strlen(names[i]) == lengths[0] &&
            !memcmp(names[i], fields[0], lengths[0])) {
            entry.component = (uint8_t)i;
            found = true;
            break;
        }
    }
    if (!found)
        return PK_FW_MANIFEST_INVALID;
    pk_fw_semver_t version;
    if (!pk_fw_semver_parse(fields[1], lengths[1], &version) ||
        !pk_fw_build_parse(fields[2], lengths[2], &entry.version.build) ||
        !pk_fw_semver_parse(fields[3], lengths[3], &entry.min_p4) ||
        lengths[4] != 64)
        return PK_FW_MANIFEST_INVALID;
    entry.version.major = version.major;
    entry.version.minor = version.minor;
    entry.version.patch = version.patch;
    for (unsigned i = 0; i < 32; i++) {
        int hi = hex(fields[4][i * 2]), lo = hex(fields[4][i * 2 + 1]);
        if (hi < 0 || lo < 0)
            return PK_FW_MANIFEST_INVALID;
        entry.sha256[i] = (uint8_t)((hi << 4) | lo);
    }
    *out = entry;
    return PK_FW_MANIFEST_ENTRY;
}

pk_fw_manifest_result_t pk_fw_manifest_find(const char *text, size_t len,
                                            uint8_t component,
                                            pk_fw_manifest_entry_t *out) {
    if (!text || !out || component > PK_FW_COMPONENT_CC13)
        return PK_FW_MANIFEST_INVALID;
    unsigned seen = 0;
    size_t at = 0;
    pk_fw_manifest_entry_t selected = {0};
    while (at < len) {
        size_t end = at;
        while (end < len && text[end] != '\n')
            end++;
        pk_fw_manifest_entry_t entry;
        pk_fw_manifest_result_t result =
            pk_fw_manifest_parse_line(text + at, end - at, &entry);
        if (result == PK_FW_MANIFEST_INVALID)
            return result;
        if (result == PK_FW_MANIFEST_ENTRY) {
            unsigned bit = 1u << entry.component;
            if (seen & bit)
                return PK_FW_MANIFEST_INVALID;
            seen |= bit;
            if (entry.component == component)
                selected = entry;
        }
        at = end + (end < len);
    }
    if (!(seen & (1u << component)))
        return PK_FW_MANIFEST_NOT_FOUND;
    *out = selected;
    return PK_FW_MANIFEST_ENTRY;
}

bool pk_fw_manifest_read_file(FILE *file, pk_fw_manifest_entry_t out[3]) {
    if (!file || !out)
        return false;
    char *line = NULL;
    size_t used = 0, capacity = 0;
    unsigned seen = 0;
    pk_fw_manifest_entry_t entries[3];
    bool ok = true;
    for (;;) {
        int c = fgetc(file);
        if (c == EOF || c == '\n') {
            pk_fw_manifest_entry_t entry;
            pk_fw_manifest_result_t r =
                pk_fw_manifest_parse_line(line ? line : "", used, &entry);
            if (r == PK_FW_MANIFEST_INVALID) {
                ok = false;
                break;
            }
            if (r == PK_FW_MANIFEST_ENTRY) {
                unsigned bit = 1u << entry.component;
                if (seen & bit) {
                    ok = false;
                    break;
                }
                seen |= bit;
                entries[entry.component] = entry;
            }
            used = 0;
            if (c == EOF)
                break;
        } else {
            if (used == capacity) {
                if (capacity > SIZE_MAX / 2) {
                    ok = false;
                    break;
                }
                size_t next = capacity ? capacity * 2 : 128;
                char *p = realloc(line, next);
                if (!p) {
                    ok = false;
                    break;
                }
                line = p;
                capacity = next;
            }
            line[used++] = (char)c;
        }
    }
    if (ferror(file) || seen != 7)
        ok = false;
    free(line);
    if (ok)
        memcpy(out, entries, sizeof entries);
    return ok;
}
