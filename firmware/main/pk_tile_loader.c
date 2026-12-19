/*
 * pk_tile_loader.c — 实现说明见 pk_tile_loader.h。
 */
#include "pk_tile_loader.h"

#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"

/* 解码器用 vendored 上游 lodepng（纯 malloc、线程安全）而非 LVGL 自带那份：
 * LVGL 的 lodepng 走 lv_malloc(TLSF,非线程安全)且返回 lv_draw_buf_t*——本任务
 * 与 LVGL 任务并发进其分配器会撞（真机实测:进地图页卡死）。本文件从此不碰
 * 任何 LVGL API。 */
#include "third_party/pk_lodepng.h"
#include "pk_jpeg_dec.h"     /* 硬件 JPEG 解码（JPEG 包走这条路） */
#include "pk_pmtiles.h"      /* PK_PMTILES_TYPE_JPEG */
#include "esp_heap_caps.h"
#if PK_MAP_STORE_VECTOR
#include "esp_heap_caps.h"
#include "pk_mvt.h"
#include "pk_mvt_labels.h"
#if defined(ESP_PLATFORM)
#include "pk_tile_disk_cache.h"
#include <time.h>
#endif
#endif

/* lodepng 的错误码表里 83 = "memory allocation failed"（pk_lodepng.c:6991，
 * 上游没给这些码起名字，这里补一个，别在业务代码里写裸 83）。 */
#define LODEPNG_ERR_OUT_OF_MEMORY 83u

#include "esp_attr.h"
#include "pk_sdcard.h"
#include "pk_tile_cache.h"
#include "display.h"               /* pk_rgb565 */
#include "ui_state.h"               /* pk_ui_toast_show */
#include "i18n_catalog.h"

static const char *TAG = "tile_loader";

#define MAP_DIR              "/sdcard/maps"
#if PK_MAP_STORE_VECTOR
/* SQLite file lookup reaches FatFs and SDMMC on the same worker stack. */
#define LOADER_TASK_STACK    12288
#else
#define LOADER_TASK_STACK    6144
#endif
#define LOADER_QUEUE_DEPTH   32
#define LOADER_INFLIGHT_MAX  32
/* 原始 PNG 上限——spec §盒子端架构:内存预算,压缩输入 ≤1MB。超限直接当失败处理。 */
#define LOADER_PNG_MAX_BYTES (1u * 1024u * 1024u)
/* SD 状态探测周期:队列空闲时的 xQueueReceive 超时,顺带充当"卡插回来了"轮询。 */
#define LOADER_POLL_MS       300

typedef struct {
    size_t   pack_index;
    uint8_t  z;
    uint32_t x, y;
    uint32_t view_gen;
} loader_req_t;

/* 本模块的大静态一律放 PSRAM .bss，不占内部 RAM——这不是优化，是硬约束。
 *
 * ESP32-P4 rev<v3 的内存布局（heap/port/esp32p4/memory_layout.c）里，高位那
 * 两段（日志中的 18KiB + 224KiB）标着 startup_stack，**调度器启动之前不可
 * 分配**；那段窗口里系统能用的只有 [_heap_start_low, 0x4ff3afc0) 这一段，
 * 本工程实测仅 65KB 且已被 dsp_task 等吃到只剩约 1.5KB 余量。往内部 .bss
 * 里再加 2KB，vTaskStartScheduler 里 2KB 的定时器任务栈就分配不出来，直接
 * assert boot loop（2026-08-01：加 2KB 无意义填充同样必崩，与改动语义无关）。
 *
 * s_store 是 16 包 × (pk_pmtiles_t + path[]) 的冷结构，s_cache/s_inflight 同理
 * ——都只在 loader 任务与渲染线程里访问，不做 DMA，PSRAM 完全够快。
 * 三者合计曾占 dram0 约 11KB，正是压垮那 65KB 窗口的主因。 */
EXT_RAM_BSS_ATTR static pk_map_store_t s_store;
EXT_RAM_BSS_ATTR static pk_tile_cache_t s_cache;
static SemaphoreHandle_t s_lock;          /* 保护 s_store 的 meta 快照 + s_cache。
                                             绝不横跨 SD I/O 持有——渲染线程在
                                             try_blit/route 里等它,I/O 挪进 s_io_lock */
static SemaphoreHandle_t s_io_lock;       /* 串行化 pmtiles 文件 I/O(fetch/scan) 与
                                             pre-unmount 关句柄回调;锁序恒为
                                             io_lock → s_lock,反向禁止 */
#if PK_MAP_STORE_VECTOR
static SemaphoreHandle_t s_vec_decode_lock; /* 串行化矢量瓦片 inflate+MVT 光栅化：
                                               1) 避免双 worker 同时 inflate 翻倍吃光 PSRAM；
                                               2) 持锁期间每 150ms 让渡 10ms，保证 CPU1 IDLE1
                                                  必能喂狗（V5 TASK_WDT_PANIC=y）。 */
#endif
static QueueHandle_t     s_queue;
static uint32_t s_view_gen;
static volatile uint32_t s_tile_commit_gen;

uint32_t pk_tile_loader_commit_gen(void)
{
    return __atomic_load_n(&s_tile_commit_gen, __ATOMIC_ACQUIRE);
}
#if PK_MAP_STORE_VECTOR
static bool s_night;
typedef struct {
    pk_tile_key_t key;
    uint32_t generation;
    pk_mvt_labels_t labels;
} LabelTile;
EXT_RAM_BSS_ATTR static LabelTile s_label_tiles[PK_TILE_CACHE_SLOTS];

unsigned pk_tile_loader_map_labels(unsigned zoom, int left, int top, int right,
                                   int bottom, pk_mvt_label_t *out, unsigned limit)
{
    unsigned count = 0;
    if (!s_lock || !limit || !pk_sdcard_is_mounted()) return 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const unsigned theme = pk_tile_loader_is_night();
    for (unsigned slot = 0; slot < PK_TILE_CACHE_SLOTS; ++slot) {
        const pk_tile_cache_slot_t *raster = &s_cache.slots[slot];
        const LabelTile *tile = &s_label_tiles[slot];
        const pk_tile_key_t key = tile->key;
        if (!raster->used || !raster->data || raster->generation != s_cache.generation ||
            tile->generation != raster->generation || key.pack_id != theme || key.z != zoom ||
            key.pack_id != raster->key.pack_id || key.z != raster->key.z ||
            key.x != raster->key.x || key.y != raster->key.y ||
            (int)key.x < left || (int)key.x > right || (int)key.y < top || (int)key.y > bottom)
            continue;
        for (unsigned j = 0; j < tile->labels.count; ++j) {
            pk_mvt_label_t item = tile->labels.items[j];
            item.tile_x = key.x;
            item.tile_y = key.y;
            unsigned i = 0;
            while (i < count && out[i].priority <= item.priority) ++i;
            if (i == limit) break;
            if (count < limit) ++count;
            memmove(out+i+1, out+i, (count-i-1)*sizeof(*out));
            out[i] = item;
        }
    }
    xSemaphoreGive(s_lock);
    return count;
}

static bool s_vector_rescan;
static bool s_vector_scanning;
#if defined(ESP_PLATFORM)
static pk_tile_disk_cache_t *s_disk_cache; /* guarded by s_io_lock */
/* Deferred L2 persistence flags per RAM tile slot: tiles are installed into
 * RAM immediately for zero-latency display, then compressed & written to
 * .pk_tcache.bin in the background when the visible tile queue is empty. */
EXT_RAM_BSS_ATTR static uint8_t  s_l2_pending[PK_TILE_CACHE_SLOTS];
EXT_RAM_BSS_ATTR static uint32_t s_l2_pending_gen[PK_TILE_CACHE_SLOTS];
static volatile int              s_prefetch_busy;

static uint32_t disk_cache_utc_day(void)
{
    time_t now = time(NULL);
    return (now > 1700000000) ? (uint32_t)(now / 86400) : 0u;
}
#endif
static struct {
    int32_t left, top, right, bottom;
    uint8_t zoom;
    bool valid;
} s_viewport;
/* Seqlock counter for lock-free reads of s_viewport inside vector_request_cancelled()
 * so MVT rasterization on CPU 1 never contends on s_lock with pfd_task on CPU 0. */
static volatile uint32_t s_vp_seq;

/* 4-slot LRU inflated PBF cache protected by s_vec_decode_lock: covers all 4
 * z9/z12 parent tiles underlying a viewport simultaneously so overzoomed child
 * tiles hit RAM directly (read=0ms, inf=0ms) without repeating SQLite or tinfl. */
#define PBF_CACHE_SLOTS 4
typedef struct {
    bool     valid;
    size_t   pack_index;
    uint8_t  actual_z;
    uint32_t actual_x, actual_y;
    uint8_t *pbf;
    size_t   pbf_size;
    uint32_t seq;
} pbf_cache_t;
EXT_RAM_BSS_ATTR static pbf_cache_t s_pbf_cache[PBF_CACHE_SLOTS];
static uint32_t s_pbf_cache_tick;

static void pbf_cache_clear_locked(void)
{
    for (int i = 0; i < PBF_CACHE_SLOTS; i++) {
        free(s_pbf_cache[i].pbf);
        memset(&s_pbf_cache[i], 0, sizeof(s_pbf_cache[i]));
    }
}

static int pbf_cache_find(size_t pack_index, uint8_t z, uint32_t x, uint32_t y)
{
    for (int i = 0; i < PBF_CACHE_SLOTS; i++) {
        if (s_pbf_cache[i].valid && s_pbf_cache[i].pbf != NULL &&
            s_pbf_cache[i].pack_index == pack_index &&
            s_pbf_cache[i].actual_z == z &&
            s_pbf_cache[i].actual_x == x &&
            s_pbf_cache[i].actual_y == y) {
            return i;
        }
    }
    return -1;
}
#endif
static bool               s_sd_was_mounted;
/* 上一轮看到的 pk_sdcard_media_error()，「卡在位但读不出」的边沿判定用。
 * 两个 worker 共享，读改写走 claim_edge() 的 CAS。 */
static bool               s_sd_media_err_seen;

/* 去重表:记录已入队/正在处理、尚未有结果的瓦片,避免 map_page 每帧重复请求
 * 同一块缺失瓦片把队列灌满。 */
typedef struct { bool used; size_t pack_index; uint8_t z; uint32_t x, y; } inflight_t;
EXT_RAM_BSS_ATTR static inflight_t s_inflight[LOADER_INFLIGHT_MAX];

/* 任务上下文诊断：两个 worker 共用 s_lock 抢占 2s 日志时点；锁外打印。
 * 仅累计既有工作，不新增读盘/分配，不在 ISR 或逐像素路径计数。 */
typedef enum {
    DIAG_READ, DIAG_READ_BYTES, DIAG_IO, DIAG_DIR_OOM, DIAG_INPUT_OOM,
    DIAG_BUFFER_OOM, DIAG_PNG_OOM, DIAG_PNG_BAD, DIAG_JPEG_BAD,
    DIAG_SIZE_BAD, DIAG_INFLATE_OOM, DIAG_RENDER_OOM, DIAG_INFLATE_BAD, DIAG_COUNT
} loader_diag_event_t;
typedef struct {
    uint32_t events[DIAG_COUNT];
    uint32_t calls, ok, missing, transient, max_total_ms;
#if PK_MAP_STORE_VECTOR
    loader_req_t evict_req;
    size_t inflate_before, inflate_after;
#endif
    int64_t last_log_us;
    bool logged;
} loader_diag_t;
EXT_RAM_BSS_ATTR static loader_diag_t s_diag;

static void diag_add(loader_diag_event_t event, uint32_t amount)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_diag.events[event] += amount;
    xSemaphoreGive(s_lock);
}

/* 返回值同时供 host 证明跨 worker 限频。 */
static bool diagnostic_log_maybe(void)
{
    loader_diag_t d;
    pk_tile_cache_diag_t c;
    int64_t now = esp_timer_get_time();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_diag.calls == 0 || (s_diag.logged && now - s_diag.last_log_us < 2000000)) {
        xSemaphoreGive(s_lock);
        return false;
    }
    s_diag.logged = true;
    s_diag.last_log_us = now;
    d = s_diag;
#if PK_MAP_STORE_VECTOR
    pk_tile_key_t victim = s_cache.last_evicted;
    bool watermark = s_cache.last_evict_watermark;
    size_t evict_free = s_cache.last_evict_free;
    uint32_t wm_total = s_cache.watermark_evicts, alloc_retries = s_cache.alloc_retries;
#endif
    pk_tile_cache_diag(&s_cache, &c);
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "MAP_DIAG cumulative fetch=%lu ok=%lu missing=%lu transient=%lu "
                  "resident=%lu/%uKB neg=%lu temp=%lu retry=%lu mem_evict=%lu slot_evict=%lu "
                  "tile_read=%lu tile_bytes=%lu io=%lu dir_oom=%lu input_oom=%lu buffer_oom=%lu "
                  "png83=%lu png_bad=%lu jpeg_bad=%lu size_bad=%lu max_total=%lums",
             (unsigned long)d.calls, (unsigned long)d.ok, (unsigned long)d.missing,
             (unsigned long)d.transient, (unsigned long)c.tiles,
             (unsigned)(c.tiles * PK_TILE_BUF_BYTES / 1024),
             (unsigned long)c.missing, (unsigned long)c.temporary, (unsigned long)c.retry,
             (unsigned long)c.memory_evicts, (unsigned long)c.capacity_evicts,
             (unsigned long)d.events[DIAG_READ], (unsigned long)d.events[DIAG_READ_BYTES],
             (unsigned long)d.events[DIAG_IO], (unsigned long)d.events[DIAG_DIR_OOM],
             (unsigned long)d.events[DIAG_INPUT_OOM], (unsigned long)d.events[DIAG_BUFFER_OOM],
             (unsigned long)d.events[DIAG_PNG_OOM], (unsigned long)d.events[DIAG_PNG_BAD],
             (unsigned long)d.events[DIAG_JPEG_BAD], (unsigned long)d.events[DIAG_SIZE_BAD],
             (unsigned long)d.max_total_ms);
