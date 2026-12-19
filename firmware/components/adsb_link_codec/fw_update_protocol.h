/* V5 update/service protocol v1. Explicit LE fields, never C struct packing.
 * Only framing/shape is checked here; transport checks current boot/transfer,
 * capacity, sequencing, compatibility and actual image hash before execution.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#define ADSB_LINK_MSG_FW_CAP 0x30
#define ADSB_LINK_MSG_FW_BEGIN 0x31
#define ADSB_LINK_MSG_FW_CHUNK 0x32
#define ADSB_LINK_MSG_FW_ACK 0x33
#define ADSB_LINK_MSG_FW_STATUS 0x34
#define ADSB_LINK_MSG_FW_COMMIT 0x35
#define ADSB_LINK_MSG_FW_ABORT 0x36
#define ADSB_LINK_MSG_SERVICE_REQ 0x37
#define ADSB_LINK_MSG_SERVICE_STATE 0x38
#define ADSB_LINK_MSG_FW_STATUS_REQ 0x39
#define PK_FW_PROTOCOL 1u
#define PK_FW_HARDWARE 5u
#define PK_FW_CAP_LEN 34u
#define PK_FW_BEGIN_LEN 59u
#define PK_FW_CHUNK_MAX 128u
#define PK_FW_CHUNK_HEADER_LEN 12u
#define PK_FW_STATUS_LEN 20u
#define PK_FW_COMMAND_LEN 8u
#define PK_FW_SERVICE_REQ_LEN 10u
#define PK_FW_SERVICE_STATE_LEN 12u
#define PK_FW_TARGET_RP 1u
#define PK_FW_TARGET_CC13 2u
#define PK_FW_CAP_RP_SELF 1u
#define PK_FW_CAP_CC_SAFE 2u
#define PK_FW_CAP_BOOTROM 4u
#define PK_FW_CAP_DEBUG_RELEASE 8u
#define PK_FW_CHUNK_TIMEOUT_MS 500u
#define PK_FW_OPERATION_TIMEOUT_MS 5000u
#define PK_FW_CC13_IMAGE_LEN 0x58000u
#define PK_FW_CC13_CCFG_OFFSET 0x56000u
#define PK_FW_CC13_CCFG_LEN 0x2000u
typedef struct {
    uint16_t major, minor, patch;
} pk_fw_semver_t;
typedef struct {
    uint16_t major, minor, patch;
    uint32_t build;
} pk_fw_version_t;
typedef enum {
    PK_FW_STAGE_IDLE,
    PK_FW_STAGE_RECEIVING,
    PK_FW_STAGE_READY,
    PK_FW_STAGE_ERASING,
    PK_FW_STAGE_PROGRAMMING,
    PK_FW_STAGE_VERIFYING,
    PK_FW_STAGE_COMPLETE,
    PK_FW_STAGE_ERROR,
    PK_FW_STAGE_ABORTED
} pk_fw_stage_t;
typedef enum {
    PK_FW_OK,
    PK_FW_INVALID,
    PK_FW_INCOMPATIBLE,
    PK_FW_BUSY,
    PK_FW_SEQUENCE,
    PK_FW_CRC,
    PK_FW_IO,
    PK_FW_TIMEOUT,
    PK_FW_ABORTED,
    PK_FW_NO_MEMORY,
    PK_FW_CCFG,
    PK_FW_VERIFY
} pk_fw_result_t;
typedef enum {
    PK_FW_SERVICE_QUERY,
    PK_FW_SERVICE_ENTER_BOOTROM,
    PK_FW_SERVICE_RELEASE_DEBUG
} pk_fw_service_action_t;
typedef enum {
    PK_FW_SERVICE_IDLE,
    PK_FW_SERVICE_ACCEPTED,
    PK_FW_SERVICE_COMPLETE,
    PK_FW_SERVICE_ERROR
} pk_fw_service_phase_t;
typedef struct {
    uint32_t boot;
    pk_fw_version_t rp, cc13;
    uint8_t known_bits;
    uint32_t rp_max_logical;
    uint16_t chunk_max;
    uint8_t caps;
} pk_fw_cap_t;
typedef struct {
    uint32_t boot, transfer;
    pk_fw_version_t p4;
    uint8_t target;
    uint32_t logical, physical, physical_crc;
    pk_fw_version_t firmware;
    pk_fw_semver_t min_p4;
    uint32_t expected_bl, expected_image, expected_ccfg_crc;
} pk_fw_begin_t;
typedef struct {
    uint32_t boot, transfer, offset;
    const uint8_t *data;
    size_t size;
} pk_fw_chunk_t;
typedef struct {
    uint32_t boot, transfer;
    uint8_t target, stage, result;
    uint32_t received, programmed;
} pk_fw_status_t;
typedef struct {
    uint32_t boot, transfer;
} pk_fw_command_t;
typedef struct {
    uint32_t boot, request;
    uint8_t action;
} pk_fw_service_request_t;
typedef struct {
    uint32_t boot, request;
    uint8_t action, result, state;
} pk_fw_service_state_t;

static inline uint16_t pk_fw_read16(const uint8_t *p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}
static inline uint32_t pk_fw_read32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}
static inline void pk_fw_write16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}
static inline void pk_fw_write32(uint8_t *p, uint32_t v) {
    for (unsigned i = 0; i < 4; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}
static inline bool pk_fw_decimal(const char *p, size_t n, uint32_t max,
                                 uint32_t *out) {
    if (!p || !out || !n || (n > 1 && p[0] == '0'))
        return false;
    uint32_t v = 0;
    for (size_t i = 0; i < n; i++) {
        if (p[i] < '0' || p[i] > '9')
            return false;
        unsigned d = (unsigned)(p[i] - '0');
        if (v > (max - d) / 10u)
            return false;
        v = v * 10u + d;
    }
    *out = v;
    return true;
}
static inline bool pk_fw_semver_parse(const char *p, size_t n,
                                      pk_fw_semver_t *out) {
    if (!p || !out || !n)
        return false;
    if (*p == 'v') {
        p++;
        n--;
    }
    uint16_t fields[3];
    size_t at = 0;
    for (unsigned i = 0; i < 3; i++) {
        size_t end = at;
        while (end < n && p[end] != '.')
            end++;
        uint32_t v;
        if (!pk_fw_decimal(p + at, end - at, UINT16_MAX, &v) ||
            (i < 2 && end == n) || (i == 2 && end != n))
            return false;
        fields[i] = (uint16_t)v;
        at = end + 1;
    }
    *out = (pk_fw_semver_t){fields[0], fields[1], fields[2]};
    return true;
}
static inline bool pk_fw_build_parse(const char *p, size_t n, uint32_t *out) {
    uint32_t v;
    if (!pk_fw_decimal(p, n, UINT32_MAX, &v) || !v || !out)
        return false;
    *out = v;
    return true;
}
static inline int pk_fw_semver_compare(const pk_fw_semver_t *a,
                                       const pk_fw_semver_t *b) {
    if (a->major != b->major)
        return a->major > b->major ? 1 : -1;
    if (a->minor != b->minor)
        return a->minor > b->minor ? 1 : -1;
    return (a->patch > b->patch) - (a->patch < b->patch);
}
static inline int pk_fw_version_compare(const pk_fw_version_t *a,
                                        const pk_fw_version_t *b) {
    pk_fw_semver_t x = {a->major, a->minor, a->patch},
                   y = {b->major, b->minor, b->patch};
    int n = pk_fw_semver_compare(&x, &y);
    return n ? n : (a->build > b->build) - (a->build < b->build);
}
static inline void pk_fw_version_encode(uint8_t *p, const pk_fw_version_t *v) {
    pk_fw_write16(p, v->major);
    pk_fw_write16(p + 2, v->minor);
    pk_fw_write16(p + 4, v->patch);
    pk_fw_write32(p + 6, v->build);
}
static inline pk_fw_version_t pk_fw_version_decode(const uint8_t *p) {
    return (pk_fw_version_t){pk_fw_read16(p), pk_fw_read16(p + 2),
                             pk_fw_read16(p + 4), pk_fw_read32(p + 6)};
}
static inline bool pk_fw_version_zero(const pk_fw_version_t *v) {
    return !v->major && !v->minor && !v->patch && !v->build;
}
static inline bool pk_fw_target_valid(uint8_t target) {
    return target == PK_FW_TARGET_RP || target == PK_FW_TARGET_CC13;
}
static inline bool pk_fw_cap_valid(const pk_fw_cap_t *c) {
    return c && c->boot && !(c->known_bits & ~3u) && !(c->caps & ~15u) &&
           c->chunk_max && c->chunk_max <= PK_FW_CHUNK_MAX &&
           ((c->known_bits & 1u) ? !pk_fw_version_zero(&c->rp)
                                 : pk_fw_version_zero(&c->rp)) &&
           ((c->known_bits & 2u) ? !pk_fw_version_zero(&c->cc13)
                                 : pk_fw_version_zero(&c->cc13)) &&
           (!(c->caps & PK_FW_CAP_RP_SELF) || c->rp_max_logical >= 264u);
}
static inline size_t pk_fw_cap_encode(uint8_t *p, size_t cap,
                                      const pk_fw_cap_t *c) {
    if (!p || cap < 34 || !pk_fw_cap_valid(c))
        return 0;
    p[0] = 1;
    p[1] = 5;
    pk_fw_write32(p + 2, c->boot);
    pk_fw_version_encode(p + 6, &c->rp);
    pk_fw_version_encode(p + 16, &c->cc13);
    p[26] = c->known_bits;
    pk_fw_write32(p + 27, c->rp_max_logical);
    pk_fw_write16(p + 31, c->chunk_max);
    p[33] = c->caps;
    return 34;
}
static inline bool pk_fw_cap_decode(pk_fw_cap_t *c, const uint8_t *p,
                                    size_t n) {
    if (!c || !p || n != 34 || p[0] != 1 || p[1] != 5)
        return false;
    pk_fw_cap_t x = {.boot = pk_fw_read32(p + 2),
                     .rp = pk_fw_version_decode(p + 6),
                     .cc13 = pk_fw_version_decode(p + 16),
                     .known_bits = p[26],
                     .rp_max_logical = pk_fw_read32(p + 27),
                     .chunk_max = pk_fw_read16(p + 31),
                     .caps = p[33]};
    if (!pk_fw_cap_valid(&x))
        return false;
    *c = x;
    return true;
}
static inline bool pk_fw_ccfg_bl_valid(uint32_t word) {
    return (word >> 24) == 0xc5u && (word & 255u) == 0xc5u &&
           ((word >> 8) & 255u) == 13u && ((word >> 16) & 1u) == 1u;
}
static inline bool pk_fw_begin_valid(const pk_fw_begin_t *b) {
    if (!b || !b->boot || !b->transfer || !b->p4.build || !b->firmware.build ||
        !pk_fw_target_valid(b->target))
        return false;
    if (b->target == PK_FW_TARGET_RP)
        return b->logical >= 264u && b->logical <= UINT32_MAX - 255u &&
               b->physical == ((b->logical + 255u) & ~255u) &&
               !b->expected_bl && !b->expected_image && !b->expected_ccfg_crc;
    return b->logical == PK_FW_CC13_IMAGE_LEN &&
           b->physical == PK_FW_CC13_IMAGE_LEN &&
           pk_fw_ccfg_bl_valid(b->expected_bl) && !b->expected_image;
}
static inline size_t pk_fw_begin_encode(uint8_t *p, size_t cap,
                                        const pk_fw_begin_t *b) {
    if (!p || cap < 59 || !pk_fw_begin_valid(b))
        return 0;
    pk_fw_write32(p, b->boot);
    pk_fw_write32(p + 4, b->transfer);
    pk_fw_version_encode(p + 8, &b->p4);
    p[18] = b->target;
    pk_fw_write32(p + 19, b->logical);
    pk_fw_write32(p + 23, b->physical);
    pk_fw_write32(p + 27, b->physical_crc);
    pk_fw_version_encode(p + 31, &b->firmware);
    pk_fw_write16(p + 41, b->min_p4.major);
    pk_fw_write16(p + 43, b->min_p4.minor);
    pk_fw_write16(p + 45, b->min_p4.patch);
    pk_fw_write32(p + 47, b->expected_bl);
    pk_fw_write32(p + 51, b->expected_image);
    pk_fw_write32(p + 55, b->expected_ccfg_crc);
    return 59;
}
static inline bool pk_fw_begin_decode(pk_fw_begin_t *b, const uint8_t *p,
                                      size_t n) {
    if (!b || !p || n != 59)
        return false;
    pk_fw_begin_t x = {.boot = pk_fw_read32(p),
                       .transfer = pk_fw_read32(p + 4),
                       .p4 = pk_fw_version_decode(p + 8),
                       .target = p[18],
                       .logical = pk_fw_read32(p + 19),
                       .physical = pk_fw_read32(p + 23),
                       .physical_crc = pk_fw_read32(p + 27),
                       .firmware = pk_fw_version_decode(p + 31),
                       .min_p4 = {pk_fw_read16(p + 41), pk_fw_read16(p + 43),
                                  pk_fw_read16(p + 45)},
                       .expected_bl = pk_fw_read32(p + 47),
                       .expected_image = pk_fw_read32(p + 51),
                       .expected_ccfg_crc = pk_fw_read32(p + 55)};
    if (!pk_fw_begin_valid(&x))
        return false;
    *b = x;
    return true;
}
static inline size_t pk_fw_chunk_encode(uint8_t *p, size_t cap,
                                        const pk_fw_chunk_t *c) {
    if (!p || !c || !c->boot || !c->transfer || !c->data || !c->size ||
        c->size > 128 || cap < 12 + c->size || c->offset > UINT32_MAX - c->size)
        return 0;
    pk_fw_write32(p, c->boot);
    pk_fw_write32(p + 4, c->transfer);
    pk_fw_write32(p + 8, c->offset);
    memcpy(p + 12, c->data, c->size);
    return 12 + c->size;
}
static inline bool pk_fw_chunk_decode(pk_fw_chunk_t *c, const uint8_t *p,
                                      size_t n) {
    if (!c || !p || n <= 12 || n > 140)
        return false;
    pk_fw_chunk_t x = {pk_fw_read32(p), pk_fw_read32(p + 4),
                       pk_fw_read32(p + 8), p + 12, n - 12};
    if (!x.boot || !x.transfer || x.offset > UINT32_MAX - x.size)
        return false;
    *c = x;
    return true;
}
static inline bool pk_fw_status_valid(const pk_fw_status_t *s) {
    return s && s->boot && pk_fw_target_valid(s->target) &&
           s->stage <= PK_FW_STAGE_ABORTED && s->result <= PK_FW_VERIFY &&
           (s->transfer || s->stage == PK_FW_STAGE_IDLE);
}
static inline size_t pk_fw_status_encode(uint8_t *p, size_t cap,
                                         const pk_fw_status_t *s) {
    if (!p || cap < 20 || !pk_fw_status_valid(s))
        return 0;
    pk_fw_write32(p, s->boot);
    pk_fw_write32(p + 4, s->transfer);
    p[8] = s->target;
    p[9] = s->stage;
    p[10] = s->result;
    p[11] = 0;
    pk_fw_write32(p + 12, s->received);
    pk_fw_write32(p + 16, s->programmed);
    return 20;
}
static inline bool pk_fw_status_decode(pk_fw_status_t *s, const uint8_t *p,
                                       size_t n) {
    if (!s || !p || n != 20 || p[11])
        return false;
    pk_fw_status_t x = {
        pk_fw_read32(p),      pk_fw_read32(p + 4), p[8], p[9], p[10],
        pk_fw_read32(p + 12), pk_fw_read32(p + 16)};
    if (!pk_fw_status_valid(&x))
        return false;
    *s = x;
    return true;
}
static inline size_t pk_fw_command_encode(uint8_t *p, size_t cap,
                                          const pk_fw_command_t *c) {
    if (!p || !c || cap < 8 || !c->boot || !c->transfer)
        return 0;
    pk_fw_write32(p, c->boot);
    pk_fw_write32(p + 4, c->transfer);
    return 8;
}
static inline bool pk_fw_command_decode(pk_fw_command_t *c, const uint8_t *p,
                                        size_t n) {
    if (!c || !p || n != 8 || !pk_fw_read32(p) || !pk_fw_read32(p + 4))
        return false;
    *c = (pk_fw_command_t){pk_fw_read32(p), pk_fw_read32(p + 4)};
    return true;
}
static inline size_t
pk_fw_service_request_encode(uint8_t *p, size_t cap,
                             const pk_fw_service_request_t *s) {
    if (!p || !s || cap < 10 || !s->boot || !s->request || s->action > 2)
        return 0;
    pk_fw_write32(p, s->boot);
    pk_fw_write32(p + 4, s->request);
    p[8] = s->action;
    p[9] = 0;
    return 10;
}
static inline bool pk_fw_service_request_decode(pk_fw_service_request_t *s,
                                                const uint8_t *p, size_t n) {
    if (!s || !p || n != 10 || !pk_fw_read32(p) || !pk_fw_read32(p + 4) ||
        p[8] > 2 || p[9])
        return false;
    *s = (pk_fw_service_request_t){pk_fw_read32(p), pk_fw_read32(p + 4), p[8]};
    return true;
}
static inline size_t
pk_fw_service_state_encode(uint8_t *p, size_t cap,
                           const pk_fw_service_state_t *s) {
    if (!p || !s || cap < 12 || !s->boot || !s->request || s->action > 2 ||
        s->result > PK_FW_VERIFY || s->state > 3)
        return 0;
    pk_fw_write32(p, s->boot);
    pk_fw_write32(p + 4, s->request);
    p[8] = s->action;
    p[9] = s->result;
    p[10] = s->state;
    p[11] = 0;
    return 12;
}
static inline bool pk_fw_service_state_decode(pk_fw_service_state_t *s,
                                              const uint8_t *p, size_t n) {
    if (!s || !p || n != 12 || !pk_fw_read32(p) || !pk_fw_read32(p + 4) ||
        p[8] > 2 || p[9] > PK_FW_VERIFY || p[10] > 3 || p[11])
        return false;
    *s = (pk_fw_service_state_t){pk_fw_read32(p), pk_fw_read32(p + 4), p[8],
                                 p[9], p[10]};
    return true;
}
