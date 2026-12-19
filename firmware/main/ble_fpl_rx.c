/*
 * ble_fpl_rx.c — BLE GATT 0x000B 飞行计划分包接收与 32 B 状态编解码实现。
 */
#include "ble_fpl_rx.h"

#include <string.h>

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

static void reset_rx_session(pk_ble_fpl_rx_t *rx)
{
    rx->rx_in_progress    = false;
    rx->rx_total_len      = 0;
    rx->rx_next_offset    = 0;
    rx->rx_expected_crc32 = 0;
    rx->rx_revision       = 0;
}

void pk_ble_fpl_rx_init(pk_ble_fpl_rx_t *rx)
{
    if (!rx) return;
    memset(rx, 0, sizeof(*rx));
}

void pk_ble_fpl_rx_on_disconnect(pk_ble_fpl_rx_t *rx)
{
    if (!rx) return;
    reset_rx_session(rx);
    rx->pending_op  = PK_BLE_FPL_PENDING_NONE;
    rx->pending_len = 0;
}

static pk_fpl_result_t validate_wire_header_and_legs(const uint8_t *buf, size_t len)
{
    return pk_fpl_validate_wire(buf, len);
}

static pk_fpl_result_t record_result(pk_ble_fpl_rx_t *rx, uint8_t cmd, uint8_t seq,
                                     pk_fpl_result_t res)
{
    rx->last_cmd    = cmd;
    rx->last_seq    = seq;
    rx->last_result = (uint8_t)res;
    return res;
}

