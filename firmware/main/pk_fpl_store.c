/*
 * pk_fpl_store.c — PKFPL1 编解码 + 唯一真源飞行计划状态 + SD 卡原子持久化。
 *
 * 所有多字节字段严格逐字节小端编解码（RISC-V 安全，无未对齐强转）。
 * 在 ESP32-P4 上将 128 腿状态与工作缓冲放入 PSRAM (EXT_RAM_BSS_ATTR)，
 * 绝不挤压宝贵的内部 early heap。
 */
#include "pk_fpl_store.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(ESP_PLATFORM)
#include "esp_attr.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "pk_sdcard.h"
#define PK_FPL_EXT_RAM EXT_RAM_BSS_ATTR
static const char *TAG = "pk_fpl";
#else
#define PK_FPL_EXT_RAM
#endif

/* ── 小端逐字节辅助（零未对齐强转）──────────────────────────────────── */
static inline void put_u16_le(uint8_t *b, size_t o, uint16_t v)
{
    b[o]     = (uint8_t)(v & 0xFFu);
    b[o + 1] = (uint8_t)((v >> 8) & 0xFFu);
}

static inline void put_u32_le(uint8_t *b, size_t o, uint32_t v)
{
    b[o]     = (uint8_t)(v & 0xFFu);
    b[o + 1] = (uint8_t)((v >> 8) & 0xFFu);
    b[o + 2] = (uint8_t)((v >> 16) & 0xFFu);
    b[o + 3] = (uint8_t)((v >> 24) & 0xFFu);
}

static inline uint16_t get_u16_le(const uint8_t *b, size_t o)
{
    return (uint16_t)((uint16_t)b[o] | ((uint16_t)b[o + 1] << 8));
}

static inline uint32_t get_u32_le(const uint8_t *b, size_t o)
{
    return (uint32_t)b[o]
         | ((uint32_t)b[o + 1] << 8)
         | ((uint32_t)b[o + 2] << 16)
         | ((uint32_t)b[o + 3] << 24);
}

static bool s_incoming_prompt = false;
static bool s_nav_armed       = true;
static bool s_missed_active   = false;
static bool s_saved_approach_valid = false;
static uint16_t s_saved_approach_leg_idx = 0;
static PK_FPL_EXT_RAM pk_fpl_plan_t s_saved_approach_plan;

static void copy_fixed_str(char *dst, size_t dst_cap, const uint8_t *src, size_t src_len)
{
    size_t n = 0;
    while (n < src_len && n + 1 < dst_cap && src[n] != 0) {
        dst[n] = (char)src[n];
        ++n;
    }
    dst[n] = '\0';
}

static void write_fixed_str(uint8_t *dst, size_t dst_len, const char *src)
{
    memset(dst, 0, dst_len);
    if (!src) return;
    size_t n = strnlen(src, dst_len);
    memcpy(dst, src, n);
}

/* ── IEEE 802.3 CRC32 (poly 0xEDB88320) ─────────────────────────────── */
uint32_t pk_fpl_crc32_update(uint32_t crc_state, const uint8_t *data, size_t len)
{
    uint32_t crc = crc_state;
    for (size_t i = 0; i < len; ++i) {
        crc ^= (uint32_t)data[i];
        for (int bit = 0; bit < 8; ++bit) {
            if (crc & 1u) {
                crc = (crc >> 1) ^ 0xEDB88320u;
            } else {
                crc >>= 1;
            }
        }
    }
    return crc;
}

uint32_t pk_fpl_crc32(const uint8_t *data, size_t len)
{
    if (!data && len > 0) return 0u;
    return pk_fpl_crc32_update(0xFFFFFFFFu, data, len) ^ 0xFFFFFFFFu;
}

/* ── UUID 编解码 ────────────────────────────────────────────────────── */
void pk_fpl_uuid_to_str(const uint8_t uuid[16], char out[37])
{
    if (!out) return;
    if (!uuid) {
        snprintf(out, 37, "00000000-0000-0000-0000-000000000000");
        return;
    }
    snprintf(out, 37,
             "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             uuid[0], uuid[1], uuid[2], uuid[3],
             uuid[4], uuid[5],
             uuid[6], uuid[7],
             uuid[8], uuid[9],
             uuid[10], uuid[11], uuid[12], uuid[13], uuid[14], uuid[15]);
}

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool pk_fpl_uuid_from_str(const char *str, uint8_t out[16])
{
    if (!str || !out) return false;
    uint8_t tmp[16];
    size_t bi = 0;
    const char *p = str;
    while (*p && bi < 16) {
        if (*p == '-') {
            ++p;
            continue;
        }
        int hi = hex_nibble(p[0]);
        int lo = p[1] ? hex_nibble(p[1]) : -1;
        if (hi < 0 || lo < 0) return false;
        tmp[bi++] = (uint8_t)((hi << 4) | lo);
        p += 2;
    }
    if (bi != 16 || *p != '\0') return false;
    memcpy(out, tmp, 16);
    return true;
}

/* ── 合法性校验 ─────────────────────────────────────────────────────── */
static bool validate_leg(const pk_fpl_leg_t *leg)
{
    if (!leg) return false;
    if (leg->lat_e7 < -900000000 || leg->lat_e7 > 900000000) return false;
    if (leg->lon_e7 < -1800000000 || leg->lon_e7 > 1800000000) return false;
    if (leg->leg_phase > PK_FPL_PHASE_MAX) return false;
    if (leg->alt_desc > PK_FPL_ALT_DESC_MAX) return false;
    return true;
}

static bool validate_airspace(const pk_fpl_airspace_t *as)
{
    if (!as || !as->valid) return false;
    if (as->shape_type > 1u || as->alt_ref > 1u) return false;
    if (as->center_lat_e7 < -900000000 || as->center_lat_e7 > 900000000) return false;
    if (as->center_lon_e7 < -1800000000 || as->center_lon_e7 > 1800000000) return false;
    if (as->shape_type == 0u) {
        if (as->vertex_count != 0u || as->radius_nm_x100 == 0u) return false;
    } else {
        if (as->vertex_count < 3u || as->vertex_count > PK_FPL_MAX_AIRSPACE_VERTS) return false;
        for (uint8_t i = 0; i < as->vertex_count; ++i) {
            if (as->verts[i].lat_e7 < -900000000 || as->verts[i].lat_e7 > 900000000) return false;
            if (as->verts[i].lon_e7 < -1800000000 || as->verts[i].lon_e7 > 1800000000) return false;
        }
    }
    return true;
}

static bool validate_holding(const pk_fpl_holding_t *h)
{
    if (!h) return false;
    if (h->lat_e7 < -900000000 || h->lat_e7 > 900000000) return false;
    if (h->lon_e7 < -1800000000 || h->lon_e7 > 1800000000) return false;
    if (h->inbound_course_d10 >= 3600u) return false;
    return true;
}

static void encode_leg_wire(uint8_t *p, const pk_fpl_leg_t *leg)
{
    memset(p, 0, PK_FPL_LEG_SIZE);
    put_u32_le(p, 0, (uint32_t)leg->lat_e7);
    put_u32_le(p, 4, (uint32_t)leg->lon_e7);
    write_fixed_str(p + 8, 8, leg->ident);
    write_fixed_str(p + 16, 8, leg->via);
    p[24] = leg->leg_phase;
    p[25] = leg->alt_desc;
    p[26] = leg->flags;
    p[27] = leg->spd_limit_kt_div2;
    put_u16_le(p, 28, (uint16_t)leg->alt1_100ft);
    put_u16_le(p, 30, (uint16_t)leg->alt2_100ft);
    put_u16_le(p, 32, leg->dtk_d10);
    put_u16_le(p, 34, leg->dist_nm_x10);
    put_u16_le(p, 36, leg->ete_min);
    put_u16_le(p, 38, 0u);
}

