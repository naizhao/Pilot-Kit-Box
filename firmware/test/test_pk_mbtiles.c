/*
 * cc -Wall -Wextra -Werror -DPK_MAP_ENABLE_MBTILES -Ifirmware/main \
 *    firmware/test/test_pk_mbtiles.c firmware/main/pk_map_store.c \
 *    firmware/main/pk_mbtiles.c firmware/main/pk_pmtiles.c firmware/main/pk_mvt.c \
 *    firmware/main/third_party/pk_tinfl.c -lsqlite3 -lz -lm -o /tmp/test_pk_mbtiles
 */
#include "pk_map_store.h"
#include "pk_mvt.h"

#include <assert.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <zlib.h>

static void make_pack(const char *path, int max_zoom, const char *tiles)
{
    sqlite3 *db = NULL;
    assert(sqlite3_open(path, &db) == SQLITE_OK);
    char *sql = sqlite3_mprintf(
        "CREATE TABLE metadata(name TEXT, value TEXT);"
        "INSERT INTO metadata VALUES ('format','pbf'),('minzoom','0'),('maxzoom','%d');"
        "CREATE TABLE tiles(zoom_level INTEGER,tile_column INTEGER,tile_row INTEGER,tile_data BLOB);"
        "CREATE UNIQUE INDEX tile_index ON tiles(zoom_level,tile_column,tile_row);"
        "%s", max_zoom, tiles);
    assert(sql && sqlite3_exec(db, sql, NULL, NULL, NULL) == SQLITE_OK);
    sqlite3_free(sql);
    assert(sqlite3_close(db) == SQLITE_OK);
}

static int interrupt_query(void *unused)
{
    (void)unused;
    return 1;
}

