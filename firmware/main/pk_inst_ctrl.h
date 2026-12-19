/*
 * pk_inst_ctrl.h — Versioned Instrument Control & Status protocol shared by
 * BLE GATT characteristic 0x0A (1090AD5B-0000-1000-8000-1090AD5B000A) and
 * Wi-Fi HTTP endpoint GET/POST /instruments.
 *
 * Pure C11 codec & JSON parser have zero OS dependencies and are host-tested
 * in firmware/test/test_pk_inst_ctrl.c. All wire integers are little-endian
 * byte-by-byte encoded (RISC-V safe, no unaligned access).
 */
#pragma once

#include <ctype.h>
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PK_INST_PROTO_VERSION        1u
#define PK_INST_STATUS_WIRE_LEN      32u
#define PK_INST_CMD_MIN_LEN          3u
#define PK_INST_CMD_MAX_LEN          7u

#define PK_INST_QNH_MIN_X100         95000u   /* 950.00 hPa */
#define PK_INST_QNH_MAX_X100         105000u  /* 1050.00 hPa */
#define PK_INST_FACTORY_RESET_MAGIC  0x52535431u /* "1TSR" LE safety guard */

/* Command opcodes */
typedef enum {
    PK_INST_CMD_NONE            = 0x00,
    PK_INST_CMD_SET_QNH_MANUAL  = 0x01, /* arg_u32 = qnh_hpa_x100 (95000..105000) */
    PK_INST_CMD_SET_QNH_AUTO    = 0x02, /* no arg */
    PK_INST_CMD_IMU_LEVEL_TARE  = 0x10, /* no arg — 1s hold Level equivalent */
    PK_INST_CMD_IMU_YAW_RESET   = 0x11, /* no arg — reset 3D forward mount yaw */
    PK_INST_CMD_IMU_FACTORY_RST = 0x12, /* arg_u32 = PK_INST_FACTORY_RESET_MAGIC */
} pk_inst_cmd_op_t;

/* Command result codes echoed in status.last_result */
typedef enum {
    PK_INST_RES_OK          = 0,
    PK_INST_RES_INVALID_ARG = 1,
    PK_INST_RES_NOT_READY   = 2,
    PK_INST_RES_HW_ERROR    = 3,
    PK_INST_RES_BUSY        = 4,
} pk_inst_result_t;

/* Status flags bitmask (wire byte 1) */
#define PK_INST_FLAG_BARO_VALID       (1u << 0)
#define PK_INST_FLAG_QNH_MANUAL       (1u << 1)
#define PK_INST_FLAG_IMU_READY        (1u << 2)
#define PK_INST_FLAG_IMU_VALID        (1u << 3)
#define PK_INST_FLAG_MOUNT_YAW_LOCKED (1u << 4)
#define PK_INST_FLAG_GNSS_HAE_VALID   (1u << 5)
#define PK_INST_FLAG_CMD_BUSY         (1u << 6)

typedef struct {
    uint8_t  op;      /* pk_inst_cmd_op_t */
    uint8_t  seq;     /* client sequence 0..255 */
    uint32_t arg_u32; /* optional argument */
} pk_inst_cmd_t;

typedef struct {
    uint8_t  flags;           /* PK_INST_FLAG_* */
    uint8_t  last_cmd;        /* pk_inst_cmd_op_t */
    uint8_t  last_seq;
    uint8_t  last_result;     /* pk_inst_result_t */
    uint8_t  imu_accuracy;    /* 0..3 */
    uint32_t qnh_hpa_x100;    /* e.g. 101325 = 1013.25 hPa */
    uint32_t pressure_pa;     /* raw BMP388 static pressure (Pa) */
    int32_t  baro_alt_ft;     /* QNH-adjusted barometric altitude (ft) */
    int32_t  press_alt_ft;    /* ISA 1013.25 hPa pressure altitude (ft) */
    int16_t  vs_fpm;          /* barometric VSI (ft/min) */
    int16_t  mount_yaw_d10;   /* 3D mount forward yaw (0.1 deg) */
    int16_t  mount_align_cnt; /* straight-accel alignment sample count */
    int32_t  gnss_hae_ft;     /* GNSS WGS-84 ellipsoid height (ft) */
    char     device_id[13];   /* 12-char P4 eFuse base MAC hex (optional, HTTP JSON) */
    char     device_name[32]; /* unified BLE / Wi-Fi / Hotspot device name (HTTP JSON) */
} pk_inst_status_t;