#if PK_MAP_STORE_VECTOR
    ESP_LOGI(TAG, "MAP_MEM watermark_evict=%u pixel_malloc_fail=%u last_evict=%s "
                  "new=%u/%u/%u victim=%u/%u/%u psram_before_evict=%u threshold=%u "
                  "psram_before_inflate=%u after_inflate=%u io_retry=%u gzip_oom=%u "
                  "inflate_oom=%u inflate_bad=%u pixels_oom=%u render_oom=%u",
             (unsigned)wm_total, (unsigned)alloc_retries,
             c.memory_evicts ? (watermark ? "watermark" : "malloc") : "none",
             d.evict_req.z, (unsigned)d.evict_req.x, (unsigned)d.evict_req.y,
             victim.z, (unsigned)victim.x, (unsigned)victim.y, (unsigned)evict_free,
             (unsigned)(PK_TILE_CACHE_PSRAM_FLOOR_BYTES + PK_TILE_BUF_BYTES),
             (unsigned)d.inflate_before, (unsigned)d.inflate_after, (unsigned)d.events[DIAG_IO],
             (unsigned)d.events[DIAG_INPUT_OOM], (unsigned)d.events[DIAG_INFLATE_OOM],
             (unsigned)d.events[DIAG_INFLATE_BAD], (unsigned)d.events[DIAG_BUFFER_OOM],
             (unsigned)d.events[DIAG_RENDER_OOM]);
#endif
    return true;
}

static bool key_eq(size_t pi, uint8_t z, uint32_t x, uint32_t y,
                   size_t pi2, uint8_t z2, uint32_t x2, uint32_t y2)
{
    return pi == pi2 && z == z2 && x == x2 && y == y2;
}

static bool inflight_mark(size_t pack_index, uint8_t z, uint32_t x, uint32_t y)
{
    int free_slot = -1;
    for (int i = 0; i < LOADER_INFLIGHT_MAX; i++) {
        if (!s_inflight[i].used) { if (free_slot < 0) free_slot = i; continue; }
        if (key_eq(s_inflight[i].pack_index, s_inflight[i].z, s_inflight[i].x, s_inflight[i].y,
                  pack_index, z, x, y))
            return false;   /* 已经在跑 */
    }
    if (free_slot < 0) return false;   /* 去重表满,静默丢弃这次请求 */
    s_inflight[free_slot] = (inflight_t){ .used = true, .pack_index = pack_index,
                                          .z = z, .x = x, .y = y };
    return true;
}

static void inflight_clear(size_t pack_index, uint8_t z, uint32_t x, uint32_t y)
{
    for (int i = 0; i < LOADER_INFLIGHT_MAX; i++) {
        if (s_inflight[i].used &&
            key_eq(s_inflight[i].pack_index, s_inflight[i].z, s_inflight[i].x, s_inflight[i].y,
                  pack_index, z, x, y)) {
            s_inflight[i].used = false;
            return;
        }
    }
}

/* ── 请求/路由/blit：渲染线程调用 ─────────────────────────────────── */

bool pk_tile_loader_route(uint8_t z, uint32_t x, uint32_t y, pk_map_route_result_t *out)
{
    pk_map_pack_meta_t meta[PK_MAP_STORE_MAX_PACKS];
    size_t count;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    count = s_store.count;
    for (size_t i = 0; i < count; i++) meta[i] = s_store.packs[i].meta;
    xSemaphoreGive(s_lock);

    if (count == 0) { memset(out, 0, sizeof(*out)); return false; }
    *out = pk_map_route_find(meta, count, z, x, y, /*min_zoom_floor=*/0);
#if PK_MAP_STORE_VECTOR
    /* Each cache entry is rendered for the requested XYZ. The worker resolves
     * the actual source pack and ancestor, then projects it before caching. */
    if (out->found) {
        out->pack_index = __atomic_load_n(&s_night, __ATOMIC_RELAXED);
        out->actual_z = z;
        out->actual_x = x;
        out->actual_y = y;
        out->scale = 1;
    }
#endif
    return out->found;
}

size_t pk_tile_loader_pack_count(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    size_t n = s_store.count;
    xSemaphoreGive(s_lock);
    return n;
}

bool pk_tile_loader_is_scanning(void)
{
#if PK_MAP_STORE_VECTOR
    return __atomic_load_n(&s_vector_scanning, __ATOMIC_ACQUIRE);
#else
    return false;
#endif
}

/* Aligned 32-bit halfword row copy: ESP32-P4 ROM memcpy falls back to a slow
 * byte-by-byte loop whenever dst and src have opposite 2-byte alignment
 * (odd dst_x0 — 50% of North-Up frames). This always issues 4-byte aligned
 * 32-bit loads & stores (8 pixels per unrolled loop). */
static inline void copy_row_u16(uint16_t *dst, const uint16_t *src, int n)
{
    if (n <= 0) return;
    if (((uintptr_t)dst & 2u) != 0) {
        *dst++ = *src++;
        n--;
        if (n <= 0) return;
    }
    if (((uintptr_t)src & 2u) == 0) {
        uint32_t *d32 = (uint32_t *)dst;
        const uint32_t *s32 = (const uint32_t *)src;
        int pairs = n >> 1;
        while (pairs >= 4) {
            d32[0] = s32[0];
            d32[1] = s32[1];
            d32[2] = s32[2];
            d32[3] = s32[3];
            d32 += 4;
            s32 += 4;
            pairs -= 4;
        }
        while (pairs-- > 0) *d32++ = *s32++;
        if (n & 1) *(uint16_t *)d32 = *(const uint16_t *)s32;
    } else if (n >= 2) {
        /* dst is 4-byte aligned, src is 2-byte aligned (odd u16 offset).
         * Assemble aligned 32-bit stores from consecutive aligned 32-bit loads. */
        uint32_t *d32 = (uint32_t *)dst;
        const uint32_t *s32 = (const uint32_t *)((uintptr_t)src & ~(uintptr_t)3u);
        uint32_t prev = *s32++;
        int pairs = n >> 1;
        while (pairs >= 4) {
            uint32_t v0 = s32[0], v1 = s32[1], v2 = s32[2], v3 = s32[3];
            d32[0] = (prev >> 16) | (v0 << 16);
            d32[1] = (v0   >> 16) | (v1 << 16);
            d32[2] = (v1   >> 16) | (v2 << 16);
            d32[3] = (v2   >> 16) | (v3 << 16);
            prev = v3;
            d32 += 4;
            s32 += 4;
            pairs -= 4;
        }
        while (pairs-- > 0) {
            uint32_t cur = *s32++;
            *d32++ = (prev >> 16) | (cur << 16);
            prev = cur;
        }
        if (n & 1) *(uint16_t *)d32 = (uint16_t)(prev >> 16);
    } else {
        *dst = *src;
    }
}

/* 快速瓦片 blit：
 *   - scale==1：先在循环外把 dst/src 矩形一次性裁剪到屏幕范围，走 32 位对齐
 *     批量行拷贝（避开 ESP32-P4 ROM memcpy 奇偏移回退逐字节拷贝）；
 *   - scale>1（overzoom / 祖先放大）：同样外置裁剪，用 >> shift 取代整数除法。 */
static void blit_tile_scaled(const uint16_t *src, uint32_t scale,
                             uint32_t crop_x0, uint32_t crop_y0, uint32_t crop,
                             uint16_t *fb, int dst_x0, int dst_y0)
{
    (void)crop;
    int dy0 = (dst_y0 < 0) ? -dst_y0 : 0;
    int dy1 = (dst_y0 + PK_TILE_PIXELS > PK_DISPLAY_H) ? (PK_DISPLAY_H - dst_y0) : PK_TILE_PIXELS;
    int dx0 = (dst_x0 < 0) ? -dst_x0 : 0;
    int dx1 = (dst_x0 + PK_TILE_PIXELS > PK_DISPLAY_W) ? (PK_DISPLAY_W - dst_x0) : PK_TILE_PIXELS;
    if (dy0 >= dy1 || dx0 >= dx1) return;

    if (scale <= 1u) {
        const int row_px = dx1 - dx0;
        const int px0 = dst_x0 + dx0;
        const uint32_t sx0 = crop_x0 + (uint32_t)dx0;
        for (int dy = dy0; dy < dy1; dy++) {
            const uint32_t sy = crop_y0 + (uint32_t)dy;
            copy_row_u16(&fb[(size_t)(dst_y0 + dy) * PK_DISPLAY_W + px0],
                         &src[(size_t)sy * PK_TILE_PIXELS + sx0],
                         row_px);
        }
        return;
    }

    uint32_t shift = 0;
    for (uint32_t s = scale; s > 1; s >>= 1) shift++;
    for (int dy = dy0; dy < dy1; dy++) {
        const uint32_t sy = crop_y0 + ((uint32_t)dy >> shift);
        const uint16_t *srow = &src[(size_t)sy * PK_TILE_PIXELS + crop_x0];
        uint16_t *drow = &fb[(size_t)(dst_y0 + dy) * PK_DISPLAY_W + dst_x0];
        for (int dx = dx0; dx < dx1; dx++) {
            drow[dx] = srow[(uint32_t)dx >> shift];
        }
    }
}

#if PK_MAP_STORE_VECTOR
bool pk_tile_loader_try_blit_direct(uint8_t z, uint32_t tx, uint32_t ty,
                                    uint16_t *fb, int dst_x0, int dst_y0,
                                    uint32_t now_ms, bool *out_negative)
{
    *out_negative = false;
    if (!s_lock) return false;
    const pk_tile_key_t key = {
        .pack_id = pk_tile_loader_is_night() ? 1u : 0u,
        .z = z, .x = tx, .y = ty,
    };
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool neg = false;
    const uint16_t *data = pk_tile_cache_get(&s_cache, key, now_ms, &neg);
    if (data == NULL) {
        xSemaphoreGive(s_lock);
        *out_negative = neg;
        return false;
    }
    blit_tile_scaled(data, 1u, 0u, 0u, PK_TILE_PIXELS, fb, dst_x0, dst_y0);
    xSemaphoreGive(s_lock);
    return true;
}
#endif

bool pk_tile_loader_try_blit(const pk_map_route_result_t *route,
                             uint32_t req_x, uint32_t req_y,
                             uint16_t *fb, int dst_x0, int dst_y0,
                             uint32_t now_ms, bool *out_negative)
{
    *out_negative = false;
    if (!route->found) return false;

    /* scale 上限钳到 256(2^8)：crop 尺寸最小 1 像素,再大只是更深的马赛克,
     * 不再有视觉意义,也避免整数除法出现 crop=0。 */
    uint32_t scale = route->scale;
    if (scale > PK_TILE_PIXELS) scale = PK_TILE_PIXELS;
    uint32_t crop = PK_TILE_PIXELS / scale;

    /* 请求瓦片在 actual（更粗 zoom）瓦片里的子格位置：actual 瓦片覆盖
     * scale×scale 个当前 zoom 的瓦片格，req_x/req_y 落在其中第几格由
     * `req - (actual << log2(scale))` 给出（route.scale==1 时该式恒为 0，
     * 与"精确命中、不裁剪"的语义一致）。 */
    uint32_t shift = 0;
    for (uint32_t s = scale; s > 1; s >>= 1) shift++;
    uint32_t local_x = req_x - (route->actual_x << shift);
    uint32_t local_y = req_y - (route->actual_y << shift);
    uint32_t crop_x0 = local_x * crop;
    uint32_t crop_y0 = local_y * crop;

    pk_tile_key_t key = {
        .pack_id = (uint32_t)route->pack_index,
        .z = route->actual_z, .x = route->actual_x, .y = route->actual_y,
    };

    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool neg = false;
    const uint16_t *data = pk_tile_cache_get(&s_cache, key, now_ms, &neg);
    if (data == NULL) {
        xSemaphoreGive(s_lock);
        *out_negative = neg;
        return false;
    }
    blit_tile_scaled(data, scale, crop_x0, crop_y0, crop, fb, dst_x0, dst_y0);
    xSemaphoreGive(s_lock);
    return true;
}

