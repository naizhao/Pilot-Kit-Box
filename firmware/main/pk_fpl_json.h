/*
 * pk_fpl_json.h — Pure C11 JSON parser & formatter for Box Wi-Fi HTTP
 * /api/v1/flight-plan endpoints (Spec §5.3).
 *
 * Zero OS / ESP-IDF dependencies so host unit tests compile and verify every
 * JSON <-> PKFPL1 field mapping directly.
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

typedef enum {
    PK_FPL_LEG_CMD_INVALID = 0,
    PK_FPL_LEG_CMD_SET_LEG,
    PK_FPL_LEG_CMD_NEXT,
    PK_FPL_LEG_CMD_PREV,
    PK_FPL_LEG_CMD_DIRECT_TO,
    PK_FPL_LEG_CMD_CANCEL_DIRECT_TO,
} pk_fpl_leg_cmd_kind_t;

typedef struct {
    pk_fpl_leg_cmd_kind_t kind;
    uint16_t index;
    double   lat;
    double   lon;
    bool     has_from;
    double   from_lat;
    double   from_lon;
    char     ident[9];
} pk_fpl_leg_cmd_t;

/* 解析 PUT /api/v1/flight-plan JSON 到 pk_fpl_plan_t。
 * 成功返回 PK_FPL_RES_OK；超 128 腿返回 PK_FPL_RES_TOO_LARGE；其它格式错误返回 PK_FPL_RES_INVALID_ARG。 */
pk_fpl_result_t pk_fpl_json_parse_plan(const char *json, pk_fpl_plan_t *out);

/* 解析 POST /api/v1/flight-plan/active-leg JSON 命令。 */
bool pk_fpl_json_parse_leg_cmd(const char *json, pk_fpl_leg_cmd_t *out);

/* 格式化飞行计划头部与实时导航态 JSON（不含末尾 "]}"，供 chunked 输出逐条追加 legs）。 */
size_t pk_fpl_json_format_head(const pk_fpl_summary_t *sum,
                               const pk_fpl_nav_t *nav,
                               bool include_idempotent,
                               bool idempotent,
                               char *out, size_t cap);

/* 格式化单条航腿 JSON（不含逗号分隔符）。 */
size_t pk_fpl_json_format_leg(const pk_fpl_leg_t *leg, uint16_t index,
                              char *out, size_t cap);

#ifdef __cplusplus
}
#endif