/* ── Little-endian byte helpers ──────────────────────────────────────── */
static inline void pk_inst_put_u16(uint8_t *b, size_t o, uint16_t v)
{
    b[o]     = (uint8_t)(v & 0xFFu);
    b[o + 1] = (uint8_t)((v >> 8) & 0xFFu);
}

static inline void pk_inst_put_u32(uint8_t *b, size_t o, uint32_t v)
{
    b[o]     = (uint8_t)(v & 0xFFu);
    b[o + 1] = (uint8_t)((v >> 8) & 0xFFu);
    b[o + 2] = (uint8_t)((v >> 16) & 0xFFu);
    b[o + 3] = (uint8_t)((v >> 24) & 0xFFu);
}

static inline uint16_t pk_inst_get_u16(const uint8_t *b, size_t o)
{
    return (uint16_t)((uint16_t)b[o] | ((uint16_t)b[o + 1] << 8));
}

static inline uint32_t pk_inst_get_u32(const uint8_t *b, size_t o)
{
    return (uint32_t)b[o]
         | ((uint32_t)b[o + 1] << 8)
         | ((uint32_t)b[o + 2] << 16)
         | ((uint32_t)b[o + 3] << 24);
}

/* ── BLE Command Codec ───────────────────────────────────────────────── */
static inline bool pk_inst_cmd_decode(const uint8_t *buf, size_t len, pk_inst_cmd_t *out)
{
    if (!buf || !out || len < PK_INST_CMD_MIN_LEN || len > PK_INST_CMD_MAX_LEN) return false;
    if (buf[0] != PK_INST_PROTO_VERSION) return false;
    const uint8_t op  = buf[1];
    const uint8_t seq = buf[2];
    uint32_t arg = 0;

    switch (op) {
    case PK_INST_CMD_SET_QNH_MANUAL:
        if (len != 7) return false;
        arg = pk_inst_get_u32(buf, 3);
        if (arg < PK_INST_QNH_MIN_X100 || arg > PK_INST_QNH_MAX_X100) return false;
        break;
    case PK_INST_CMD_SET_QNH_AUTO:
    case PK_INST_CMD_IMU_LEVEL_TARE:
    case PK_INST_CMD_IMU_YAW_RESET:
        if (len != 3) return false;
        break;
    case PK_INST_CMD_IMU_FACTORY_RST:
        if (len != 7) return false;
        arg = pk_inst_get_u32(buf, 3);
        if (arg != PK_INST_FACTORY_RESET_MAGIC) return false;
        break;
    default:
        return false;
    }

    out->op      = op;
    out->seq     = seq;
    out->arg_u32 = arg;
    return true;
}

static inline size_t pk_inst_cmd_encode(const pk_inst_cmd_t *cmd, uint8_t out[PK_INST_CMD_MAX_LEN])
{
    if (!cmd || !out) return 0;
    out[0] = PK_INST_PROTO_VERSION;
    out[1] = cmd->op;
    out[2] = cmd->seq;
    if (cmd->op == PK_INST_CMD_SET_QNH_MANUAL || cmd->op == PK_INST_CMD_IMU_FACTORY_RST) {
        pk_inst_put_u32(out, 3, cmd->arg_u32);
        return 7;
    }
    return 3;
}

/* ── BLE 32-Byte Status Codec ────────────────────────────────────────── */
static inline void pk_inst_status_encode(const pk_inst_status_t *st,
                                         uint8_t buf[PK_INST_STATUS_WIRE_LEN])
{
    memset(buf, 0, PK_INST_STATUS_WIRE_LEN);
    if (!st) return;
    buf[0] = PK_INST_PROTO_VERSION;
    buf[1] = st->flags;
    buf[2] = st->last_cmd;
    buf[3] = st->last_seq;
    buf[4] = st->last_result;
    buf[5] = st->imu_accuracy;
    pk_inst_put_u32(buf, 6,  st->qnh_hpa_x100);
    pk_inst_put_u32(buf, 10, st->pressure_pa);
    pk_inst_put_u32(buf, 14, (uint32_t)st->baro_alt_ft);
    pk_inst_put_u32(buf, 18, (uint32_t)st->press_alt_ft);
    pk_inst_put_u16(buf, 22, (uint16_t)st->vs_fpm);
    pk_inst_put_u16(buf, 24, (uint16_t)st->mount_yaw_d10);
    pk_inst_put_u16(buf, 26, (uint16_t)st->mount_align_cnt);
    pk_inst_put_u32(buf, 28, (uint32_t)st->gnss_hae_ft);
}

