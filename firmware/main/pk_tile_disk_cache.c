/*
 * pk_tile_disk_cache.c — V5 persistent L2 SD-card vector tile cache
 * backed by a single flat slot-pool file `<maps_dir>/.pk_tcache.bin`.
 */
#include "pk_tile_disk_cache.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(ESP_PLATFORM)
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
static const char *TAG = "tile_dcache";
#define DC_LOGI(fmt, ...) ESP_LOGI(TAG, fmt, ##__VA_ARGS__)
#define DC_LOGW(fmt, ...) ESP_LOGW(TAG, fmt, ##__VA_ARGS__)
static void *dc_malloc(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
static void *dc_calloc(size_t c, size_t s) { return heap_caps_calloc(c, s, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
static uint32_t dc_crc32(uint32_t init, const void *buf, size_t len)
{
    return esp_rom_crc32_le(init, (const uint8_t *)buf, (uint32_t)len);
}
#else
#include <zlib.h>
#define DC_LOGI(fmt, ...) ((void)0)
#define DC_LOGW(fmt, ...) fprintf(stderr, "W tile_dcache: " fmt "\n", ##__VA_ARGS__)
static void *dc_malloc(size_t n) { return malloc(n); }
static void *dc_calloc(size_t c, size_t s) { return calloc(c, s); }
static uint32_t dc_crc32(uint32_t init, const void *buf, size_t len)
{
    return (uint32_t)crc32(init, (const Bytef *)buf, (uInt)len);
}
#endif

#define TILE_PIXELS       (256u * 256u)
#define TILE_RAW_BYTES    (TILE_PIXELS * 2u) /* 131072 B */
#define SLOT_STRIDE       (140u * 1024u)     /* 143360 B: fits header + labels + raw worst case */
#define POOL_MAGIC        0x50544B50u        /* 'PKTP' */
#define TILE_MAGIC        0x43544B50u        /* 'PKTC' */
#define FORMAT_VERSION    2u
#define ENC_RAW565        0u
#define ENC_RLE16         1u
#define FLUSH_EVERY_PUTS  4u

typedef struct {
    uint64_t key_hash;
    uint32_t seq;
    uint32_t file_bytes;
    uint32_t created_day;
    uint32_t x;
    uint32_t y;
    uint8_t  z;
    uint8_t  theme;
    uint8_t  valid;
    uint8_t  _pad;
} index_entry_t;

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t slot_cap;
    uint32_t slot_stride;
    uint32_t data_offset;
    uint64_t catalog_hash;
    uint32_t seq_counter;
    uint32_t total_bytes;
    uint32_t body_crc;
    uint32_t _pad;
} pool_header_t;

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint8_t  z;
    uint8_t  theme;
    uint32_t x;
    uint32_t y;
    uint64_t catalog_hash;
    uint32_t payload_bytes;
    uint32_t labels_bytes;
    uint32_t payload_crc;
    uint8_t  encoding;
    uint8_t  _pad[3];
} tile_slot_header_t;

struct pk_tile_disk_cache_impl {
    char           pool_path[224];
    FILE          *fp;
    uint64_t       catalog_hash;
    uint32_t       max_slots;
    uint32_t       max_bytes;
    uint32_t       slot_stride;
    uint32_t       data_offset;
    uint32_t       seq_counter;
    uint32_t       total_bytes;
    uint32_t       slots_used;
    uint32_t       dirty_puts;
    bool           dirty;
    index_entry_t *entries;
    pk_tile_disk_cache_stats_t stats;
};

/* ── FNV-1a 64-bit hashing ──────────────────────────────────────────── */

static uint64_t fnv1a_update(uint64_t h, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0; i < len; i++) {
        h ^= (uint64_t)p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static uint64_t tile_key_hash(uint8_t theme, uint8_t z, uint32_t x, uint32_t y)
{
    uint8_t buf[10];
    buf[0] = theme;
    buf[1] = z;
    memcpy(buf + 2, &x, 4);
    memcpy(buf + 6, &y, 4);
    uint64_t h = fnv1a_update(14695981039346656037ULL, buf, sizeof(buf));
    return h ? h : 1ULL;
}

uint64_t pk_tile_disk_cache_catalog_hash(const pk_map_store_t *store,
                                         uint32_t style_ver)
{
    uint64_t h = 14695981039346656037ULL;
    h = fnv1a_update(h, &style_ver, sizeof(style_ver));
    if (!store) return h;
    uint32_t count = (uint32_t)store->count;
    h = fnv1a_update(h, &count, sizeof(count));
    for (size_t i = 0; i < store->count; i++) {
        const char *path = store->packs[i].path;
        h = fnv1a_update(h, path, strlen(path) + 1);
        struct stat st;
        if (stat(path, &st) == 0) {
            uint64_t sz = (uint64_t)st.st_size;
            uint64_t mt = (uint64_t)st.st_mtime;
            h = fnv1a_update(h, &sz, sizeof(sz));
            h = fnv1a_update(h, &mt, sizeof(mt));
        }
    }
    return h ? h : 1ULL;
}

/* ── PackBits-u16 lossless RLE ──────────────────────────────────────── */

static size_t rle16_encode(const uint16_t *src, size_t n, uint8_t *dst, size_t dst_cap)
{
    size_t i = 0, out = 0;
    while (i < n) {
        size_t run = 1;
        while (i + run < n && run < 129 && src[i + run] == src[i]) run++;
        if (run >= 2) {
            if (out + 3 > dst_cap) return 0;
            dst[out++] = (uint8_t)(0x80u | (run - 2u));
            dst[out++] = (uint8_t)(src[i] & 0xFFu);
            dst[out++] = (uint8_t)(src[i] >> 8);
            i += run;
        } else {
            size_t start = i;
            i++;
            while (i < n && (i - start) < 128) {
                if (i + 1 < n && src[i] == src[i + 1]) break;
                i++;
            }
            size_t lit = i - start;
            if (out + 1 + lit * 2 > dst_cap) return 0;
            dst[out++] = (uint8_t)(lit - 1u);
            memcpy(dst + out, src + start, lit * 2);
            out += lit * 2;
        }
    }
    return out;
}

static bool rle16_decode(const uint8_t *src, size_t src_len, uint16_t *dst, size_t n)
{
    size_t p = 0, out = 0;
    while (p < src_len && out < n) {
        uint8_t b = src[p++];
        if (b & 0x80u) {
            size_t run = (size_t)(b & 0x7Fu) + 2u;
            if (p + 2 > src_len || out + run > n) return false;
            uint16_t v = (uint16_t)src[p] | ((uint16_t)src[p + 1] << 8);
            p += 2;
            uint32_t v32 = ((uint32_t)v << 16) | (uint32_t)v;
            size_t k = 0;
            if ((((uintptr_t)(dst + out)) & 2u) != 0 && k < run) {
                dst[out++] = v;
                k++;
            }
            uint32_t *d32 = (uint32_t *)(dst + out);
            size_t pairs = (run - k) >> 1;
            for (size_t j = 0; j < pairs; j++) d32[j] = v32;
            out += pairs * 2;
            k += pairs * 2;
            if (k < run) dst[out++] = v;
        } else {
            size_t lit = (size_t)b + 1u;
            if (p + lit * 2 > src_len || out + lit > n) return false;
            memcpy(dst + out, src + p, lit * 2);
            p += lit * 2;
            out += lit;
        }
    }
    return p == src_len && out == n;
}

/* ── Legacy v1 directory cleanup (one-shot when upgrading to flat pool) ─ */

static void remove_legacy_dir_if_present(const char *maps_dir)
{
    char legacy[224];
    int n = snprintf(legacy, sizeof(legacy), "%s/.pk_tcache", maps_dir);
    if (n <= 0 || (size_t)n >= sizeof(legacy)) return;
    struct stat st;
    if (stat(legacy, &st) != 0 || !S_ISDIR(st.st_mode)) return;

    char sub[256], fpath[320];
    for (unsigned b = 0; b < 16; b++) {
        snprintf(sub, sizeof(sub), "%s/%x", legacy, b);
        DIR *d = opendir(sub);
        if (!d) continue;
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL) {
            if (ent->d_name[0] == '.') continue;
            int fn = snprintf(fpath, sizeof(fpath), "%s/%s", sub, ent->d_name);
            if (fn > 0 && (size_t)fn < sizeof(fpath)) (void)unlink(fpath);
        }
        closedir(d);
        (void)rmdir(sub);
    }
    snprintf(sub, sizeof(sub), "%s/index.bin", legacy);
    (void)unlink(sub);
    (void)rmdir(legacy);
    DC_LOGI("Cleaned up legacy v1 .pk_tcache directory");
}

/* ── Slot addressing, index lookup & LRU eviction ───────────────────── */

static inline long slot_file_offset(const pk_tile_disk_cache_t *c, uint32_t slot)
{
    return (long)((uint64_t)c->data_offset + (uint64_t)slot * (uint64_t)c->slot_stride);
}

static int find_slot(const pk_tile_disk_cache_t *c, uint64_t h,
                     uint8_t theme, uint8_t z, uint32_t x, uint32_t y)
{
    for (uint32_t i = 0; i < c->max_slots; i++) {
        const index_entry_t *e = &c->entries[i];
        if (e->valid && e->key_hash == h && e->theme == theme &&
            e->z == z && e->x == x && e->y == y) {
            return (int)i;
        }
    }
    return -1;
}

static bool entry_expired(const index_entry_t *e, uint32_t now_day)
{
    return now_day > 0 && e->created_day > 0 &&
           now_day > e->created_day &&
           (now_day - e->created_day) > PK_TILE_DISK_CACHE_TTL_DAYS;
}

static void remove_slot(pk_tile_disk_cache_t *c, int idx)
{
    index_entry_t *e = &c->entries[idx];
    if (!e->valid) return;
    if (c->total_bytes >= e->file_bytes) c->total_bytes -= e->file_bytes;
    else c->total_bytes = 0;
    if (c->slots_used > 0) c->slots_used--;
    memset(e, 0, sizeof(*e));
    c->dirty = true;
}

static int evict_one_lru(pk_tile_disk_cache_t *c)
{
    int victim = -1;
    for (uint32_t i = 0; i < c->max_slots; i++) {
        const index_entry_t *e = &c->entries[i];
        if (!e->valid) continue;
        if (victim < 0 || e->seq < c->entries[victim].seq) victim = (int)i;
    }
    if (victim < 0) return -1;
    remove_slot(c, victim);
    c->stats.evicts++;
    return victim;
}

static bool write_header_and_index(pk_tile_disk_cache_t *c)
{
    if (!c || !c->fp) return false;
    size_t body_sz = (size_t)c->max_slots * sizeof(index_entry_t);
    pool_header_t hdr = {
        .magic        = POOL_MAGIC,
        .version      = FORMAT_VERSION,
        .slot_cap     = (uint16_t)c->max_slots,
        .slot_stride  = c->slot_stride,
        .data_offset  = c->data_offset,
        .catalog_hash = c->catalog_hash,
        .seq_counter  = c->seq_counter,
        .total_bytes  = c->total_bytes,
        .body_crc     = dc_crc32(0, c->entries, body_sz),
        ._pad         = 0,
    };
    if (fseek(c->fp, 0, SEEK_SET) != 0) return false;
    bool ok = (fwrite(&hdr, sizeof(hdr), 1, c->fp) == 1) &&
              (fwrite(c->entries, body_sz, 1, c->fp) == 1);
    if (ok) {
        (void)fflush(c->fp);
        (void)fsync(fileno(c->fp));
        c->dirty = false;
        c->dirty_puts = 0;
    }
    return ok;
}

static bool try_load_existing_pool(pk_tile_disk_cache_t *c)
{
    FILE *f = fopen(c->pool_path, "r+b");
    if (!f) return false;

    pool_header_t hdr;
    bool ok = (fread(&hdr, sizeof(hdr), 1, f) == 1) &&
              hdr.magic == POOL_MAGIC &&
              hdr.version == FORMAT_VERSION &&
              hdr.slot_cap == c->max_slots &&
              hdr.slot_stride == c->slot_stride &&
              hdr.data_offset == c->data_offset &&
              hdr.catalog_hash == c->catalog_hash;
    if (ok) {
        size_t body_sz = (size_t)c->max_slots * sizeof(index_entry_t);
        if (fread(c->entries, body_sz, 1, f) != 1 ||
            dc_crc32(0, c->entries, body_sz) != hdr.body_crc) {
            ok = false;
        }
    }
    if (!ok) {
        fclose(f);
        return false;
    }

    (void)setvbuf(f, NULL, _IONBF, 0);
    c->fp = f;
    c->seq_counter = hdr.seq_counter;
    c->total_bytes = 0;
    c->slots_used = 0;
    for (uint32_t i = 0; i < c->max_slots; i++) {
        if (c->entries[i].valid) {
            if (c->entries[i].file_bytes == 0 || c->entries[i].file_bytes > c->slot_stride) {
                memset(&c->entries[i], 0, sizeof(c->entries[i]));
                c->dirty = true;
            } else {
                c->slots_used++;
                c->total_bytes += c->entries[i].file_bytes;
            }
        }
    }
    return true;
}

static bool create_fresh_pool(pk_tile_disk_cache_t *c)
{
    FILE *f = fopen(c->pool_path, "w+b");
    if (!f) return false;
    (void)setvbuf(f, NULL, _IONBF, 0);
    c->fp = f;
    memset(c->entries, 0, (size_t)c->max_slots * sizeof(index_entry_t));
    c->seq_counter = 0;
    c->total_bytes = 0;
    c->slots_used = 0;
    c->dirty = true;

    if (!write_header_and_index(c)) {
        fclose(c->fp);
        c->fp = NULL;
        (void)unlink(c->pool_path);
        return false;
    }
    return true;
}

void pk_tile_disk_cache_flush(pk_tile_disk_cache_t *c)
{
    if (!c || !c->dirty || !c->fp) return;
    (void)write_header_and_index(c);
}

/* ── Public API ─────────────────────────────────────────────────────── */

pk_tile_disk_cache_t *pk_tile_disk_cache_open(const char *maps_dir,
                                              uint64_t catalog_hash,
                                              uint32_t max_slots,
                                              uint32_t max_bytes)
{
    if (!maps_dir || !maps_dir[0]) return NULL;
    if (max_slots == 0) max_slots = PK_TILE_DISK_CACHE_MAX_SLOTS;
    if (max_slots > 1024u) max_slots = 1024u;
    if (max_bytes == 0) max_bytes = PK_TILE_DISK_CACHE_MAX_BYTES;

    /* Ensure slot_stride fits header + labels + worst-case raw RGB565 tile. */
    const uint32_t min_stride = (uint32_t)(sizeof(tile_slot_header_t) +
                                           sizeof(pk_mvt_labels_t) + TILE_RAW_BYTES);
    const uint32_t slot_stride = (SLOT_STRIDE >= min_stride)
        ? SLOT_STRIDE
        : ((min_stride + 4095u) & ~4095u);
    const uint32_t hdr_bytes = (uint32_t)(sizeof(pool_header_t) +
                                          (size_t)max_slots * sizeof(index_entry_t));
    const uint32_t data_offset = (hdr_bytes + 4095u) & ~4095u;

    pk_tile_disk_cache_t *c = dc_calloc(1, sizeof(*c));
    if (!c) return NULL;
    c->entries = dc_calloc(max_slots, sizeof(index_entry_t));
    if (!c->entries) {
        free(c);
        return NULL;
    }
    int n = snprintf(c->pool_path, sizeof(c->pool_path), "%s/.pk_tcache.bin", maps_dir);
    if (n <= 0 || (size_t)n >= sizeof(c->pool_path)) {
        free(c->entries);
        free(c);
        return NULL;
    }
    c->catalog_hash = catalog_hash;
    c->max_slots = max_slots;
    c->max_bytes = max_bytes;
    c->slot_stride = slot_stride;
    c->data_offset = data_offset;

    remove_legacy_dir_if_present(maps_dir);

    if (try_load_existing_pool(c)) {
        DC_LOGI("L2 flat tile pool mounted: %u/%u tiles (%u KiB), stride=%u KiB, hash=%016llx",
                (unsigned)c->slots_used, (unsigned)c->max_slots,
                (unsigned)(c->total_bytes / 1024u),
                (unsigned)(c->slot_stride / 1024u),
                (unsigned long long)c->catalog_hash);
    } else if (create_fresh_pool(c)) {
        DC_LOGI("L2 flat tile pool initialized fresh (%u slots, stride=%u KiB, hash=%016llx)",
                (unsigned)c->max_slots, (unsigned)(c->slot_stride / 1024u),
                (unsigned long long)c->catalog_hash);
    } else {
        DC_LOGW("L2 flat tile pool open failed: %s (errno=%d)", c->pool_path, errno);
        free(c->entries);
        free(c);
        return NULL;
    }
    return c;
}

void pk_tile_disk_cache_close(pk_tile_disk_cache_t *c)
{
    if (!c) return;
    pk_tile_disk_cache_flush(c);
    if (c->fp) {
        fclose(c->fp);
        c->fp = NULL;
    }
    free(c->entries);
    free(c);
}

bool pk_tile_disk_cache_contains(const pk_tile_disk_cache_t *c,
                                 uint8_t theme, uint8_t z,
                                 uint32_t x, uint32_t y,
                                 uint32_t now_day)
{
    if (!c || !c->fp) return false;
    uint64_t h = tile_key_hash(theme, z, x, y);
    int idx = find_slot(c, h, theme, z, x, y);
    if (idx < 0) return false;
    return !entry_expired(&c->entries[idx], now_day);
}

bool pk_tile_disk_cache_get(pk_tile_disk_cache_t *c,
                            uint8_t theme, uint8_t z,
                            uint32_t x, uint32_t y,
                            uint32_t now_day,
                            uint16_t *out_pixels,
                            pk_mvt_labels_t *out_labels)
{
    if (!c || !c->fp || !out_pixels) return false;
    uint64_t h = tile_key_hash(theme, z, x, y);
    int idx = find_slot(c, h, theme, z, x, y);
    if (idx < 0) {
        c->stats.misses++;
        return false;
    }
    if (entry_expired(&c->entries[idx], now_day)) {
        remove_slot(c, idx);
        c->stats.misses++;
        return false;
    }

    const uint32_t rec_bytes = c->entries[idx].file_bytes;
    const uint32_t min_bytes = (uint32_t)(sizeof(tile_slot_header_t) + sizeof(pk_mvt_labels_t));
    if (rec_bytes <= min_bytes || rec_bytes > c->slot_stride) {
        remove_slot(c, idx);
        c->stats.misses++;
        return false;
    }

    uint8_t *io_buf = dc_malloc(rec_bytes);
    if (!io_buf) {
        c->stats.misses++;
        return false;
    }

    /* Single contiguous fseek + fread on the persistent FILE* (zero open/close). */
    bool ok = (fseek(c->fp, slot_file_offset(c, (uint32_t)idx), SEEK_SET) == 0) &&
              (fread(io_buf, rec_bytes, 1, c->fp) == 1);

    tile_slot_header_t hdr;
    if (ok) {
        memcpy(&hdr, io_buf, sizeof(hdr));
        ok = hdr.magic == TILE_MAGIC &&
             hdr.version == FORMAT_VERSION &&
             hdr.z == z && hdr.theme == theme && hdr.x == x && hdr.y == y &&
             hdr.catalog_hash == c->catalog_hash &&
             hdr.labels_bytes == sizeof(pk_mvt_labels_t) &&
             hdr.payload_bytes > 0 &&
             (uint64_t)sizeof(hdr) + hdr.labels_bytes + hdr.payload_bytes == rec_bytes;
    }

    if (ok) {
        const uint8_t *lbl_ptr = io_buf + sizeof(hdr);
        const uint8_t *pay_ptr = lbl_ptr + hdr.labels_bytes;
        uint32_t crc = dc_crc32(0, lbl_ptr, hdr.labels_bytes + hdr.payload_bytes);
        if (crc != hdr.payload_crc) {
            ok = false;
        } else if (hdr.encoding == ENC_RLE16) {
            ok = rle16_decode(pay_ptr, hdr.payload_bytes, out_pixels, TILE_PIXELS);
        } else if (hdr.encoding == ENC_RAW565 && hdr.payload_bytes == TILE_RAW_BYTES) {
            memcpy(out_pixels, pay_ptr, TILE_RAW_BYTES);
        } else {
            ok = false;
        }
        if (ok && out_labels) {
            memcpy(out_labels, lbl_ptr, sizeof(*out_labels));
        }
    }
    free(io_buf);

    if (!ok) {
        DC_LOGW("L2 slot %d corrupt z%u(%u,%u) t=%u, invalidating",
                idx, z, (unsigned)x, (unsigned)y, theme);
        remove_slot(c, idx);
        c->stats.misses++;
        return false;
    }

    c->entries[idx].seq = ++c->seq_counter;
    c->stats.hits++;
    return true;
}

bool pk_tile_disk_cache_put(pk_tile_disk_cache_t *c,
                            uint8_t theme, uint8_t z,
                            uint32_t x, uint32_t y,
                            uint32_t now_day,
                            const uint16_t *pixels,
                            const pk_mvt_labels_t *labels)
{
    if (!c || !c->fp || !pixels) return false;

    const size_t hdr_lbl_sz = sizeof(tile_slot_header_t) + sizeof(pk_mvt_labels_t);
    const size_t max_payload = c->slot_stride - hdr_lbl_sz;
    uint8_t *io_buf = dc_malloc(c->slot_stride);
    if (!io_buf) return false;

    uint8_t *lbl_ptr = io_buf + sizeof(tile_slot_header_t);
    uint8_t *pay_ptr = io_buf + hdr_lbl_sz;
    if (labels) {
        memcpy(lbl_ptr, labels, sizeof(*labels));
    } else {
        memset(lbl_ptr, 0, sizeof(*labels));
    }

    /* Try lossless PackBits-u16 RLE; fall back to raw RGB565 if incompressible. */
    size_t rle_len = rle16_encode(pixels, TILE_PIXELS, pay_ptr,
                                  (TILE_RAW_BYTES < max_payload) ? TILE_RAW_BYTES : max_payload);
    uint8_t encoding;
    uint32_t payload_bytes;
    if (rle_len > 0 && rle_len < TILE_RAW_BYTES) {
        encoding = ENC_RLE16;
        payload_bytes = (uint32_t)rle_len;
    } else if (TILE_RAW_BYTES <= max_payload) {
        encoding = ENC_RAW565;
        payload_bytes = TILE_RAW_BYTES;
        memcpy(pay_ptr, pixels, TILE_RAW_BYTES);
    } else {
        free(io_buf);
        return false;
    }

    const uint32_t rec_bytes = (uint32_t)(hdr_lbl_sz + payload_bytes);
    if (rec_bytes > c->max_bytes || rec_bytes > c->slot_stride) {
        free(io_buf);
        return false;
    }

    uint64_t h = tile_key_hash(theme, z, x, y);
    int slot = find_slot(c, h, theme, z, x, y);
    if (slot >= 0) {
        remove_slot(c, slot);
    }
    while ((c->slots_used >= c->max_slots || c->total_bytes + rec_bytes > c->max_bytes)) {
        int victim = evict_one_lru(c);
        if (victim < 0) break;
        if (slot < 0) slot = victim;
    }
    if (slot < 0) {
        for (uint32_t i = 0; i < c->max_slots; i++) {
            if (!c->entries[i].valid) { slot = (int)i; break; }
        }
    }
    if (slot < 0) {
        free(io_buf);
        return false;
    }

    tile_slot_header_t hdr = {
        .magic         = TILE_MAGIC,
        .version       = FORMAT_VERSION,
        .z             = z,
        .theme         = theme,
        .x             = x,
        .y             = y,
        .catalog_hash  = c->catalog_hash,
        .payload_bytes = payload_bytes,
        .labels_bytes  = (uint32_t)sizeof(pk_mvt_labels_t),
        .payload_crc   = dc_crc32(0, lbl_ptr, sizeof(pk_mvt_labels_t) + payload_bytes),
        .encoding      = encoding,
        ._pad          = {0, 0, 0},
    };
    memcpy(io_buf, &hdr, sizeof(hdr));

    bool ok = (fseek(c->fp, slot_file_offset(c, (uint32_t)slot), SEEK_SET) == 0) &&
              (fwrite(io_buf, rec_bytes, 1, c->fp) == 1);
    free(io_buf);
    if (!ok) {
        return false;
    }

    c->entries[slot] = (index_entry_t){
        .key_hash    = h,
        .seq         = ++c->seq_counter,
        .file_bytes  = rec_bytes,
        .created_day = now_day,
        .x           = x,
        .y           = y,
        .z           = z,
        .theme       = theme,
        .valid       = 1,
    };
    c->slots_used++;
    c->total_bytes += rec_bytes;
    c->stats.puts++;
    c->dirty = true;
    c->dirty_puts++;
    if (c->dirty_puts >= FLUSH_EVERY_PUTS) {
        pk_tile_disk_cache_flush(c);
    }
    return true;
}

void pk_tile_disk_cache_stats(const pk_tile_disk_cache_t *c,
                              pk_tile_disk_cache_stats_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!c) return;
    *out = c->stats;
    out->slots_used = c->slots_used;
    out->total_bytes = c->total_bytes;
}
