/*
 * pk_fpl_store.h — Box 飞行计划唯一真源（PKFPL1 紧凑二进制编解码 + 内存状态 +
 * SD 卡原子持久化 /sdcard/fpl/active.bin）。
 *
 * 设计依据：Pilot Kit 3.0 M4 Spec §5.1 / §5.2。
 *
 * 架构分层：
 *   - 纯 C11 编解码（PKFPL1 64 B 头 + 1..128 × 40 B 航腿 + IEEE CRC32），
 *     逐字节小端解析，无未对齐指针强转，零 OS 依赖，host 单测直编。
 *   - 唯一真源状态机：Wi-Fi HTTP (/api/v1/flight-plan)、BLE GATT (0x000B) 与
 *     Box 本机 UI（切腿 / Direct-To / 清空）均只经本模块读写，严禁旁路。
 *   - SD 卡持久化严格走 `.tmp -> fsync -> rename` 原子替换；任一校验或写盘失败
 *     绝不覆盖当前激活计划。
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ── PKFPL1 格式常量（严格对齐 Spec §5.2）────────────────────────────── */
#define PK_FPL_MAGIC            "PKFPL1"
#define PK_FPL_MAGIC_LEN        6u
#define PK_FPL_VERSION          1u
#define PK_FPL_HEADER_SIZE          64u
#define PK_FPL_LEG_SIZE             40u
#define PK_FPL_MAX_LEGS             128u
#define PK_FPL_AIRSPACE_MAGIC       "PKAS"
#define PK_FPL_AIRSPACE_HEADER_SIZE 48u
#define PK_FPL_AIRSPACE_VERTEX_SIZE 8u
#define PK_FPL_MAX_AIRSPACE_VERTS   32u
#define PK_FPL_MAX_AIRSPACE_BYTES   (PK_FPL_AIRSPACE_HEADER_SIZE + PK_FPL_MAX_AIRSPACE_VERTS * PK_FPL_AIRSPACE_VERTEX_SIZE) /* 304 B */
#define PK_FPL_TERMINAL_AUX_MAGIC   "PKTA"
#define PK_FPL_TERMINAL_AUX_HDR_SZ  8u
#define PK_FPL_MAX_MISSED_LEGS      16u
#define PK_FPL_MAX_HOLDINGS         4u
#define PK_FPL_HOLDING_WIRE_SIZE    32u
#define PK_FPL_MAX_TERMINAL_AUX_B   (PK_FPL_TERMINAL_AUX_HDR_SZ + PK_FPL_MAX_MISSED_LEGS * PK_FPL_LEG_SIZE + PK_FPL_MAX_HOLDINGS * PK_FPL_HOLDING_WIRE_SIZE) /* 776 B */
#define PK_FPL_MAX_WIRE_LEN         (PK_FPL_HEADER_SIZE + PK_FPL_MAX_LEGS * PK_FPL_LEG_SIZE + PK_FPL_MAX_AIRSPACE_BYTES + PK_FPL_MAX_TERMINAL_AUX_B) /* 6264 B */

/* Header flags (byte 7) */
#define PK_FPL_FLAG_IS_IFR          (1u << 0)
#define PK_FPL_FLAG_HAS_AIRSPACE    (1u << 1)
#define PK_FPL_FLAG_HAS_TERM_AUX    (1u << 2)

/* Holding flags (holding byte 23) */
#define PK_FPL_HOLD_FLAG_LEFT_TURN  (1u << 0)
#define PK_FPL_HOLD_SRC_STAR        0u
#define PK_FPL_HOLD_SRC_IAP         1u
#define PK_FPL_HOLD_SRC_MISSED      2u

/* Leg flags (leg byte 26) */
#define PK_FPL_LEG_FLAG_FLY_OVER  (1u << 0)
#define PK_FPL_LEG_FLAG_USER_WPT  (1u << 1)

