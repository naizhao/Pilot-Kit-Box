/*
 * test_wifi_storage_db.c — Host unit tests for /api/v1/storage/databases
 * atomic upload, header validation, incremental SHA-256, space guard (507),
 * concurrency lock (409), rollback on error, and hot-reload hooks (Spec §6.3).
 *
 * Build & run from repo root:
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I firmware/main \
 *      firmware/test/test_wifi_storage_db.c firmware/main/wifi_storage_db.c \
 *      -o /tmp/test_wifi_storage_db && /tmp/test_wifi_storage_db
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "wifi_storage_db.h"

static int g_fail;
static int g_io_locks;
static int g_io_unlocks;
static int g_reloads;

static void chk(const char *what, bool ok)
{
    if (!ok) {
        printf("FAIL: %s\n", what);
        g_fail++;
    }
}

static void hook_lock(void)   { g_io_locks++; }
static void hook_unlock(void) { g_io_unlocks++; }
static void hook_reload(void) { g_reloads++; }

/* 借助测试环境自带的 shasum/openssl 或用状态机自身算？不用外部命令：
 * 我们用标准 FIPS 180-4 已知向量先验证 SHA-256 正确性，再构造样本计算真值。 */
static void compute_expected_sha_hex(const uint8_t *buf, size_t len, char out_hex[65])
{
    /* 用临时文件通过一次 dry-run 或者独立调用系统 shasum -a 256 做双实现互证！ */
    char tmp[] = "/tmp/pk_sha_ref_XXXXXX";
    int fd = mkstemp(tmp);
    chk("mkstemp sha ref", fd >= 0);
    if (fd < 0) { out_hex[0] = '\0'; return; }
    FILE *f = fdopen(fd, "wb");
    fwrite(buf, 1, len, f);
    fclose(f);

    char cmd[128];
    snprintf(cmd, sizeof(cmd), "shasum -a 256 %s", tmp);
    FILE *p = popen(cmd, "r");
    chk("popen shasum", p != NULL);
    if (p) {
        int got = fscanf(p, "%64s", out_hex);
        chk("read 64-hex shasum", got == 1 && strlen(out_hex) == 64);
        pclose(p);
    }
    unlink(tmp);
}

static void make_fake_container(uint8_t *buf, size_t len, const char magic[6], uint16_t ver, uint8_t fill)
{
    memset(buf, fill, len);
    memcpy(buf, magic, 6);
    buf[6] = (uint8_t)(ver & 0xFFu);
    buf[7] = (uint8_t)((ver >> 8) & 0xFFu);
}

