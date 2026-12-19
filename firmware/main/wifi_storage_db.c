/*
 * wifi_storage_db.c — Box SD 卡离线航空/机型数据库原子推送与热重载实现（Spec §6.3）。
 */
#include "wifi_storage_db.h"

#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(ESP_PLATFORM)
#include "esp_attr.h"
#include "esp_log.h"
#include "psa/crypto.h"
#include "aircraft_db.h"
#include "pk_aero_db.h"
#include "pk_sdcard.h"
static const char *TAG = "wifi_db";
#endif

/* ── 纯 C11 SHA-256（host 测试零外部依赖；ESP-IDF 用硬件 PSA Crypto）── */
#if !defined(ESP_PLATFORM)
static const uint32_t K_SHA256[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
    0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
    0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
    0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffaU, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static inline uint32_t rotr32(uint32_t x, unsigned n)
{
    return (x >> n) | (x << (32u - n));
}

static void sha256_transform(uint32_t st[8], const uint8_t block[64])
{
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) {
        w[i] = ((uint32_t)block[i * 4] << 24)
             | ((uint32_t)block[i * 4 + 1] << 16)
             | ((uint32_t)block[i * 4 + 2] << 8)
             | ((uint32_t)block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = st[0], b = st[1], c = st[2], d = st[3];
    uint32_t e = st[4], f = st[5], g = st[6], h = st[7];
    for (int i = 0; i < 64; ++i) {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + K_SHA256[i] + w[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    st[0] += a; st[1] += b; st[2] += c; st[3] += d;
    st[4] += e; st[5] += f; st[6] += g; st[7] += h;
}

static bool sha_init(pk_db_sha256_t *s)
{
    memset(s, 0, sizeof(*s));
    s->h[0] = 0x6a09e667u; s->h[1] = 0xbb67ae85u;
    s->h[2] = 0x3c6ef372u; s->h[3] = 0xa54ff53au;
    s->h[4] = 0x510e527fu; s->h[5] = 0x9b05688cu;
    s->h[6] = 0x1f83d9abu; s->h[7] = 0x5be0cd19u;
    return true;
}

static bool sha_update(pk_db_sha256_t *s, const uint8_t *data, size_t len)
{
    s->bit_len += (uint64_t)len * 8ull;
    while (len > 0) {
        size_t take = 64u - s->buf_len;
        if (take > len) take = len;
        memcpy(s->buf + s->buf_len, data, take);
        s->buf_len += take;
        data += take;
        len -= take;
        if (s->buf_len == 64u) {
            sha256_transform(s->h, s->buf);
            s->buf_len = 0;
        }
    }
    return true;
}

static bool sha_finish(pk_db_sha256_t *s, uint8_t out[32])
{
    s->buf[s->buf_len++] = 0x80u;
    if (s->buf_len > 56u) {
        while (s->buf_len < 64u) s->buf[s->buf_len++] = 0;
        sha256_transform(s->h, s->buf);
        s->buf_len = 0;
    }
    while (s->buf_len < 56u) s->buf[s->buf_len++] = 0;
    for (int i = 0; i < 8; ++i) {
        s->buf[56 + i] = (uint8_t)((s->bit_len >> (56 - i * 8)) & 0xFFu);
    }
    sha256_transform(s->h, s->buf);
    for (int i = 0; i < 8; ++i) {
        out[i * 4]     = (uint8_t)((s->h[i] >> 24) & 0xFFu);
        out[i * 4 + 1] = (uint8_t)((s->h[i] >> 16) & 0xFFu);
        out[i * 4 + 2] = (uint8_t)((s->h[i] >> 8) & 0xFFu);
        out[i * 4 + 3] = (uint8_t)(s->h[i] & 0xFFu);
    }
    return true;
}

static void sha_abort(pk_db_sha256_t *s) { (void)s; }
#else
static psa_hash_operation_t s_psa_op;
static bool s_psa_active;

static bool sha_init(pk_db_sha256_t *s)
{
    memset(s, 0, sizeof(*s));
    if (psa_crypto_init() != PSA_SUCCESS) return false;
    s_psa_op = psa_hash_operation_init();
    if (psa_hash_setup(&s_psa_op, PSA_ALG_SHA_256) != PSA_SUCCESS) return false;
    s_psa_active = true;
    s->psa_handle = &s_psa_op;
    return true;
}

static bool sha_update(pk_db_sha256_t *s, const uint8_t *data, size_t len)
{
    if (!s->psa_handle || !s_psa_active) return false;
    return psa_hash_update(&s_psa_op, data, len) == PSA_SUCCESS;
}

static bool sha_finish(pk_db_sha256_t *s, uint8_t out[32])
{
    if (!s->psa_handle || !s_psa_active) return false;
    size_t dlen = 0;
    psa_status_t st = psa_hash_finish(&s_psa_op, out, 32, &dlen);
    s_psa_active = false;
    s->psa_handle = NULL;
    return st == PSA_SUCCESS && dlen == 32;
}

static void sha_abort(pk_db_sha256_t *s)
{
    if (s && s->psa_handle && s_psa_active) {
        psa_hash_abort(&s_psa_op);
        s_psa_active = false;
        s->psa_handle = NULL;
    }
}
#endif

/* ── 公共解析与校验 ─────────────────────────────────────────────────── */
static atomic_bool s_upload_busy;

bool pk_storage_db_parse_kind(const char *name, pk_storage_db_kind_t *out)
{
    if (!name || !out) return false;
    if (strcmp(name, "aero") == 0)  { *out = PK_STORAGE_DB_AERO;  return true; }
    if (strcmp(name, "actdb") == 0) { *out = PK_STORAGE_DB_ACTDB; return true; }
    return false;
}

static int hex_val_lower(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

bool pk_storage_db_parse_sha256_hex(const char *hex, uint8_t out[32])
{
    if (!hex || !out || strlen(hex) != 64u) return false;
    for (size_t i = 0; i < 32u; ++i) {
        int hi = hex_val_lower(hex[i * 2]);
        int lo = hex_val_lower(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}

void pk_storage_db_format_sha256_hex(const uint8_t sha[32], char out[65])
{
    static const char HEX[] = "0123456789abcdef";
    if (!out) return;
    if (!sha) { out[0] = '\0'; return; }
    for (size_t i = 0; i < 32u; ++i) {
        out[i * 2]     = HEX[(sha[i] >> 4) & 0x0Fu];
        out[i * 2 + 1] = HEX[sha[i] & 0x0Fu];
    }
    out[64] = '\0';
}

bool pk_storage_db_validate_header(pk_storage_db_kind_t kind, const uint8_t head[64])
{
    if (!head) return false;
    const uint16_t ver = (uint16_t)((uint16_t)head[6] | ((uint16_t)head[7] << 8));
    if (kind == PK_STORAGE_DB_AERO) {
        return memcmp(head, "PKAER1", 6) == 0 && ver >= 2u && ver <= 4u;
    }
    if (kind == PK_STORAGE_DB_ACTDB) {
        return memcmp(head, "PKACT1", 6) == 0 && ver >= 1u && ver <= 2u;
    }
    return false;
}

void pk_db_upload_reset_concurrency_for_test(void)
{
    atomic_store(&s_upload_busy, false);
}

pk_db_upload_err_t pk_db_upload_begin(pk_db_upload_t *u,
                                      pk_storage_db_kind_t kind,
                                      const char *dir_path,
                                      uint64_t content_len,
                                      uint64_t sd_free_bytes,
                                      const char *expected_sha_hex,
                                      const pk_db_upload_hooks_t *hooks)
{
    if (!u || !dir_path || !dir_path[0]) return PK_DB_UP_ERR_INVALID_ARG;
    if (content_len < PK_STORAGE_DB_MIN_SIZE || content_len > PK_STORAGE_DB_MAX_SIZE) {
        return PK_DB_UP_ERR_INVALID_ARG;
    }

    uint8_t exp_sha[32];
    if (!pk_storage_db_parse_sha256_hex(expected_sha_hex, exp_sha)) {
        return PK_DB_UP_ERR_INVALID_ARG;
    }

    /* 空间预检：freeBytes >= contentLength * 2 + 4MB (Spec §6.3) */
    const uint64_t need = content_len * 2ull + PK_STORAGE_DB_SPACE_MARGIN;
    if (sd_free_bytes < need) {
        return PK_DB_UP_ERR_NO_SPACE;
    }

    /* 并发互斥（409 Conflict） */
    bool expected_false = false;
    if (!atomic_compare_exchange_strong(&s_upload_busy, &expected_false, true)) {
        return PK_DB_UP_ERR_CONFLICT;
    }

    memset(u, 0, sizeof(*u));
    u->kind          = kind;
    u->expected_size = content_len;
    memcpy(u->expected_sha, exp_sha, 32);
    if (hooks) u->hooks = *hooks;

    const char *fname = (kind == PK_STORAGE_DB_AERO) ? "pk_aero.bin" : "pk_actdb.bin";
    int n0 = snprintf(u->dir_path, sizeof(u->dir_path), "%s", dir_path);
    int n1 = snprintf(u->dst_path, sizeof(u->dst_path), "%s/%s", dir_path, fname);
    int n2 = snprintf(u->tmp_path, sizeof(u->tmp_path), "%s/%s.tmp", dir_path, fname);
    int n3 = snprintf(u->bak_path, sizeof(u->bak_path), "%s/%s.bak", dir_path, fname);
    if (n0 <= 0 || (size_t)n0 >= sizeof(u->dir_path) ||
        n1 <= 0 || (size_t)n1 >= sizeof(u->dst_path) ||
        n2 <= 0 || (size_t)n2 >= sizeof(u->tmp_path) ||
        n3 <= 0 || (size_t)n3 >= sizeof(u->bak_path)) {
        atomic_store(&s_upload_busy, false);
        return PK_DB_UP_ERR_INVALID_ARG;
    }

    if (mkdir(u->dir_path, 0755) != 0 && errno != EEXIST) {
        atomic_store(&s_upload_busy, false);
        return PK_DB_UP_ERR_IO;
    }

    u->fp = fopen(u->tmp_path, "wb");
    if (!u->fp) {
        atomic_store(&s_upload_busy, false);
        return PK_DB_UP_ERR_IO;
    }

    if (!sha_init(&u->sha)) {
        fclose(u->fp);
        u->fp = NULL;
        unlink(u->tmp_path);
        atomic_store(&s_upload_busy, false);
        return PK_DB_UP_ERR_IO;
    }

    u->active = true;
    return PK_DB_UP_OK;
}

pk_db_upload_err_t pk_db_upload_write(pk_db_upload_t *u,
                                      const uint8_t *data, size_t len)
{
    if (!u || !u->active || !u->fp) return PK_DB_UP_ERR_INVALID_ARG;
    if (len == 0) return PK_DB_UP_OK;
    if (!data) { pk_db_upload_abort(u); return PK_DB_UP_ERR_INVALID_ARG; }

    if (u->written + (uint64_t)len > u->expected_size) {
        pk_db_upload_abort(u);
        return PK_DB_UP_ERR_INVALID_ARG;
    }

    /* 收集前 64 B 立即校验魔数与版本（fail-fast，不白写 17 MB 坏文件） */
    if (u->head_got < 64u) {
        size_t take = 64u - u->head_got;
        if (take > len) take = len;
        memcpy(u->head64 + u->head_got, data, take);
        u->head_got += take;
        if (u->head_got == 64u && !u->header_checked) {
            u->header_checked = true;
            if (!pk_storage_db_validate_header(u->kind, u->head64)) {
                pk_db_upload_abort(u);
                return PK_DB_UP_ERR_BAD_HEADER;
            }
        }
    }

    if (fwrite(data, 1, len, u->fp) != len) {
        pk_db_upload_abort(u);
        return PK_DB_UP_ERR_IO;
    }
    if (!sha_update(&u->sha, data, len)) {
        pk_db_upload_abort(u);
        return PK_DB_UP_ERR_IO;
    }
    u->written += (uint64_t)len;
    return PK_DB_UP_OK;
}

pk_db_upload_err_t pk_db_upload_commit(pk_db_upload_t *u)
{
    if (!u || !u->active || !u->fp) return PK_DB_UP_ERR_INVALID_ARG;

    if (u->written != u->expected_size || !u->header_checked) {
        pk_db_upload_abort(u);
        return PK_DB_UP_ERR_INVALID_ARG;
    }

    if (!sha_finish(&u->sha, u->final_sha)) {
        pk_db_upload_abort(u);
        return PK_DB_UP_ERR_IO;
    }

    if (memcmp(u->final_sha, u->expected_sha, 32) != 0) {
        pk_db_upload_abort(u);
        return PK_DB_UP_ERR_SHA_MISMATCH;
    }

    const int flush_rc = fflush(u->fp);
    const int sync_rc  = (flush_rc == 0) ? fsync(fileno(u->fp)) : -1;
    const int close_rc = fclose(u->fp);
    u->fp = NULL;
    if (flush_rc != 0 || sync_rc != 0 || close_rc != 0) {
        unlink(u->tmp_path);
        u->active = false;
        atomic_store(&s_upload_busy, false);
        return PK_DB_UP_ERR_IO;
    }

    /* 持有 DB IO 栅栏锁后执行原子替换（兼容 POSIX rename 与 ESP-IDF FATFS EEXIST） */
    if (u->hooks.io_lock) u->hooks.io_lock();
    bool replaced = false;
    if (rename(u->tmp_path, u->dst_path) == 0) {
        replaced = true;
    } else if (errno == EEXIST || errno == EACCES) {
        unlink(u->bak_path);
        bool backed_up = (rename(u->dst_path, u->bak_path) == 0);
        if (rename(u->tmp_path, u->dst_path) == 0) {
            if (backed_up) unlink(u->bak_path);
            replaced = true;
        } else {
            if (backed_up) (void)rename(u->bak_path, u->dst_path);
            unlink(u->tmp_path);
        }
    } else {
        unlink(u->tmp_path);
    }
    if (u->hooks.io_unlock) u->hooks.io_unlock();

    u->active = false;
    atomic_store(&s_upload_busy, false);

    if (!replaced) return PK_DB_UP_ERR_IO;

    /* 触发后台异步热重载（无需拔卡） */
    if (u->hooks.request_reload) u->hooks.request_reload();
    return PK_DB_UP_OK;
}

void pk_db_upload_abort(pk_db_upload_t *u)
{
    if (!u) return;
    sha_abort(&u->sha);
    if (u->fp) {
        fclose(u->fp);
        u->fp = NULL;
    }
    if (u->tmp_path[0]) {
        unlink(u->tmp_path);
    }
    if (u->active) {
        u->active = false;
        atomic_store(&s_upload_busy, false);
    }
}

/* ── ESP-IDF HTTP Endpoints (Spec §6.3) ─────────────────────────────── */
#if defined(ESP_PLATFORM)

#define STORAGE_DB_URI      "/api/v1/storage/databases"
#define STORAGE_DB_KIND_URI STORAGE_DB_URI "/"

static pk_wifi_http_auth_fn_t s_auth_fn;
static EXT_RAM_BSS_ATTR uint8_t s_chunk_buf[PK_STORAGE_DB_CHUNK_BYTES];
static EXT_RAM_BSS_ATTR pk_db_upload_t s_up_ctx;

static esp_err_t send_empty(httpd_req_t *req, const char *status)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, NULL, 0);
}

static const char *aero_state_str(pk_aero_db_state_t st)
{
    switch (st) {
    case PK_AERO_DB_READY:   return "ready";
    case PK_AERO_DB_LOADING: return "loading";
    case PK_AERO_DB_ERROR:   return "error";
    default:                 return "absent";
    }
}

static const char *actdb_state_str(pk_aircraft_db_state_t st)
{
    switch (st) {
    case PK_ACTDB_STATE_READY:   return "ready";
    case PK_ACTDB_STATE_LOADING: return "loading";
    case PK_ACTDB_STATE_ERROR:   return "error";
    default:                     return "absent";
    }
}

static esp_err_t send_databases_json(httpd_req_t *req, const char *updated_kind)
{
    const bool mounted = pk_sdcard_is_mounted();
    uint64_t total_b = 0, free_b = 0;
    if (mounted) (void)pk_sdcard_info(&total_b, &free_b);

    pk_aero_db_status_t aero = {0};
    pk_aero_db_status_get(&aero);
    char aero_sha[65] = "";
    if (aero.has_file_sha256) pk_storage_db_format_sha256_hex(aero.file_sha256, aero_sha);

    pk_aircraft_db_status_t act = {0};
    pk_aircraft_db_status_get(&act);
    char act_sha[65] = "";
    if (act.has_file_sha256) pk_storage_db_format_sha256_hex(act.file_sha256, act_sha);

    char upd_s[48] = "";
    if (updated_kind) {
        snprintf(upd_s, sizeof(upd_s), "\"updated\":\"%s\",\"reloading\":true,", updated_kind);
    }

    char json[1024];
    snprintf(
        json, sizeof(json),
        "{\"version\":1,%s\"sdMounted\":%s,\"totalBytes\":%llu,\"freeBytes\":%llu,"
        "\"aero\":{\"state\":\"%s\",\"formatVersion\":%u,\"cycle\":\"%s\","
        "\"sizeBytes\":%llu,\"sha256\":\"%s\","
        "\"nAirports\":%lu,\"nNavaids\":%lu,\"nFixes\":%lu,"
        "\"nAirspaces\":%lu,\"nAirways\":%lu},"
        "\"actdb\":{\"state\":\"%s\",\"formatVersion\":%u,\"cycle\":\"%s\","
        "\"sizeBytes\":%llu,\"sha256\":\"%s\",\"nAircraft\":%lu}}",
        upd_s,
        mounted ? "true" : "false",
        (unsigned long long)total_b,
        (unsigned long long)free_b,
        aero_state_str(aero.state),
        (unsigned)aero.version,
        aero.cycle,
        (unsigned long long)aero.file_bytes,
        aero_sha,
        (unsigned long)aero.n_airports,
        (unsigned long)aero.n_navaids,
        (unsigned long)aero.n_fixes,
        (unsigned long)aero.n_airspaces,
        (unsigned long)aero.n_airways,
        actdb_state_str(act.state),
        (unsigned)act.container_version,
        act.cycle,
        (unsigned long long)act.file_bytes,
        act_sha,
        (unsigned long)act.n_records);

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, json);
}

static esp_err_t storage_db_get_handler(httpd_req_t *req)
{
    if (!s_auth_fn || !s_auth_fn(req)) return send_empty(req, "403 Forbidden");
    return send_databases_json(req, NULL);
}

static esp_err_t storage_db_put_handler(httpd_req_t *req)
{
    if (!s_auth_fn || !s_auth_fn(req)) return send_empty(req, "403 Forbidden");

    const char *kind_str = req->uri + (sizeof(STORAGE_DB_KIND_URI) - 1);
    pk_storage_db_kind_t kind;
    if (!pk_storage_db_parse_kind(kind_str, &kind)) {
        return send_empty(req, "404 Not Found");
    }

    char sha_hdr[72] = {0};
    if (httpd_req_get_hdr_value_str(req, "X-Expected-SHA256", sha_hdr, sizeof(sha_hdr)) != ESP_OK) {
        return send_empty(req, "400 Bad Request");
    }

    if (!pk_sdcard_is_mounted()) {
        return send_empty(req, "503 Service Unavailable");
    }
    uint64_t total_b = 0, free_b = 0;
    if (!pk_sdcard_info(&total_b, &free_b)) {
        return send_empty(req, "503 Service Unavailable");
    }

    if (!pk_sdcard_io_acquire()) {
        return send_empty(req, "503 Service Unavailable");
    }

    const pk_db_upload_hooks_t hooks = (kind == PK_STORAGE_DB_AERO)
        ? (pk_db_upload_hooks_t){
              .io_lock        = pk_aero_db_io_lock,
              .io_unlock      = pk_aero_db_io_unlock,
              .request_reload = pk_aero_db_request_reload,
          }
        : (pk_db_upload_hooks_t){
              .io_lock        = pk_aircraft_db_io_lock,
              .io_unlock      = pk_aircraft_db_io_unlock,
              .request_reload = aircraft_db_request_reload,
          };

    char dir_path[64];
    snprintf(dir_path, sizeof(dir_path), "%s/aero", pk_sdcard_mount_point());

    pk_db_upload_err_t err = pk_db_upload_begin(
        &s_up_ctx, kind, dir_path,
        (uint64_t)req->content_len, free_b, sha_hdr, &hooks);
    if (err != PK_DB_UP_OK) {
        pk_sdcard_io_release();
        if (err == PK_DB_UP_ERR_NO_SPACE) return send_empty(req, "507 Insufficient Storage");
        if (err == PK_DB_UP_ERR_CONFLICT) return send_empty(req, "409 Conflict");
        if (err == PK_DB_UP_ERR_IO)       return send_empty(req, "500 Internal Server Error");
        return send_empty(req, "400 Bad Request");
    }

    size_t remaining = req->content_len;
    while (remaining > 0) {
        if (!s_auth_fn(req)) {
            pk_db_upload_abort(&s_up_ctx);
            pk_sdcard_io_release();
            return send_empty(req, "403 Forbidden");
        }
        size_t want = remaining > sizeof(s_chunk_buf) ? sizeof(s_chunk_buf) : remaining;
        int n = httpd_req_recv(req, (char *)s_chunk_buf, want);
        if (n <= 0) {
            if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
            pk_db_upload_abort(&s_up_ctx);
            pk_sdcard_io_release();
            return ESP_FAIL;
        }
        err = pk_db_upload_write(&s_up_ctx, s_chunk_buf, (size_t)n);
        if (err != PK_DB_UP_OK) {
            pk_sdcard_io_release();
            if (err == PK_DB_UP_ERR_BAD_HEADER) return send_empty(req, "422 Unprocessable Entity");
            if (err == PK_DB_UP_ERR_IO)         return send_empty(req, "500 Internal Server Error");
            return send_empty(req, "400 Bad Request");
        }
        remaining -= (size_t)n;
    }

    err = pk_db_upload_commit(&s_up_ctx);
    pk_sdcard_io_release();

    if (err == PK_DB_UP_ERR_SHA_MISMATCH || err == PK_DB_UP_ERR_BAD_HEADER) {
        return send_empty(req, "422 Unprocessable Entity");
    }
    if (err != PK_DB_UP_OK) {
        return send_empty(req, "500 Internal Server Error");
    }

    ESP_LOGI(TAG, "HTTP PUT /api/v1/storage/databases/%s committed (%u B) & hot-reload requested",
             kind_str, (unsigned)req->content_len);
    return send_databases_json(req, kind_str);
}

esp_err_t pk_wifi_storage_db_register(httpd_handle_t server,
                                      pk_wifi_http_auth_fn_t auth_fn)
{
    if (!server || !auth_fn) return ESP_ERR_INVALID_ARG;
    s_auth_fn = auth_fn;

    const httpd_uri_t uris[] = {
        { .uri = STORAGE_DB_URI,          .method = HTTP_GET, .handler = storage_db_get_handler },
        { .uri = STORAGE_DB_KIND_URI "*", .method = HTTP_PUT, .handler = storage_db_put_handler },
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); ++i) {
        esp_err_t err = httpd_register_uri_handler(server, &uris[i]);
        if (err != ESP_OK) return err;
    }
    return ESP_OK;
}
#endif /* ESP_PLATFORM */