pk_fpl_result_t pk_ble_fpl_rx_handle_write(pk_ble_fpl_rx_t *rx,
                                           const uint8_t *frame, size_t len,
                                           bool defer_sd_io,
                                           bool own_pos_valid,
                                           double own_lat, double own_lon)
{
    if (!rx || !frame || len < 3u) {
        if (rx) {
            rx->last_result = (uint8_t)PK_FPL_RES_INVALID_ARG;
        }
        return PK_FPL_RES_INVALID_ARG;
    }
    if (frame[0] != PK_BLE_FPL_PROTO_VERSION) {
        return record_result(rx, frame[1], frame[2], PK_FPL_RES_INVALID_ARG);
    }

    const uint8_t op  = frame[1];
    const uint8_t seq = frame[2];

    if (rx->pending_op != PK_BLE_FPL_PENDING_NONE && op != PK_BLE_FPL_CMD_ABORT) {
        return record_result(rx, op, seq, PK_FPL_RES_BUSY);
    }

    switch (op) {
    case PK_BLE_FPL_CMD_BEGIN: {
        if (len != 13u) return record_result(rx, op, seq, PK_FPL_RES_INVALID_ARG);
        const uint16_t total_len = get_u16_le(frame, 3);
        const uint32_t crc32     = get_u32_le(frame, 5);
        const uint32_t revision  = get_u32_le(frame, 9);
        if (total_len > PK_FPL_MAX_WIRE_LEN || total_len > PK_BLE_FPL_RX_BUF_CAP) {
            reset_rx_session(rx);
            return record_result(rx, op, seq, PK_FPL_RES_TOO_LARGE);
        }
        if (total_len < PK_FPL_HEADER_SIZE + PK_FPL_LEG_SIZE) {
            reset_rx_session(rx);
            return record_result(rx, op, seq, PK_FPL_RES_INVALID_ARG);
        }
        memset(rx->rx_buf, 0, total_len);
        rx->rx_in_progress    = true;
        rx->rx_total_len      = total_len;
        rx->rx_next_offset    = 0;
        rx->rx_expected_crc32 = crc32;
        rx->rx_revision       = revision;
        return record_result(rx, op, seq, PK_FPL_RES_OK);
    }

    case PK_BLE_FPL_CMD_CHUNK: {
        if (!rx->rx_in_progress) return record_result(rx, op, seq, PK_FPL_RES_INVALID_ARG);
        if (len < 6u) return record_result(rx, op, seq, PK_FPL_RES_INVALID_ARG);
        const uint16_t offset = get_u16_le(frame, 3);
        const size_t chunk_len = len - 5u;
        if ((size_t)offset + chunk_len > (size_t)rx->rx_total_len) {
            return record_result(rx, op, seq, PK_FPL_RES_TOO_LARGE);
        }
        /* 允许严格顺序推进或同偏移重试覆盖；拒绝跳洞乱序写 */
        if (offset > rx->rx_next_offset) {
            return record_result(rx, op, seq, PK_FPL_RES_INVALID_ARG);
        }
        memcpy(rx->rx_buf + offset, frame + 5, chunk_len);
        uint16_t end_off = (uint16_t)(offset + chunk_len);
        if (end_off > rx->rx_next_offset) {
            rx->rx_next_offset = end_off;
        }
        return record_result(rx, op, seq, PK_FPL_RES_OK);
    }

    case PK_BLE_FPL_CMD_COMMIT: {
        if (!rx->rx_in_progress || len != 7u) {
            reset_rx_session(rx);
            return record_result(rx, op, seq, PK_FPL_RES_INVALID_ARG);
        }
        const uint32_t commit_crc = get_u32_le(frame, 3);
        const uint16_t total_len  = rx->rx_total_len;
        if (rx->rx_next_offset != total_len) {
            reset_rx_session(rx);
            return record_result(rx, op, seq, PK_FPL_RES_INVALID_ARG);
        }
        const uint32_t actual_crc = pk_fpl_crc32(rx->rx_buf, total_len);
        if (commit_crc != rx->rx_expected_crc32 || actual_crc != commit_crc) {
            reset_rx_session(rx);
            return record_result(rx, op, seq, PK_FPL_RES_CRC_MISMATCH);
        }
        pk_fpl_result_t vres = validate_wire_header_and_legs(rx->rx_buf, total_len);
        if (vres != PK_FPL_RES_OK) {
            reset_rx_session(rx);
            return record_result(rx, op, seq, vres);
        }

        if (defer_sd_io) {
            rx->rx_in_progress = false;
            rx->pending_op     = PK_BLE_FPL_PENDING_COMMIT;
            rx->pending_seq    = seq;
            rx->pending_len    = total_len;
            return record_result(rx, op, seq, PK_FPL_RES_OK);
        }

        bool idempotent = false;
        pk_fpl_result_t apply_res = pk_fpl_store_apply_wire(rx->rx_buf, total_len, &idempotent);
        if (apply_res == PK_FPL_RES_OK) {
            /* 即便与 SD 卡已加载计划幂等（如盒子重启后重推或点「稍后」后重推），
               只要移动端显式推送就必须重新弹出确认窗 */
            pk_fpl_store_notify_remote_received();
        }
        reset_rx_session(rx);
        return record_result(rx, op, seq, apply_res);
    }

    case PK_BLE_FPL_CMD_SET_LEG: {
        if (len != 5u) return record_result(rx, op, seq, PK_FPL_RES_INVALID_ARG);
        const uint16_t leg_idx = get_u16_le(frame, 3);
        pk_fpl_result_t res = pk_fpl_store_set_active_leg(leg_idx);
        return record_result(rx, op, seq, res);
    }

    case PK_BLE_FPL_CMD_DIRECT_TO: {
        if (len != 19u) return record_result(rx, op, seq, PK_FPL_RES_INVALID_ARG);
        const int32_t lat_e7 = (int32_t)get_u32_le(frame, 3);
        const int32_t lon_e7 = (int32_t)get_u32_le(frame, 7);
        if (lat_e7 < -900000000 || lat_e7 > 900000000 ||
            lon_e7 < -1800000000 || lon_e7 > 1800000000) {
            return record_result(rx, op, seq, PK_FPL_RES_INVALID_ARG);
        }
        char ident[9];
        size_t n = 0;
        while (n < 8 && frame[11 + n] != 0) {
            ident[n] = (char)frame[11 + n];
            ++n;
        }
        ident[n] = '\0';
        pk_fpl_result_t res = pk_fpl_store_set_direct_to(
            own_lat, own_lon, own_pos_valid,
            (double)lat_e7 / 1e7, (double)lon_e7 / 1e7, ident);
        return record_result(rx, op, seq, res);
    }

    case PK_BLE_FPL_CMD_CLEAR: {
        if (len != 3u) return record_result(rx, op, seq, PK_FPL_RES_INVALID_ARG);
        reset_rx_session(rx);
        if (defer_sd_io) {
            rx->pending_op  = PK_BLE_FPL_PENDING_CLEAR;
            rx->pending_seq = seq;
            rx->pending_len = 0;
            return record_result(rx, op, seq, PK_FPL_RES_OK);
        }
        pk_fpl_result_t res = pk_fpl_store_clear();
        pk_fpl_nav_reset();
        return record_result(rx, op, seq, res);
    }

    case PK_BLE_FPL_CMD_ABORT: {
        if (len != 3u) return record_result(rx, op, seq, PK_FPL_RES_INVALID_ARG);
        reset_rx_session(rx);
        rx->pending_op  = PK_BLE_FPL_PENDING_NONE;
        rx->pending_len = 0;
        return record_result(rx, op, seq, PK_FPL_RES_OK);
    }

    default:
        return record_result(rx, op, seq, PK_FPL_RES_INVALID_ARG);
    }
}

