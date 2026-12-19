/* Host equivalent for the ESP ROM compressor; production reader, compaction,
 * and tinfl decoder below are exercised with a synthetic multi-page container
 * (or an optional real pk_actdb.bin passed as argv[1]).
 * cc -O2 firmware/test/test_aircraft_db_pages.c firmware/main/third_party/pk_tinfl.c -lz -o /tmp/test_aircraft_db_pages && /tmp/test_aircraft_db_pages
 */
#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <zlib.h>
#include "../main/third_party/pk_tinfl.h"
#include "../main/aircraft_db_reader.c"

typedef int tdefl_compressor;
typedef int tdefl_status;
enum { TDEFL_STATUS_OKAY, TDEFL_STATUS_DONE, TDEFL_FINISH };
#define tdefl_init(...) TDEFL_STATUS_OKAY
static int tdefl_compress(tdefl_compressor *c, const void *src, size_t *n,
                          void *dst, size_t *out, int flags)
{
    (void)c; (void)flags;
    z_stream z = {0};
    assert(deflateInit2(&z, 1, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) == Z_OK);
    z.next_in = (Bytef *)src; z.avail_in = *n;
    z.next_out = dst; z.avail_out = *out;
    int ret = deflate(&z, Z_FINISH);
    *n = z.total_in; *out = z.total_out;
    deflateEnd(&z);
    return ret == Z_STREAM_END ? TDEFL_STATUS_DONE : -1;
}
#define EXT_RAM_BSS_ATTR
#define heap_caps_malloc(n, caps) malloc(n)
#define heap_caps_realloc(p, n, caps) realloc(p, n)
#define vTaskDelay(t) ((void)0)
#define ESP_LOGI(tag, ...) printf(__VA_ARGS__)
#define ESP_LOGE(tag, ...) ((void)0)
static pk_actdb_t s_db;
#include "../main/aircraft_db_pages.inc"

static void wr_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void wr_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint8_t *build_synthetic_container(size_t *out_len)
{
    /* Synthesize a multi-page PKACT1 + PKADB1 container (> 3 * ACTDB_PAGE
     * string pool) so paged_string, compaction, and corruption recovery are
     * fully exercised without needing external proprietary data files. */
    const uint32_t n_records = 1200;
    const uint16_t n_types = 2;
    const uint32_t rec_off = 32;
    const uint32_t typ_off = rec_off + n_records * PK_ACTDB_RECORD_SIZE;
    const uint32_t str_off = typ_off + (uint32_t)n_types * PK_ACTDB_TYPE_SIZE;

    size_t str_cap = 32768;
    uint8_t *strs = calloc(1, str_cap);
    assert(strs);
    uint32_t sp = 1; /* offset 0 = PK_ACTDB_STR_NONE */

    uint32_t *reg_offs = calloc(n_records, sizeof(uint32_t));
    assert(reg_offs);
    for (uint32_t i = 0; i < n_records; i++) {
        char reg[24];
        int n = snprintf(reg, sizeof(reg), "N%05uPK-%02u", i, i % 97u);
        assert(n > 0 && sp + (uint32_t)n + 1 < str_cap);
        reg_offs[i] = sp;
        memcpy(strs + sp, reg, (size_t)n + 1);
        sp += (uint32_t)n + 1;
    }

    const uint32_t payload_len = str_off + sp;
    const size_t total_len = PK_ACTDB_HEADER_SIZE + payload_len;
    uint8_t *buf = calloc(1, total_len);
    assert(buf);

    /* 64-byte PKACT1 container header */
    memcpy(buf, PK_ACTDB_MAGIC, 6);
    wr_u16(buf + 6, PK_ACTDB_VERSION);
    memcpy(buf + 8, "20261220", 8);
    wr_u16(buf + 16, 0);
    wr_u32(buf + 18, PK_ACTDB_HEADER_SIZE);
    buf[22] = PK_ACTDB_ENC_NONE;

    /* Inner PKADB1 payload */
    uint8_t *p = buf + PK_ACTDB_HEADER_SIZE;
    memcpy(p, PK_ACTDB_PAYLOAD_MAGIC, 6);
    wr_u16(p + 6, PK_ACTDB_PAYLOAD_VER);
    wr_u32(p + 8, n_records);
    wr_u32(p + 12, rec_off);
    wr_u16(p + 16, n_types);
    wr_u32(p + 20, typ_off);
    wr_u32(p + 24, str_off);
    wr_u32(p + 28, sp);

    /* Types: 3 x u32le string-pool offsets (code, model, desc) */
    uint32_t type_code_off = sp;
    memcpy(strs + sp, "C172", 5); sp += 5;
    uint32_t type_model_off = sp;
    memcpy(strs + sp, "Cessna 172", 11); sp += 11;
    uint32_t type_desc_off = sp;
    memcpy(strs + sp, "L1P", 4); sp += 4;
    for (uint16_t ti = 0; ti < n_types; ti++) {
        uint8_t *t = p + typ_off + (size_t)ti * PK_ACTDB_TYPE_SIZE;
        wr_u32(t + 0, type_code_off);
        wr_u32(t + 4, type_model_off);
        wr_u32(t + 8, type_desc_off);
    }

    /* Update header strings_size & total_len with appended type strings */
    const uint32_t final_payload_len = str_off + sp;
    const size_t final_total_len = PK_ACTDB_HEADER_SIZE + final_payload_len;
    buf = realloc(buf, final_total_len);
    assert(buf);
    p = buf + PK_ACTDB_HEADER_SIZE;
    wr_u32(p + 28, sp);

    /* Records (ascending icao24, 24-bit BE + u16le type_idx + 24-bit BE reg_off) */
    for (uint32_t i = 0; i < n_records; i++) {
        uint8_t *r = p + rec_off + i * PK_ACTDB_RECORD_SIZE;
        uint32_t icao = 0xA00000u + i * 7u;
        r[0] = (uint8_t)((icao >> 16) & 0xFFu);
        r[1] = (uint8_t)((icao >> 8) & 0xFFu);
        r[2] = (uint8_t)(icao & 0xFFu);
        wr_u16(r + 3, (uint16_t)(i % n_types));
        uint32_t ro = reg_offs[i];
        r[5] = (uint8_t)((ro >> 16) & 0xFFu);
        r[6] = (uint8_t)((ro >> 8) & 0xFFu);
        r[7] = (uint8_t)(ro & 0xFFu);
    }

    memcpy(p + str_off, strs, sp);
    free(strs);
    free(reg_offs);
    *out_len = final_total_len;
    return buf;
}

