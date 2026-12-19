#include "pk_mbtiles.h"

#include <math.h>
#include <sqlite3.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#if defined(ESP_PLATFORM)
#include "esp_heap_caps.h"
#include "esp_sqlite3.h"
#include "esp_rom_crc.h"
#include "miniz.h"
#else
#include "third_party/pk_tinfl.h"
#include <zlib.h>
#endif

static const char TILE_SQL[] =
    "SELECT tile_data FROM tiles"
    " WHERE zoom_level = ?1 AND tile_column = ?2 AND tile_row = ?3 LIMIT 1";

void pk_mbtiles_close(pk_mbtiles_t *reader)
{
    sqlite3_finalize(reader->tile);
    sqlite3_close(reader->db);
    *reader = (pk_mbtiles_t){0};
}

bool pk_mbtiles_open(pk_mbtiles_t *reader, const char *path)
{
    struct stat info;
    if (stat(path, &info) != 0 || !S_ISREG(info.st_mode) ||
        info.st_size <= 0 || (uint64_t)info.st_size > PK_MBTILES_MAX_FILE_BYTES) return false;
#if defined(ESP_PLATFORM)
    if (esp_sqlite3_init() != ESP_OK) return false;
#endif
    if (sqlite3_open_v2(path, &reader->db, SQLITE_OPEN_READONLY, NULL) == SQLITE_OK) {
        /* SQLite may allocate a whole BLOB before column_bytes() returns. */
        sqlite3_limit(reader->db, SQLITE_LIMIT_LENGTH, PK_MBTILES_MAX_PBF_BYTES);
        if (sqlite3_db_config(reader->db, SQLITE_DBCONFIG_TRUSTED_SCHEMA, 0, NULL) == SQLITE_OK &&
            sqlite3_exec(reader->db, "PRAGMA cache_size=-256; PRAGMA temp_store=MEMORY;",
                         NULL, NULL, NULL) == SQLITE_OK &&
            sqlite3_prepare_v2(reader->db, TILE_SQL, -1, &reader->tile, NULL) == SQLITE_OK) {
            return true;
        }
    }
    pk_mbtiles_close(reader);
    return false;
}

static bool parse_zoom(const char *value, uint8_t *zoom)
{
    char *end;
    long n = strtol(value, &end, 10);
    if (end == value || *end || n < 0 || n > 30) return false;
    *zoom = (uint8_t)n;
    return true;
}

static bool parse_bounds(const char *value, double bounds[4])
{
    double limits[] = {180, 90, 180, 90};
    for (unsigned i = 0; i < 4; i++) {
        char *end;
        bounds[i] = strtod(value, &end);
        if (end == value || !isfinite(bounds[i]) || fabs(bounds[i]) > limits[i] ||
            *end != (i == 3 ? '\0' : ',')) return false;
        value = end + 1;
    }
    return bounds[0] <= bounds[2] && bounds[1] <= bounds[3];
}

static bool read_edge_zoom(sqlite3 *db, const char *query, uint8_t *zoom)
{
    sqlite3_stmt *stmt = NULL;
    bool ok = sqlite3_prepare_v2(db, query, -1, &stmt, NULL) == SQLITE_OK &&
              sqlite3_step(stmt) == SQLITE_ROW &&
              sqlite3_column_type(stmt, 0) == SQLITE_INTEGER;
    sqlite3_int64 value = ok ? sqlite3_column_int64(stmt, 0) : -1;
    sqlite3_finalize(stmt);
    if (value < 0 || value > 30) return false;
    *zoom = (uint8_t)value;
    return true;
}

bool pk_mbtiles_metadata(pk_mbtiles_t *reader, double bounds[4],
                        uint8_t *min_zoom, uint8_t *max_zoom)
{
    bounds[0] = -180; bounds[1] = -90; bounds[2] = 180; bounds[3] = 90;
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(reader->db, "SELECT name, value FROM metadata "
                           "WHERE name IN ('format','bounds','minzoom','maxzoom')",
                           -1, &stmt, NULL) != SQLITE_OK) return false;

    bool vector = false, have_min = false, have_max = false, valid = true;
    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        const char *name = (const char *)sqlite3_column_text(stmt, 0);
        const char *value = (const char *)sqlite3_column_text(stmt, 1);
        if (!name || !value) { valid = false; break; }
        if (strcmp(name, "format") == 0) {
            vector = strcmp(value, "pbf") == 0;
        } else if (strcmp(name, "bounds") == 0) {
            if (!parse_bounds(value, bounds)) { valid = false; break; }
        } else if (strcmp(name, "minzoom") == 0) {
            have_min = parse_zoom(value, min_zoom);
            if (!have_min) { valid = false; break; }
        } else if (strcmp(name, "maxzoom") == 0) {
            have_max = parse_zoom(value, max_zoom);
            if (!have_max) { valid = false; break; }
        }
    }
    sqlite3_finalize(stmt);
    if (!valid || rc != SQLITE_DONE || !vector) return false;
    return (have_min || read_edge_zoom(reader->db,
               "SELECT zoom_level FROM tiles ORDER BY zoom_level LIMIT 1", min_zoom)) &&
           (have_max || read_edge_zoom(reader->db,
               "SELECT zoom_level FROM tiles ORDER BY zoom_level DESC LIMIT 1", max_zoom)) &&
           *min_zoom <= *max_zoom;
}

