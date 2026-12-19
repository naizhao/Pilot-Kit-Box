/*
 * pk_tile_disk_cache.h — V5 persistent L2 SD-card vector tile cache.
 *
 * Stores already-rasterized RGB565-swapped 256x256 vector tiles (lossless
 * PackBits-u16 RLE with raw fallback, ~35-65 KiB/tile) alongside their
 * extracted pk_mvt_labels_t inside a single persistent flat slot-pool file
 * `<maps_dir>/.pk_tcache.bin`. Keeping one resident FILE* eliminates FatFs
 * per-tile directory traversal and open/close overhead (~5-15 ms/tile hit vs
 * ~0.3-1.5 s live MVT rasterization).
 *
 * Correctness & lifecycle guarantees:
 *   - Cache key includes (catalog_hash, theme [0=day, 1=night], z, x, y).
 *   - catalog_hash hashes all scanned .mbtiles filenames + sizes + mtimes +
 *     style version; changing any map pack resets the pool automatically.
 *   - In-PSRAM slot index (~8 KiB for 256 slots) gives O(1) zero-SD-I/O miss
 *     checks and strict LRU eviction bounded by slot count and total bytes,
 *     plus 30-day TTL expiration when wall clock is synced.
 *   - Every slot carries a full CRC32 checksum; any corrupt slot is silently
 *     invalidated and falls back to live MVT rasterization.
 *   - Caller serializes all calls under s_io_lock; call close() in SD unmount.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "pk_map_store.h"
#include "pk_mvt_labels.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PK_TILE_DISK_CACHE_STYLE_VER   3u
#define PK_TILE_DISK_CACHE_MAX_SLOTS   256u
#define PK_TILE_DISK_CACHE_MAX_BYTES   (32u * 1024u * 1024u)
#define PK_TILE_DISK_CACHE_TTL_DAYS    30u

typedef struct pk_tile_disk_cache_impl pk_tile_disk_cache_t;

/* Compute deterministic 64-bit fingerprint over all scanned packs in store
 * (path + file size + mtime) mixed with style_ver. */
uint64_t pk_tile_disk_cache_catalog_hash(const pk_map_store_t *store,
                                         uint32_t style_ver);

/* Open/mount flat slot-pool disk cache `<maps_dir>/.pk_tcache.bin`. If on-disk
 * header catalog_hash differs from `catalog_hash`, resets the pool cleanly.
 * Returns handle (heap/PSRAM allocated) or NULL on OOM/I/O error. */
pk_tile_disk_cache_t *pk_tile_disk_cache_open(const char *maps_dir,
                                              uint64_t catalog_hash,
                                              uint32_t max_slots,
                                              uint32_t max_bytes);

/* Flush dirty index, close resident FILE*, and free handle (safe with NULL). */
void pk_tile_disk_cache_close(pk_tile_disk_cache_t *cache);

/* Fast O(1) RAM-only existence probe (0 SD I/O). */
bool pk_tile_disk_cache_contains(const pk_tile_disk_cache_t *cache,
                                 uint8_t theme, uint8_t z,
                                 uint32_t x, uint32_t y,
                                 uint32_t now_day);

/* Read and decode RGB565-swapped tile (65536 uint16_t) + labels from L2 cache.
 * Returns true on verified CRC hit; false on miss/expired/corrupt. */
bool pk_tile_disk_cache_get(pk_tile_disk_cache_t *cache,
                            uint8_t theme, uint8_t z,
                            uint32_t x, uint32_t y,
                            uint32_t now_day,
                            uint16_t *out_pixels,
                            pk_mvt_labels_t *out_labels);

/* Encode and persist RGB565-swapped tile + labels into L2 cache, evicting LRU
 * entries if needed to stay within max_slots and max_bytes. */
bool pk_tile_disk_cache_put(pk_tile_disk_cache_t *cache,
                            uint8_t theme, uint8_t z,
                            uint32_t x, uint32_t y,
                            uint32_t now_day,
                            const uint16_t *pixels,
                            const pk_mvt_labels_t *labels);

/* Persist dirty index header to offset 0 and fsync (called every N writes and on close). */
void pk_tile_disk_cache_flush(pk_tile_disk_cache_t *cache);

typedef struct {
    uint32_t slots_used;
    uint32_t total_bytes;
    uint32_t hits;
    uint32_t misses;
    uint32_t puts;
    uint32_t evicts;
} pk_tile_disk_cache_stats_t;

void pk_tile_disk_cache_stats(const pk_tile_disk_cache_t *cache,
                              pk_tile_disk_cache_stats_t *out);

#ifdef __cplusplus
}
#endif