int main(int argc, char **argv)
{
    uint8_t *gold = NULL;
    size_t len = 0;
    if (argc == 2) {
        FILE *f = fopen(argv[1], "rb");
        assert(f && !fseek(f, 0, SEEK_END));
        len = (size_t)ftell(f);
        rewind(f);
        gold = malloc(len);
        assert(gold && fread(gold, 1, len, f) == len);
        fclose(f);
    } else {
        gold = build_synthetic_container(&len);
    }
    uint8_t *copy = malloc(len);
    assert(copy);
    memcpy(copy, gold, len);
    pk_actdb_t reference;
    assert(pk_actdb_init(&reference, gold, len, true) == PK_ACTDB_OK);
    assert(pk_actdb_init(&s_db, copy, len, true) == PK_ACTDB_OK);
    compact_strings(&s_db, &copy, len);
    assert(s_db.read_string == paged_string);
    for (uint32_t i = 0; i < reference.n_records; i++) {
        uint32_t key = rec_icao(reference.records + i * PK_ACTDB_RECORD_SIZE);
        pk_aircraft_info_t a, b;
        assert(pk_actdb_lookup(&reference, key, &a));
        assert(pk_actdb_lookup(&s_db, key, &b) && !memcmp(&a, &b, sizeof(a)));
    }
    /* Corrupt the first DEFLATE header in a used registration page. A prior
     * decoded page must not be mistaken for that page after a failed read. */
    for (uint32_t i = 0; i < reference.n_records; i++) {
        const uint8_t *r = reference.records + i * PK_ACTDB_RECORD_SIZE;
        uint32_t off = rec_reg_off(r), page = off / ACTDB_PAGE;
        if (!off || page == 0 || s_pages.offsets[page+1] - s_pages.offsets[page] >= ACTDB_PAGE) continue;
        char ch[2];
        assert(paged_string(1,ch,sizeof(ch)));
        uint8_t *hdr = (uint8_t *)s_db.strings + s_pages.offsets[page];
        uint8_t saved = *hdr;
        *hdr |= 7; /* Reserved BTYPE. */
        pk_aircraft_info_t bad, zero = {0};
        assert(!pk_actdb_lookup(&s_db, rec_icao(r), &bad));
        assert(s_pages.current == UINT32_MAX && s_pages.read_failed && !memcmp(&bad, &zero, sizeof(bad)));
        *hdr = saved;
        assert(paged_string(1,ch,sizeof(ch)));
        assert(pk_actdb_lookup(&s_db, rec_icao(r), &bad));
        printf("\n%u records matched; corrupted page rejected and retry succeeded\n", reference.n_records);
        free(gold); free(copy); free(s_pages.offsets);
        return 0;
    }
    return 1;
}