/* Sentinels */
#define PK_FPL_ALT_NONE         ((int16_t)-32768)
#define PK_FPL_DTK_NONE         0xFFFFu
#define PK_FPL_DIS_NONE         0xFFFFu
#define PK_FPL_ETE_NONE         0xFFFFu
#define PK_FPL_XTK_NONE         ((int16_t)-32768)

/* Leg phase enum (leg byte 24) */
typedef enum {
    PK_FPL_PHASE_DEP  = 0,
    PK_FPL_PHASE_SID  = 1,
    PK_FPL_PHASE_ENR  = 2,
    PK_FPL_PHASE_STAR = 3,
    PK_FPL_PHASE_IAP  = 4,
    PK_FPL_PHASE_DEST = 5,
    PK_FPL_PHASE_USER = 6,
    PK_FPL_PHASE_ALT  = 7,
    PK_FPL_PHASE_MAX  = 7,
} pk_fpl_phase_t;

/* Altitude constraint descriptor (leg byte 25) */
typedef enum {
    PK_FPL_ALT_DESC_NONE        = 0,
    PK_FPL_ALT_DESC_AT          = 1,
    PK_FPL_ALT_DESC_AT_OR_ABOVE = 2,
    PK_FPL_ALT_DESC_AT_OR_BELOW = 3,
    PK_FPL_ALT_DESC_BETWEEN     = 4,
    PK_FPL_ALT_DESC_MAX         = 4,
} pk_fpl_alt_desc_t;

/* Uniform result codes (matches BLE 0x000B Notify last_result enum, Spec §5.4) */
typedef enum {
    PK_FPL_RES_OK           = 0,
    PK_FPL_RES_INVALID_ARG  = 1,
    PK_FPL_RES_CRC_MISMATCH = 2,
    PK_FPL_RES_TOO_LARGE    = 3,
    PK_FPL_RES_BUSY         = 4,
    PK_FPL_RES_IO_ERR       = 5,
    PK_FPL_RES_NO_PLAN      = 6,
} pk_fpl_result_t;

/* ── 内存数据结构 ───────────────────────────────────────────────────── */
typedef struct {
    int32_t  lat_e7;            /* 纬度 × 1e7 */
    int32_t  lon_e7;            /* 经度 × 1e7 */
    char     ident[9];          /* 最多 8 字符 + NUL */
    char     via[9];            /* 最多 8 字符 + NUL */
    uint8_t  leg_phase;         /* pk_fpl_phase_t */
    uint8_t  alt_desc;          /* pk_fpl_alt_desc_t */
    uint8_t  flags;             /* PK_FPL_LEG_FLAG_* */
    uint8_t  spd_limit_kt_div2; /* 0=无限制，实际速度 = val * 2 kt */
    int16_t  alt1_100ft;        /* 100 ft，PK_FPL_ALT_NONE = 无 */
    int16_t  alt2_100ft;        /* BETWEEN 上限，PK_FPL_ALT_NONE = 无 */
    uint16_t dtk_d10;           /* 预计算磁航迹 0.1°，PK_FPL_DTK_NONE = 由 Box 现算 */
    uint16_t dist_nm_x10;       /* 本腿距离 0.1 NM */
    uint16_t ete_min;           /* 预估本腿耗时（分钟，0=未知） */
} pk_fpl_leg_t;

typedef struct {
    int32_t lat_e7;
    int32_t lon_e7;
} pk_fpl_vertex_t;

typedef struct {
    bool            valid;
    uint8_t         shape_type;      /* 0=circle, 1=polygon */
    uint8_t         alt_ref;         /* 0=AGL, 1=MSL */
    uint8_t         vertex_count;    /* 0 (circle) or 3..PK_FPL_MAX_AIRSPACE_VERTS */
    int32_t         center_lat_e7;
    int32_t         center_lon_e7;
    uint32_t        radius_nm_x100;  /* 单位 0.01 NM */
    int16_t         floor_100ft;     /* 单位 100 ft */
    int16_t         ceiling_100ft;   /* 单位 100 ft */
    char            name[25];        /* 最多 24 B UTF-8/ASCII + NUL */
    pk_fpl_vertex_t verts[PK_FPL_MAX_AIRSPACE_VERTS];
} pk_fpl_airspace_t;

