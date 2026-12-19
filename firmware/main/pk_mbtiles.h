#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct sqlite3;
struct sqlite3_stmt;

typedef struct {
    struct sqlite3 *db;
    struct sqlite3_stmt *tile;
    /* Owned by the positioned statement until reset or finalize. */
    const uint8_t *row_data;
    size_t row_size;
    uint32_t row_x, row_y;
    uint8_t row_z;
} pk_mbtiles_t;

typedef enum {
    PK_MBTILES_FOUND,
    PK_MBTILES_MISSING,
    PK_MBTILES_INVALID_TILE,
    PK_MBTILES_ERROR,
} pk_mbtiles_result_t;

/* Reader access is serialized by the map loader. Zero-initialize before use. */
bool pk_mbtiles_open(pk_mbtiles_t *reader, const char *path);
bool pk_mbtiles_metadata(pk_mbtiles_t *reader, double bounds[4],
                        uint8_t *min_zoom, uint8_t *max_zoom);
void pk_mbtiles_close(pk_mbtiles_t *reader);
pk_mbtiles_result_t pk_mbtiles_read(pk_mbtiles_t *reader, uint8_t z, uint32_t x,
                                  uint32_t y, const uint8_t **data, size_t *size);

/* V5 file access uses signed 32-bit lseek offsets. */
#define PK_MBTILES_MAX_FILE_BYTES INT32_MAX
/* Bound memory consumed by one tile, independent of gzip ISIZE and SQLite. */
#define PK_MBTILES_MAX_TILE_BYTES (1024u * 1024u)
#define PK_MBTILES_MAX_PBF_BYTES  (4u * 1024u * 1024u)
pk_mbtiles_result_t pk_mbtiles_inflate(const uint8_t *gzip, size_t size,
                                      uint8_t **pbf, size_t *pbf_size);