static void decode_leg_wire(const uint8_t *p, pk_fpl_leg_t *leg)
{
    leg->lat_e7            = (int32_t)get_u32_le(p, 0);
    leg->lon_e7            = (int32_t)get_u32_le(p, 4);
    copy_fixed_str(leg->ident, sizeof(leg->ident), p + 8, 8);
    copy_fixed_str(leg->via, sizeof(leg->via), p + 16, 8);
    leg->leg_phase         = p[24];
    leg->alt_desc          = p[25];
    leg->flags             = p[26];
    leg->spd_limit_kt_div2 = p[27];
    leg->alt1_100ft        = (int16_t)get_u16_le(p, 28);
    leg->alt2_100ft        = (int16_t)get_u16_le(p, 30);
    leg->dtk_d10           = get_u16_le(p, 32);
    leg->dist_nm_x10       = get_u16_le(p, 34);
    leg->ete_min           = get_u16_le(p, 36);
}

static bool validate_leg_wire(const uint8_t *p)
{
    int32_t lat_e7 = (int32_t)get_u32_le(p, 0);
    int32_t lon_e7 = (int32_t)get_u32_le(p, 4);
    if (lat_e7 < -900000000 || lat_e7 > 900000000) return false;
    if (lon_e7 < -1800000000 || lon_e7 > 1800000000) return false;
    if (p[24] > PK_FPL_PHASE_MAX) return false;
    if (p[25] > PK_FPL_ALT_DESC_MAX) return false;
    return true;
}

/* ── PKFPL1 编码 / 解码 ─────────────────────────────────────────────── */
pk_fpl_result_t pk_fpl_encode(const pk_fpl_plan_t *plan,
                              uint8_t *out_buf, size_t out_cap,
                              size_t *out_len, uint32_t *out_plan_crc32)
{
    if (!plan || !out_buf) return PK_FPL_RES_INVALID_ARG;
    if (plan->leg_count == 0 || plan->leg_count > PK_FPL_MAX_LEGS) {
        return plan->leg_count > PK_FPL_MAX_LEGS ? PK_FPL_RES_TOO_LARGE : PK_FPL_RES_INVALID_ARG;
    }
    if (plan->missed_count > PK_FPL_MAX_MISSED_LEGS ||
        plan->holding_count > PK_FPL_MAX_HOLDINGS) {
        return PK_FPL_RES_TOO_LARGE;
    }
    const bool has_as = plan->airspace.valid;
    size_t as_len = 0u;
    if (has_as) {
        if (!validate_airspace(&plan->airspace)) return PK_FPL_RES_INVALID_ARG;
        as_len = PK_FPL_AIRSPACE_HEADER_SIZE +
                 (size_t)plan->airspace.vertex_count * PK_FPL_AIRSPACE_VERTEX_SIZE;
    }
    const bool has_ta = (plan->missed_count > 0u || plan->holding_count > 0u);
    size_t ta_len = 0u;
    if (has_ta) {
        ta_len = PK_FPL_TERMINAL_AUX_HDR_SZ +
                 (size_t)plan->missed_count * PK_FPL_LEG_SIZE +
                 (size_t)plan->holding_count * PK_FPL_HOLDING_WIRE_SIZE;
    }
    const size_t legs_len = (size_t)plan->leg_count * PK_FPL_LEG_SIZE;
    const size_t total = PK_FPL_HEADER_SIZE + legs_len + as_len + ta_len;
    if (out_cap < total) return PK_FPL_RES_TOO_LARGE;

    uint16_t init_leg = plan->initial_active_leg;
    if (init_leg >= plan->leg_count) return PK_FPL_RES_INVALID_ARG;

    /* 1. 先编码全部航腿、可选 PKAS 训练空域块与可选 PKTA 终端区辅助块，再计算 payload_crc32 */
    uint8_t *legs_base = out_buf + PK_FPL_HEADER_SIZE;
    for (uint16_t i = 0; i < plan->leg_count; ++i) {
        const pk_fpl_leg_t *leg = &plan->legs[i];
        if (!validate_leg(leg)) return PK_FPL_RES_INVALID_ARG;
        encode_leg_wire(legs_base + (size_t)i * PK_FPL_LEG_SIZE, leg);
    }

    if (has_as) {
        uint8_t *ap = legs_base + legs_len;
        memset(ap, 0, as_len);
        memcpy(ap, PK_FPL_AIRSPACE_MAGIC, 4u);
        ap[4] = plan->airspace.shape_type;
        ap[5] = plan->airspace.alt_ref;
        ap[6] = plan->airspace.vertex_count;
        ap[7] = 0u;
        put_u32_le(ap, 8, (uint32_t)plan->airspace.center_lat_e7);
        put_u32_le(ap, 12, (uint32_t)plan->airspace.center_lon_e7);
        put_u32_le(ap, 16, plan->airspace.radius_nm_x100);
        put_u16_le(ap, 20, (uint16_t)plan->airspace.floor_100ft);
        put_u16_le(ap, 22, (uint16_t)plan->airspace.ceiling_100ft);
        write_fixed_str(ap + 24, 24, plan->airspace.name);
        for (uint8_t i = 0; i < plan->airspace.vertex_count; ++i) {
            uint8_t *vp = ap + PK_FPL_AIRSPACE_HEADER_SIZE + (size_t)i * PK_FPL_AIRSPACE_VERTEX_SIZE;
            put_u32_le(vp, 0, (uint32_t)plan->airspace.verts[i].lat_e7);
            put_u32_le(vp, 4, (uint32_t)plan->airspace.verts[i].lon_e7);
        }
    }

    if (has_ta) {
        uint8_t *tp = legs_base + legs_len + as_len;
        memset(tp, 0, ta_len);
        memcpy(tp, PK_FPL_TERMINAL_AUX_MAGIC, 4u);
        tp[4] = plan->missed_count;
        tp[5] = plan->holding_count;
        put_u16_le(tp, 6, 0u);
        uint8_t *cur = tp + PK_FPL_TERMINAL_AUX_HDR_SZ;
        for (uint8_t i = 0; i < plan->missed_count; ++i) {
            if (!validate_leg(&plan->missed_legs[i])) return PK_FPL_RES_INVALID_ARG;
            encode_leg_wire(cur, &plan->missed_legs[i]);
            cur += PK_FPL_LEG_SIZE;
        }
        for (uint8_t i = 0; i < plan->holding_count; ++i) {
            const pk_fpl_holding_t *h = &plan->holdings[i];
            if (!validate_holding(h)) return PK_FPL_RES_INVALID_ARG;
            put_u32_le(cur, 0, (uint32_t)h->lat_e7);
            put_u32_le(cur, 4, (uint32_t)h->lon_e7);
            write_fixed_str(cur + 8, 8, h->ident);
            put_u16_le(cur, 16, h->inbound_course_d10);
            put_u16_le(cur, 18, h->leg_dist_nm_x10);
            put_u16_le(cur, 20, (uint16_t)h->alt1_100ft);
            cur[22] = h->spd_limit_kt_div2;
            cur[23] = h->flags;
            put_u16_le(cur, 24, (uint16_t)h->mag_var_x10);
            cur += PK_FPL_HOLDING_WIRE_SIZE;
        }
    }

    const uint32_t payload_crc = pk_fpl_crc32(legs_base, legs_len + as_len + ta_len);

    /* 2. 编码 64 字节固定头 */
    memset(out_buf, 0, PK_FPL_HEADER_SIZE);
    memcpy(out_buf, PK_FPL_MAGIC, PK_FPL_MAGIC_LEN);
    out_buf[6] = PK_FPL_VERSION;
    out_buf[7] = (uint8_t)((plan->flags & ~(PK_FPL_FLAG_HAS_AIRSPACE | PK_FPL_FLAG_HAS_TERM_AUX)) |
                           (has_as ? PK_FPL_FLAG_HAS_AIRSPACE : 0u) |
                           (has_ta ? PK_FPL_FLAG_HAS_TERM_AUX : 0u));
    memcpy(out_buf + 8, plan->plan_uuid, 16);
    put_u32_le(out_buf, 24, plan->revision);
    put_u32_le(out_buf, 28, payload_crc);
    write_fixed_str(out_buf + 32, 8, plan->dep_icao);
    write_fixed_str(out_buf + 40, 8, plan->dest_icao);
    write_fixed_str(out_buf + 48, 4, plan->dep_rwy);
    write_fixed_str(out_buf + 52, 4, plan->arr_rwy);
    put_u16_le(out_buf, 56, plan->cruise_alt_100ft);
    put_u16_le(out_buf, 58, plan->cruise_tas_kt);
    put_u16_le(out_buf, 60, plan->leg_count);
    put_u16_le(out_buf, 62, init_leg);

    if (out_len) *out_len = total;
    if (out_plan_crc32) *out_plan_crc32 = pk_fpl_crc32(out_buf, total);
    return PK_FPL_RES_OK;
}