pk_mbtiles_result_t pk_mbtiles_read(pk_mbtiles_t *reader, uint8_t z, uint32_t x,
                                  uint32_t y, const uint8_t **data, size_t *size)
{
    if (reader->row_data && reader->row_z == z && reader->row_x == x && reader->row_y == y) {
        *data = reader->row_data;
        *size = reader->row_size;
        return PK_MBTILES_FOUND;
    }
    sqlite3_stmt *tile = reader->tile;
    reader->row_data = NULL;
    sqlite3_reset(tile);
    if (z > 30 || x >= (1u << z) || y >= (1u << z)) return PK_MBTILES_MISSING;
    uint32_t tms_y = (1u << z) - 1u - y;
    if (sqlite3_bind_int(tile, 1, z) != SQLITE_OK ||
        sqlite3_bind_int64(tile, 2, x) != SQLITE_OK ||
        sqlite3_bind_int64(tile, 3, tms_y) != SQLITE_OK) return PK_MBTILES_ERROR;

    int rc = sqlite3_step(tile);
    if (rc == SQLITE_ROW) {
        int length = sqlite3_column_bytes(tile, 0);
        const uint8_t *blob = sqlite3_column_blob(tile, 0);
        if (blob && length >= 20 && (unsigned)length <= PK_MBTILES_MAX_TILE_BYTES && blob[0] == 0x1f && blob[1] == 0x8b && blob[2] == 8) {
            reader->row_z = z;
            reader->row_x = x;
            reader->row_y = y;
            reader->row_data = blob;
            reader->row_size = (size_t)length;
            *data = blob;
            *size = (size_t)length;
            return PK_MBTILES_FOUND;
        }
        sqlite3_reset(tile);
        return PK_MBTILES_INVALID_TILE;
    }
    sqlite3_reset(tile);
    return rc == SQLITE_DONE ? PK_MBTILES_MISSING : PK_MBTILES_ERROR;
}

static uint32_t read_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 |
           (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

pk_mbtiles_result_t pk_mbtiles_inflate(const uint8_t *gzip, size_t size,
                                      uint8_t **pbf, size_t *pbf_size)
{
    *pbf = NULL;
    *pbf_size = 0;
    if (size < 20 || size > PK_MBTILES_MAX_TILE_BYTES || gzip[0] != 0x1f ||
        gzip[1] != 0x8b || gzip[2] != 8 || (gzip[3] & 0xe0)) return PK_MBTILES_INVALID_TILE;

    const size_t footer = size - 8;
    const uint8_t flags = gzip[3];
    size_t pos = 10;
    if (flags & 4) {
        pos += 2 + (size_t)(gzip[10] | gzip[11] << 8);
        if (pos >= footer) return PK_MBTILES_INVALID_TILE;
    }
    for (unsigned flag = 8; flag <= 16; flag <<= 1) {
        if (flags & flag) {
            const uint8_t *end = memchr(gzip + pos, 0, footer - pos);
            if (!end) return PK_MBTILES_INVALID_TILE;
            pos = (size_t)(end - gzip) + 1;
        }
    }
    if (flags & 2) pos += 2;
    if (pos >= footer) return PK_MBTILES_INVALID_TILE;
    uint32_t expected = read_le32(gzip + footer + 4);
    if (expected > PK_MBTILES_MAX_PBF_BYTES) return PK_MBTILES_INVALID_TILE;

#if defined(ESP_PLATFORM)
    uint8_t *output = heap_caps_malloc(expected ? expected : 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    tinfl_decompressor *decompressor = heap_caps_malloc(sizeof(*decompressor), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    uint8_t *output = malloc(expected ? expected : 1);
    tinfl_decompressor *decompressor = malloc(sizeof(*decompressor));
#endif
    if (!output || !decompressor) {
        free(output);
        free(decompressor);
        return PK_MBTILES_ERROR;
    }

    tinfl_init(decompressor);
    size_t consumed = footer - pos;
    size_t produced = expected;
    tinfl_status status = tinfl_decompress(decompressor, gzip + pos, &consumed,
                                           output, output, &produced,
                                           TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    free(decompressor);
#if defined(ESP_PLATFORM)
    uint32_t crc = esp_rom_crc32_le(0, output, produced);
#else
    uint32_t crc = (uint32_t)crc32(0, output, (uInt)produced);
#endif
    if (status != TINFL_STATUS_DONE || consumed != footer - pos ||
        produced != expected || crc != read_le32(gzip + footer)) {
        free(output);
        return PK_MBTILES_INVALID_TILE;
    }
    *pbf = output;
    *pbf_size = produced;
    return PK_MBTILES_FOUND;
}
