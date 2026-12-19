/*
 * ble_fpl_rx.h — Pure C11 state machine for BLE GATT characteristic 0x000B
 * (1090AD5B-0000-1000-8000-1090AD5B000B) flight-plan chunked transfer &
 * 32-byte navigation status Read/Notify wire codec (Spec §5.4).
 *
 * Zero NimBLE / OS dependencies in core state machine so host tests
 * (firmware/test/test_ble_fpl_rx.c) verify MTU fragmentation, out-of-order,
 * truncation, CRC mismatch, disconnect cleanup, and 32 B Notify encoding.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "pk_fpl_nav.h"
#include "pk_fpl_store.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PK_BLE_FPL_PROTO_VERSION    1u
#define PK_BLE_FPL_STATUS_WIRE_LEN  32u
#define PK_BLE_FPL_RX_BUF_CAP       8192u

/* Write command opcodes (Spec §5.4) */
typedef enum {
    PK_BLE_FPL_CMD_NONE      = 0x00,
    PK_BLE_FPL_CMD_BEGIN     = 0x01, /* [v=1, 0x01, seq, total_len(u16), crc32(u32), revision(u32)] (13 B) */
    PK_BLE_FPL_CMD_CHUNK     = 0x02, /* [v=1, 0x02, seq, offset(u16), chunk_bytes...] */
    PK_BLE_FPL_CMD_COMMIT    = 0x03, /* [v=1, 0x03, seq, crc32(u32)] (7 B) */
    PK_BLE_FPL_CMD_SET_LEG   = 0x10, /* [v=1, 0x10, seq, leg_index(u16)] (5 B) */
    PK_BLE_FPL_CMD_DIRECT_TO = 0x11, /* [v=1, 0x11, seq, lat_e7(i32), lon_e7(i32), ident[8]] (19 B) */
    PK_BLE_FPL_CMD_CLEAR     = 0x12, /* [v=1, 0x12, seq] (3 B) */
    PK_BLE_FPL_CMD_ABORT     = 0x13, /* [v=1, 0x13, seq] (3 B) */
} pk_ble_fpl_cmd_t;

/* 32 B Notify status flags (byte 1) */
#define PK_BLE_FPL_FLAG_HAS_PLAN        (1u << 0)
#define PK_BLE_FPL_FLAG_DIRECT_TO       (1u << 1)
#define PK_BLE_FPL_FLAG_NAV_VALID       (1u << 2)
#define PK_BLE_FPL_FLAG_RX_IN_PROGRESS  (1u << 3)
#define PK_BLE_FPL_FLAG_AUTO_SEQ        (1u << 4)

/* 延迟提交动作（避免在 NimBLE host 回调中阻塞 SD 卡写盘） */
typedef enum {
    PK_BLE_FPL_PENDING_NONE = 0,
    PK_BLE_FPL_PENDING_COMMIT,
    PK_BLE_FPL_PENDING_CLEAR,
} pk_ble_fpl_pending_t;

typedef struct {
    bool                 rx_in_progress;
    uint16_t             rx_total_len;
    uint16_t             rx_next_offset;
    uint32_t             rx_expected_crc32;
    uint32_t             rx_revision;
    uint8_t              last_cmd;
    uint8_t              last_seq;
    uint8_t              last_result;        /* pk_fpl_result_t */
    pk_ble_fpl_pending_t pending_op;
    uint8_t              pending_seq;
    uint16_t             pending_len;
    uint8_t              rx_buf[PK_BLE_FPL_RX_BUF_CAP];
} pk_ble_fpl_rx_t;

typedef struct {
    uint8_t  version;
    uint8_t  flags;
    uint8_t  last_cmd;
    uint8_t  last_seq;
    uint8_t  last_result;
    uint32_t revision;
    uint32_t plan_crc32;
    uint16_t leg_count;
    uint16_t active_leg_idx;
    uint16_t dtk_d10;
    int16_t  xtk_nm_x100;
    uint16_t dis_nm_x10;
    uint16_t ete_sec;
    uint16_t rx_next_offset;
} pk_ble_fpl_status_t;

/* 初始化接收状态机（不会影响 pk_fpl_store 中的激活计划）。 */
void pk_ble_fpl_rx_init(pk_ble_fpl_rx_t *rx);

/* BLE 断连清理：中止未完成的接收会话与挂起任务，绝不破坏当前激活计划。 */
void pk_ble_fpl_rx_on_disconnect(pk_ble_fpl_rx_t *rx);

/* 处理单帧 BLE 0x000B Write 命令：
 *   - defer_sd_io == false（host 测试）：COMMIT / CLEAR 同步落盘并返回终态结果；
 *   - defer_sd_io == true（NimBLE 回调）：COMMIT 在内存校验通过后置 pending_op，
 *     由 emitter_task 调 pk_ble_fpl_rx_poll_pending() 在安全栈上落盘。
 *   - own_pos_valid / own_lat / own_lon 用于 DIRECT_TO 填充起点（可传 false）。 */
pk_fpl_result_t pk_ble_fpl_rx_handle_write(pk_ble_fpl_rx_t *rx,
                                           const uint8_t *frame, size_t len,
                                           bool defer_sd_io,
                                           bool own_pos_valid,
                                           double own_lat, double own_lon);

/* 在工作任务（如 gdl90_emit）中执行挂起的 COMMIT / CLEAR SD 操作。
 * 若执行了挂起操作返回 true（并更新 rx->last_cmd/seq/result），否则 false。 */
bool pk_ble_fpl_rx_poll_pending(pk_ble_fpl_rx_t *rx);

/* 组装并编码 32 B Read / Notify 状态帧（严格对齐 Spec §5.4）。 */
void pk_ble_fpl_status_build(const pk_ble_fpl_rx_t *rx,
                             const pk_fpl_summary_t *sum,
                             const pk_fpl_nav_t *nav,
                             pk_ble_fpl_status_t *out);
void pk_ble_fpl_status_encode(const pk_ble_fpl_status_t *st,
                              uint8_t out[PK_BLE_FPL_STATUS_WIRE_LEN]);
bool pk_ble_fpl_status_decode(const uint8_t buf[PK_BLE_FPL_STATUS_WIRE_LEN],
                              pk_ble_fpl_status_t *out);

#ifdef __cplusplus
}
#endif