pk_fpl_result_t pk_fpl_validate_wire(const uint8_t *buf, size_t len)
{
    if (!buf) return PK_FPL_RES_INVALID_ARG;
    if (len < PK_FPL_HEADER_SIZE + PK_FPL_LEG_SIZE) return PK_FPL_RES_INVALID_ARG;
    if (len > PK_FPL_MAX_WIRE_LEN) return PK_FPL_RES_TOO_LARGE;

    if (memcmp(buf, PK_FPL_MAGIC, PK_FPL_MAGIC_LEN) != 0) return PK_FPL_RES_INVALID_ARG;
    if (buf[6] != PK_FPL_VERSION) return PK_FPL_RES_INVALID_ARG;

    const uint16_t leg_count = get_u16_le(buf, 60);
    if (leg_count == 0 || leg_count > PK_FPL_MAX_LEGS) {
        return leg_count > PK_FPL_MAX_LEGS ? PK_FPL_RES_TOO_LARGE : PK_FPL_RES_INVALID_ARG;
    }
    const bool has_as = (buf[7] & PK_FPL_FLAG_HAS_AIRSPACE) != 0u;
    const bool has_ta = (buf[7] & PK_FPL_FLAG_HAS_TERM_AUX) != 0u;
    const size_t legs_len = (size_t)leg_count * PK_FPL_LEG_SIZE;
    size_t cursor = PK_FPL_HEADER_SIZE + legs_len;
    if (len < cursor) return PK_FPL_RES_INVALID_ARG;
    if (!has_as && !has_ta && len != cursor) return PK_FPL_RES_INVALID_ARG;

    const uint16_t init_leg = get_u16_le(buf, 62);
    if (init_leg >= leg_count) return PK_FPL_RES_INVALID_ARG;

    const uint32_t expected_payload_crc = get_u32_le(buf, 28);
    const uint8_t *legs_base = buf + PK_FPL_HEADER_SIZE;
    const uint32_t actual_payload_crc = pk_fpl_crc32(legs_base, len - PK_FPL_HEADER_SIZE);
    if (actual_payload_crc != expected_payload_crc) return PK_FPL_RES_CRC_MISMATCH;

    for (uint16_t i = 0; i < leg_count; ++i) {
        if (!validate_leg_wire(legs_base + (size_t)i * PK_FPL_LEG_SIZE)) {
            return PK_FPL_RES_INVALID_ARG;
        }
    }

    if (has_as) {
        if (len < cursor + PK_FPL_AIRSPACE_HEADER_SIZE) return PK_FPL_RES_INVALID_ARG;
        const uint8_t *ap = buf + cursor;
        if (memcmp(ap, PK_FPL_AIRSPACE_MAGIC, 4u) != 0) return PK_FPL_RES_INVALID_ARG;
        const uint8_t shape_type = ap[4];
        const uint8_t alt_ref    = ap[5];
        const uint8_t vcnt       = ap[6];
        if (shape_type > 1u || alt_ref > 1u) return PK_FPL_RES_INVALID_ARG;
        if (shape_type == 0u && (vcnt != 0u || get_u32_le(ap, 16) == 0u)) return PK_FPL_RES_INVALID_ARG;
        if (shape_type == 1u && (vcnt < 3u || vcnt > PK_FPL_MAX_AIRSPACE_VERTS)) return PK_FPL_RES_INVALID_ARG;
        const size_t as_len = PK_FPL_AIRSPACE_HEADER_SIZE + (size_t)vcnt * PK_FPL_AIRSPACE_VERTEX_SIZE;
        if (len < cursor + as_len) return PK_FPL_RES_INVALID_ARG;
        int32_t clat = (int32_t)get_u32_le(ap, 8);
        int32_t clon = (int32_t)get_u32_le(ap, 12);
        if (clat < -900000000 || clat > 900000000 || clon < -1800000000 || clon > 1800000000) {
            return PK_FPL_RES_INVALID_ARG;
        }
        for (uint8_t i = 0; i < vcnt; ++i) {
            const uint8_t *vp = ap + PK_FPL_AIRSPACE_HEADER_SIZE + (size_t)i * PK_FPL_AIRSPACE_VERTEX_SIZE;
            int32_t vlat = (int32_t)get_u32_le(vp, 0);
            int32_t vlon = (int32_t)get_u32_le(vp, 4);
            if (vlat < -900000000 || vlat > 900000000 || vlon < -1800000000 || vlon > 1800000000) {
                return PK_FPL_RES_INVALID_ARG;
            }
        }
        cursor += as_len;
    }

    if (has_ta) {
        if (len < cursor + PK_FPL_TERMINAL_AUX_HDR_SZ) return PK_FPL_RES_INVALID_ARG;
        const uint8_t *tp = buf + cursor;
        if (memcmp(tp, PK_FPL_TERMINAL_AUX_MAGIC, 4u) != 0) return PK_FPL_RES_INVALID_ARG;
        const uint8_t mcnt = tp[4];
        const uint8_t hcnt = tp[5];
        if (mcnt > PK_FPL_MAX_MISSED_LEGS || hcnt > PK_FPL_MAX_HOLDINGS) return PK_FPL_RES_TOO_LARGE;
        const size_t ta_len = PK_FPL_TERMINAL_AUX_HDR_SZ +
                              (size_t)mcnt * PK_FPL_LEG_SIZE +
                              (size_t)hcnt * PK_FPL_HOLDING_WIRE_SIZE;
        if (len < cursor + ta_len) return PK_FPL_RES_INVALID_ARG;
        const uint8_t *cur = tp + PK_FPL_TERMINAL_AUX_HDR_SZ;
        for (uint8_t i = 0; i < mcnt; ++i) {
            if (!validate_leg_wire(cur)) return PK_FPL_RES_INVALID_ARG;
            cur += PK_FPL_LEG_SIZE;
        }
        for (uint8_t i = 0; i < hcnt; ++i) {
            int32_t hlat = (int32_t)get_u32_le(cur, 0);
            int32_t hlon = (int32_t)get_u32_le(cur, 4);
            uint16_t inb = get_u16_le(cur, 16);
            if (hlat < -900000000 || hlat > 900000000 ||
                hlon < -1800000000 || hlon > 1800000000 || inb >= 3600u) {
                return PK_FPL_RES_INVALID_ARG;
            }
            cur += PK_FPL_HOLDING_WIRE_SIZE;
        }
        cursor += ta_len;
    }

    return (cursor == len) ? PK_FPL_RES_OK : PK_FPL_RES_INVALID_ARG;
}