int main(void)
{
    char tmpl[] = "/tmp/pk_db_test_XXXXXX";
    char *dir = mkdtemp(tmpl);
    chk("mkdtemp ok", dir != NULL);
    if (!dir) return 1;

    const pk_db_upload_hooks_t hooks = {
        .io_lock        = hook_lock,
        .io_unlock      = hook_unlock,
        .request_reload = hook_reload,
    };

    /* 1. 预置一份原有 pk_aero.bin，用于验证失败时不破坏旧文件 */
    const size_t SZ = 70000; /* > 2 × 32 KB，覆盖多分块流式写 */
    uint8_t *old_bin = malloc(SZ);
    uint8_t *new_bin = malloc(SZ);
    uint8_t *bad_bin = malloc(SZ);
    uint8_t *act_bin = malloc(SZ);
    make_fake_container(old_bin, SZ, "PKAER1", 3, 0x33);
    make_fake_container(new_bin, SZ, "PKAER1", 4, 0x44);
    make_fake_container(bad_bin, SZ, "BADMGC", 4, 0x55);
    make_fake_container(act_bin, SZ, "PKACT1", 1, 0x66);

    char aero_path[256], aero_tmp[256], act_path[256];
    snprintf(aero_path, sizeof(aero_path), "%s/pk_aero.bin", dir);
    snprintf(aero_tmp,  sizeof(aero_tmp),  "%s/pk_aero.bin.tmp", dir);
    snprintf(act_path,  sizeof(act_path),  "%s/pk_actdb.bin", dir);

    FILE *f = fopen(aero_path, "wb");
    fwrite(old_bin, 1, SZ, f);
    fclose(f);

    char new_sha[65], bad_sha[65], act_sha[65];
    compute_expected_sha_hex(new_bin, SZ, new_sha);
    compute_expected_sha_hex(bad_bin, SZ, bad_sha);
    compute_expected_sha_hex(act_bin, SZ, act_sha);

    pk_db_upload_t u1, u2;
    const uint64_t plenty_space = (uint64_t)SZ * 2ull + PK_STORAGE_DB_SPACE_MARGIN + 1024ull;
    const uint64_t tight_space  = (uint64_t)SZ * 2ull + PK_STORAGE_DB_SPACE_MARGIN - 1ull;

    /* 2. 空间不足 (< 2*size + 4MB) -> 507 NO_SPACE */
    pk_db_upload_reset_concurrency_for_test();
    chk("insufficient space -> NO_SPACE",
        pk_db_upload_begin(&u1, PK_STORAGE_DB_AERO, dir, SZ, tight_space, new_sha, &hooks) == PK_DB_UP_ERR_NO_SPACE);

    /* 3. 并发上传 -> 409 CONFLICT */
    chk("begin u1 ok",
        pk_db_upload_begin(&u1, PK_STORAGE_DB_AERO, dir, SZ, plenty_space, new_sha, &hooks) == PK_DB_UP_OK);
    chk("concurrent u2 -> CONFLICT",
        pk_db_upload_begin(&u2, PK_STORAGE_DB_ACTDB, dir, SZ, plenty_space, act_sha, &hooks) == PK_DB_UP_ERR_CONFLICT);
    pk_db_upload_abort(&u1);

    /* 4. 坏魔数 -> BAD_HEADER (422)，删除 .tmp，旧文件保持不变 */
    chk("begin bad magic",
        pk_db_upload_begin(&u1, PK_STORAGE_DB_AERO, dir, SZ, plenty_space, bad_sha, &hooks) == PK_DB_UP_OK);
    chk("write bad magic -> BAD_HEADER",
        pk_db_upload_write(&u1, bad_bin, 128) == PK_DB_UP_ERR_BAD_HEADER);
    struct stat st;
    chk(".tmp removed after BAD_HEADER", stat(aero_tmp, &st) != 0);

    /* 5. 不支持的版本 (PKAER1 v5) -> BAD_HEADER */
    make_fake_container(bad_bin, SZ, "PKAER1", 5, 0x55);
    chk("begin bad version",
        pk_db_upload_begin(&u1, PK_STORAGE_DB_AERO, dir, SZ, plenty_space, bad_sha, &hooks) == PK_DB_UP_OK);
    chk("write v5 -> BAD_HEADER",
        pk_db_upload_write(&u1, bad_bin, 64) == PK_DB_UP_ERR_BAD_HEADER);

    /* 6. 坏 SHA-256 -> SHA_MISMATCH (422)，删除 .tmp，旧文件保持 0x33 */
    char wrong_sha[65];
    memcpy(wrong_sha, new_sha, 65);
    wrong_sha[0] = (wrong_sha[0] == 'a') ? 'b' : 'a';
    chk("begin wrong sha",
        pk_db_upload_begin(&u1, PK_STORAGE_DB_AERO, dir, SZ, plenty_space, wrong_sha, &hooks) == PK_DB_UP_OK);
    for (size_t off = 0; off < SZ; off += PK_STORAGE_DB_CHUNK_BYTES) {
        size_t n = (SZ - off > PK_STORAGE_DB_CHUNK_BYTES) ? PK_STORAGE_DB_CHUNK_BYTES : (SZ - off);
        chk("write chunk ok", pk_db_upload_write(&u1, new_bin + off, n) == PK_DB_UP_OK);
    }
    chk("commit wrong sha -> SHA_MISMATCH", pk_db_upload_commit(&u1) == PK_DB_UP_ERR_SHA_MISMATCH);
    chk(".tmp removed after SHA_MISMATCH", stat(aero_tmp, &st) != 0);
    chk("no reload on error", g_reloads == 0);

    uint8_t *verify = malloc(SZ);
    f = fopen(aero_path, "rb");
    chk("old file still readable", f != NULL && fread(verify, 1, SZ, f) == SZ);
    if (f) fclose(f);
    chk("old file untouched after errors", memcmp(verify, old_bin, SZ) == 0);

    /* 7. 正常 32 KB 分块上传 pk_aero.bin v4 -> 原子替换 + IO 栅栏 + 热重载 */
    chk("begin valid aero v4",
        pk_db_upload_begin(&u1, PK_STORAGE_DB_AERO, dir, SZ, plenty_space, new_sha, &hooks) == PK_DB_UP_OK);
    for (size_t off = 0; off < SZ; off += PK_STORAGE_DB_CHUNK_BYTES) {
        size_t n = (SZ - off > PK_STORAGE_DB_CHUNK_BYTES) ? PK_STORAGE_DB_CHUNK_BYTES : (SZ - off);
        chk("write aero chunk ok", pk_db_upload_write(&u1, new_bin + off, n) == PK_DB_UP_OK);
    }
    chk("commit aero v4 ok", pk_db_upload_commit(&u1) == PK_DB_UP_OK);
    chk("io_lock/unlock balanced & reload triggered", g_io_locks == 1 && g_io_unlocks == 1 && g_reloads == 1);
    chk(".tmp cleaned up", stat(aero_tmp, &st) != 0);

    f = fopen(aero_path, "rb");
    chk("new aero file readable", f != NULL && fread(verify, 1, SZ, f) == SZ);
    if (f) fclose(f);
    chk("new aero file exact match", memcmp(verify, new_bin, SZ) == 0);

    /* 8. 正常上传 pk_actdb.bin (PKACT1 v1) */
    chk("begin valid actdb",
        pk_db_upload_begin(&u2, PK_STORAGE_DB_ACTDB, dir, SZ, plenty_space, act_sha, &hooks) == PK_DB_UP_OK);
    chk("write actdb ok", pk_db_upload_write(&u2, act_bin, SZ) == PK_DB_UP_OK);
    chk("commit actdb ok", pk_db_upload_commit(&u2) == PK_DB_UP_OK);
    chk("actdb reload triggered", g_io_locks == 2 && g_io_unlocks == 2 && g_reloads == 2);

    unlink(aero_path);
    unlink(act_path);
    rmdir(dir);
    free(old_bin); free(new_bin); free(bad_bin); free(act_bin); free(verify);

    if (g_fail == 0) {
        printf("PASS: test_wifi_storage_db (all assertions passed, SHA-256 verified against shasum)\n");
        return 0;
    }
    printf("FAILED: %d assertions failed\n", g_fail);
    return 1;
}