bool pk_tile_loader_lock_sample(uint8_t z, uint32_t tx, uint32_t ty, uint32_t now_ms,
                                const uint16_t **out_data, uint32_t *out_shift,
                                uint32_t *out_crop_x0, uint32_t *out_crop_y0,
                                bool *out_negative)
{
    *out_negative = false;
    pk_map_route_result_t route;
    if (!pk_tile_loader_route(z, tx, ty, &route)) return false;

    uint32_t scale = route.scale;
    if (scale > PK_TILE_PIXELS) scale = PK_TILE_PIXELS;
    uint32_t crop = PK_TILE_PIXELS / scale;
    uint32_t shift = 0;
    for (uint32_t s = scale; s > 1; s >>= 1) shift++;
    uint32_t local_x = tx - (route.actual_x << shift);
    uint32_t local_y = ty - (route.actual_y << shift);

    pk_tile_key_t key = {
        .pack_id = (uint32_t)route.pack_index,
        .z = route.actual_z, .x = route.actual_x, .y = route.actual_y,
    };

    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool neg = false;
    const uint16_t *data = pk_tile_cache_get(&s_cache, key, now_ms, &neg);
    if (data == NULL) {
        xSemaphoreGive(s_lock);
        /* C2（2026-10-01 调查 §8.2）：负缓存结果必须上抛——机头朝上分支旧实现
         * 拿到 neg 却丢弃、对所有采样失败重新 request，30s 缺失缓存与 2/5s
         * 退避在旋转模式下全部失效（每帧重灌请求队列）。对齐北朝上 try_blit
         * 的语义：neg=true 时调用方不再发起加载。 */
        *out_negative = neg;
        return false;
    }
    *out_data = data;
    *out_shift = shift;
    *out_crop_x0 = local_x * crop;
    *out_crop_y0 = local_y * crop;
    return true;   /* 锁仍持有,调用方用完必须调 pk_tile_loader_unlock_sample() */
}

void pk_tile_loader_unlock_sample(void)
{
    xSemaphoreGive(s_lock);
}

void pk_tile_loader_lock_grid(uint8_t z, int32_t tx0, int32_t ty0,
                              int gw, int gh, uint32_t now_ms,
                              pk_tile_grid_entry_t *grid)
{
    const int total = gw * gh;
    memset(grid, 0, (size_t)total * sizeof(*grid));
    const int32_t ntiles = (int32_t)1 << z;

#if PK_MAP_STORE_VECTOR
    const uint32_t theme = pk_tile_loader_is_night() ? 1u : 0u;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int gy = 0; gy < gh; gy++) {
        const int32_t ty = ty0 + gy;
        if (ty < 0 || ty >= ntiles) continue;
        for (int gx = 0; gx < gw; gx++) {
            const int32_t tx = tx0 + gx;
            if (tx < 0 || tx >= ntiles) continue;
            pk_tile_grid_entry_t *e = &grid[gy * gw + gx];
            pk_tile_key_t key = { .pack_id = theme, .z = z, .x = (uint32_t)tx, .y = (uint32_t)ty };
            bool neg = false;
            const uint16_t *data = pk_tile_cache_get(&s_cache, key, now_ms, &neg);
            if (data != NULL) {
                e->data = data;
                e->exact_hit = true;
                continue;
            }
            e->negative = neg;
            /* Ancestor fallback right inside the grid lock so zooming never
             * flashes blank while crisp vector tiles rasterize. */
            for (int k = 1; k <= 4 && k <= (int)z; k++) {
                const uint32_t scale = 1u << k;
                const uint32_t crop  = PK_TILE_PIXELS >> k;
                pk_tile_key_t akey = { .pack_id = theme, .z = (uint8_t)(z - k),
                                       .x = (uint32_t)tx >> k, .y = (uint32_t)ty >> k };
                bool aneg = false;
                const uint16_t *adata = pk_tile_cache_get(&s_cache, akey, now_ms, &aneg);
                if (adata != NULL) {
                    e->data    = adata;
                    e->shift   = (uint32_t)k;
                    e->crop_x0 = ((uint32_t)tx & (scale - 1u)) * crop;
                    e->crop_y0 = ((uint32_t)ty & (scale - 1u)) * crop;
                    break;
                }
            }
        }
    }
#else
    pk_map_pack_meta_t meta[PK_MAP_STORE_MAX_PACKS];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const size_t count = s_store.count;
    for (size_t i = 0; i < count; i++) meta[i] = s_store.packs[i].meta;
    if (count > 0) {
        for (int gy = 0; gy < gh; gy++) {
            const int32_t ty = ty0 + gy;
            if (ty < 0 || ty >= ntiles) continue;
            for (int gx = 0; gx < gw; gx++) {
                const int32_t tx = tx0 + gx;
                if (tx < 0 || tx >= ntiles) continue;
                pk_map_route_result_t route = pk_map_route_find(meta, count, z, (uint32_t)tx, (uint32_t)ty, 0);
                if (!route.found) continue;
                uint32_t scale = route.scale > PK_TILE_PIXELS ? PK_TILE_PIXELS : route.scale;
                uint32_t crop  = PK_TILE_PIXELS / scale;
                uint32_t shift = 0;
                for (uint32_t s = scale; s > 1; s >>= 1) shift++;
                pk_tile_key_t key = { .pack_id = (uint32_t)route.pack_index,
                                      .z = route.actual_z, .x = route.actual_x, .y = route.actual_y };
                bool neg = false;
                const uint16_t *data = pk_tile_cache_get(&s_cache, key, now_ms, &neg);
                pk_tile_grid_entry_t *e = &grid[gy * gw + gx];
                if (data != NULL) {
                    e->data      = data;
                    e->shift     = shift;
                    e->crop_x0   = ((uint32_t)tx - (route.actual_x << shift)) * crop;
                    e->crop_y0   = ((uint32_t)ty - (route.actual_y << shift)) * crop;
                    e->exact_hit = true;
                } else {
                    e->negative  = neg;
                }
            }
        }
    }
#endif
    /* s_lock stays held until pk_tile_loader_unlock_grid(). */
}

void pk_tile_loader_blit_grid_entry(const pk_tile_grid_entry_t *entry,
                                    uint16_t *fb, int dst_x0, int dst_y0)
{
    if (!entry || !entry->data) return;
    const uint32_t scale = 1u << entry->shift;
    blit_tile_scaled(entry->data, scale, entry->crop_x0, entry->crop_y0,
                     PK_TILE_PIXELS >> entry->shift, fb, dst_x0, dst_y0);
}

void pk_tile_loader_unlock_grid(void)
{
    xSemaphoreGive(s_lock);
}

bool pk_tile_loader_try_blit_ancestor(uint8_t z, uint32_t x, uint32_t y,
                                      uint16_t *fb, int dst_x0, int dst_y0,
                                      uint32_t now_ms, int max_levels_up)
{
#if PK_MAP_STORE_VECTOR
    /* Stretch an already-cached coarser vector tile as an instant placeholder
     * while the crisp target-zoom vector tile rasterizes in the background —
     * eliminates blank gray screens during zoom-in. */
    if (!s_lock) return false;
    const uint32_t theme = pk_tile_loader_is_night() ? 1u : 0u;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int k = 1; k <= max_levels_up && k <= (int)z; k++) {
        const uint32_t scale = 1u << k;
        if (scale > PK_TILE_PIXELS) break;
        const uint32_t crop = PK_TILE_PIXELS >> k;
        pk_tile_key_t key = { .pack_id = theme, .z = (uint8_t)(z - k),
                              .x = x >> k, .y = y >> k };
        bool neg = false;
        const uint16_t *data = pk_tile_cache_get(&s_cache, key, now_ms, &neg);
        if (data != NULL) {
            const uint32_t crop_x0 = (x & (scale - 1u)) * crop;
            const uint32_t crop_y0 = (y & (scale - 1u)) * crop;
            blit_tile_scaled(data, scale, crop_x0, crop_y0, crop, fb, dst_x0, dst_y0);
            xSemaphoreGive(s_lock);
            return true;
        }
    }
    xSemaphoreGive(s_lock);
#else
    for (int k = 1; k <= max_levels_up && k <= z; k++) {
        uint8_t  az = (uint8_t)(z - k);
        uint32_t ax = x >> k, ay = y >> k;

        pk_map_route_result_t route;
        if (!pk_tile_loader_route(az, ax, ay, &route)) continue;
        /* 只认精确命中的祖先：route 自己还在 overzoom 说明那一级也没数据，
           继续往上找更粗的，别在这里叠两层放大。 */
        if (route.scale != 1) continue;

        pk_tile_key_t key = { .pack_id = (uint32_t)route.pack_index,
                              .z = az, .x = ax, .y = ay };
        uint32_t scale = 1u << k;
        if (scale > PK_TILE_PIXELS) break;      /* 再往上子块不足 1 像素，没意义 */
        uint32_t crop = PK_TILE_PIXELS / scale;
        uint32_t crop_x0 = (x & (scale - 1)) * crop;
        uint32_t crop_y0 = (y & (scale - 1)) * crop;

        xSemaphoreTake(s_lock, portMAX_DELAY);
        bool neg = false;
        const uint16_t *data = pk_tile_cache_get(&s_cache, key, now_ms, &neg);
        if (data != NULL) {
            blit_tile_scaled(data, scale, crop_x0, crop_y0, crop, fb, dst_x0, dst_y0);
            xSemaphoreGive(s_lock);
            return true;
        }
        xSemaphoreGive(s_lock);
    }
#endif
    return false;
}

static void request_enqueue(const pk_map_route_result_t *route, bool to_front)
{
    if (!route->found || s_queue == NULL) return;

    const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    /* Never enqueue a tile already present in RAM cache or negative cache
     * (prevents parent-placeholder or duplicate re-fetch loops). */
    bool neg = false;
    pk_tile_key_t ckey = {
        .pack_id = (uint32_t)route->pack_index,
        .z = route->actual_z, .x = route->actual_x, .y = route->actual_y,
    };
    if (pk_tile_cache_get(&s_cache, ckey, now_ms, &neg) != NULL || neg) {
        xSemaphoreGive(s_lock);
        return;
    }
    bool need = inflight_mark(route->pack_index, route->actual_z, route->actual_x, route->actual_y);
    xSemaphoreGive(s_lock);
    if (!need) return;

    loader_req_t req = {
        .pack_index = route->pack_index, .z = route->actual_z,
        .x = route->actual_x, .y = route->actual_y,
        .view_gen = __atomic_load_n(&s_view_gen, __ATOMIC_RELAXED),
    };
    BaseType_t sent = to_front ? xQueueSendToFront(s_queue, &req, 0)
                               : xQueueSend(s_queue, &req, 0);
    if (sent != pdTRUE) {
        /* 队满：撤回去重标记，下一帧还会再试一次。 */
        xSemaphoreTake(s_lock, portMAX_DELAY);
        inflight_clear(req.pack_index, req.z, req.x, req.y);
        xSemaphoreGive(s_lock);
    }
}

void pk_tile_loader_request(const pk_map_route_result_t *route)
{
    request_enqueue(route, false);
}

void pk_tile_loader_request_front(const pk_map_route_result_t *route)
{
    request_enqueue(route, true);
}

bool pk_tile_loader_has_fast_tile(uint8_t z, uint32_t x, uint32_t y)
{
#if PK_MAP_STORE_VECTOR && defined(ESP_PLATFORM)
    if (!s_io_lock || !s_disk_cache || !pk_sdcard_is_mounted()) return false;
    bool hit = false;
    if (xSemaphoreTake(s_io_lock, 0) == pdTRUE) {
        if (s_disk_cache && pk_sdcard_is_mounted()) {
            const uint8_t theme = pk_tile_loader_is_night() ? 1u : 0u;
            hit = pk_tile_disk_cache_contains(s_disk_cache, theme, z, x, y,
                                              disk_cache_utc_day());
        }
        xSemaphoreGive(s_io_lock);
    }
    return hit;
#else
    (void)z; (void)x; (void)y;
    return false;
#endif
}

void pk_tile_loader_bump_view(void)
{
    __atomic_add_fetch(&s_view_gen, 1, __ATOMIC_RELAXED);
}

#if PK_MAP_STORE_VECTOR
bool pk_tile_loader_is_night(void)
{
    return __atomic_load_n(&s_night, __ATOMIC_RELAXED);
}

void pk_tile_loader_set_viewport(uint8_t zoom, int32_t left, int32_t top,
                                  int32_t right, int32_t bottom)
{
    /* Lock-free seqlock writer (single-caller pfd_task): avoids contending on
     * s_lock every frame while vector_request_cancelled() polls lock-free. */
    __atomic_add_fetch(&s_vp_seq, 1u, __ATOMIC_RELEASE);
    s_viewport.zoom = zoom;
    s_viewport.left = left;
    s_viewport.top = top;
    s_viewport.right = right;
    s_viewport.bottom = bottom;
    s_viewport.valid = true;
    __atomic_add_fetch(&s_vp_seq, 1u, __ATOMIC_RELEASE);
}

void pk_tile_loader_set_night(bool night)
{
    if (__atomic_exchange_n(&s_night, night, __ATOMIC_RELAXED) != night)
        pk_tile_loader_bump_view();
}
#endif

/* ── loader 任务：唯一碰 SD 卡的地方 ──────────────────────────────── */

/* 前 N 张瓦片打 INFO 级分段耗时(find/read/decode),之后降 DEBUG——
 * 优化对比要数据不要体感,又不能让稳态刷屏。 */
#if !PK_MAP_STORE_VECTOR
static volatile uint32_t s_timing_logged;
#define TIMING_LOG_FIRST_N 20

/* 把所有打了 io_error 的包句柄重开一遍，返回是否至少有一个包出过 I/O 故障。
 * 必须在持 s_io_lock 时调用（要碰 FILE*，与 sd_close_files_cb 互斥）。
 *
 * 为什么要整包重开而不是重试一次读：FatFs 的 FIL 在 disk_read 失败后把
 * fp->err 钉死，同一个句柄再读多少次都直接返回错误，不会真去碰卡。
 * 卡已经拔掉时 fopen 会失败，io_error 保持置位，下一轮插卡重扫会整体重来。 */