pk_fpl_result_t pk_fpl_decode(const uint8_t *buf, size_t len, pk_fpl_plan_t *out)
{
    if (!buf || !out) return PK_FPL_RES_INVALID_ARG;
    pk_fpl_result_t vres = pk_fpl_validate_wire(buf, len);
    if (vres != PK_FPL_RES_OK) return vres;

    const uint16_t leg_count = get_u16_le(buf, 60);
    const uint16_t init_leg  = get_u16_le(buf, 62);
    const bool has_as = (buf[7] & PK_FPL_FLAG_HAS_AIRSPACE) != 0u;
    const bool has_ta = (buf[7] & PK_FPL_FLAG_HAS_TERM_AUX) != 0u;
    const uint8_t *legs_base = buf + PK_FPL_HEADER_SIZE;
    size_t cursor = PK_FPL_HEADER_SIZE + (size_t)leg_count * PK_FPL_LEG_SIZE;

    memset(out, 0, sizeof(*out));
    out->flags = buf[7];
    memcpy(out->plan_uuid, buf + 8, 16);
    out->revision           = get_u32_le(buf, 24);
    out->payload_crc32      = get_u32_le(buf, 28);
    out->plan_crc32         = pk_fpl_crc32(buf, len);
    copy_fixed_str(out->dep_icao, sizeof(out->dep_icao), buf + 32, 8);
    copy_fixed_str(out->dest_icao, sizeof(out->dest_icao), buf + 40, 8);
    copy_fixed_str(out->dep_rwy, sizeof(out->dep_rwy), buf + 48, 4);
    copy_fixed_str(out->arr_rwy, sizeof(out->arr_rwy), buf + 52, 4);
    out->cruise_alt_100ft   = get_u16_le(buf, 56);
    out->cruise_tas_kt      = get_u16_le(buf, 58);
    out->leg_count          = leg_count;
    out->initial_active_leg = init_leg;

    for (uint16_t i = 0; i < leg_count; ++i) {
        decode_leg_wire(legs_base + (size_t)i * PK_FPL_LEG_SIZE, &out->legs[i]);
    }

    if (has_as) {
        const uint8_t *ap = buf + cursor;
        out->airspace.valid          = true;
        out->airspace.shape_type     = ap[4];
        out->airspace.alt_ref        = ap[5];
        out->airspace.vertex_count   = ap[6];
        out->airspace.center_lat_e7  = (int32_t)get_u32_le(ap, 8);
        out->airspace.center_lon_e7  = (int32_t)get_u32_le(ap, 12);
        out->airspace.radius_nm_x100 = get_u32_le(ap, 16);
        out->airspace.floor_100ft    = (int16_t)get_u16_le(ap, 20);
        out->airspace.ceiling_100ft  = (int16_t)get_u16_le(ap, 22);
        copy_fixed_str(out->airspace.name, sizeof(out->airspace.name), ap + 24, 24);
        for (uint8_t i = 0; i < out->airspace.vertex_count && i < PK_FPL_MAX_AIRSPACE_VERTS; ++i) {
            const uint8_t *vp = ap + PK_FPL_AIRSPACE_HEADER_SIZE + (size_t)i * PK_FPL_AIRSPACE_VERTEX_SIZE;
            out->airspace.verts[i].lat_e7 = (int32_t)get_u32_le(vp, 0);
            out->airspace.verts[i].lon_e7 = (int32_t)get_u32_le(vp, 4);
        }
        cursor += PK_FPL_AIRSPACE_HEADER_SIZE +
                  (size_t)out->airspace.vertex_count * PK_FPL_AIRSPACE_VERTEX_SIZE;
    }

    if (has_ta) {
        const uint8_t *tp = buf + cursor;
        out->missed_count  = tp[4];
        out->holding_count = tp[5];
        const uint8_t *cur = tp + PK_FPL_TERMINAL_AUX_HDR_SZ;
        for (uint8_t i = 0; i < out->missed_count; ++i) {
            decode_leg_wire(cur, &out->missed_legs[i]);
            cur += PK_FPL_LEG_SIZE;
        }
        for (uint8_t i = 0; i < out->holding_count; ++i) {
            pk_fpl_holding_t *h = &out->holdings[i];
            h->lat_e7             = (int32_t)get_u32_le(cur, 0);
            h->lon_e7             = (int32_t)get_u32_le(cur, 4);
            copy_fixed_str(h->ident, sizeof(h->ident), cur + 8, 8);
            h->inbound_course_d10 = get_u16_le(cur, 16);
            h->leg_dist_nm_x10    = get_u16_le(cur, 18);
            h->alt1_100ft         = (int16_t)get_u16_le(cur, 20);
            h->spd_limit_kt_div2  = cur[22];
            h->flags              = cur[23];
            h->mag_var_x10        = (int16_t)get_u16_le(cur, 24);
            cur += PK_FPL_HOLDING_WIRE_SIZE;
        }
    }

    return PK_FPL_RES_OK;
}

/* ── 运行时单一真源状态与持久化 ─────────────────────────────────────── */
static PK_FPL_EXT_RAM pk_fpl_state_t s_state;
static PK_FPL_EXT_RAM pk_fpl_plan_t  s_decode_scratch;
static PK_FPL_EXT_RAM uint8_t        s_wire_scratch[PK_FPL_MAX_WIRE_LEN];

static char s_storage_dir[128] = "/sdcard/fpl";
static bool s_inited;
static bool s_sd_autoload_done;
static pk_fpl_change_cb_t s_change_cb;

#if defined(ESP_PLATFORM)
static StaticSemaphore_t s_lock_buf;
static SemaphoreHandle_t s_lock;

static void store_lock(void)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void store_unlock(void)
{
    if (s_lock) xSemaphoreGive(s_lock);
}
#else
static void store_lock(void) {}
static void store_unlock(void) {}
#endif

static void notify_change(uint32_t epoch)
{
    pk_fpl_change_cb_t cb = s_change_cb;
    if (cb) cb(epoch);
}

static bool build_paths(char *bin_path, size_t bin_cap,
                        char *tmp_path, size_t tmp_cap,
                        char *bak_path, size_t bak_cap)
{
    int n1 = snprintf(bin_path, bin_cap, "%s/active.bin", s_storage_dir);
    int n2 = snprintf(tmp_path, tmp_cap, "%s/active.tmp", s_storage_dir);
    int n3 = snprintf(bak_path, bak_cap, "%s/active.bak", s_storage_dir);
    return n1 > 0 && (size_t)n1 < bin_cap &&
           n2 > 0 && (size_t)n2 < tmp_cap &&
           n3 > 0 && (size_t)n3 < bak_cap;
}