typedef struct {
    int32_t  lat_e7;              /* 纬度 × 1e7 */
    int32_t  lon_e7;              /* 经度 × 1e7 */
    char     ident[9];            /* 最多 8 字符 + NUL */
    uint16_t inbound_course_d10;  /* 入航磁航向 0.1° (0..3599) */
    uint16_t leg_dist_nm_x10;     /* 0=默认1分钟/4NM, >0=指定直边距离 0.1 NM */
    int16_t  alt1_100ft;          /* 100 ft, PK_FPL_ALT_NONE = 无 */
    uint8_t  spd_limit_kt_div2;   /* 0=无限制, 实际速度 = val * 2 kt */
    uint8_t  flags;               /* bit0=LeftTurn, bits1..2=source_phase */
    int16_t  mag_var_x10;         /* PK_FPL_ALT_NONE=无, 否则 0.1° 东偏为正 */
} pk_fpl_holding_t;

typedef struct {
    uint8_t           flags;               /* PK_FPL_FLAG_* */
    uint8_t           plan_uuid[16];       /* 128-bit UUID raw bytes */
    uint32_t          revision;            /* 递增修订号（双通道幂等去重） */
    uint32_t          payload_crc32;       /* 全部 payload（legs + 可选 PKAS / PKTA 块）的 IEEE CRC32 */
    uint32_t          plan_crc32;          /* 完整 PKFPL1 字节流的 IEEE CRC32 */
    char              dep_icao[9];         /* 最多 8 字符 + NUL */
    char              dest_icao[9];        /* 最多 8 字符 + NUL */
    char              dep_rwy[5];          /* 最多 4 字符 + NUL */
    char              arr_rwy[5];          /* 最多 4 字符 + NUL */
    uint16_t          cruise_alt_100ft;    /* 单位 100 ft */
    uint16_t          cruise_tas_kt;       /* 巡航真空速 kt */
    uint16_t          leg_count;           /* 1..PK_FPL_MAX_LEGS */
    uint16_t          initial_active_leg;  /* 0..leg_count-1 */
    pk_fpl_leg_t      legs[PK_FPL_MAX_LEGS];
    pk_fpl_airspace_t airspace;            /* 可选训练空域（flags & PK_FPL_FLAG_HAS_AIRSPACE） */
    uint8_t           missed_count;        /* 0..PK_FPL_MAX_MISSED_LEGS */
    uint8_t           holding_count;       /* 0..PK_FPL_MAX_HOLDINGS */
    pk_fpl_leg_t      missed_legs[PK_FPL_MAX_MISSED_LEGS];
    pk_fpl_holding_t  holdings[PK_FPL_MAX_HOLDINGS];
} pk_fpl_plan_t;

typedef struct {
    bool   active;
    bool   from_valid;
    double from_lat;
    double from_lon;
    double to_lat;
    double to_lon;
    char   ident[9];
} pk_fpl_direct_to_t;

typedef struct {
    bool               has_plan;
    bool               auto_seq_enabled;
    uint16_t           active_leg_idx;
    uint32_t           state_epoch;   /* 每次计划/航腿/Direct-To 变更递增 */
    pk_fpl_direct_to_t direct_to;
    pk_fpl_plan_t      plan;
} pk_fpl_state_t;