static inline bool pk_inst_status_decode(const uint8_t buf[PK_INST_STATUS_WIRE_LEN],
                                         pk_inst_status_t *out)
{
    if (!buf || !out || buf[0] != PK_INST_PROTO_VERSION) return false;
    out->flags           = buf[1];
    out->last_cmd        = buf[2];
    out->last_seq        = buf[3];
    out->last_result     = buf[4];
    out->imu_accuracy    = buf[5];
    out->qnh_hpa_x100    = pk_inst_get_u32(buf, 6);
    out->pressure_pa     = pk_inst_get_u32(buf, 10);
    out->baro_alt_ft     = (int32_t)pk_inst_get_u32(buf, 14);
    out->press_alt_ft    = (int32_t)pk_inst_get_u32(buf, 18);
    out->vs_fpm          = (int16_t)pk_inst_get_u16(buf, 22);
    out->mount_yaw_d10   = (int16_t)pk_inst_get_u16(buf, 24);
    out->mount_align_cnt = (int16_t)pk_inst_get_u16(buf, 26);
    out->gnss_hae_ft     = (int32_t)pk_inst_get_u32(buf, 28);
    return true;
}

/* ── Wi-Fi HTTP JSON Parser & Formatter ──────────────────────────────── */
static inline const char *pk_inst_json_find_key(const char *json, const char *key)
{
    if (!json || !key) return NULL;
    char pat[36];
    int n = snprintf(pat, sizeof(pat), "\"%s\"", key);
    if (n <= 0 || (size_t)n >= sizeof(pat)) return NULL;
    const char *p = strstr(json, pat);
    if (!p) return NULL;
    p += (size_t)n;
    while (*p && isspace((unsigned char)*p)) ++p;
    if (*p != ':') return NULL;
    ++p;
    while (*p && isspace((unsigned char)*p)) ++p;
    return p;
}

static inline bool pk_inst_json_get_str(const char *json, const char *key,
                                        char *out, size_t cap)
{
    const char *p = pk_inst_json_find_key(json, key);
    if (!p || *p != '"' || !out || cap == 0) return false;
    ++p;
    size_t i = 0;
    while (*p && *p != '"') {
        if (*p == '\\') return false;
        if (i + 1 >= cap) return false;
        out[i++] = *p++;
    }
    if (*p != '"') return false;
    out[i] = '\0';
    return true;
}

static inline bool pk_inst_json_get_num(const char *json, const char *key, double *out)
{
    const char *p = pk_inst_json_find_key(json, key);
    if (!p || !out) return false;
    char *end = NULL;
    double v = strtod(p, &end);
    if (end == p || !isfinite(v)) return false;
    *out = v;
    return true;
}

static inline bool pk_inst_parse_json_cmd(const char *json, pk_inst_cmd_t *out)
{
    if (!json || !out) return false;
    char cmd[32];
    if (!pk_inst_json_get_str(json, "cmd", cmd, sizeof(cmd))) return false;

    double seq_d = 0.0;
    uint8_t seq = 0;
    if (pk_inst_json_get_num(json, "seq", &seq_d) && seq_d >= 0.0 && seq_d <= 255.0) {
        seq = (uint8_t)lround(seq_d);
    }

    memset(out, 0, sizeof(*out));
    out->seq = seq;

    if (strcmp(cmd, "set_qnh") == 0 || strcmp(cmd, "set_qnh_manual") == 0) {
        double hpa = 0.0;
        if (!pk_inst_json_get_num(json, "qnhHpa", &hpa)) return false;
        long x100 = lround(hpa * 100.0);
        if (x100 < (long)PK_INST_QNH_MIN_X100 || x100 > (long)PK_INST_QNH_MAX_X100) return false;
        out->op      = PK_INST_CMD_SET_QNH_MANUAL;
        out->arg_u32 = (uint32_t)x100;
        return true;
    }
    if (strcmp(cmd, "set_qnh_auto") == 0) {
        out->op = PK_INST_CMD_SET_QNH_AUTO;
        return true;
    }
    if (strcmp(cmd, "imu_level") == 0 || strcmp(cmd, "imu_tare") == 0) {
        out->op = PK_INST_CMD_IMU_LEVEL_TARE;
        return true;
    }
    if (strcmp(cmd, "imu_yaw_reset") == 0) {
        out->op = PK_INST_CMD_IMU_YAW_RESET;
        return true;
    }
    if (strcmp(cmd, "imu_factory_reset") == 0) {
        char confirm[16];
        if (!pk_inst_json_get_str(json, "confirm", confirm, sizeof(confirm))) return false;
        if (strcmp(confirm, "RESET") != 0) return false;
        out->op      = PK_INST_CMD_IMU_FACTORY_RST;
        out->arg_u32 = PK_INST_FACTORY_RESET_MAGIC;
        return true;
    }
    return false;
}