/* 原子持久化到 active.bin（兼容 POSIX rename 与 ESP-IDF FATFS f_rename）。
 * 必须在调用方已确保无需持内存状态锁的情况下调用（或仅做短盘写）。 */
static pk_fpl_result_t persist_wire_atomic(const uint8_t *wire, size_t len)
{
    if (s_storage_dir[0] == '\0') return PK_FPL_RES_OK;

#if defined(ESP_PLATFORM)
    if (!pk_sdcard_is_mounted()) {
        ESP_LOGW(TAG, "SD not mounted; active flight plan kept in RAM only");
        return PK_FPL_RES_OK;
    }
    if (!pk_sdcard_io_acquire()) {
        ESP_LOGW(TAG, "SD IO acquire failed; cannot persist active.bin");
        return PK_FPL_RES_IO_ERR;
    }
#endif

    pk_fpl_result_t res = PK_FPL_RES_IO_ERR;
    char bin_path[160], tmp_path[160], bak_path[160];
    if (!build_paths(bin_path, sizeof(bin_path),
                     tmp_path, sizeof(tmp_path),
                     bak_path, sizeof(bak_path))) {
        goto out;
    }

    if (mkdir(s_storage_dir, 0755) != 0 && errno != EEXIST) {
        goto out;
    }

    FILE *f = fopen(tmp_path, "wb");
    if (!f) goto out;

    const size_t written = fwrite(wire, 1, len, f);
    const int flush_rc = fflush(f);
    const int sync_rc = (written == len && flush_rc == 0) ? fsync(fileno(f)) : -1;
    const int close_rc = fclose(f);

    if (written != len || flush_rc != 0 || sync_rc != 0 || close_rc != 0) {
        unlink(tmp_path);
        goto out;
    }

    /* POSIX 下直接原子替换；FATFS 目标已存在时返回 EEXIST，走 .bak 安全回滚换入 */
    if (rename(tmp_path, bin_path) == 0) {
        res = PK_FPL_RES_OK;
    } else if (errno == EEXIST || errno == EACCES) {
        unlink(bak_path);
        bool backed_up = (rename(bin_path, bak_path) == 0);
        if (rename(tmp_path, bin_path) == 0) {
            if (backed_up) unlink(bak_path);
            res = PK_FPL_RES_OK;
        } else {
            if (backed_up) (void)rename(bak_path, bin_path);
            unlink(tmp_path);
        }
    } else {
        unlink(tmp_path);
    }

out:
#if defined(ESP_PLATFORM)
    pk_sdcard_io_release();
#endif
    return res;
}

static void delete_persisted_file(void)
{
    if (s_storage_dir[0] == '\0') return;
#if defined(ESP_PLATFORM)
    if (!pk_sdcard_is_mounted()) return;
    if (!pk_sdcard_io_acquire()) return;
#endif
    char bin_path[160], tmp_path[160], bak_path[160];
    if (build_paths(bin_path, sizeof(bin_path),
                    tmp_path, sizeof(tmp_path),
                    bak_path, sizeof(bak_path))) {
        unlink(bin_path);
        unlink(tmp_path);
        unlink(bak_path);
    }
#if defined(ESP_PLATFORM)
    pk_sdcard_io_release();
#endif
}

static bool load_from_disk_locked(void)
{
    if (s_storage_dir[0] == '\0') return false;
#if defined(ESP_PLATFORM)
    if (!pk_sdcard_is_mounted()) return false;
    if (!pk_sdcard_io_acquire()) return false;
#endif

    bool loaded = false;
    char bin_path[160], tmp_path[160], bak_path[160];
    if (!build_paths(bin_path, sizeof(bin_path),
                     tmp_path, sizeof(tmp_path),
                     bak_path, sizeof(bak_path))) {
        goto out;
    }

    struct stat st;
    if (stat(bin_path, &st) != 0 || !S_ISREG(st.st_mode)) {
        goto out;
    }
    if (st.st_size < (off_t)(PK_FPL_HEADER_SIZE + PK_FPL_LEG_SIZE) ||
        st.st_size > (off_t)PK_FPL_MAX_WIRE_LEN) {
        goto out;
    }

    FILE *f = fopen(bin_path, "rb");
    if (!f) goto out;
    const size_t flen = (size_t)st.st_size;
    const size_t got = fread(s_wire_scratch, 1, flen, f);
    fclose(f);

    if (got == flen && pk_fpl_decode(s_wire_scratch, flen, &s_decode_scratch) == PK_FPL_RES_OK) {
        s_state.has_plan       = true;
        s_state.plan           = s_decode_scratch;
        s_state.active_leg_idx = s_decode_scratch.initial_active_leg;
        memset(&s_state.direct_to, 0, sizeof(s_state.direct_to));
        s_state.state_epoch++;
        loaded = true;
    }

out:
#if defined(ESP_PLATFORM)
    pk_sdcard_io_release();
    if (loaded) {
        ESP_LOGI(TAG, "restored active flight plan %s->%s (%u legs, rev=%lu, crc=%08lx)",
                 s_state.plan.dep_icao, s_state.plan.dest_icao,
                 (unsigned)s_state.plan.leg_count,
                 (unsigned long)s_state.plan.revision,
                 (unsigned long)s_state.plan.plan_crc32);
    }
#endif
    return loaded;
}

void pk_fpl_store_init(const char *dir_override)
{
    store_lock();
    if (dir_override) {
        snprintf(s_storage_dir, sizeof(s_storage_dir), "%s", dir_override);
    } else {
        snprintf(s_storage_dir, sizeof(s_storage_dir), "/sdcard/fpl");
    }
    if (!s_inited) {
        memset(&s_state, 0, sizeof(s_state));
        s_state.auto_seq_enabled = true;
        s_inited = true;
    }
    s_sd_autoload_done = false;
    bool loaded = false;
    if (!s_state.has_plan) {
        loaded = load_from_disk_locked();
        if (loaded) s_sd_autoload_done = true;
    }
    uint32_t epoch = s_state.state_epoch;
    store_unlock();
    if (loaded) notify_change(epoch);
}

void pk_fpl_store_reset_for_test(void)
{
    store_lock();
    memset(&s_state, 0, sizeof(s_state));
    s_state.auto_seq_enabled = true;
    s_inited = true;
    s_sd_autoload_done = false;
    s_change_cb = NULL;
    s_missed_active = false;
    s_saved_approach_valid = false;
    store_unlock();
}

void pk_fpl_store_try_autoload_sd(void)
{
#if defined(ESP_PLATFORM)
    if (s_sd_autoload_done || !pk_sdcard_is_mounted()) return;
#else
    if (s_sd_autoload_done) return;
#endif
    store_lock();
    bool loaded = false;
    if (!s_sd_autoload_done) {
        s_sd_autoload_done = true;
        if (!s_state.has_plan) {
            loaded = load_from_disk_locked();
        }
    }
    uint32_t epoch = s_state.state_epoch;
    store_unlock();
    if (loaded) notify_change(epoch);
}