static bool reopen_faulted_packs(size_t pack_count)
{
    if (!pk_sdcard_is_mounted()) return false;
    bool any = false;
    for (size_t i = 0; i < pack_count && i < PK_MAP_STORE_MAX_PACKS; i++) {
        pk_map_pack_t *p = &s_store.packs[i];
        if (!p->pm.io_error) continue;
        any = true;
        bool ok = pk_pmtiles_reopen_file(&p->pm, p->path);
        ESP_LOGW(TAG, "包 %s 读盘出错（FatFs 句柄已钉死），重开句柄：%s",
                 p->path, ok ? "成功" : "失败");
    }
    return any;
}

#endif

/* fetch_and_decode 的三态结果。为什么不能只用 bool（2026-08-02 真机自检）：
 * 老代码"失败即 put_negative"，把「这块瓦片确实不存在」和「这次内存/IO 不
 * 凑手」混为一谈。PSRAM 被吃穿时后者成片出现，负缓存 30 s TTL 把整屏钉成
 * 占位网格，且负缓存条目还会把正常瓦片从 LRU 里挤掉——一次瞬时抖动放大成
 * 半分钟的全屏缺图。瞬时失败必须原样退回，让下一帧重试。 */
typedef enum {
    FETCH_OK = 0,
    FETCH_MISSING,      /* 数据本身不存在/不可用 → 该进负缓存 */
    FETCH_TRANSIENT,    /* 内存不足、SD 读失败等 → 不进负缓存，下一帧重试 */
} fetch_result_t;

/* C1（2026-10-01 调查 §8.2）：资源/解码类瞬时失败的短退避标记。
 *
 * 旧实现里输入 malloc 失败 / 输出缓冲 acquire 失败 / PNG 解码 OOM(83) /
 * JPEG 解码失败这几条路径只 return TRANSIENT：inflight 清掉后下一帧立刻
 * 重发请求，每次都是完整的"目录查找 + SD 全读 + 解码"白做——SD 并发过载
 * 时正是在给自己火上浇油。
 *
 * 资源失败使用独立计数，和 SD 失败共用槽位及 2/5s 临时负缓存。
 * 不得累计到 sd_fail_count：首次 SD 失败必须仍能重开 FatFs 粘滞句柄。
 * 资源失败一次即插，持续≥5次升级为5s；成功 put 同时清两类计数。 */
#if !PK_MAP_STORE_VECTOR
static void mark_transient_backoff(size_t pack_index, uint8_t z, uint32_t x, uint32_t y)
{
    pk_tile_key_t key = { .pack_id = (uint32_t)pack_index, .z = z, .x = x, .y = y };
    uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    pk_tile_cache_bump_resource_fail(&s_cache, key, now_ms);
    pk_tile_cache_put_temp_negative(&s_cache, key, now_ms);
    xSemaphoreGive(s_lock);
}