/* 轻量摘要（渲染/状态查询用，避免拷贝完整 128 腿数组到小栈上） */
typedef struct {
    bool               has_plan;
    bool               auto_seq_enabled;
    uint8_t            flags;
    uint8_t            plan_uuid[16];
    uint32_t           revision;
    uint32_t           plan_crc32;
    uint32_t           payload_crc32;
    uint32_t           state_epoch;
    char               dep_icao[9];
    char               dest_icao[9];
    char               dep_rwy[5];
    char               arr_rwy[5];
    uint16_t           cruise_alt_100ft;
    uint16_t           cruise_tas_kt;
    uint16_t           leg_count;
    uint16_t           active_leg_idx;
    uint8_t            missed_count;
    uint8_t            holding_count;
    bool               missed_active;
    bool               can_restore_approach;
    pk_fpl_direct_to_t direct_to;
} pk_fpl_summary_t;

/* ── 纯编解码与工具函数（无 OS 依赖）────────────────────────────────── */

/* 标准 IEEE 802.3 CRC32 (poly 0xEDB88320, init/final 0xFFFFFFFF). */
uint32_t pk_fpl_crc32(const uint8_t *data, size_t len);
uint32_t pk_fpl_crc32_update(uint32_t crc_state, const uint8_t *data, size_t len);

/* 将内存 plan 编码为 PKFPL1 字节流（写入 payload_crc32 并返回完整流大小）。
 * out_plan_crc32 非空时返回完整字节流（header + legs）的 IEEE CRC32。 */
pk_fpl_result_t pk_fpl_encode(const pk_fpl_plan_t *plan,
                              uint8_t *out_buf, size_t out_cap,
                              size_t *out_len, uint32_t *out_plan_crc32);

/* 解码并严格校验 PKFPL1 字节流（magic / version / 长度 / 腿数 / 经纬度 /
 * 枚举范围 / payload_crc32 / 可选 PKAS / 可选 PKTA）。同时计算并写入 out->plan_crc32。 */
pk_fpl_result_t pk_fpl_decode(const uint8_t *buf, size_t len, pk_fpl_plan_t *out);

/* 轻量零大栈校验 PKFPL1 字节流（供 BLE NimBLE 回调快速校验）。 */
pk_fpl_result_t pk_fpl_validate_wire(const uint8_t *buf, size_t len);

/* UUID 16 B <-> 标准 36 字符小写连字符串（"xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx"）。 */
void pk_fpl_uuid_to_str(const uint8_t uuid[16], char out[37]);
bool pk_fpl_uuid_from_str(const char *str, uint8_t out[16]);

/* ── 运行时单一真源存储 API ─────────────────────────────────────────── */

/* 初始化真源存储并尝试从持久化路径加载 active.bin。
 * dir_override == NULL 时使用默认 "/sdcard/fpl"；host 测试可传入临时目录。 */
void pk_fpl_store_init(const char *dir_override);

/* 重置内存态（不删盘，仅 host 测试切换用例用）。 */
void pk_fpl_store_reset_for_test(void);

/* 固件开机延迟加载钩子：若初始化时 SD 尚未挂载，后续 SD 挂载后调用此函数自动恢复
 * /sdcard/fpl/active.bin（仅加载一次，若内存已有计划则不覆盖）。 */
void pk_fpl_store_try_autoload_sd(void);

/* 校验并激活一份 PKFPL1 二进制计划：
 *   - 若与当前计划同 UUID + 同 revision + 同 plan_crc32，返回 OK 且 *out_idempotent=true；
 *   - 否则原子写 active.bin（.tmp -> fsync -> rename）并更新内存与 state_epoch；
 *   - 任一步骤失败绝不覆盖当前计划。 */
pk_fpl_result_t pk_fpl_store_apply_wire(const uint8_t *wire, size_t len,
                                        bool *out_idempotent);

/* 将内存结构编码后经同一路径校验、落盘并激活。 */
pk_fpl_result_t pk_fpl_store_apply_plan(const pk_fpl_plan_t *plan,
                                        bool *out_idempotent);

/* 清空当前飞行计划并删除 active.bin。 */
pk_fpl_result_t pk_fpl_store_clear(void);