pk_fpl_result_t pk_fpl_store_apply_wire(const uint8_t *wire, size_t len,
                                        bool *out_idempotent)
{
    if (out_idempotent) *out_idempotent = false;
    if (!wire) return PK_FPL_RES_INVALID_ARG;

    store_lock();
    if (!s_inited) {
        memset(&s_state, 0, sizeof(s_state));
        s_state.auto_seq_enabled = true;
        s_inited = true;
    }

    pk_fpl_result_t dec = pk_fpl_decode(wire, len, &s_decode_scratch);
    if (dec != PK_FPL_RES_OK) {
        store_unlock();
        return dec;
    }

    /* 幂等判断：同 UUID + 同 revision + 同完整 CRC32 直接返回 OK，不重复写卡也不重置当前腿 */
    if (s_state.has_plan &&
        memcmp(s_state.plan.plan_uuid, s_decode_scratch.plan_uuid, 16) == 0 &&
        s_state.plan.revision == s_decode_scratch.revision &&
        s_state.plan.plan_crc32 == s_decode_scratch.plan_crc32) {
        if (out_idempotent) *out_idempotent = true;
        store_unlock();
        return PK_FPL_RES_OK;
    }

    /* 原子落盘失败绝不覆盖当前激活计划 */
    pk_fpl_result_t io_res = persist_wire_atomic(wire, len);
    if (io_res != PK_FPL_RES_OK) {
        store_unlock();
        return io_res;
    }

    s_state.has_plan       = true;
    s_state.plan           = s_decode_scratch;
    s_state.active_leg_idx = s_decode_scratch.initial_active_leg;
    memset(&s_state.direct_to, 0, sizeof(s_state.direct_to));
    s_missed_active        = (s_decode_scratch.leg_count >= 2u &&
                              strcmp(s_decode_scratch.legs[1].via, "MISSED") == 0);
    if (!s_missed_active) {
        s_saved_approach_valid = false;
    }
    s_state.state_epoch++;
    s_sd_autoload_done = true;
    uint32_t epoch = s_state.state_epoch;

#if defined(ESP_PLATFORM)
    ESP_LOGI(TAG, "activated flight plan %s->%s (%u legs, rev=%lu, crc=%08lx, init_leg=%u)",
             s_state.plan.dep_icao, s_state.plan.dest_icao,
             (unsigned)s_state.plan.leg_count,
             (unsigned long)s_state.plan.revision,
             (unsigned long)s_state.plan.plan_crc32,
             (unsigned)s_state.active_leg_idx);
#endif
    store_unlock();

    notify_change(epoch);
    return PK_FPL_RES_OK;
}

pk_fpl_result_t pk_fpl_store_apply_plan(const pk_fpl_plan_t *plan,
                                        bool *out_idempotent)
{
    if (!plan) return PK_FPL_RES_INVALID_ARG;
    store_lock();
    size_t wire_len = 0;
    pk_fpl_result_t enc = pk_fpl_encode(plan, s_wire_scratch, sizeof(s_wire_scratch),
                                        &wire_len, NULL);
    if (enc != PK_FPL_RES_OK) {
        store_unlock();
        return enc;
    }
    /* 在锁内已编码到 s_wire_scratch，直接走内部校验和落盘 */
    pk_fpl_result_t dec = pk_fpl_decode(s_wire_scratch, wire_len, &s_decode_scratch);
    if (dec != PK_FPL_RES_OK) {
        store_unlock();
        return dec;
    }
    if (out_idempotent) *out_idempotent = false;
    if (s_state.has_plan &&
        memcmp(s_state.plan.plan_uuid, s_decode_scratch.plan_uuid, 16) == 0 &&
        s_state.plan.revision == s_decode_scratch.revision &&
        s_state.plan.plan_crc32 == s_decode_scratch.plan_crc32) {
        if (out_idempotent) *out_idempotent = true;
        store_unlock();
        return PK_FPL_RES_OK;
    }
    pk_fpl_result_t io_res = persist_wire_atomic(s_wire_scratch, wire_len);
    if (io_res != PK_FPL_RES_OK) {
        store_unlock();
        return io_res;
    }
    if (!s_inited) {
        s_state.auto_seq_enabled = true;
        s_inited = true;
    }
    s_state.has_plan       = true;
    s_state.plan           = s_decode_scratch;
    s_state.active_leg_idx = s_decode_scratch.initial_active_leg;
    memset(&s_state.direct_to, 0, sizeof(s_state.direct_to));
    s_missed_active        = (s_decode_scratch.leg_count >= 2u &&
                              strcmp(s_decode_scratch.legs[1].via, "MISSED") == 0);
    if (!s_missed_active) {
        s_saved_approach_valid = false;
    }
    s_state.state_epoch++;
    s_sd_autoload_done = true;
    uint32_t epoch = s_state.state_epoch;
    store_unlock();

    notify_change(epoch);
    return PK_FPL_RES_OK;
}

pk_fpl_result_t pk_fpl_store_clear(void)
{
    store_lock();
    delete_persisted_file();
    const bool keep_auto_seq = s_inited ? s_state.auto_seq_enabled : true;
    const uint32_t next_epoch = s_state.state_epoch + 1u;
    memset(&s_state, 0, sizeof(s_state));
    s_state.auto_seq_enabled = keep_auto_seq;
    s_state.state_epoch      = next_epoch;
    s_inited = true;
    s_sd_autoload_done = true;
    s_incoming_prompt = false;
    s_nav_armed = true;
    s_missed_active = false;
    s_saved_approach_valid = false;
    store_unlock();

    notify_change(next_epoch);
    return PK_FPL_RES_OK;
}

pk_fpl_result_t pk_fpl_store_set_active_leg(uint16_t leg_idx)
{
    store_lock();
    if (!s_state.has_plan) {
        store_unlock();
        return PK_FPL_RES_NO_PLAN;
    }
    if (leg_idx >= s_state.plan.leg_count) {
        store_unlock();
        return PK_FPL_RES_INVALID_ARG;
    }
    s_state.active_leg_idx   = leg_idx;
    s_state.direct_to.active = false;
    s_state.state_epoch++;
    uint32_t epoch = s_state.state_epoch;
    store_unlock();

    notify_change(epoch);
    return PK_FPL_RES_OK;
}

pk_fpl_result_t pk_fpl_store_step_leg(int delta)
{
    store_lock();
    if (!s_state.has_plan) {
        store_unlock();
        return PK_FPL_RES_NO_PLAN;
    }
    int next = (int)s_state.active_leg_idx + delta;
    if (next < 0) next = 0;
    if (next >= (int)s_state.plan.leg_count) next = (int)s_state.plan.leg_count - 1;
    s_state.active_leg_idx   = (uint16_t)next;
    s_state.direct_to.active = false;
    s_state.state_epoch++;
    uint32_t epoch = s_state.state_epoch;
    store_unlock();

    notify_change(epoch);
    return PK_FPL_RES_OK;
}