static fetch_result_t fetch_and_decode_inner(size_t pack_index, uint8_t z, uint32_t x, uint32_t y)
{
    int64_t t0 = esp_timer_get_time();
    pk_map_pack_t *pack;
    pk_pmtiles_tile_loc_t loc;
    pk_map_route_result_t route_unused;

    /* 这里直接按 (pack_index,z,x,y) 找目录项，而不是重新走
     * pk_map_store_get_tile(z,x,y=请求坐标)——那个签名找的是"请求 zoom"的
     * 瓦片并自己做 overzoom 路由；我们已经知道要的就是 actual 瓦片本身
     * （z/x/y 在这里就是 actual_z/actual_x/actual_y），所以直接对选中的包
     * 调 pk_pmtiles_find_tile。 */
    /* io_lock 覆盖 find→fread 全程：中途放锁会给 sd_close_files_cb 一个把
     * FILE* 关掉的窗口，回来 fread 就是已关句柄。渲染线程不等这把锁，长持无害。 */
    xSemaphoreTake(s_io_lock, portMAX_DELAY);
    if (!pk_sdcard_is_mounted()) {
        xSemaphoreGive(s_io_lock);
        return FETCH_TRANSIENT;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    size_t pack_count = s_store.count;
    bool idx_ok = pack_index < pack_count;
    pack = idx_ok ? &s_store.packs[pack_index] : NULL;
    xSemaphoreGive(s_lock);          /* meta 校验完立刻放,I/O 只握 io_lock */
    (void)route_unused;

    /* C3（2026-10-01 调查 §8.2）：三态查找。"目录里确实没有"才允许进 MISSING；
     * 目录自身分配失败（RESOURCE_ERROR）是内存紧张，按瞬时失败走 C1 短退避，
     * 绝不进 30s 负缓存——旧 bool API 把两类混在一起，PSRAM 吃紧时整片区域
     * 被误钉"确认缺失"半分钟，还叠加 C2 让旋转模式反复重查。 */
    bool dir_oom = false;
    pk_pmtiles_find_status_t st = idx_ok
        ? pk_pmtiles_find_tile_status(&pack->pm, z, x, y, &loc)
        : PK_PMTILES_FIND_NOT_FOUND;
    bool found = (st == PK_PMTILES_FIND_FOUND);
    if (st == PK_PMTILES_FIND_RESOURCE_ERROR) dir_oom = true;
    if (!found) {
        /* 路由只看包的 bounds/zoom 矩形范围，命中的包不一定真有这块瓦片：
         * 边界那一列瓦片"贴着"包边界时会被判为覆盖，而出包渲染的是严格落在
         * bounds 内的瓦片，于是那一列就是洞（2026-08-01 实测：z9 x=415
         * 整列空白——该列右边缘正好压在珠三角试点包的西边界 112.5°E 上）。
         *
         * 这种"声称覆盖、实际没有"的洞，降级到其它同样覆盖该瓦片的包去找，
         * 通常就落回全球底图包。缓存 key 仍用路由选中的 pack_index（渲染线程
         * 按同一套路由算 key），只是数据来源换了一个包，两边保持一致。 */
        for (size_t i = 0; i < pack_count && !found; i++) {
            if (i == pack_index) continue;
            xSemaphoreTake(s_lock, portMAX_DELAY);
            pk_map_pack_t *alt = (i < s_store.count) ? &s_store.packs[i] : NULL;
            bool z_ok = alt && z >= alt->meta.min_zoom && z <= alt->meta.max_zoom;
            xSemaphoreGive(s_lock);
            if (!z_ok) continue;
            st = pk_pmtiles_find_tile_status(&alt->pm, z, x, y, &loc);
            if (st == PK_PMTILES_FIND_FOUND) {
                pack = alt;
                found = true;
            } else if (st == PK_PMTILES_FIND_RESOURCE_ERROR) {
                dir_oom = true;   /* 别的包目录 OOM 也记下：全都未命中时按资源错退避 */
            }
        }
    }
    if (!found) {
        /* 先分清"目录里确实没有"和"目录压根读不出来"。后者会被 io_error 标
         * 出来：FatFs 一次 disk_read 失败就把句柄钉死，之后整个包每次读都失败
         * ——这时候把整片区域记成"确认缺失"是彻头彻尾的误判（2026-08-02 实测：
         * 一次 sdmmc 0x106 之后，剩下 120 s 里该包一张瓦片都没能读出来）。 */
        bool io_fault = reopen_faulted_packs(pack_count);
        xSemaphoreGive(s_io_lock);
        if (io_fault) { diag_add(DIAG_IO, 1); return FETCH_TRANSIENT; }
        if (dir_oom) {
            diag_add(DIAG_DIR_OOM, 1);
            /* C3：目录分配失败 ≠ 瓦片不存在。短退避（C1 同款标记）后重试，
             * 不进 30s 负缓存。 */
            ESP_LOGW(TAG, "瓦片 z%u(%u,%u) 目录内存不足（resource error），短退避",
                     z, x, y);
            mark_transient_backoff(pack_index, z, x, y);
            return FETCH_TRANSIENT;
        }
        /* 这条曾经是整条链路上唯一一个「静默失败」：目录没命中就直接进负缓存，
         * 屏上表现为网格占位，但串口里一个字都没有——排查时分不清瓦片到底是
         * 「没请求」「读失败」还是「解码失败」，三者修法完全不同。补一条 W。 */
        ESP_LOGW(TAG, "瓦片 z%u(%u,%u) 所有包目录均未命中（稀疏空洞），pack=%u/%u",
                 z, x, y, (unsigned)pack_index, (unsigned)pack_count);
        return FETCH_MISSING;
    }
    if (loc.length == 0 || loc.length > LOADER_PNG_MAX_BYTES) {
        diag_add(DIAG_SIZE_BAD, 1);
        xSemaphoreGive(s_io_lock);
        ESP_LOGW(TAG, "tile z%u(%u,%u) 长度异常 %u,当失败处理", z, x, y,
                (unsigned)loc.length);
        return FETCH_MISSING;
    }

    uint8_t *png = heap_caps_malloc(loc.length, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (png == NULL) {
        diag_add(DIAG_INPUT_OOM, 1);
        xSemaphoreGive(s_io_lock);
        ESP_LOGW(TAG, "png scratch alloc 失败 (%u B)", (unsigned)loc.length);
        mark_transient_backoff(pack_index, z, x, y);   /* C1：短退避，防每帧重查重读 */
        return FETCH_TRANSIENT;
    }

    int64_t t_find = esp_timer_get_time();
    diag_add(DIAG_READ, 1);
    bool ok = pack->pm.read(pack->pm.read_ctx,
                            pack->pm.header.tile_data_offset + loc.offset,
                            png, loc.length) == 0;
    xSemaphoreGive(s_io_lock);
    int64_t t_read = esp_timer_get_time();
    if (ok) diag_add(DIAG_READ_BYTES, loc.length);
    if (!ok) {
        diag_add(DIAG_IO, 1);
        free(png);
        /* SD 读取失败（0x106 在当前 SDK 为 ESP_ERR_NOT_SUPPORTED，不能据此判超时/内存不足）：瞬时错误，不是"瓦片不存在"。
         *
         * 退避（2026-08-04）：历史抓包发现读取失败后密集重试——
         * 旧逻辑每次失败都 reopen（reopen 本身要读 FAT 表，火上浇油），且
         * TRANSIENT 不进负缓存、每帧重试 → "失败-重开-再失败"死循环刷屏。
         * 现在改为：
         *   - 只在首次失败 reopen（清 FatFs 粘滞），后续退避期间不重复 reopen；
         *   - 计数到阈值(3)插临时负缓存：这段时间内 map_page 走 ancestor blit
         *     （糊但不空白）、不再 request → 不再抢 SD，给卡喘息；
         *   - 持续失败(≥5)升级到长 TTL。read 成功后 reset 清零（见 FETCH_OK 路径）。
         * 仍 return TRANSIENT：临时负缓存 ≠ "确认缺失"，只是"这段时间别再 request"。*/
        pk_tile_key_t fkey = { .pack_id = (uint32_t)pack_index, .z = z, .x = x, .y = y };
        uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
        uint8_t fails;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        fails = pk_tile_cache_bump_sd_fail(&s_cache, fkey, now_ms);
        if (fails >= PK_TILE_CACHE_SD_FAIL_BACKOFF) {
            pk_tile_cache_put_temp_negative(&s_cache, fkey, now_ms);
        }
        xSemaphoreGive(s_lock);

        /* reopen 与 cache 操作用不同的锁，不能嵌套（锁序约定 io→s）。
         * 首次失败才 reopen：清 FatFs 粘滞；后续退避期不重复——reopen 要读
         * SD（FAT 表），过载期反复重开只会加剧争抢。 */
        if (fails == 1) {
            xSemaphoreTake(s_io_lock, portMAX_DELAY);
            pack->pm.io_error = true;
            reopen_faulted_packs(pack_count);
            xSemaphoreGive(s_io_lock);
        }

        if (fails >= PK_TILE_CACHE_SD_FAIL_BACKOFF) {
            ESP_LOGW(TAG, "读瓦片 z%u(%u,%u) 失败（第 %u 次，退避 %lus）",
                     z, x, y, fails,
                     (unsigned long)(fails >= 5 ? PK_TILE_CACHE_TEMP_NEG_LONG_TTL_MS
                                                : PK_TILE_CACHE_TEMP_NEG_TTL_MS) / 1000);
        } else {
            ESP_LOGW(TAG, "读瓦片 z%u(%u,%u) 失败（第 %u 次）", z, x, y, fails);
        }
        return FETCH_TRANSIENT;
    }

    /* decode 分发：按 PMTiles header 的 tile_type 决定走硬件 JPEG 还是
     * lodepng。两种包能在同一张 SD 卡上共存（迁移期安全）。解码产物都
     * 是 RGB565 swapped，写入同一个瓦片缓存槽，下游 blit 路径无感知。 */
    uint8_t tile_type = pack->pm.header.tile_type;

    /* acquire 会在 PSRAM 触及水位线时先淘汰最久未用的瓦片——缓存自己把
     * 内存让出来，而不是把内存耗光再让别人失败。持锁调用是它的契约。
     * 提到 decode 之前：两条路径都要这个 buf，提前 acquire 避免解码成功
     * 却没槽可放。 */
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint16_t *buf = pk_tile_cache_acquire_buffer(&s_cache);
    xSemaphoreGive(s_lock);
    if (buf == NULL) {
        diag_add(DIAG_BUFFER_OOM, 1);
        free(png);
        mark_transient_backoff(pack_index, z, x, y);   /* C1：SD 已全读，短退避防每帧重读 */
        return FETCH_TRANSIENT;
    }

    if (tile_type == PK_PMTILES_TYPE_JPEG) {
        /* 硬件 JPEG 解码：JPEG 字节 → RGB565 swapped（pk_jpeg_dec 内部做
         * RGB888→RGB565 转换）。png 这个变量名是历史遗留（原 PNG 路径），
         * 这里装的是 JPEG 压缩数据，语义不变。 */
        if (!pk_jpeg_decode_tile(png, loc.length, buf)) {
            diag_add(DIAG_JPEG_BAD, 1);
            free(png);
            free(buf);
            ESP_LOGW(TAG, "JPEG 解码失败 z%u(%u,%u) len=%u", z, x, y, (unsigned)loc.length);
            mark_transient_backoff(pack_index, z, x, y);   /* C1 */
            return FETCH_TRANSIENT;
        }
        free(png);
    } else {
        /* PNG 路径：lodepng 软解 → RGBA32 → RGB565。原逻辑不动。 */
        unsigned char *rgba = NULL;
        unsigned pw = 0, ph = 0;
        unsigned err = lodepng_decode32(&rgba, &pw, &ph, png, loc.length);
        free(png);
        if (err != 0 || rgba == NULL) {
            diag_add(err == LODEPNG_ERR_OUT_OF_MEMORY ? DIAG_PNG_OOM : DIAG_PNG_BAD, 1);
            ESP_LOGW(TAG, "PNG 解码失败 z%u(%u,%u): lodepng err=%u", z, x, y, err);
            free(rgba);
            free(buf);
            /* lodepng 的 83 = "memory allocation failed"（它自己的错误码表）。
             * 这条是内存紧张的信号，不是 PNG 坏了，绝不能记成"确认缺失"。 */
            if (err == LODEPNG_ERR_OUT_OF_MEMORY) {
                mark_transient_backoff(pack_index, z, x, y);   /* C1 */
                return FETCH_TRANSIENT;
            }
            return FETCH_MISSING;
        }
        if (pw != PK_TILE_PIXELS || ph != PK_TILE_PIXELS) {
            diag_add(DIAG_SIZE_BAD, 1);
            ESP_LOGW(TAG, "瓦片尺寸异常 z%u(%u,%u): %ux%u（期望 %dx%d）",
                    z, x, y, pw, ph, PK_TILE_PIXELS, PK_TILE_PIXELS);
            free(rgba);
            free(buf);
            return FETCH_MISSING;
        }
        for (int i = 0; i < PK_TILE_BUF_PIXELS; i++) {
            const unsigned char *p = &rgba[(size_t)i * 4];
            buf[i] = pk_rgb565(p[0], p[1], p[2]);
        }
        free(rgba);
    }

    pk_tile_key_t key = { .pack_id = (uint32_t)pack_index, .z = z, .x = x, .y = y };
    xSemaphoreTake(s_lock, portMAX_DELAY);
    pk_tile_cache_put(&s_cache, key, buf);
    xSemaphoreGive(s_lock);

    int64_t t_done = esp_timer_get_time();
    uint32_t n = s_timing_logged++;
    if (n < TIMING_LOG_FIRST_N) {
        ESP_LOGI(TAG, "tile z%u(%u,%u) %uB: find=%dms read=%dms decode=%dms total=%dms",
                 z, x, y, (unsigned)loc.length,
                 (int)((t_find - t0) / 1000), (int)((t_read - t_find) / 1000),
                 (int)((t_done - t_read) / 1000), (int)((t_done - t0) / 1000));
    } else {
        ESP_LOGD(TAG, "tile z%u(%u,%u) total=%dms", z, x, y, (int)((t_done - t0) / 1000));
    }
    return FETCH_OK;
}

#else
static bool vector_request_cancelled_lockfree(const loader_req_t *req)
{
    if (req->view_gen != __atomic_load_n(&s_view_gen, __ATOMIC_RELAXED) ||
        (req->pack_index != 0) != pk_tile_loader_is_night() ||
        !pk_sdcard_is_mounted()) {
        return true;
    }
    /* Read s_viewport via seqlock without taking s_lock (eliminates mutex
     * contention between CPU 1 MVT rasterizer and CPU 0 pfd_task). */
    for (int tries = 0; tries < 4; ++tries) {
        uint32_t seq0 = __atomic_load_n(&s_vp_seq, __ATOMIC_ACQUIRE);
        if (seq0 & 1u) continue;
        bool valid = s_viewport.valid;
        uint8_t zoom = s_viewport.zoom;
        int32_t left = s_viewport.left, top = s_viewport.top;
        int32_t right = s_viewport.right, bottom = s_viewport.bottom;
        uint32_t seq1 = __atomic_load_n(&s_vp_seq, __ATOMIC_ACQUIRE);
        if (seq0 == seq1) {
            if (!valid) return false;
            if (req->z == zoom) {
                return (int32_t)req->x < left || (int32_t)req->x > right ||
                       (int32_t)req->y < top  || (int32_t)req->y > bottom;
            }
            /* Allow 1..2 level coarser parent placeholder tiles covering the viewport. */
            if (req->z < zoom && (zoom - req->z) <= 2u) {
                unsigned shift = zoom - req->z;
                int32_t pleft   = left   >> shift;
                int32_t pright  = right  >> shift;
                int32_t ptop    = top    >> shift;
                int32_t pbottom = bottom >> shift;
                return (int32_t)req->x < pleft || (int32_t)req->x > pright ||
                       (int32_t)req->y < ptop  || (int32_t)req->y > pbottom;
            }
            return true;
        }
    }
    return false;
}

static bool vector_request_cancelled_locked(const loader_req_t *req)
{
    return vector_request_cancelled_lockfree(req);
}

typedef struct {
    const loader_req_t *req;
    int64_t             last_yield_us;
    bool                allow_yield;
} vector_cancel_ctx_t;

static bool vector_request_cancelled(void *context)
{
    vector_cancel_ctx_t *vctx = (vector_cancel_ctx_t *)context;
    if (vctx->allow_yield) {
        const int64_t now_us = esp_timer_get_time();
        if (now_us - vctx->last_yield_us >= 150000) {
            /* Yield 10 ms every 150 ms during CPU-heavy MVT decode/raster so
             * IDLE1 always feeds the V5 Task WDT (CONFIG_ESP_TASK_WDT_PANIC=y). */
            vTaskDelay(pdMS_TO_TICKS(10));
            vctx->last_yield_us = esp_timer_get_time();
        }
    }
    return vector_request_cancelled_lockfree(vctx->req);
}

static volatile uint32_t s_vec_timing_logged;

static fetch_result_t fetch_vector(loader_req_t *req)
{
    const int64_t t0 = esp_timer_get_time();
    const uint8_t *blob;
    size_t size;
    pk_map_route_result_t source;
    uint8_t *gzip = NULL;
    vector_cancel_ctx_t vctx = {
        .req = req,
        .last_yield_us = t0,
        .allow_yield = false,
    };

    xSemaphoreTake(s_io_lock, portMAX_DELAY);
    if (vector_request_cancelled(&vctx)) {
        xSemaphoreGive(s_io_lock);
        return FETCH_TRANSIENT;
    }
#if defined(ESP_PLATFORM)
    /* L2 persistent SD disk cache fast path (~10-20 ms vs ~800-1500 ms MVT):
     * O(1) RAM index check costs 0 SD I/O on miss. On hit, decodes lossless
     * RGB565-swapped pixels + labels directly without touching SQLite/MVT. */
    const uint8_t theme = (req->pack_index != 0) ? 1u : 0u;
    const uint32_t now_day = disk_cache_utc_day();
    if (s_disk_cache &&
        pk_tile_disk_cache_contains(s_disk_cache, theme, req->z, req->x, req->y, now_day)) {
        xSemaphoreTake(s_lock, portMAX_DELAY); /* lock order io -> s */
        /* L2 disk decode only needs ~60 KiB temp RLE buffer (no 1.1 MiB MVT Work),
         * so a 512 KiB floor lets all 12 visible tiles stay resident even during boot. */
        uint16_t *dc_px = pk_tile_cache_acquire_buffer_floor(&s_cache, 512u * 1024u);
        if (!dc_px) s_diag.events[DIAG_BUFFER_OOM]++;
        xSemaphoreGive(s_lock);
        if (dc_px) {
            pk_mvt_labels_t dc_labels = {0};
            bool dc_hit = pk_tile_disk_cache_get(s_disk_cache, theme, req->z,
                                                 req->x, req->y, now_day,
                                                 dc_px, &dc_labels);
            xSemaphoreGive(s_io_lock);
            if (dc_hit) {
                xSemaphoreTake(s_lock, portMAX_DELAY);
                if (!vector_request_cancelled_locked(req)) {
                    pk_tile_key_t key = {.pack_id = req->pack_index, .z = req->z,
                                         .x = req->x, .y = req->y};
                    pk_tile_cache_put(&s_cache, key, dc_px);
                    __atomic_fetch_add(&s_tile_commit_gen, 1u, __ATOMIC_RELEASE);
                    for (unsigned i = 0; i < PK_TILE_CACHE_SLOTS; ++i) {
                        if (s_cache.slots[i].data != dc_px) continue;
                        s_label_tiles[i].key = key;
                        s_label_tiles[i].generation = s_cache.slots[i].generation;
                        s_label_tiles[i].labels = dc_labels;
                        break;
                    }
                    xSemaphoreGive(s_lock);
                    ESP_LOGD(TAG, "VEC_L2_HIT z%u(%u,%u) t=%u tot=%dms",
                             req->z, (unsigned)req->x, (unsigned)req->y, theme,
                             (int)((esp_timer_get_time() - t0) / 1000));
                    return FETCH_OK;
                }
                xSemaphoreGive(s_lock);
                free(dc_px);
                return FETCH_TRANSIENT;
            }
            free(dc_px);
            /* Corrupt/expired L2 file was unlinked: re-take s_io_lock for live MVT. */
            xSemaphoreTake(s_io_lock, portMAX_DELAY);
            if (vector_request_cancelled(&vctx)) {
                xSemaphoreGive(s_io_lock);
                return FETCH_TRANSIENT;
            }
        }
    }
#endif
    /* Fast RAM PBF-cache prediction: if the highest-priority source tile for
     * this coordinate is already inflated in s_pbf_cache, skip SQLite SD read
     * completely (read=0ms, inf=0ms, zero s_io_lock hold!). */
    bool skipped_sql = false;
    pk_map_vector_result_t read = PK_MAP_VECTOR_ABSENT;
    if (pk_map_store_predict_vector(&s_store, req->z, req->x, req->y, 0, &source) &&
        pbf_cache_find(source.pack_index, source.actual_z, source.actual_x, source.actual_y) >= 0) {
        read = PK_MAP_VECTOR_OK;
        skipped_sql = true;
    } else {
        read = pk_map_store_read_vector(
            &s_store, req->z, req->x, req->y, 0, &blob, &size, &source);
        if (read == PK_MAP_VECTOR_OK) {
            if (pbf_cache_find(source.pack_index, source.actual_z, source.actual_x, source.actual_y) < 0) {
                gzip = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
                if (gzip) memcpy(gzip, blob, size);
            }
        }
    }
    xSemaphoreGive(s_io_lock);
    const int64_t t_read = esp_timer_get_time();
    if (read == PK_MAP_VECTOR_ABSENT) return FETCH_MISSING;
    if (read != PK_MAP_VECTOR_OK) {
        diag_add(DIAG_IO, 1);
        return FETCH_TRANSIENT;
    }

    if (s_vec_decode_lock) xSemaphoreTake(s_vec_decode_lock, portMAX_DELAY);
    const int64_t t_lock = esp_timer_get_time();

    int cache_slot = pbf_cache_find(source.pack_index, source.actual_z, source.actual_x, source.actual_y);
    bool pbf_hit = (cache_slot >= 0);
    if (!pbf_hit && skipped_sql) {
        /* Rare race: PBF slot was evicted between hint check and s_vec_decode_lock.
         * Release decode lock, fetch from SQLite cleanly, and retry next pass. */
        if (s_vec_decode_lock) xSemaphoreGive(s_vec_decode_lock);
        return FETCH_TRANSIENT;
    }
    uint8_t *pbf = NULL;
    size_t pbf_size = 0;
    size_t before = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    size_t after  = before;

    if (pbf_hit) {
        free(gzip);
        gzip = NULL;
        s_pbf_cache[cache_slot].seq = ++s_pbf_cache_tick;
        pbf = s_pbf_cache[cache_slot].pbf;
        pbf_size = s_pbf_cache[cache_slot].pbf_size;
    } else {
        if (!gzip) {
            /* Cache was evicted between hint check and lock: retry cleanly. */
            if (s_vec_decode_lock) xSemaphoreGive(s_vec_decode_lock);
            diag_add(DIAG_INPUT_OOM, 1);
            return FETCH_TRANSIENT;
        }
        diag_add(DIAG_READ, 1);
        diag_add(DIAG_READ_BYTES, size);
        /* Pick empty or LRU slot to free before inflating if PSRAM is tight. */
        int victim = 0;
        for (int i = 0; i < PBF_CACHE_SLOTS; i++) {
            if (!s_pbf_cache[i].valid) { victim = i; break; }
            if (s_pbf_cache[i].seq < s_pbf_cache[victim].seq) victim = i;
        }
        if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) < 1024u * 1024u) {
            pbf_cache_clear_locked();
            victim = 0;
        } else if (s_pbf_cache[victim].valid) {
            free(s_pbf_cache[victim].pbf);
            memset(&s_pbf_cache[victim], 0, sizeof(s_pbf_cache[victim]));
        }
        before = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
        pk_mbtiles_result_t inflated = pk_mbtiles_inflate(gzip, size, &pbf, &pbf_size);
        after = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
        free(gzip);
        gzip = NULL;
        if (inflated != PK_MBTILES_FOUND) {
            vTaskDelay(pdMS_TO_TICKS(2));
            if (s_vec_decode_lock) xSemaphoreGive(s_vec_decode_lock);
            diag_add(inflated == PK_MBTILES_INVALID_TILE ? DIAG_INFLATE_BAD : DIAG_INFLATE_OOM, 1);
            return inflated == PK_MBTILES_INVALID_TILE ? FETCH_MISSING : FETCH_TRANSIENT;
        }
        if (after > 896u * 1024u) {
            s_pbf_cache[victim] = (pbf_cache_t){
                .valid = true, .pack_index = source.pack_index,
                .actual_z = source.actual_z, .actual_x = source.actual_x,
                .actual_y = source.actual_y, .pbf = pbf, .pbf_size = pbf_size,
                .seq = ++s_pbf_cache_tick,
            };
            cache_slot = victim;
        }
    }
    const int64_t t_inf = esp_timer_get_time();

    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint32_t evicts = s_cache.memory_evicts;
    uint16_t *pixels = pk_tile_cache_acquire_buffer(&s_cache);
    if (s_cache.memory_evicts != evicts) {
        s_diag.evict_req = *req;
        s_diag.inflate_before = before;
        s_diag.inflate_after = after;
    }
    if (!pixels) s_diag.events[DIAG_BUFFER_OOM]++;
    xSemaphoreGive(s_lock);
    if (!pixels) {
        if (cache_slot < 0) free(pbf);
        else pbf_cache_clear_locked();
        vTaskDelay(pdMS_TO_TICKS(2));
        if (s_vec_decode_lock) xSemaphoreGive(s_vec_decode_lock);
        return FETCH_TRANSIENT;
    }

    vctx.allow_yield = true;
    vctx.last_yield_us = esp_timer_get_time();
    pk_mvt_result_t rendered = pk_mvt_render(pbf, pbf_size, req->z, req->x, req->y,
                                             source.actual_z, source.actual_x, source.actual_y,
                                             req->pack_index != 0, pixels,
                                             vector_request_cancelled, &vctx);
    const int64_t t_mvt = esp_timer_get_time();
    if (rendered == PK_MVT_NO_MEMORY) {
        diag_add(DIAG_RENDER_OOM, 1);
        /* Immediately drop cached PBFs and evict 1 LRU tile so the next retry
         * gets plenty of free PSRAM instead of looping on render_oom. */
        if (cache_slot < 0) free(pbf);
        pbf_cache_clear_locked();
        cache_slot = 0; /* already freed above */
        xSemaphoreTake(s_lock, portMAX_DELAY);
        pk_tile_cache_evict_lru(&s_cache);
        xSemaphoreGive(s_lock);
    }
    pk_mvt_labels_t labels = {0};
    if (rendered == PK_MVT_OK)
        pk_mvt_labels_extract(pbf, pbf_size, req->z, source.actual_z, req->x, req->y,
                              &labels, vector_request_cancelled, &vctx);
    const int64_t t_lbl = esp_timer_get_time();
    if (cache_slot < 0) free(pbf);
    /* Cooperative WDT breathing room while holding s_vec_decode_lock so IDLE1 runs. */
    vTaskDelay(pdMS_TO_TICKS(2));
    if (s_vec_decode_lock) xSemaphoreGive(s_vec_decode_lock);

    if (rendered == PK_MVT_OK) {
        /* 32-bit word bswap16 (2 pixels per iteration -> half PSRAM transactions). */
        uint32_t *w = (uint32_t *)pixels;
        for (size_t i = 0; i < PK_TILE_BUF_PIXELS / 2; i++) {
            uint32_t v = w[i];
            w[i] = ((v & 0x00FF00FFu) << 8) | ((v & 0xFF00FF00u) >> 8);
        }
    }
    const int64_t t_done = esp_timer_get_time();

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (rendered == PK_MVT_OK && !vector_request_cancelled_locked(req)) {
        pk_tile_key_t key = {.pack_id = req->pack_index, .z = req->z, .x = req->x, .y = req->y};
        pk_tile_cache_put(&s_cache, key, pixels);
        __atomic_fetch_add(&s_tile_commit_gen, 1u, __ATOMIC_RELEASE);
        for (unsigned i = 0; i < PK_TILE_CACHE_SLOTS; ++i) {
            if (s_cache.slots[i].data != pixels) continue;
            s_label_tiles[i].key = key;
            s_label_tiles[i].generation = s_cache.slots[i].generation;
            s_label_tiles[i].labels = labels;
#if defined(ESP_PLATFORM)
            s_l2_pending[i] = 1u;
            s_l2_pending_gen[i] = s_cache.slots[i].generation;
#endif
            break;
        }
        xSemaphoreGive(s_lock);
        uint32_t logged = __atomic_fetch_add(&s_vec_timing_logged, 1u, __ATOMIC_RELAXED);
        if (logged < 8u) {
            ESP_LOGD(TAG, "VEC_TILE z%u<-z%u(%u,%u) pbf=%uB hit=%d | read=%dms wait=%dms inf=%dms mvt=%dms lbl=%dms swap=%dms tot=%dms",
                     req->z, source.actual_z, (unsigned)req->x, (unsigned)req->y,
                     (unsigned)pbf_size, (int)pbf_hit,
                     (int)((t_read - t0) / 1000), (int)((t_lock - t_read) / 1000),
                     (int)((t_inf - t_lock) / 1000),
                     (int)((t_mvt - t_inf) / 1000), (int)((t_lbl - t_mvt) / 1000),
                     (int)((t_done - t_lbl) / 1000), (int)((t_done - t0) / 1000));
        }
        return FETCH_OK;
    }
    xSemaphoreGive(s_lock);
    free(pixels);
    return rendered == PK_MVT_INVALID ? FETCH_MISSING : FETCH_TRANSIENT;
}
#endif

