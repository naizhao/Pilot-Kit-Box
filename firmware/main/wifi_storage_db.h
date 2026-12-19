/*
 * wifi_storage_db.h — Box SD 卡离线航空/机型数据库查询、原子推送与热重载协议
 * (GET / PUT /api/v1/storage/databases, Spec §6.3)。
 *
 * 架构分层：
 *   - 纯 C11 安全写入状态机（pk_db_upload_*）：空间预检 (>= 2*size + 4MB)、
 *     并发互斥 (409)、流式增量 SHA-256、前 64 B 容器头魔数与版本校验、
 *     .tmp -> fsync -> IO 栅栏下原子 rename -> 触发热重载；零 ESP-IDF 依赖，
 *     host 单测 test_wifi_storage_db.c 直编。
 *   - ESP-IDF httpd 路由（#ifdef ESP_PLATFORM）：GET /api/v1/storage/databases
 *     与 PUT /api/v1/storage/databases/{aero|actdb}（32 KB 流式分块写）。
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PK_STORAGE_DB_CHUNK_BYTES      (32u * 1024u)
#define PK_STORAGE_DB_SPACE_MARGIN     (4ull * 1024ull * 1024ull)
#define PK_STORAGE_DB_MIN_SIZE         64u
#define PK_STORAGE_DB_MAX_SIZE         (64u * 1024u * 1024u)

typedef enum {
    PK_STORAGE_DB_AERO = 0,
    PK_STORAGE_DB_ACTDB,
} pk_storage_db_kind_t;

typedef enum {
    PK_DB_UP_OK = 0,
    PK_DB_UP_ERR_INVALID_ARG,    /* 400 Bad Request */
    PK_DB_UP_ERR_CONFLICT,       /* 409 Conflict (concurrent upload) */
    PK_DB_UP_ERR_NO_SPACE,       /* 507 Insufficient Storage */
    PK_DB_UP_ERR_BAD_HEADER,     /* 422 Unprocessable Entity (bad magic/version) */
    PK_DB_UP_ERR_SHA_MISMATCH,   /* 422 Unprocessable Entity (sha256 mismatch) */
    PK_DB_UP_ERR_IO,             /* 500 Internal Server Error */
} pk_db_upload_err_t;

typedef struct {
    void (*io_lock)(void);
    void (*io_unlock)(void);
    void (*request_reload)(void);
} pk_db_upload_hooks_t;

/* 增量 SHA-256 状态（在 host 使用纯 C11 FIPS 180-4 实现；在 ESP-IDF 使用硬件 PSA Crypto） */
typedef struct {
    uint32_t h[8];
    uint64_t bit_len;
    uint8_t  buf[64];
    size_t   buf_len;
    void    *psa_handle; /* 仅 ESP-IDF 内部使用 */
} pk_db_sha256_t;

typedef struct {
    bool                  active;
    pk_storage_db_kind_t  kind;
    uint64_t              expected_size;
    uint64_t              written;
    uint8_t               expected_sha[32];
    uint8_t               head64[64];
    size_t                head_got;
    bool                  header_checked;
    char                  dir_path[128];
    char                  tmp_path[192];
    char                  dst_path[192];
    char                  bak_path[192];
    FILE                 *fp;
    pk_db_sha256_t        sha;
    pk_db_upload_hooks_t  hooks;
    uint8_t               final_sha[32];
} pk_db_upload_t;

/* 解析数据库类型名："aero" / "actdb" */
bool pk_storage_db_parse_kind(const char *name, pk_storage_db_kind_t *out);

/* 解析严格 64 位小写 hex SHA-256 */
bool pk_storage_db_parse_sha256_hex(const char *hex, uint8_t out[32]);

/* 格式化 32 B SHA-256 为 64 位小写 hex */
void pk_storage_db_format_sha256_hex(const uint8_t sha[32], char out[65]);

/* 校验 64 字节容器头（aero: PKAER1 v2..v4；actdb: PKACT1 v1..v2） */
bool pk_storage_db_validate_header(pk_storage_db_kind_t kind, const uint8_t head[64]);

/* 纯 C11 安全写入状态机（全局并发互斥锁保证同一时间仅允许 1 路上传） */
pk_db_upload_err_t pk_db_upload_begin(pk_db_upload_t *u,
                                      pk_storage_db_kind_t kind,
                                      const char *dir_path,
                                      uint64_t content_len,
                                      uint64_t sd_free_bytes,
                                      const char *expected_sha_hex,
                                      const pk_db_upload_hooks_t *hooks);

pk_db_upload_err_t pk_db_upload_write(pk_db_upload_t *u,
                                      const uint8_t *data, size_t len);

pk_db_upload_err_t pk_db_upload_commit(pk_db_upload_t *u);

void pk_db_upload_abort(pk_db_upload_t *u);

/* 仅 host 测试清理全局并发锁用 */
void pk_db_upload_reset_concurrency_for_test(void);

#if defined(ESP_PLATFORM)
#include "esp_err.h"
#include "esp_http_server.h"
#include "wifi_flight_plan.h" /* pk_wifi_http_auth_fn_t */

esp_err_t pk_wifi_storage_db_register(httpd_handle_t server,
                                      pk_wifi_http_auth_fn_t auth_fn);
#endif

#ifdef __cplusplus
}
#endif