pk_fpl_result_t pk_fpl_store_set_direct_to(double from_lat, double from_lon,
                                           bool from_valid,
                                           double to_lat, double to_lon,
                                           const char *ident)
{
    if (to_lat < -90.0 || to_lat > 90.0 || to_lon < -180.0 || to_lon > 180.0) {
        return PK_FPL_RES_INVALID_ARG;
    }
    store_lock();
    if (!s_inited) {
        memset(&s_state, 0, sizeof(s_state));
        s_state.auto_seq_enabled = true;
        s_inited = true;
    }
    s_state.direct_to.active     = true;
    s_state.direct_to.from_valid = from_valid &&
                                   from_lat >= -90.0 && from_lat <= 90.0 &&
                                   from_lon >= -180.0 && from_lon <= 180.0;
    s_state.direct_to.from_lat   = s_state.direct_to.from_valid ? from_lat : 0.0;
    s_state.direct_to.from_lon   = s_state.direct_to.from_valid ? from_lon : 0.0;
    s_state.direct_to.to_lat     = to_lat;
    s_state.direct_to.to_lon     = to_lon;
    memset(s_state.direct_to.ident, 0, sizeof(s_state.direct_to.ident));
    if (ident && ident[0]) {
        snprintf(s_state.direct_to.ident, sizeof(s_state.direct_to.ident), "%.8s", ident);
    } else {
        snprintf(s_state.direct_to.ident, sizeof(s_state.direct_to.ident), "DCT");
    }
    s_state.state_epoch++;
    uint32_t epoch = s_state.state_epoch;
    store_unlock();

    notify_change(epoch);
    return PK_FPL_RES_OK;
}

pk_fpl_result_t pk_fpl_store_cancel_direct_to(void)
{
    store_lock();
    if (!s_state.direct_to.active) {
        store_unlock();
        return PK_FPL_RES_OK;
    }
    s_state.direct_to.active = false;
    s_state.state_epoch++;
    uint32_t epoch = s_state.state_epoch;
    store_unlock();

    notify_change(epoch);
    return PK_FPL_RES_OK;
}

void pk_fpl_store_set_auto_seq(bool enabled)
{
    store_lock();
    if (!s_inited) {
        memset(&s_state, 0, sizeof(s_state));
        s_inited = true;
    }
    s_state.auto_seq_enabled = enabled;
    s_state.state_epoch++;
    uint32_t epoch = s_state.state_epoch;
    store_unlock();
    notify_change(epoch);
}

static void fill_summary_locked(pk_fpl_summary_t *out)
{
    memset(out, 0, sizeof(*out));
    out->has_plan         = s_state.has_plan;
    out->auto_seq_enabled = s_inited ? s_state.auto_seq_enabled : true;
    out->state_epoch      = s_state.state_epoch;
    out->direct_to        = s_state.direct_to;
    if (s_state.has_plan) {
        out->flags            = s_state.plan.flags;
        memcpy(out->plan_uuid, s_state.plan.plan_uuid, 16);
        out->revision         = s_state.plan.revision;
        out->plan_crc32       = s_state.plan.plan_crc32;
        out->payload_crc32    = s_state.plan.payload_crc32;
        memcpy(out->dep_icao, s_state.plan.dep_icao, sizeof(out->dep_icao));
        memcpy(out->dest_icao, s_state.plan.dest_icao, sizeof(out->dest_icao));
        memcpy(out->dep_rwy, s_state.plan.dep_rwy, sizeof(out->dep_rwy));
        memcpy(out->arr_rwy, s_state.plan.arr_rwy, sizeof(out->arr_rwy));
        out->cruise_alt_100ft = s_state.plan.cruise_alt_100ft;
        out->cruise_tas_kt    = s_state.plan.cruise_tas_kt;
        out->leg_count            = s_state.plan.leg_count;
        out->active_leg_idx       = s_state.active_leg_idx;
        out->missed_count         = s_state.plan.missed_count;
        out->holding_count        = s_state.plan.holding_count;
        out->missed_active        = s_missed_active;
        out->can_restore_approach = s_missed_active && s_saved_approach_valid;
    }
}

void pk_fpl_store_get_summary(pk_fpl_summary_t *out)
{
    if (!out) return;
    store_lock();
    fill_summary_locked(out);
    store_unlock();
}

bool pk_fpl_store_get_leg(uint16_t idx, pk_fpl_leg_t *out)
{
    if (!out) return false;
    store_lock();
    bool ok = s_state.has_plan && idx < s_state.plan.leg_count;
    if (ok) *out = s_state.plan.legs[idx];
    store_unlock();
    return ok;
}

bool pk_fpl_store_get_airspace(pk_fpl_airspace_t *out)
{
    if (!out) return false;
    store_lock();
    bool ok = s_state.has_plan && s_state.plan.airspace.valid;
    if (ok) {
        *out = s_state.plan.airspace;
    } else {
        memset(out, 0, sizeof(*out));
    }
    store_unlock();
    return ok;
}

uint8_t pk_fpl_store_copy_missed_legs(pk_fpl_leg_t *out_legs, uint8_t max_legs)
{
    if (!out_legs || max_legs == 0u) return 0u;
    store_lock();
    uint8_t n = 0u;
    if (s_state.has_plan && s_state.plan.missed_count > 0u) {
        n = s_state.plan.missed_count < max_legs ? s_state.plan.missed_count : max_legs;
        memcpy(out_legs, s_state.plan.missed_legs, (size_t)n * sizeof(pk_fpl_leg_t));
    }
    store_unlock();
    return n;
}

uint8_t pk_fpl_store_copy_holdings(pk_fpl_holding_t *out_holdings, uint8_t max_holdings)
{
    if (!out_holdings || max_holdings == 0u) return 0u;
    store_lock();
    uint8_t n = 0u;
    if (s_state.has_plan && s_state.plan.holding_count > 0u) {
        n = s_state.plan.holding_count < max_holdings ? s_state.plan.holding_count : max_holdings;
        memcpy(out_holdings, s_state.plan.holdings, (size_t)n * sizeof(pk_fpl_holding_t));
    }
    store_unlock();
    return n;
}

pk_fpl_result_t pk_fpl_store_activate_missed_approach(void)
{
    store_lock();
    if (!s_state.has_plan || s_state.plan.missed_count == 0u) {
        store_unlock();
        return PK_FPL_RES_NO_PLAN;
    }
    if (!s_missed_active) {
        s_saved_approach_plan    = s_state.plan;
        s_saved_approach_leg_idx = s_state.active_leg_idx;
        s_saved_approach_valid   = true;
    }

    pk_fpl_plan_t ga = s_state.plan;
    ga.revision = s_state.plan.revision + 1u;
    /* 起点取当前计划终点（跑道/复飞点），紧接全部复飞航段 */
    const pk_fpl_leg_t *anchor = &s_state.plan.legs[s_state.plan.leg_count - 1u];
    memset(ga.legs, 0, sizeof(ga.legs));
    ga.legs[0]           = *anchor;
    ga.legs[0].leg_phase = PK_FPL_PHASE_DEST;
    snprintf(ga.legs[0].via, sizeof(ga.legs[0].via), "MAP");
    uint16_t cnt = 1u;
    for (uint8_t i = 0; i < s_state.plan.missed_count && cnt < PK_FPL_MAX_LEGS; ++i) {
        ga.legs[cnt]           = s_state.plan.missed_legs[i];
        ga.legs[cnt].leg_phase = PK_FPL_PHASE_ALT;
        snprintf(ga.legs[cnt].via, sizeof(ga.legs[cnt].via), "MISSED");
        ++cnt;
    }
    ga.leg_count          = cnt;
    ga.initial_active_leg = (cnt > 1u) ? 1u : 0u;
    /* 保留原复飞与等待航线便于地图继续展示 Racetrack */
    size_t wire_len = 0u;
    pk_fpl_result_t enc = pk_fpl_encode(&ga, s_wire_scratch, sizeof(s_wire_scratch), &wire_len, NULL);
    if (enc != PK_FPL_RES_OK) {
        store_unlock();
        return enc;
    }
    pk_fpl_result_t dec = pk_fpl_decode(s_wire_scratch, wire_len, &s_decode_scratch);
    if (dec != PK_FPL_RES_OK) {
        store_unlock();
        return dec;
    }
    (void)persist_wire_atomic(s_wire_scratch, wire_len);
    s_state.has_plan       = true;
    s_state.plan           = s_decode_scratch;
    s_state.active_leg_idx = s_decode_scratch.initial_active_leg;
    memset(&s_state.direct_to, 0, sizeof(s_state.direct_to));
    s_missed_active        = true;
    s_nav_armed            = true;
    s_state.state_epoch++;
    uint32_t epoch = s_state.state_epoch;
    store_unlock();

    notify_change(epoch);
    return PK_FPL_RES_OK;
}