static inline size_t pk_inst_format_json_status(const pk_inst_status_t *st,
                                                char *out, size_t cap)
{
    if (!st || !out || cap == 0) return 0;
    const bool baro_ok   = (st->flags & PK_INST_FLAG_BARO_VALID) != 0;
    const bool qnh_man   = (st->flags & PK_INST_FLAG_QNH_MANUAL) != 0;
    const bool imu_ready = (st->flags & PK_INST_FLAG_IMU_READY) != 0;
    const bool imu_ok    = (st->flags & PK_INST_FLAG_IMU_VALID) != 0;
    const bool yaw_lock  = (st->flags & PK_INST_FLAG_MOUNT_YAW_LOCKED) != 0;
    const bool hae_ok    = (st->flags & PK_INST_FLAG_GNSS_HAE_VALID) != 0;
    const bool busy      = (st->flags & PK_INST_FLAG_CMD_BUSY) != 0;
    int n = snprintf(
        out, cap,
        "{\"version\":%u,\"deviceId\":\"%s\",\"deviceName\":\"%s\","
        "\"qnhHpa\":%.2f,\"qnhMode\":\"%s\","
        "\"baroValid\":%s,\"pressurePa\":%lu,\"baroAltFt\":%ld,\"pressAltFt\":%ld,\"vsFpm\":%d,"
        "\"gnssHaeValid\":%s,\"gnssHaeFt\":%ld,"
        "\"imuReady\":%s,\"imuValid\":%s,\"imuAccuracy\":%u,"
        "\"mountYawLocked\":%s,\"mountYawDeg\":%.1f,\"mountAlignCount\":%d,"
        "\"busy\":%s,\"lastCmd\":%u,\"lastSeq\":%u,\"lastResult\":%u}",
        (unsigned)PK_INST_PROTO_VERSION,
        st->device_id,
        st->device_name,
        (double)st->qnh_hpa_x100 / 100.0,
        qnh_man ? "manual" : "auto",
        baro_ok ? "true" : "false",
        (unsigned long)st->pressure_pa,
        (long)st->baro_alt_ft,
        (long)st->press_alt_ft,
        (int)st->vs_fpm,
        hae_ok ? "true" : "false",
        (long)st->gnss_hae_ft,
        imu_ready ? "true" : "false",
        imu_ok ? "true" : "false",
        (unsigned)st->imu_accuracy,
        yaw_lock ? "true" : "false",
        (double)st->mount_yaw_d10 / 10.0,
        (int)st->mount_align_cnt,
        busy ? "true" : "false",
        (unsigned)st->last_cmd,
        (unsigned)st->last_seq,
        (unsigned)st->last_result);
    if (n < 0) return 0;
    return (size_t)n >= cap ? (cap - 1) : (size_t)n;
}

/* ── Firmware Runtime API (implemented in pk_inst_ctrl.c) ────────────── */
void pk_inst_ctrl_snapshot(pk_inst_status_t *out);
pk_inst_result_t pk_inst_ctrl_exec_sync(const pk_inst_cmd_t *cmd);
bool pk_inst_ctrl_enqueue_async(const pk_inst_cmd_t *cmd);
bool pk_inst_ctrl_poll_async(pk_inst_status_t *out_status);

#ifdef __cplusplus
}
#endif