#if PK_MAP_STORE_VECTOR
static fetch_result_t fetch_request(loader_req_t *req)
{
    int64_t start = esp_timer_get_time();
    fetch_result_t result = fetch_vector(req);
#else
static fetch_result_t fetch_and_decode(size_t pack_index, uint8_t z, uint32_t x, uint32_t y)
{
    int64_t start = esp_timer_get_time();
    fetch_result_t result = fetch_and_decode_inner(pack_index, z, x, y);
#endif
    uint32_t elapsed_ms = (uint32_t)((esp_timer_get_time() - start) / 1000);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_diag.calls++;
    if (result == FETCH_OK) s_diag.ok++;
    else if (result == FETCH_MISSING) s_diag.missing++;
    else s_diag.transient++;
    if (elapsed_ms > s_diag.max_total_ms) s_diag.max_total_ms = elapsed_ms;
    xSemaphoreGive(s_lock);
    return result;
}

/* 认领一次布尔跳变：*flag（上一轮观测值）与 now（本轮观测值）不同时，把 *flag
 * 更新为 now 并返回 true；相同则返回 false。跳变的方向由调用方看 now 判断。
 *
 * 为什么要 CAS：handle_sd_transition() 同时跑在 tile_ld0/tile_ld1 两个 worker
 * 上，两者的轮询周期相同（LOADER_POLL_MS），"读 flag → 判断 → 写 flag"这段
 * 若不原子，两个任务可能都看到同一次跳变，于是重扫跑两遍、toast 弹两次。
 * 单条 CAS 保证一次跳变只被一个 worker 认领。 */
static bool claim_edge(bool *flag, bool now)
{
    bool expected = !now;
    return __atomic_compare_exchange_n(flag, &expected, now, false,
                                       __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}

static void handle_sd_transition(void)
{
    pk_sd_state_t st = pk_sdcard_state();

    /* 格式化期间 is_mounted() 为假，但那是用户在设置页显式发起的操作、不是
     * 插拔事件。不跳过的话每次格式化都会误弹一对"已拔出 / 已挂载"。 */
    if (st == PK_SD_FORMATTING) return;

    bool mounted = (st == PK_SD_MOUNTED);

    /* 挂载态跳变。开机就插着卡的情况**不会**在这里响：pk_tile_loader_init()
     * 已按真实状态给 s_sd_was_mounted 播种，首轮轮询看到的是"没变化"。
     * 常态不是事件，不该弹提示。 */
    bool changed = claim_edge(&s_sd_was_mounted, mounted);
#if PK_MAP_STORE_VECTOR
    if (changed && mounted) __atomic_store_n(&s_vector_rescan, true, __ATOMIC_RELAXED);
    bool refresh = mounted && __atomic_load_n(&s_vector_rescan, __ATOMIC_RELAXED);
    if (changed || refresh) {
#else
    if (changed) {
#endif
        if (mounted) {
            xSemaphoreTake(s_io_lock, portMAX_DELAY);   /* 锁序 io→s */
            if (!pk_sdcard_is_mounted()) {
#if PK_MAP_STORE_VECTOR
                __atomic_store_n(&s_vector_scanning, false, __ATOMIC_RELEASE);
#endif
                xSemaphoreGive(s_io_lock);
                return;
            }
#if PK_MAP_STORE_VECTOR
            if (!__atomic_exchange_n(&s_vector_rescan, false, __ATOMIC_RELAXED)) {
                xSemaphoreGive(s_io_lock);
                return;
            }
            __atomic_store_n(&s_vector_scanning, true, __ATOMIC_RELEASE);
            /* Scan builds a new catalog while the UI can still read the old
             * one. The only database is closed under the I/O lock. */
            EXT_RAM_BSS_ATTR static pk_map_store_t next_store;
            pk_map_store_invalidate(&next_store);
            size_t n = pk_map_store_scan(&next_store, MAP_DIR);
#if defined(ESP_PLATFORM)
            pk_tile_disk_cache_close(s_disk_cache);
            s_disk_cache = NULL;
            if (n > 0) {
                uint64_t chash = pk_tile_disk_cache_catalog_hash(
                    &next_store, PK_TILE_DISK_CACHE_STYLE_VER);
                s_disk_cache = pk_tile_disk_cache_open(
                    MAP_DIR, chash, PK_TILE_DISK_CACHE_MAX_SLOTS,
                    PK_TILE_DISK_CACHE_MAX_BYTES);
            }
#endif
            xSemaphoreTake(s_lock, portMAX_DELAY);
            pk_map_store_invalidate(&s_store);
            s_store = next_store;
#else
            xSemaphoreTake(s_lock, portMAX_DELAY);
            pk_map_store_invalidate(&s_store);
            size_t n = pk_map_store_scan(&s_store, MAP_DIR);
#endif
            pk_tile_cache_bump_generation(&s_cache);
            __atomic_fetch_add(&s_tile_commit_gen, 1u, __ATOMIC_RELEASE);
#if PK_MAP_STORE_VECTOR && defined(ESP_PLATFORM)
            memset(s_l2_pending, 0, sizeof(s_l2_pending));
#endif
#if PK_MAP_STORE_VECTOR
            pk_tile_loader_bump_view();
            __atomic_store_n(&s_vector_scanning, false, __ATOMIC_RELEASE);
#endif
            xSemaphoreGive(s_lock);
            xSemaphoreGive(s_io_lock);
            ESP_LOGI(TAG, "SD (重新)挂载，重扫 %s：%u 个有效包", MAP_DIR, (unsigned)n);
            /* 报挂载**结果**而不是"卡插进来了"——后者用户自己看得见。扫出包
             * 才是绿的好消息；卡认了但 /maps 下没有有效包，对地图页来说和没卡
             * 一样用不了，按错误态提示，省得用户以为插上就好了。 */
#if PK_MAP_STORE_VECTOR
            if (changed)
#endif
                pk_ui_toast_show(n > 0 ? PK_TR_MAP_SD_MOUNTED : PK_TR_MAP_SD_NO_PACKS, n == 0);
        } else {
            /* 文件句柄已由 pre-unmount 回调（sd_close_files_cb，在 pk_sdcard
             * 卸载序列里同步跑）关掉，这里只负责 toast/日志。包清单 meta 与
             * 缓存原样保留，已缓存瓦片继续显示（spec 错误态「运行中拔卡」）
             * 的行为不变——只是不会再有新瓦片进来，直到卡回来触发上面那支
             * 重扫。 */
            ESP_LOGW(TAG, "SD 卡被拔出——地图降级，已缓存瓦片继续显示");
            pk_ui_toast_show(PK_TR_MAP_SD_REMOVED, true);
        }
    }

    /* 「插了张读不出的卡」是独立于挂载状态的一条线：这种卡永远挂不上，
     * mounted 一直是 false，上面两支边沿都不会响。同样只在跳变时提示一次，
     * 否则周期重试（3 s 起随探测退避放慢到 12 s，最多尝试 8 次）会把 toast 一直顶在屏上。 */
    bool media_err = pk_sdcard_media_error();
    if (claim_edge(&s_sd_media_err_seen, media_err) && media_err) {
        ESP_LOGW(TAG, "SD 卡在位但文件系统挂不上");
        pk_ui_toast_show(PK_TR_MAP_SD_UNREADABLE, true);
    }
}

int pk_tile_loader_pending(void)
{
    if (s_lock == NULL) return 0;
    /* 数的是**去重表**而不是队列长度：inflight 标记在 pk_tile_loader_request
     * 里 xQueueSend **之前**就打上、在 worker 处理完之后才清掉，所以它同时
     * 覆盖"排队中"与"正在解码中"两种状态。只看 uxQueueMessagesWaiting 会漏
     * 掉"队列已空但两个 worker 都在解 PNG"——那正是最该让路的时刻；两者相加
     * 则会把排队中的请求数两遍。 */
    int n = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < LOADER_INFLIGHT_MAX; i++)
        if (s_inflight[i].used) n++;
    xSemaphoreGive(s_lock);
    return n;
}

#if PK_MAP_STORE_VECTOR && defined(ESP_PLATFORM)
/* Persist one queued RAM tile to the L2 flat disk pool when s_queue is empty.
 * Returns true if a pending slot was drained (caller should re-check s_queue
 * before draining another so interactive tile requests always preempt writes). */
static bool drain_one_l2_pending(void)
{
    if (!s_disk_cache || !pk_sdcard_is_mounted()) return false;

    uint16_t *snap = heap_caps_malloc(PK_TILE_BUF_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!snap) return false;

    pk_tile_key_t key = {0};
    pk_mvt_labels_t labels = {0};
    bool found = false;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (unsigned i = 0; i < PK_TILE_CACHE_SLOTS; ++i) {
        if (!s_l2_pending[i]) continue;
        s_l2_pending[i] = 0;
        const pk_tile_cache_slot_t *sl = &s_cache.slots[i];
        if (!sl->used || !sl->data || sl->negative || sl->temp_negative ||
            sl->generation != s_l2_pending_gen[i] || sl->generation != s_cache.generation) {
            continue;
        }
        key = sl->key;
        memcpy(snap, sl->data, PK_TILE_BUF_BYTES);
        if (s_label_tiles[i].generation == sl->generation &&
            s_label_tiles[i].key.pack_id == key.pack_id &&
            s_label_tiles[i].key.z == key.z &&
            s_label_tiles[i].key.x == key.x &&
            s_label_tiles[i].key.y == key.y) {
            labels = s_label_tiles[i].labels;
        }
        found = true;
        break;
    }
    xSemaphoreGive(s_lock);

    if (!found) {
        free(snap);
        return false;
    }

    const uint8_t theme = (key.pack_id != 0) ? 1u : 0u;
    const uint32_t now_day = disk_cache_utc_day();
    xSemaphoreTake(s_io_lock, portMAX_DELAY);
    if (s_disk_cache && pk_sdcard_is_mounted()) {
        (void)pk_tile_disk_cache_put(s_disk_cache, theme, key.z, key.x, key.y,
                                     now_day, snap, &labels);
    }
    xSemaphoreGive(s_io_lock);
    free(snap);
    return true;
}

typedef struct {
    uint32_t start_view_gen;
    int64_t  last_yield_us;
} prefetch_cancel_ctx_t;

static bool prefetch_cancelled(void *context)
{
    prefetch_cancel_ctx_t *pctx = (prefetch_cancel_ctx_t *)context;
    const int64_t now_us = esp_timer_get_time();
    if (now_us - pctx->last_yield_us >= 150000) {
        vTaskDelay(pdMS_TO_TICKS(10));
        pctx->last_yield_us = esp_timer_get_time();
    }
    if (!pk_sdcard_is_mounted()) return true;
    if (__atomic_load_n(&s_view_gen, __ATOMIC_RELAXED) != pctx->start_view_gen) return true;
    if (s_queue && uxQueueMessagesWaiting(s_queue) > 0) return true;
    return false;
}

/* Silently warm ONE nearby tile (opposite theme visible viewport / z-1 / z+1)
 * into L2 disk cache during idle periods without evicting any active RAM tile.
 * Returns true if a tile was prefetched; aborts in <10 ms on pan/zoom/theme. */
static bool prefetch_one_idle_tile(void)
{
    if (!s_disk_cache || !pk_sdcard_is_mounted() || s_vector_scanning) return false;
    if (pk_tile_loader_pending() > 0) return false;
    if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) < 768u * 1024u) return false;
    if (__atomic_exchange_n(&s_prefetch_busy, 1, __ATOMIC_ACQ_REL) != 0) return false;

    /* Snapshot viewport lock-free via seqlock. */
    uint8_t vp_z = 0;
    int32_t left = 0, top = 0, right = 0, bottom = 0;
    bool valid = false;
    for (int tries = 0; tries < 4; ++tries) {
        uint32_t seq0 = __atomic_load_n(&s_vp_seq, __ATOMIC_ACQUIRE);
        if (seq0 & 1u) continue;
        valid = s_viewport.valid;
        vp_z = s_viewport.zoom;
        left = s_viewport.left; top = s_viewport.top;
        right = s_viewport.right; bottom = s_viewport.bottom;
        if (seq0 == __atomic_load_n(&s_vp_seq, __ATOMIC_ACQUIRE)) break;
        valid = false;
    }
    if (!valid || vp_z < 3 || vp_z > 14) {
        __atomic_store_n(&s_prefetch_busy, 0, __ATOMIC_RELEASE);
        return false;
    }

    const uint32_t start_gen = __atomic_load_n(&s_view_gen, __ATOMIC_RELAXED);
    const uint8_t cur_theme = pk_tile_loader_is_night() ? 1u : 0u;
    const uint8_t opp_theme = cur_theme ^ 1u;
    const int32_t vis_l = left + 1, vis_r = right - 1;
    const int32_t vis_t = top + 1,  vis_b = bottom - 1;
    const int32_t cx = (vis_l + vis_r) / 2;
    const int32_t cy = (vis_t + vis_b) / 2;

    typedef struct { uint8_t theme, z; int32_t x, y; int32_t dist2; } pf_cand_t;
    pf_cand_t cands[24];
    int nc = 0;
    /* 1. Opposite theme visible tiles (center-outward) -> instant Lamp flip */
    if (vis_r >= vis_l && vis_b >= vis_t &&
        (vis_r - vis_l + 1) * (vis_b - vis_t + 1) <= 16) {
        int opp_start = nc;
        for (int32_t ty = vis_t; ty <= vis_b && nc < 16; ++ty) {
            for (int32_t tx = vis_l; tx <= vis_r && nc < 16; ++tx) {
                int32_t dx = tx - cx, dy = ty - cy;
                cands[nc++] = (pf_cand_t){ opp_theme, vp_z, tx, ty, dx * dx + dy * dy };
            }
        }
        /* Insertion-sort opposite-theme candidates center-outward. */
        for (int i = opp_start + 1; i < nc; ++i) {
            pf_cand_t tmp = cands[i];
            int j = i - 1;
            while (j >= opp_start && cands[j].dist2 > tmp.dist2) {
                cands[j + 1] = cands[j];
                --j;
            }
            cands[j + 1] = tmp;
        }
    }
    /* 2. z-1 parent tiles -> instant zoom-out + warm L2 placeholder */
    if (vp_z > 3 && nc + 4 <= 24) {
        int32_t pl = vis_l >> 1, pr = vis_r >> 1;
        int32_t pt = vis_t >> 1, pb = vis_b >> 1;
        for (int32_t py = pt; py <= pb && nc < 20; ++py) {
            for (int32_t px = pl; px <= pr && nc < 20; ++px) {
                cands[nc++] = (pf_cand_t){ cur_theme, (uint8_t)(vp_z - 1), px, py, 0 };
            }
        }
    }
    /* 3. z+1 center 4 children -> instant zoom-in */
    if (vp_z < 14 && nc + 4 <= 24) {
        cands[nc++] = (pf_cand_t){ cur_theme, (uint8_t)(vp_z + 1), cx * 2,     cy * 2,     0 };
        cands[nc++] = (pf_cand_t){ cur_theme, (uint8_t)(vp_z + 1), cx * 2 + 1, cy * 2,     0 };
        cands[nc++] = (pf_cand_t){ cur_theme, (uint8_t)(vp_z + 1), cx * 2,     cy * 2 + 1, 0 };
        cands[nc++] = (pf_cand_t){ cur_theme, (uint8_t)(vp_z + 1), cx * 2 + 1, cy * 2 + 1, 0 };
    }

    const uint32_t now_day = disk_cache_utc_day();
    pf_cand_t pick = {0};
    bool have_pick = false;

    if (xSemaphoreTake(s_io_lock, 0) == pdTRUE) {
        for (int i = 0; i < nc; ++i) {
            int32_t ntiles = (int32_t)1 << cands[i].z;
            if (cands[i].x < 0 || cands[i].x >= ntiles ||
                cands[i].y < 0 || cands[i].y >= ntiles) continue;
            if (s_disk_cache &&
                !pk_tile_disk_cache_contains(s_disk_cache, cands[i].theme, cands[i].z,
                                             (uint32_t)cands[i].x, (uint32_t)cands[i].y,
                                             now_day)) {
                pick = cands[i];
                have_pick = true;
                break;
            }
        }
        xSemaphoreGive(s_io_lock);
    }

    if (!have_pick) {
        __atomic_store_n(&s_prefetch_busy, 0, __ATOMIC_RELEASE);
        return false;
    }

    prefetch_cancel_ctx_t pctx = {
        .start_view_gen = start_gen,
        .last_yield_us = esp_timer_get_time(),
    };
    if (prefetch_cancelled(&pctx)) {
        __atomic_store_n(&s_prefetch_busy, 0, __ATOMIC_RELEASE);
        return false;
    }

    const uint8_t *blob = NULL;
    size_t size = 0;
    pk_map_route_result_t source = {0};
    uint8_t *gzip = NULL;
    bool skipped_sql = false;

    /* Predict pack/source under s_io_lock, then check PBF RAM cache under s_vec_decode_lock. */
    bool predicted = false;
    xSemaphoreTake(s_io_lock, portMAX_DELAY);
    if (!prefetch_cancelled(&pctx)) {
        predicted = pk_map_store_predict_vector(&s_store, pick.z, (uint32_t)pick.x,
                                                (uint32_t)pick.y, 0, &source);
    }
    xSemaphoreGive(s_io_lock);

    if (predicted && s_vec_decode_lock) {
        if (xSemaphoreTake(s_vec_decode_lock, 0) == pdTRUE) {
            if (pbf_cache_find(source.pack_index, source.actual_z,
                               source.actual_x, source.actual_y) >= 0) {
                skipped_sql = true;
            }
            xSemaphoreGive(s_vec_decode_lock);
        }
    }

    pk_map_vector_result_t rd = skipped_sql ? PK_MAP_VECTOR_OK : PK_MAP_VECTOR_ABSENT;
    if (!skipped_sql && !prefetch_cancelled(&pctx)) {
        xSemaphoreTake(s_io_lock, portMAX_DELAY);
        if (!prefetch_cancelled(&pctx)) {
            rd = pk_map_store_read_vector(&s_store, pick.z, (uint32_t)pick.x,
                                          (uint32_t)pick.y, 0, &blob, &size, &source);
            if (rd == PK_MAP_VECTOR_OK) {
                gzip = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
                if (gzip) memcpy(gzip, blob, size);
            }
        }
        xSemaphoreGive(s_io_lock);
    }

    if (rd != PK_MAP_VECTOR_OK || prefetch_cancelled(&pctx)) {
        free(gzip);
        __atomic_store_n(&s_prefetch_busy, 0, __ATOMIC_RELEASE);
        return false;
    }

    if (s_vec_decode_lock) xSemaphoreTake(s_vec_decode_lock, portMAX_DELAY);
    int cslot = pbf_cache_find(source.pack_index, source.actual_z,
                               source.actual_x, source.actual_y);
    uint8_t *pbf = NULL;
    size_t pbf_size = 0;
    bool owns_pbf = false;
    if (cslot >= 0) {
        free(gzip);
        gzip = NULL;
        s_pbf_cache[cslot].seq = ++s_pbf_cache_tick;
        pbf = s_pbf_cache[cslot].pbf;
        pbf_size = s_pbf_cache[cslot].pbf_size;
    } else if (!skipped_sql && gzip) {
        pk_mbtiles_result_t inf = pk_mbtiles_inflate(gzip, size, &pbf, &pbf_size);
        free(gzip);
        gzip = NULL;
        if (inf == PK_MBTILES_FOUND) owns_pbf = true;
    } else {
        free(gzip);
        gzip = NULL;
    }

    uint16_t *pixels = NULL;
    pk_mvt_labels_t labels = {0};
    pk_mvt_result_t rendered = PK_MVT_CANCELLED;
    if (pbf && !prefetch_cancelled(&pctx)) {
        pixels = heap_caps_malloc(PK_TILE_BUF_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (pixels) {
            pctx.last_yield_us = esp_timer_get_time();
            rendered = pk_mvt_render(pbf, pbf_size, pick.z, (uint32_t)pick.x, (uint32_t)pick.y,
                                     source.actual_z, source.actual_x, source.actual_y,
                                     pick.theme != 0, pixels, prefetch_cancelled, &pctx);
            if (rendered == PK_MVT_OK) {
                pk_mvt_labels_extract(pbf, pbf_size, pick.z, source.actual_z,
                                      (uint32_t)pick.x, (uint32_t)pick.y,
                                      &labels, prefetch_cancelled, &pctx);
            }
        }
    }
    if (owns_pbf) free(pbf);
    if (s_vec_decode_lock) xSemaphoreGive(s_vec_decode_lock);

    bool wrote = false;
    if (rendered == PK_MVT_OK && pixels && !prefetch_cancelled(&pctx)) {
        uint32_t *w = (uint32_t *)pixels;
        for (size_t i = 0; i < PK_TILE_BUF_PIXELS / 2; i++) {
            uint32_t v = w[i];
            w[i] = ((v & 0x00FF00FFu) << 8) | ((v & 0xFF00FF00u) >> 8);
        }
        xSemaphoreTake(s_io_lock, portMAX_DELAY);
        if (s_disk_cache && pk_sdcard_is_mounted()) {
            wrote = pk_tile_disk_cache_put(s_disk_cache, pick.theme, pick.z,
                                           (uint32_t)pick.x, (uint32_t)pick.y,
                                           now_day, pixels, &labels);
        }
        xSemaphoreGive(s_io_lock);
    }
    free(pixels);
    __atomic_store_n(&s_prefetch_busy, 0, __ATOMIC_RELEASE);
    return wrote;
}
#endif

static void loader_task(void *arg)
{
    (void)arg;
    while (1) {
        handle_sd_transition();
        diagnostic_log_maybe();

        loader_req_t req;
#if PK_MAP_STORE_VECTOR && defined(ESP_PLATFORM)
        if (xQueueReceive(s_queue, &req, 0) != pdTRUE) {
            /* Visible queue empty: drain deferred L2 writes one at a time so
             * any new visible tile request immediately preempts background SD writes. */
            if (drain_one_l2_pending()) {
                continue;
            }
            if (xQueueReceive(s_queue, &req, pdMS_TO_TICKS(LOADER_POLL_MS)) != pdTRUE) {
                if (s_disk_cache && pk_sdcard_is_mounted() &&
                    xSemaphoreTake(s_io_lock, 0) == pdTRUE) {
                    if (s_disk_cache && pk_sdcard_is_mounted()) {
                        pk_tile_disk_cache_flush(s_disk_cache);
                    }
                    xSemaphoreGive(s_io_lock);
                }
                while (prefetch_one_idle_tile()) {
                    /* Yield 20 ms between prefetched tiles and abort immediately on new demand. */
                    if (xQueueReceive(s_queue, &req, pdMS_TO_TICKS(20)) == pdTRUE) {
                        goto process_req;
                    }
                }
                if (s_disk_cache && pk_sdcard_is_mounted() &&
                    xSemaphoreTake(s_io_lock, 0) == pdTRUE) {
                    if (s_disk_cache && pk_sdcard_is_mounted()) {
                        pk_tile_disk_cache_flush(s_disk_cache);
                    }
                    xSemaphoreGive(s_io_lock);
                }
                continue;
            }
        }
process_req:
#else
        if (xQueueReceive(s_queue, &req, pdMS_TO_TICKS(LOADER_POLL_MS)) != pdTRUE)
            continue;
#endif

        bool stale = (req.view_gen != __atomic_load_n(&s_view_gen, __ATOMIC_RELAXED));
        bool mounted = pk_sdcard_is_mounted();

        if (!stale && mounted) {
#if PK_MAP_STORE_VECTOR
            fetch_result_t r = fetch_request(&req);
#else
            fetch_result_t r = fetch_and_decode(req.pack_index, req.z, req.x, req.y);
#endif
            if (r == FETCH_MISSING) {
                pk_tile_key_t key = { .pack_id = (uint32_t)req.pack_index,
                                      .z = req.z, .x = req.x, .y = req.y };
                xSemaphoreTake(s_lock, portMAX_DELAY);
#if PK_MAP_STORE_VECTOR
                if (!vector_request_cancelled_locked(&req))
#endif
                    pk_tile_cache_put_negative(&s_cache, key, (uint32_t)(esp_timer_get_time() / 1000));
                xSemaphoreGive(s_lock);
            }
            /* FETCH_TRANSIENT：不进负缓存。inflight 标记在下面清掉后，下一帧
             * map_page 还会再请求一次——瞬时失败该重试，不该被钉 30 s。 */
        }
        /* stale（视图已经翻页）或未挂载：直接丢弃，不入负缓存——那不是
         * "这块瓦片确认缺失"，只是这次请求已经过时/暂时拿不到卡。 */

        xSemaphoreTake(s_lock, portMAX_DELAY);
        inflight_clear(req.pack_index, req.z, req.x, req.y);
        xSemaphoreGive(s_lock);
        /* Cooperative breathing room between tiles so IDLE0/IDLE1 feed WDT. */
        vTaskDelay(pdMS_TO_TICKS(2));
    }
}

/* pk_sdcard 卸载前回调：关掉所有 pmtiles 文件句柄。fetch_and_decode 的
 * fread 全程持 s_lock，这里 take 本身就是「等在途读退出」的栅栏——回调
 * 返回时本模块保证无打开的 SD fd、无在途 SD I/O（pk_sdcard.h 契约）。
 * meta/缓存不动，「拔卡后已缓存瓦片继续显示」由 handle_sd_transition
 * 那条注释接管。 */
static void sd_close_files_cb(void)
{
    xSemaphoreTake(s_io_lock, portMAX_DELAY);
#if PK_MAP_STORE_VECTOR
    pk_tile_loader_bump_view();
    __atomic_store_n(&s_vector_rescan, true, __ATOMIC_RELAXED);
    if (s_vec_decode_lock) {
        xSemaphoreTake(s_vec_decode_lock, portMAX_DELAY);
        pbf_cache_clear_locked();
        xSemaphoreGive(s_vec_decode_lock);
    } else {
        pbf_cache_clear_locked();
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memset(s_label_tiles, 0, sizeof(s_label_tiles));
    xSemaphoreGive(s_lock);
#endif
    pk_map_store_close_files(&s_store);
#if PK_MAP_STORE_VECTOR && defined(ESP_PLATFORM)
    pk_tile_disk_cache_close(s_disk_cache);
    s_disk_cache = NULL;
#endif
    xSemaphoreGive(s_io_lock);
}

/* ── PSRAM 自检（默认关闭）────────────────────────────────────────────
 * 「Z7 连续一片瓦片缺失」的怀疑对象之一是 PSRAM 被机型库/航空库吃光，
 * pk_tile_cache_alloc_tile_buffer() 分配不出来 → 进负缓存 → 屏上一片占位。
 * 手滑屏幕复现慢且不可量化，这里用程序化请求把缓存灌满，每 N 张打一次
 * PSRAM 余量 / 最大连续块 / 缓存槽数 / 分配失败数，直接给出曲线。
 *
 * 只在排查时临时改成 1 编译，不进常规固件——它会持续占满瓦片缓存。 */
#define PK_TILE_LOADER_SELFTEST 0

#if PK_TILE_LOADER_SELFTEST
#include "esp_heap_caps.h"

/* 华北（北京 39.9°N,116.4°E）在 z7 的瓦片坐标，其余 zoom 由位移得到。 */
#define SELFTEST_BASE_Z 7
#define SELFTEST_BASE_X 105
#define SELFTEST_BASE_Y 48
#define SELFTEST_RADIUS 6      /* 每级扫 (2r+1)^2 = 169 张，远超一屏 15 张 */

static void selftest_log(const char *phase, unsigned requested)
{
    int used = 0, neg = 0;
    size_t bytes = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    pk_tile_cache_stats(&s_cache, &used, &neg, &bytes);
    xSemaphoreGive(s_lock);
    ESP_LOGW(TAG, "SELFTEST %s req=%u cache=%d槽/%uKB neg=%d allocfail=%u "
                  "psram_free=%uKB psram_largest=%uKB",
             phase, requested, used, (unsigned)(bytes / 1024), neg,
             (unsigned)pk_tile_cache_alloc_fail_count(),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
             (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) / 1024));
}

static void selftest_task(void *arg)
{
    (void)arg;
    /* 等航空库/机型库在后台把 PSRAM 吃到稳态——自检要量的是稳态余量。 */
    vTaskDelay(pdMS_TO_TICKS(45000));
    selftest_log("baseline", 0);

    unsigned requested = 0;
    for (int pass = 0; pass < 3; pass++) {
        for (uint8_t z = 5; z <= 10; z++) {
            int32_t cx = SELFTEST_BASE_X, cy = SELFTEST_BASE_Y;
            if (z >= SELFTEST_BASE_Z) { cx <<= (z - SELFTEST_BASE_Z); cy <<= (z - SELFTEST_BASE_Z); }
            else                      { cx >>= (SELFTEST_BASE_Z - z); cy >>= (SELFTEST_BASE_Z - z); }
            for (int dy = -SELFTEST_RADIUS; dy <= SELFTEST_RADIUS; dy++) {
                for (int dx = -SELFTEST_RADIUS; dx <= SELFTEST_RADIUS; dx++) {
                    int32_t tx = cx + dx, ty = cy + dy;
                    int32_t n = (int32_t)1 << z;
                    if (tx < 0 || ty < 0 || tx >= n || ty >= n) continue;

                    pk_map_route_result_t route;
                    if (pk_tile_loader_route(z, (uint32_t)tx, (uint32_t)ty, &route))
                        pk_tile_loader_request(&route);
                    requested++;
                    /* 给两个 worker 留出解码时间；太快只会把队列打满被丢弃，
                     * 量不出真实的缓存增长速度。 */
                    vTaskDelay(pdMS_TO_TICKS(40));
                    if (requested % 16 == 0) selftest_log("scan", requested);
                }
            }
        }
        selftest_log("pass-done", requested);
    }
    selftest_log("final", requested);
    vTaskDelete(NULL);
}
#endif /* PK_TILE_LOADER_SELFTEST */

void pk_tile_loader_init(void)
{
    if (s_lock != NULL) return;   /* 幂等 */

    s_lock    = xSemaphoreCreateMutex();
    s_io_lock = xSemaphoreCreateMutex();
#if PK_MAP_STORE_VECTOR
    s_vec_decode_lock = xSemaphoreCreateMutex();
#endif
    s_queue = xQueueCreate(LOADER_QUEUE_DEPTH, sizeof(loader_req_t));
    pk_tile_cache_init(&s_cache);
    memset(&s_store, 0, sizeof(s_store));
    pk_sdcard_register_pre_unmount_cb(sd_close_files_cb);

#if !PK_MAP_STORE_VECTOR
    /* 硬件 JPEG 引擎：JPEG 包走这条路。初始化失败不致命——PNG 包照常
     * 用 lodepng，只是 JPEG 包会解码失败（fetch_and_decode 里报 TRANSIENT）。 */
    if (!pk_jpeg_dec_init()) {
        ESP_LOGW(TAG, "JPEG 硬件解码器未就绪，仅支持 PNG 瓦片包");
    }
#endif

#if PK_MAP_STORE_VECTOR
    /* On V5, scanning 14 .mbtiles SQLite packages takes ~10 s synchronously;
     * delegate the initial scan to background tile_ld0 on CPU 1 so the UI
     * boots ~10 s faster without showing a spurious SD-mounted toast. */
    if (pk_sdcard_is_mounted()) {
        __atomic_store_n(&s_vector_scanning, true, __ATOMIC_RELEASE);
        __atomic_store_n(&s_vector_rescan, true, __ATOMIC_RELAXED);
    }
#else
    xSemaphoreTake(s_io_lock, portMAX_DELAY);
    if (pk_sdcard_is_mounted()) {
        size_t n = pk_map_store_scan(&s_store, MAP_DIR);
        ESP_LOGI(TAG, "启动扫描 %s：%u 个有效包", MAP_DIR, (unsigned)n);
    }
    xSemaphoreGive(s_io_lock);
#endif
    /* 按真实状态播种，两条边沿都从"当前即常态"起步：开机就插着卡不弹
     * "已挂载"，开机就插着一张坏卡也不弹"读不出"——那是启动状态，不是
     * 用户刚做的动作，日志里已经有记录。 */
    s_sd_was_mounted     = pk_sdcard_is_mounted();
    s_sd_media_err_seen  = pk_sdcard_media_error();

    /* Pin both workers to CPU 1 on V5 vector builds so CPU 0 stays clear for
     * pfd_task + sensors + IDLE0 WDT (CONFIG_ESP_TASK_WDT_PANIC=y). s_vec_decode_lock
     * serializes inflate/raster with periodic 10 ms yields so IDLE1 always feeds WDT too. */
    BaseType_t ok0 = xTaskCreatePinnedToCoreWithCaps(
        loader_task, "tile_ld0", LOADER_TASK_STACK, NULL, 2, NULL,
#if PK_MAP_STORE_VECTOR
        1,
#else
        0,
#endif
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    BaseType_t ok1 = xTaskCreatePinnedToCoreWithCaps(
        loader_task, "tile_ld1", LOADER_TASK_STACK, NULL, 2, NULL, 1,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok0 != pdTRUE || ok1 != pdTRUE) ESP_LOGE(TAG, "loader task create failed");

#if PK_TILE_LOADER_SELFTEST
    xTaskCreate(selftest_task, "tile_st", 4096, NULL, 2, NULL);
#endif
}