bool pk_ble_fpl_rx_poll_pending(pk_ble_fpl_rx_t *rx)
{
    if (!rx || rx->pending_op == PK_BLE_FPL_PENDING_NONE) return false;

    const pk_ble_fpl_pending_t op = rx->pending_op;
    const uint8_t seq             = rx->pending_seq;
    const uint16_t plen           = rx->pending_len;
    rx->pending_op  = PK_BLE_FPL_PENDING_NONE;
    rx->pending_len = 0;

    if (op == PK_BLE_FPL_PENDING_COMMIT) {
        bool idempotent = false;
        pk_fpl_result_t res = pk_fpl_store_apply_wire(rx->rx_buf, plen, &idempotent);
        if (res == PK_FPL_RES_OK) {
            pk_fpl_store_notify_remote_received();
        }
        reset_rx_session(rx);
        (void)record_result(rx, PK_BLE_FPL_CMD_COMMIT, seq, res);
        return true;
    }
    if (op == PK_BLE_FPL_PENDING_CLEAR) {
        pk_fpl_result_t res = pk_fpl_store_clear();
        pk_fpl_nav_reset();
        (void)record_result(rx, PK_BLE_FPL_CMD_CLEAR, seq, res);
        return true;
    }
    return false;
}

void pk_ble_fpl_status_build(const pk_ble_fpl_rx_t *rx,
                             const pk_fpl_summary_t *sum,
                             const pk_fpl_nav_t *nav,
                             pk_ble_fpl_status_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->version     = PK_BLE_FPL_PROTO_VERSION;
    out->dtk_d10     = PK_FPL_DTK_NONE;
    out->xtk_nm_x100 = PK_FPL_XTK_NONE;
    out->dis_nm_x10  = PK_FPL_DIS_NONE;
    out->ete_sec     = PK_FPL_ETE_NONE;

    uint8_t flags = 0;
    if (sum) {
        if (sum->has_plan)         flags |= PK_BLE_FPL_FLAG_HAS_PLAN;
        if (sum->direct_to.active) flags |= PK_BLE_FPL_FLAG_DIRECT_TO;
        if (sum->auto_seq_enabled) flags |= PK_BLE_FPL_FLAG_AUTO_SEQ;
        out->revision       = sum->revision;
        out->plan_crc32     = sum->plan_crc32;
        out->leg_count      = sum->leg_count;
        out->active_leg_idx = sum->active_leg_idx;
    }
    if (nav && nav->nav_valid) {
        flags |= PK_BLE_FPL_FLAG_NAV_VALID;
        out->dtk_d10     = nav->dtk_d10;
        out->xtk_nm_x100 = nav->xtk_nm_x100;
        out->dis_nm_x10  = nav->dis_nm_x10;
        out->ete_sec     = nav->ete_sec;
    }
    if (rx) {
        if (rx->rx_in_progress) flags |= PK_BLE_FPL_FLAG_RX_IN_PROGRESS;
        out->last_cmd       = rx->last_cmd;
        out->last_seq       = rx->last_seq;
        out->last_result    = rx->last_result;
        out->rx_next_offset = rx->rx_next_offset;
    }
    out->flags = flags;
}

void pk_ble_fpl_status_encode(const pk_ble_fpl_status_t *st,
                              uint8_t out[PK_BLE_FPL_STATUS_WIRE_LEN])
{
    memset(out, 0, PK_BLE_FPL_STATUS_WIRE_LEN);
    if (!st) return;
    out[0] = PK_BLE_FPL_PROTO_VERSION;
    out[1] = st->flags;
    out[2] = st->last_cmd;
    out[3] = st->last_seq;
    out[4] = st->last_result;
    out[5] = 0u;
    put_u32_le(out, 6,  st->revision);
    put_u32_le(out, 10, st->plan_crc32);
    put_u16_le(out, 14, st->leg_count);
    put_u16_le(out, 16, st->active_leg_idx);
    put_u16_le(out, 18, st->dtk_d10);
    put_u16_le(out, 20, (uint16_t)st->xtk_nm_x100);
    put_u16_le(out, 22, st->dis_nm_x10);
    put_u16_le(out, 24, st->ete_sec);
    put_u16_le(out, 26, st->rx_next_offset);
    put_u32_le(out, 28, 0u);
}

bool pk_ble_fpl_status_decode(const uint8_t buf[PK_BLE_FPL_STATUS_WIRE_LEN],
                              pk_ble_fpl_status_t *out)
{
    if (!buf || !out || buf[0] != PK_BLE_FPL_PROTO_VERSION) return false;
    out->version        = buf[0];
    out->flags          = buf[1];
    out->last_cmd       = buf[2];
    out->last_seq       = buf[3];
    out->last_result    = buf[4];
    out->revision       = get_u32_le(buf, 6);
    out->plan_crc32     = get_u32_le(buf, 10);
    out->leg_count      = get_u16_le(buf, 14);
    out->active_leg_idx = get_u16_le(buf, 16);
    out->dtk_d10        = get_u16_le(buf, 18);
    out->xtk_nm_x100    = (int16_t)get_u16_le(buf, 20);
    out->dis_nm_x10     = get_u16_le(buf, 22);
    out->ete_sec        = get_u16_le(buf, 24);
    out->rx_next_offset = get_u16_le(buf, 26);
    return true;
}
