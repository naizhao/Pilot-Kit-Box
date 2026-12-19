/*
 * pk_fpl_nav.h — Box 1 Hz 实时航线导航解算引擎（纯 C11 数学 + 运行时最新快照）。
 *
 * 设计依据：Pilot Kit 3.0 M4 Spec §5.1 / §5.4 / §5.5。
 *
 * 职责：
 *   - 基于当前本机位置/地速与 pk_fpl_store 的激活航腿（或 Direct-To 目标），
 *     结合固件内置 mag_var_table.h 计算 DTK（磁期望航迹）、BRG（磁目标方位）、
 *     XTK（横向偏航距，右正左负）、DIS（距下一点距离）、CUM_DIS（总剩余距离）
 *     与 ETE（预计到达秒数，地速 < 15 kt 返回哨兵 0xFFFF）；
 *   - 区分 fly-by / fly-over 自动切腿（0.5 NM 到达圈 / 垂直过台平面）；
 *   - 发布轻量线程安全快照供 PFD、地图顶部导航条、HTTP 与 BLE 0x000B 消费。
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "pk_fpl_store.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 自动切腿与低速门限（Spec §5.1） */
#define PK_FPL_NAV_MIN_GS_KT         15.0f
#define PK_FPL_NAV_ARRIVAL_NM        0.5f
#define PK_FPL_NAV_FLYOVER_CLOSE_NM  0.15f
#define PK_FPL_NAV_PASSAGE_MAX_NM    2.0f

/* PFD CDI 满量程（Spec §5.5） */
#define PK_FPL_CDI_ENR_FULL_SCALE_NM 2.0f
#define PK_FPL_CDI_IAP_FULL_SCALE_NM 0.3f

typedef struct {
    bool   pos_valid;
    double lat_deg;
    double lon_deg;
    bool   gs_valid;
    float  gs_kt;
    bool   trk_valid;
    float  trk_true_deg;
} pk_fpl_nav_input_t;

typedef struct {
    bool     has_plan;
    bool     direct_to;
    bool     nav_valid;          /* 有有效导航目标且 pos_valid */
    bool     auto_seq_enabled;
    bool     is_approach;        /* 当前腿为 IAP（CDI ±0.3 NM） */
    bool     auto_sequenced;     /* 本 tick 是否触发了自动切腿 */

    uint16_t leg_count;
    uint16_t active_leg_idx;
    uint32_t revision;
    uint32_t plan_crc32;

    char     from_ident[9];
    char     active_ident[9];
    uint8_t  active_phase;

    /* 浮点实时导航量 */
    float    dtk_mag_deg;        /* 0..360 期望磁航迹 */
    float    brg_mag_deg;        /* 0..360 目标磁方位 */
    float    xtk_nm;             /* 偏航距 NM，右正左负 */
    float    dis_nm;             /* 距当前目标点 NM */
    float    cum_dis_nm;         /* 总剩余距离 NM */
    float    cdi_full_scale_nm;  /* 2.0 NM (航路) / 0.3 NM (进近 IAP) */

    /* 紧凑 wire 量化值（直接对齐 BLE 0x000B 32 B Notify 状态帧） */
    uint16_t dtk_d10;            /* 0.1° (0..3599)，无效 = PK_FPL_DTK_NONE (0xFFFF) */
    int16_t  xtk_nm_x100;        /* 0.01 NM 右正左负，无效 = PK_FPL_XTK_NONE (-32768) */
    uint16_t dis_nm_x10;         /* 0.1 NM，无效 = PK_FPL_DIS_NONE (0xFFFF) */
    uint16_t ete_sec;            /* 秒（最大 65534），地速 < 15 kt 或无效 = PK_FPL_ETE_NONE (0xFFFF) */
} pk_fpl_nav_t;

/* 1 Hz 更新：读取 pk_fpl_store，执行解算与自动切腿判定，并更新全局快照。
 * 若 out 非空，同时写入最新结果。 */
void pk_fpl_nav_step(const pk_fpl_nav_input_t *in, pk_fpl_nav_t *out);

/* 读取最新导航解算快照（线程安全，供 PFD / Map / HTTP / BLE 消费）。 */
void pk_fpl_nav_get(pk_fpl_nav_t *out);

/* 重置最新导航快照（单测用）。 */
void pk_fpl_nav_reset(void);

#ifdef __cplusplus
}
#endif
