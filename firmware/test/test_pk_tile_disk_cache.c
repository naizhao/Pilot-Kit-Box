/*
 * cc -std=c11 -O2 -Wall -Wextra -Werror -DPK_MAP_ENABLE_MBTILES -Ifirmware/main \
 *    firmware/test/test_pk_tile_disk_cache.c firmware/main/pk_tile_disk_cache.c \
 *    -lz -o /tmp/test_pk_tile_disk_cache && /tmp/test_pk_tile_disk_cache
 */
#define _DARWIN_C_SOURCE
#include "pk_tile_disk_cache.h"

#include <assert.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void rm_rf(const char *path)
{
    DIR *d = opendir(path);
    if (!d) { (void)unlink(path); return; }
    struct dirent *e;
    char child[512];
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        snprintf(child, sizeof(child), "%s/%s", path, e->d_name);
        struct stat st;
        if (stat(child, &st) == 0 && S_ISDIR(st.st_mode)) rm_rf(child);
        else (void)unlink(child);
    }
    closedir(d);
    (void)rmdir(path);
}

static void fill_pattern(uint16_t *px, uint16_t seed, int mode)
{
    for (size_t i = 0; i < 65536; i++) {
        if (mode == 0) px[i] = seed; /* pure run */
        else if (mode == 1) px[i] = (uint16_t)(seed + (i & 1u)); /* alternating */
        else if (mode == 2) px[i] = (uint16_t)(seed + ((i / 17) * 31)); /* blocky runs */
        else px[i] = (uint16_t)(seed ^ (uint16_t)(i * 2654435761u >> 16)); /* pseudo-random */
    }
}

int main(void)
{
    char dir[] = "/tmp/pk_dcache_test.XXXXXX";
    assert(mkdtemp(dir) != NULL);

    static uint16_t src[65536], dst[65536];
    pk_mvt_labels_t lbl_in = {0}, lbl_out = {0};
    lbl_in.count = 1;
    lbl_in.items[0].x = 123;
    lbl_in.items[0].y = 77;
    lbl_in.items[0].priority = 2;
    snprintf(lbl_in.items[0].text, sizeof(lbl_in.items[0].text), "Guangzhou");

    const uint64_t hash1 = 0x1122334455667788ULL;
    const uint64_t hash2 = 0x8877665544332211ULL;

    /* 1. Put/Get across all 4 RLE patterns + independent day/night themes */
    pk_tile_disk_cache_t *c = pk_tile_disk_cache_open(dir, hash1, 8, 2 * 1024 * 1024);
    assert(c != NULL);
    for (int m = 0; m < 4; m++) {
        fill_pattern(src, (uint16_t)(0x1234 + m * 100), m);
        assert(!pk_tile_disk_cache_contains(c, 0, 10, (uint32_t)(830 + m), 443, 20000));
        assert(pk_tile_disk_cache_put(c, 0, 10, (uint32_t)(830 + m), 443, 20000, src, &lbl_in));
        assert(pk_tile_disk_cache_contains(c, 0, 10, (uint32_t)(830 + m), 443, 20000));
        assert(!pk_tile_disk_cache_contains(c, 1, 10, (uint32_t)(830 + m), 443, 20000));
        memset(dst, 0, sizeof(dst));
        memset(&lbl_out, 0, sizeof(lbl_out));
        assert(pk_tile_disk_cache_get(c, 0, 10, (uint32_t)(830 + m), 443, 20000, dst, &lbl_out));
        assert(memcmp(src, dst, sizeof(src)) == 0);
        assert(lbl_out.count == 1 && strcmp(lbl_out.items[0].text, "Guangzhou") == 0);
        assert(lbl_out.items[0].x == 123 && lbl_out.items[0].y == 77);
    }
    /* Night theme same XYZ is separate */
    fill_pattern(src, 0xAAAA, 2);
    assert(pk_tile_disk_cache_put(c, 1, 10, 830, 443, 20000, src, &lbl_in));
    pk_tile_disk_cache_close(c);

    /* 2. Reopen persistence with same catalog_hash */
    c = pk_tile_disk_cache_open(dir, hash1, 8, 2 * 1024 * 1024);
    assert(c != NULL);
    assert(pk_tile_disk_cache_contains(c, 0, 10, 830, 443, 20005));
    assert(pk_tile_disk_cache_contains(c, 1, 10, 830, 443, 20005));
    assert(pk_tile_disk_cache_get(c, 1, 10, 830, 443, 20005, dst, &lbl_out));
    assert(memcmp(src, dst, sizeof(src)) == 0);

    /* 3. TTL expiration (> 30 days) */
    assert(!pk_tile_disk_cache_contains(c, 0, 10, 830, 443, 20031));
    assert(!pk_tile_disk_cache_get(c, 0, 10, 830, 443, 20031, dst, &lbl_out));

    /* 4. LRU eviction when slot cap (8) exceeded */
    for (uint32_t i = 0; i < 12; i++) {
        fill_pattern(src, (uint16_t)(0x4000 + i), 0);
        assert(pk_tile_disk_cache_put(c, 0, 14, 13350 + i, 7108, 20005, src, NULL));
    }
    pk_tile_disk_cache_stats_t st;
    pk_tile_disk_cache_stats(c, &st);
    assert(st.slots_used == 8 && st.evicts >= 4);
    assert(!pk_tile_disk_cache_contains(c, 0, 14, 13350, 7108, 20005)); /* evicted */
    assert(pk_tile_disk_cache_contains(c, 0, 14, 13361, 7108, 20005));  /* newest survives */

    /* 5. Corrupt slot payload inside flat .pk_tcache.bin -> CRC rejects & invalidates */
    pk_tile_disk_cache_flush(c);
    char pool_path[320];
    snprintf(pool_path, sizeof(pool_path), "%s/.pk_tcache.bin", dir);
    FILE *pf = fopen(pool_path, "r+b");
    assert(pf != NULL);
    /* Slot 0 payload begins right after 4 KiB-aligned header + tile_slot_header_t. */
    assert(fseek(pf, 4096 + 64, SEEK_SET) == 0);
    uint8_t byte = 0;
    assert(fread(&byte, 1, 1, pf) == 1);
    byte ^= 0xFF;
    assert(fseek(pf, 4096 + 64, SEEK_SET) == 0);
    assert(fwrite(&byte, 1, 1, pf) == 1);
    fclose(pf);

    int ok_count = 0;
    for (uint32_t i = 4; i < 12; i++) {
        if (pk_tile_disk_cache_get(c, 0, 14, 13350 + i, 7108, 20005, dst, NULL)) ok_count++;
    }
    assert(ok_count == 7); /* 1 corrupted slot rejected & removed, 7 valid */
    pk_tile_disk_cache_close(c);

    /* 6. Catalog hash mismatch (user replaced .mbtiles) wipes old cache */
    c = pk_tile_disk_cache_open(dir, hash2, 8, 2 * 1024 * 1024);
    assert(c != NULL);
    pk_tile_disk_cache_stats(c, &st);
    assert(st.slots_used == 0 && st.total_bytes == 0);
    assert(!pk_tile_disk_cache_contains(c, 0, 14, 13361, 7108, 20005));
    pk_tile_disk_cache_close(c);

    rm_rf(dir);
    printf("PASS test_pk_tile_disk_cache\n");
    return 0;
}