pk_fpl_result_t pk_fpl_store_restore_approach(void)
{
    store_lock();
    if (!s_missed_active || !s_saved_approach_valid) {
        store_unlock();
        return PK_FPL_RES_NO_PLAN;
    }
    pk_fpl_plan_t prev = s_saved_approach_plan;
    prev.revision = s_state.plan.revision + 1u;
    size_t wire_len = 0u;
    pk_fpl_result_t enc = pk_fpl_encode(&prev, s_wire_scratch, sizeof(s_wire_scratch), &wire_len, NULL);
    if (enc != PK_FPL_RES_OK) {
        store_unlock();
        return enc;
    }
    pk_fpl_result_t dec = pk_fpl_decode(s_wire_scratch, wire_len, &s_decode_scratch);
    if (dec != PK_FPL_RES_OK) {
        store_unlock();
        return dec;
    }
    (void)persist_wire_atomic(s_wire_scratch, wire_len);
    s_state.has_plan       = true;
    s_state.plan           = s_decode_scratch;
    s_state.active_leg_idx = s_saved_approach_leg_idx < s_decode_scratch.leg_count
                                 ? s_saved_approach_leg_idx
                                 : s_decode_scratch.initial_active_leg;
    memset(&s_state.direct_to, 0, sizeof(s_state.direct_to));
    s_missed_active        = false;
    s_saved_approach_valid = false;
    s_state.state_epoch++;
    uint32_t epoch = s_state.state_epoch;
    store_unlock();

    notify_change(epoch);
    return PK_FPL_RES_OK;
}

uint16_t pk_fpl_store_copy_legs(pk_fpl_leg_t *out_legs, uint16_t max_legs,
                                pk_fpl_summary_t *out_summary)
{
    store_lock();
    if (out_summary) fill_summary_locked(out_summary);
    uint16_t n = 0;
    if (s_state.has_plan && out_legs && max_legs > 0) {
        n = s_state.plan.leg_count < max_legs ? s_state.plan.leg_count : max_legs;
        memcpy(out_legs, s_state.plan.legs, (size_t)n * sizeof(pk_fpl_leg_t));
    }
    store_unlock();
    return n;
}

void pk_fpl_store_snapshot(pk_fpl_state_t *out)
{
    if (!out) return;
    store_lock();
    *out = s_state;
    store_unlock();
}

uint32_t pk_fpl_store_epoch(void)
{
    return s_state.state_epoch;
}

void pk_fpl_store_register_change_cb(pk_fpl_change_cb_t cb)
{
    s_change_cb = cb;
}

void pk_fpl_store_notify_remote_received(void)
{
    store_lock();
    uint32_t epoch = 0;
    bool notify = false;
    if (s_state.has_plan) {
        s_incoming_prompt = true;
        s_nav_armed = false;
        s_state.state_epoch++;
        epoch = s_state.state_epoch;
        notify = true;
    }
    store_unlock();
    if (notify) {
        notify_change(epoch);
    }
}

bool pk_fpl_store_has_incoming_prompt(void)
{
    store_lock();
    bool v = s_incoming_prompt && s_state.has_plan;
    store_unlock();
    return v;
}

void pk_fpl_store_clear_incoming_prompt(void)
{
    store_lock();
    s_incoming_prompt = false;
    store_unlock();
}

bool pk_fpl_store_is_nav_armed(void)
{
    store_lock();
    bool v = s_nav_armed;
    store_unlock();
    return v;
}

void pk_fpl_store_set_nav_armed(bool armed)
{
    store_lock();
    s_nav_armed = armed;
    s_state.state_epoch++;
    uint32_t epoch = s_state.state_epoch;
    store_unlock();
    notify_change(epoch);
}

bool pk_fpl_store_compute_bounds(double *out_center_lat,
                                 double *out_center_lon,
                                 int *out_zoom)
{
    store_lock();
    if (!s_state.has_plan || s_state.plan.leg_count == 0) {
        store_unlock();
        return false;
    }
    double min_lat =  90.0, max_lat = -90.0;
    double min_lon = 180.0, max_lon = -180.0;
    for (uint16_t i = 0; i < s_state.plan.leg_count; ++i) {
        const double lat = (double)s_state.plan.legs[i].lat_e7 / 1e7;
        const double lon = (double)s_state.plan.legs[i].lon_e7 / 1e7;
        if (lat < min_lat) min_lat = lat;
        if (lat > max_lat) max_lat = lat;
        if (lon < min_lon) min_lon = lon;
        if (lon > max_lon) max_lon = lon;
    }
    if (s_state.plan.airspace.valid) {
        const pk_fpl_airspace_t *as = &s_state.plan.airspace;
        if (as->shape_type == 1u && as->vertex_count >= 3u) {
            for (uint8_t i = 0; i < as->vertex_count; ++i) {
                const double lat = (double)as->verts[i].lat_e7 / 1e7;
                const double lon = (double)as->verts[i].lon_e7 / 1e7;
                if (lat < min_lat) min_lat = lat;
                if (lat > max_lat) max_lat = lat;
                if (lon < min_lon) min_lon = lon;
                if (lon > max_lon) max_lon = lon;
            }
        } else {
            const double clat_as = (double)as->center_lat_e7 / 1e7;
            const double clon_as = (double)as->center_lon_e7 / 1e7;
            const double d_deg = ((double)as->radius_nm_x100 / 100.0) / 60.0;
            if (clat_as - d_deg < min_lat) min_lat = clat_as - d_deg;
            if (clat_as + d_deg > max_lat) max_lat = clat_as + d_deg;
            if (clon_as - d_deg < min_lon) min_lon = clon_as - d_deg;
            if (clon_as + d_deg > max_lon) max_lon = clon_as + d_deg;
        }
    }
    store_unlock();

    const double clat = (min_lat + max_lat) * 0.5;
    const double clon = (min_lon + max_lon) * 0.5;
    const double dlat = max_lat - min_lat;
    const double dlon = max_lon - min_lon;
    const double span = dlat > dlon ? dlat : dlon;

    int zoom = 12;
    if (span > 16.0)      zoom = 5;
    else if (span > 8.0)  zoom = 6;
    else if (span > 4.0)  zoom = 7;
    else if (span > 2.0)  zoom = 8;
    else if (span > 1.0)  zoom = 9;
    else if (span > 0.45) zoom = 10;
    else if (span > 0.18) zoom = 11;
    else if (span > 0.06) zoom = 12;
    else                  zoom = 13;

    if (out_center_lat) *out_center_lat = clat;
    if (out_center_lon) *out_center_lon = clon;
    if (out_zoom)       *out_zoom       = zoom;
    return true;
}