int main(void)
{
    char dir[] = "test-mbtiles.XXXXXX";
    assert(mkdtemp(dir));
    char regional[sizeof(dir) + 24], global[sizeof(dir) + 24];
    snprintf(regional, sizeof(regional), "%s/regional.mbtiles", dir);
    snprintf(global, sizeof(global), "%s/global.mbtiles", dir);
    make_pack(regional, 10, "INSERT INTO tiles VALUES (1,0,1,X'1F8B080103000000000000000000000000000000');");
    make_pack(global, 4, "INSERT INTO tiles VALUES (2,1,3,X'1F8B080102000000000000000000000000000000'),"
                        "(2,1,0,X'1F8B080109000000000000000000000000000000');");

    uint8_t gzip[128], *pbf;
    size_t pbf_size;
    /* Northwest water polygon in a parent tile, including an interior hole. */
    const uint8_t input[] = {
        0x1a, 39, 0x0a, 5, 'w', 'a', 't', 'e', 'r',
        0x12, 26, 0x18, 3, 0x22, 22,
        9, 0, 0, 26, 16, 0, 0, 16, 15, 0, 15,
        9, 4, 11, 26, 0, 8, 8, 0, 0, 7, 15,
        0x28, 16, 0x78, 2,
    };
    z_stream stream = {0};
    assert(deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 31, 8,
                        Z_DEFAULT_STRATEGY) == Z_OK);
    stream.next_in = (Bytef *)input;
    stream.avail_in = sizeof(input);
    stream.next_out = gzip;
    stream.avail_out = sizeof(gzip);
    assert(deflate(&stream, Z_FINISH) == Z_STREAM_END);
    size_t gzip_size = stream.total_out;
    assert(deflateEnd(&stream) == Z_OK);
    assert(pk_mbtiles_inflate(gzip, gzip_size, &pbf, &pbf_size) == PK_MBTILES_FOUND);
    assert(pbf_size == sizeof(input) && pbf[0] == input[0] && pbf[1] == input[1]);
    free(pbf);
    gzip[gzip_size - 8] ^= 1;
    assert(pk_mbtiles_inflate(gzip, gzip_size, &pbf, &pbf_size) == PK_MBTILES_INVALID_TILE);
    gzip[gzip_size - 8] ^= 1;

    sqlite3 *db;
    sqlite3_stmt *write;
    assert(sqlite3_open(regional, &db) == SQLITE_OK);
    assert(sqlite3_prepare_v2(db, "INSERT INTO tiles VALUES(10, 4, 1017, ?1)", -1,
                              &write, NULL) == SQLITE_OK);
    assert(sqlite3_bind_blob(write, 1, gzip, (int)gzip_size, SQLITE_STATIC) == SQLITE_OK);
    assert(sqlite3_step(write) == SQLITE_DONE);
    assert(sqlite3_finalize(write) == SQLITE_OK);
    assert(sqlite3_close(db) == SQLITE_OK);

    /* A valid database under an AppleDouble name must never enter the catalog. */
    char hidden[sizeof(dir) + 24];
    snprintf(hidden, sizeof(hidden), "%s/._regional.mbtiles", dir);
    assert(link(regional, hidden) == 0);
    pk_map_store_t store = {0};
    assert(pk_map_store_scan(&store, dir) == 2);
    pk_map_route_result_t route;
    const uint8_t *data;
    size_t size;
    assert(pk_map_store_read_vector(&store, 2, 1, 0, 0, &data, &size, &route) ==
           PK_MAP_VECTOR_OK);
    assert(size == 20 && data[4] == 2 && route.actual_z == 2 && route.scale == 1);
    assert(pk_map_store_read_vector(&store, 3, 0, 1, 0, &data, &size, &route) ==
           PK_MAP_VECTOR_OK);
    assert(size == 20 && data[4] == 3 && route.actual_z == 1 && route.scale == 4);
    assert(pk_map_store_read_vector(&store, 3, 0, 1, 2, &data, &size, &route) ==
           PK_MAP_VECTOR_ABSENT);
    assert(pk_map_store_read_vector(&store, 11, 8, 12, 0, &data, &size, &route) ==
           PK_MAP_VECTOR_OK);
    assert(route.actual_z == 10 && route.actual_y == 6 && route.scale == 2);
    /* Two child tiles reuse the same source row. Count actual SQL executions. */
    sqlite3_stmt *statement = store.vector_reader.tile;
    int runs = sqlite3_stmt_status(statement, SQLITE_STMTSTATUS_RUN, 0);
    assert(pk_map_store_read_vector(&store, 11, 9, 12, 0, &data, &size, &route) ==
           PK_MAP_VECTOR_OK);
    assert(route.actual_z == 10 && route.actual_x == 4 && route.actual_y == 6);
    assert(sqlite3_stmt_status(statement, SQLITE_STMTSTATUS_RUN, 0) == runs);
    assert(pk_mbtiles_read(&store.vector_reader, 10, 4, 7, &data, &size) == PK_MBTILES_MISSING);
    assert(pk_mbtiles_read(&store.vector_reader, 10, 4, 6, &data, &size) == PK_MBTILES_FOUND);
    assert(sqlite3_stmt_status(statement, SQLITE_STMTSTATUS_RUN, 0) == runs + 2);
    sqlite3_progress_handler(store.vector_reader.db, 1, interrupt_query, NULL);
    assert(pk_mbtiles_read(&store.vector_reader, 10, 4, 7, &data, &size) == PK_MBTILES_ERROR);
    sqlite3_progress_handler(store.vector_reader.db, 0, NULL, NULL);
    runs = sqlite3_stmt_status(statement, SQLITE_STMTSTATUS_RUN, 0);
    assert(pk_mbtiles_read(&store.vector_reader, 10, 4, 6, &data, &size) == PK_MBTILES_FOUND);
    assert(sqlite3_stmt_status(statement, SQLITE_STMTSTATUS_RUN, 0) == runs + 1);
    assert(pk_mbtiles_inflate(data, size, &pbf, &pbf_size) == PK_MBTILES_FOUND);
    static uint16_t pixels[256 * 256];
    assert(pk_mvt_render(pbf, pbf_size, 11, 8, 12, route.actual_z, route.actual_x,
                         route.actual_y, false, pixels, NULL, NULL) == PK_MVT_OK);
    assert(pixels[32 * 256 + 8] != pixels[128 * 256 + 128]);
    uint16_t day = pixels[32 * 256 + 8];
    assert(pk_mvt_render(pbf, pbf_size, 11, 8, 12, route.actual_z, route.actual_x,
                         route.actual_y, true, pixels, NULL, NULL) == PK_MVT_OK);
    assert(pixels[32 * 256 + 8] != day);
    free(pbf);
    /* Verify warm SQLite reader pool reuses handles across alternating packs
     * (prevents open/close thrash when overlapping airport packs fall back to global). */
    sqlite3 *reg_db = store.vector_reader.db;
    assert(reg_db != NULL);
    assert(pk_map_store_read_vector(&store, 2, 1, 0, 0, &data, &size, &route) ==
           PK_MAP_VECTOR_OK && data[4] == 2);
    sqlite3 *glob_db = store.vector_reader.db;
    assert(glob_db != NULL && glob_db != reg_db);
    assert(pk_map_store_read_vector(&store, 11, 8, 12, 0, &data, &size, &route) ==
           PK_MAP_VECTOR_OK);
    assert(store.vector_reader.db == reg_db);
    assert(pk_map_store_read_vector(&store, 2, 1, 0, 0, &data, &size, &route) ==
           PK_MAP_VECTOR_OK && data[4] == 2);
    assert(store.vector_reader.db == glob_db);

    pk_map_store_close_files(&store);
    pk_map_store_close_files(&store);
    assert(store.vector_reader.db == NULL);
    for (size_t i = 0; i < PK_MAP_VECTOR_POOL_SIZE; i++)
        assert(store.vector_pool[i].db == NULL);
    assert(store.count == 2);
    assert(pk_map_store_read_vector(&store, 2, 1, 0, 0, &data, &size, &route) ==
           PK_MAP_VECTOR_RETRY);
    pk_map_store_invalidate(&store);
    assert(pk_map_store_scan(&store, dir) == 2);
    assert(pk_map_store_read_vector(&store, 2, 1, 0, 0, &data, &size, &route) ==
           PK_MAP_VECTOR_OK && data[4] == 2);
    pk_map_store_invalidate(&store);
    assert(unlink(hidden) == 0 && unlink(regional) == 0 && unlink(global) == 0 && rmdir(dir) == 0);
    return 0;
}