/* 切换激活航腿（自动退出 Direct-To）。 */
pk_fpl_result_t pk_fpl_store_set_active_leg(uint16_t leg_idx);

/* 相对切腿（delta = +1 / -1，自动退出 Direct-To）。 */
pk_fpl_result_t pk_fpl_store_step_leg(int delta);

/* 激活 Direct-To 到指定坐标与标识。 */
pk_fpl_result_t pk_fpl_store_set_direct_to(double from_lat, double from_lon,
                                           bool from_valid,
                                           double to_lat, double to_lon,
                                           const char *ident);

/* 取消 Direct-To（有计划时回归原当前航腿）。 */
pk_fpl_result_t pk_fpl_store_cancel_direct_to(void);

/* 开关自动切腿（默认开启）。 */
void pk_fpl_store_set_auto_seq(bool enabled);

/* 线程安全读取摘要（轻量，栈安全）。 */
void pk_fpl_store_get_summary(pk_fpl_summary_t *out);

/* 线程安全读取单条航腿（idx < leg_count 返回 true）。 */
bool pk_fpl_store_get_leg(uint16_t idx, pk_fpl_leg_t *out);

/* 线程安全读取激活计划附带的训练空域（有训练空域返回 true）。 */
bool pk_fpl_store_get_airspace(pk_fpl_airspace_t *out);

/* 线程安全拷贝复飞航段与等待航线（返回拷贝条数）。 */
uint8_t pk_fpl_store_copy_missed_legs(pk_fpl_leg_t *out_legs, uint8_t max_legs);
uint8_t pk_fpl_store_copy_holdings(pk_fpl_holding_t *out_holdings, uint8_t max_holdings);

/* 一键复飞 Go-Around（将复飞程序切换为当前活动航段，支持误触恢复原进近计划）。 */
pk_fpl_result_t pk_fpl_store_activate_missed_approach(void);
pk_fpl_result_t pk_fpl_store_restore_approach(void);

/* 线程安全拷贝全部航腿（返回拷贝条数，≤ max_legs；可选同时取摘要）。 */
uint16_t pk_fpl_store_copy_legs(pk_fpl_leg_t *out_legs, uint16_t max_legs,
                                pk_fpl_summary_t *out_summary);

/* 线程安全获取完整快照（注意 sizeof(pk_fpl_state_t) ~ 6 KB，勿放在小栈上）。 */
void pk_fpl_store_snapshot(pk_fpl_state_t *out);

/* 读取变更代数（用于 BLE 事件驱动即时 Notify & UI 脏检查）。 */
uint32_t pk_fpl_store_epoch(void);

/* 可选：注册状态变更通知钩子（如触发 BLE 立即 Notify）。回调在锁外执行。 */
typedef void (*pk_fpl_change_cb_t)(uint32_t new_epoch);
void pk_fpl_store_register_change_cb(pk_fpl_change_cb_t cb);

/* ── 移动设备推送待确认与地图预览导航状态机 ───────────────────────────── */
/* 收到来自 App（Wi-Fi / BLE）的新飞行计划时调用：
 *   - 置位 incoming_prompt = true（弹出全局确认模态窗）
 *   - 置位 nav_armed = false（在地图上确认并点击「开始导航」后再正式进入导航态） */
void pk_fpl_store_notify_remote_received(void);

bool pk_fpl_store_has_incoming_prompt(void);
void pk_fpl_store_clear_incoming_prompt(void);

bool pk_fpl_store_is_nav_armed(void);
void pk_fpl_store_set_nav_armed(bool armed);

/* 计算当前计划全部航腿的包围盒中心与推荐地图缩放级别 (4..13)。有计划返回 true。 */
bool pk_fpl_store_compute_bounds(double *out_center_lat,
                                 double *out_center_lon,
                                 int *out_zoom);

#ifdef __cplusplus
}
#endif
