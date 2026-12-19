/*
 * cc -std=c11 -D_DARWIN_C_SOURCE -DPK_MAP_ENABLE_MBTILES -I firmware/test/host_stubs \
 *    -I firmware/main firmware/test/test_pk_vector_tile_colors.c firmware/main/pk_tile_cache.c \
 *    firmware/main/pk_map_store.c firmware/main/pk_mbtiles.c firmware/main/pk_pmtiles.c \
 *    firmware/main/pk_mvt.c firmware/main/pk_mvt_labels.c firmware/main/pfd_aa_font.c \
 *    firmware/main/third_party/pk_tinfl.c -lsqlite3 -lz -lm -o /tmp/test_pk_vector_tile_colors
 */
#include <assert.h>
#include <sqlite3.h>
#include <stdio.h>
#include <unistd.h>
#include <zlib.h>
#include "../main/pk_tile_loader.c"

int64_t esp_timer_get_time(void) { return 0; }
bool pk_sdcard_is_mounted(void) { return true; }
pk_sd_state_t pk_sdcard_state(void) { return PK_SD_MOUNTED; }
bool pk_sdcard_media_error(void) { return false; }
bool pk_sdcard_register_pre_unmount_cb(void (*cb)(void)) { (void)cb; return true; }
void pk_ui_toast_show(pk_tr_id_t id, bool error) { (void)id; (void)error; }

static uint16_t framebuffer[PK_DISPLAY_W * PK_DISPLAY_H];

static void create_map(const char *path)
{
    /* Northwest water polygon with an interior hole, in a z10 tile. */
    const uint8_t pbf[] = {
        0x1a, 39, 0x0a, 5, 'w', 'a', 't', 'e', 'r',
        0x12, 26, 0x18, 3, 0x22, 22,
        9, 0, 0, 26, 16, 0, 0, 16, 15, 0, 15,
        9, 4, 11, 26, 0, 8, 8, 0, 0, 7, 15,
        0x28, 16, 0x78, 2,
    };
    uint8_t gzip[128];
    z_stream stream = {0};
    assert(deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 31, 8,
                        Z_DEFAULT_STRATEGY) == Z_OK);
    stream.next_in = (Bytef *)pbf;
    stream.avail_in = sizeof(pbf);
    stream.next_out = gzip;
    stream.avail_out = sizeof(gzip);
    assert(deflate(&stream, Z_FINISH) == Z_STREAM_END);
    const int gzip_size = (int)stream.total_out;
    assert(deflateEnd(&stream) == Z_OK);

    sqlite3 *db;
    sqlite3_stmt *stmt;
    assert(sqlite3_open(path, &db) == SQLITE_OK);
    assert(sqlite3_exec(db,
        "CREATE TABLE metadata(name TEXT, value TEXT);"
        "INSERT INTO metadata VALUES ('format','pbf'),('minzoom','0'),('maxzoom','10');"
        "CREATE TABLE tiles(zoom_level INTEGER,tile_column INTEGER,tile_row INTEGER,tile_data BLOB);",
        NULL, NULL, NULL) == SQLITE_OK);
    assert(sqlite3_prepare_v2(db, "INSERT INTO tiles VALUES(10, 4, 1017, ?1)", -1,
                              &stmt, NULL) == SQLITE_OK);
    assert(sqlite3_bind_blob(stmt, 1, gzip, gzip_size, SQLITE_STATIC) == SQLITE_OK);
    assert(sqlite3_step(stmt) == SQLITE_DONE);
    assert(sqlite3_finalize(stmt) == SQLITE_OK);
    assert(sqlite3_close(db) == SQLITE_OK);
}

static void check_colors(bool night, uint16_t water, uint16_t land)
{
    pk_tile_loader_set_night(night);
    pk_map_route_result_t route;
    assert(pk_tile_loader_route(10, 4, 6, &route));
    assert(route.pack_index == (size_t)night);
    loader_req_t req = {.pack_index = route.pack_index, .z = 10, .x = 4, .y = 6,
                        .view_gen = s_view_gen};
    assert(fetch_vector(&req) == FETCH_OK);

    bool negative;
    assert(pk_tile_loader_try_blit(&route, 4, 6, framebuffer, 3, 7, 0, &negative));
    assert(!negative);
    assert(framebuffer[(7 + 32) * PK_DISPLAY_W + 3 + 8] == water);
    assert(framebuffer[(7 + 64) * PK_DISPLAY_W + 3 + 64] == land);

    const uint16_t *samples;
    uint32_t shift, crop_x, crop_y;
    assert(pk_tile_loader_lock_sample(10, 4, 6, 0, &samples, &shift, &crop_x, &crop_y, &negative));
    assert(shift == 0 && crop_x == 0 && crop_y == 0 && !negative);
    assert(samples[32 * PK_TILE_PIXELS + 8] == water);
    assert(samples[64 * PK_TILE_PIXELS + 64] == land);
    pk_tile_loader_unlock_sample();
}

int main(void)
{
    char dir[] = "test-vector-colors.XXXXXX";
    assert(mkdtemp(dir));
    char path[sizeof(dir) + 12];
    snprintf(path, sizeof(path), "%s/map.mbtiles", dir);
    create_map(path);
    s_lock = xSemaphoreCreateMutex();
    s_io_lock = xSemaphoreCreateMutex();
    assert(pk_map_store_scan(&s_store, dir) == 1);
    pk_tile_cache_init(&s_cache);

    /* Expected swapped words for the reviewed water/land palette.
     * They differ from their native, complemented, and R/B-swapped forms. */
    check_colors(false, 0xdbbe, 0x7bef);
    check_colors(true, 0x4a32, 0x6621);
    pk_map_route_result_t route;
    bool negative;
    pk_tile_loader_set_night(false);
    assert(pk_tile_loader_route(10, 4, 6, &route));
    assert(pk_tile_loader_try_blit(&route, 4, 6, framebuffer, 0, 0, 0, &negative));
    assert(framebuffer[32 * PK_DISPLAY_W + 8] == 0xdbbe);

    pk_tile_cache_deinit(&s_cache);
    pk_map_store_invalidate(&s_store);
    vSemaphoreDelete(s_lock);
    vSemaphoreDelete(s_io_lock);
    assert(unlink(path) == 0 && rmdir(dir) == 0);
    puts("vector tile colors: PASS");
}
