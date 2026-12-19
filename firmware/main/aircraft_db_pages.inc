/* Writable, validated V5 SD container only. The last section is compacted
 * in place; records and types remain directly addressable for binary search. */
#define ACTDB_PAGE 4096u
static EXT_RAM_BSS_ATTR struct {
    uint32_t *offsets;
    uint32_t current;
    bool read_failed;
    uint8_t page[ACTDB_PAGE];
    tinfl_decompressor decoder;
} s_pages;

static bool paged_string(uint32_t off, char *dst, size_t cap)
{
    size_t used = 0;
    while (used + 1 < cap && off < s_db.strings_size) {
        uint32_t i = off / ACTDB_PAGE;
        size_t page_len = s_db.strings_size - i * ACTDB_PAGE;
        if (page_len > ACTDB_PAGE) page_len = ACTDB_PAGE;
        if (s_pages.current != i) {
            s_pages.current = UINT32_MAX;
            const uint8_t *src = (const uint8_t *)s_db.strings + s_pages.offsets[i];
            size_t bytes = s_pages.offsets[i + 1] - s_pages.offsets[i];
            if (bytes == page_len) {
                memcpy(s_pages.page, src, page_len);
            } else {
                size_t n = page_len, in = bytes;
                tinfl_init(&s_pages.decoder);
                tinfl_status status = tinfl_decompress(&s_pages.decoder, src, &in,
                    s_pages.page, s_pages.page, &n, TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
                if (status != TINFL_STATUS_DONE || n != page_len || in != bytes) {
                    ESP_LOGE(TAG, "invalid aircraft string page %u", (unsigned)i);
                    s_pages.read_failed = true;
                    dst[0] = 0;
                    return false;
                }
            }
            s_pages.current = i;
        }
        size_t j = off % ACTDB_PAGE;
        while (j < page_len && used + 1 < cap) {
            char c = (char)s_pages.page[j++];
            if (!c) { dst[used] = 0; return true; }
            dst[used++] = c;
            off++;
        }
    }
    dst[used] = 0;
    return true;
}

static void compact_strings(pk_actdb_t *db, uint8_t **buf, size_t len)
{
    uint8_t *base = *buf;
    size_t pool = (const uint8_t *)db->strings - base;
    size_t records = db->records - base, types = db->types - base, payload = db->payload - base;
    if (pool + db->strings_size != len ||
        records + (size_t)db->n_records * PK_ACTDB_RECORD_SIZE > pool ||
        types + (size_t)db->n_types * PK_ACTDB_TYPE_SIZE > pool) return;
    size_t count = 1 + (db->strings_size - 1) / ACTDB_PAGE;
    uint32_t *offsets = heap_caps_malloc((count + 1) * sizeof(*offsets), MALLOC_CAP_SPIRAM);
    tdefl_compressor *comp = heap_caps_malloc(sizeof(*comp), MALLOC_CAP_SPIRAM);
    if (!offsets || !comp) { free(offsets); free(comp); return; }

    uint8_t *strings = base + pool;
    size_t total = 0;
    for (size_t i = 0; i < count; i++) {
        uint8_t *src = strings + i * ACTDB_PAGE;
        size_t n = db->strings_size - i * ACTDB_PAGE;
        if (n > ACTDB_PAGE) n = ACTDB_PAGE;
        size_t in = n, out = n;
        offsets[i] = total;
        tdefl_status st = tdefl_init(comp, NULL, NULL, 16);
        if (st == TDEFL_STATUS_OKAY)
            st = tdefl_compress(comp, src, &in, s_pages.page, &out, TDEFL_FINISH);
        if (st == TDEFL_STATUS_DONE && in == n && out < n) {
            memcpy(strings + total, s_pages.page, out);
            total += out;
        } else {
            memmove(strings + total, src, n);
            total += n;
        }
        if ((i & 15) == 15) vTaskDelay(1);
    }
    offsets[count] = total;
    free(comp);
    uint8_t *smaller = heap_caps_realloc(base, pool + total, MALLOC_CAP_SPIRAM);
    if (smaller) *buf = smaller;
    db->payload = *buf + payload;
    db->records = *buf + records;
    db->types = *buf + types;
    db->strings = (const char *)*buf + pool;
    db->read_string = paged_string;
    s_pages.offsets = offsets;
    s_pages.current = UINT32_MAX;
    ESP_LOGI(TAG, "aircraft strings %u -> %u B plus index %u B, heap shrink=%u",
             (unsigned)db->strings_size, (unsigned)total,
             (unsigned)((count + 1) * sizeof(*offsets)), (unsigned)(smaller != NULL));
}
