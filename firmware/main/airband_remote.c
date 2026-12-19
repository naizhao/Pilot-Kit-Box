#include "airband_remote.h"
#include "airband.h"
#include "airband_recording_store.h"
#include "pk_sdcard.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

enum { OK, PENDING, INVALID, OFFLINE, UNCONFIRMED, NO_SD, CHANGED, NOT_FOUND, IO_ERROR };
static TaskHandle_t s_task;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static uint32_t s_epoch;
static uint8_t s_request[17];
static uint16_t s_mtu;
static uint8_t s_response[245] = {1};
static size_t s_size = 5;
static pk_airband_recording_snapshot_t s_snapshot;
static uint32_t s_snapshot_epoch;
static uint32_t s_snapshot_id;
static uint32_t s_mount;
static uint32_t s_catalog_change;

static uint32_t u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void put32(uint8_t *p, uint32_t value)
{
    for (unsigned i = 0; i < 4; i++) p[i] = (uint8_t)(value >> (8 * i));
}

static void *alloc_snapshot(void *ctx, size_t size)
{
    (void)ctx;
    return heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

static void release_snapshot(void *ctx, void *value)
{
    (void)ctx;
    heap_caps_free(value);
}

static bool live(uint32_t epoch)
{
    portENTER_CRITICAL(&s_mux);
    bool valid = epoch == s_epoch;
    portEXIT_CRITICAL(&s_mux);
    return valid;
}

static uint8_t tune(const uint8_t *request, uint8_t *value, uint32_t epoch)
{
    const bool changing = request[1] == 2;
    const uint32_t target = changing ? u32(request + 4) : 0;
    uint32_t channel, carrier;
    if (changing) {
        if (!pk_airband_get_confirmed_channel(&channel, &carrier)) return OFFLINE;
        if (!live(epoch) || !pk_airband_set_channel(target)) return INVALID;
    }
    /* The RF task has a 1 s diagnostic publication interval. Leave a second
       interval for scheduling or reconfiguration, bounded outside the host. */
    for (unsigned n = 0; n < (changing ? 100u : 1u) && live(epoch); n++) {
        if (pk_airband_get_confirmed_channel(&channel, &carrier) &&
            (!changing || channel == target)) {
            put32(value, channel);
            put32(value + 4, carrier);
            return OK;
        }
        if (!changing) return OFFLINE;
        pk_airband_control_status_t state;
        if (!pk_airband_control_get(&state) || state.scanning ||
            state.requested_channel_khz != target) return UNCONFIRMED;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return UNCONFIRMED;
}

static uint8_t read_catalog(uint8_t *value)
{
    pk_airband_recording_snapshot_release(&s_snapshot);
    s_mount = 0;
    if (!pk_sdcard_io_acquire()) return NO_SD;
    const uint32_t mount = pk_sdcard_mount_generation();
    const uint32_t change = pk_airband_recording_store_change();
    const pk_airband_recording_allocator_t allocator = {
        .alloc = alloc_snapshot, .release = release_snapshot,
    };
    char directory[PK_AIRBAND_RECORDING_PATH_MAX];
    const int count = snprintf(directory, sizeof(directory), "%s/airband", pk_sdcard_mount_point());
    const pk_airband_recording_scan_result_t scan = count < 0 ||
        (size_t)count >= sizeof(directory) ? PK_AIRBAND_RECORDING_SCAN_INVALID :
        pk_airband_recording_scan_directory(directory, &allocator, &s_snapshot);
    const bool same = mount == pk_sdcard_mount_generation() &&
                      change == pk_airband_recording_store_change();
    pk_sdcard_io_release();
    if (!same || scan == PK_AIRBAND_RECORDING_SCAN_CHANGED) return CHANGED;
    if (scan != PK_AIRBAND_RECORDING_SCAN_OK &&
        scan != PK_AIRBAND_RECORDING_SCAN_NOT_FOUND) return IO_ERROR;
    s_mount = mount;
    s_catalog_change = change;
    if (++s_snapshot_id == 0) ++s_snapshot_id;
    put32(value, s_snapshot_id);
    put32(value + 4, (uint32_t)s_snapshot.count);
    return OK;
}

static bool same_catalog(void)
{
    return s_mount == pk_sdcard_mount_generation() &&
           s_catalog_change == pk_airband_recording_store_change();
}

static uint8_t recording(const uint8_t *request, uint8_t *value,
                         uint16_t mtu, size_t *payload)
{
    if (!pk_sdcard_is_mounted()) return NO_SD;
    const uint32_t snapshot = u32(request + 4);
    if (snapshot == 0 || snapshot != s_snapshot_id || !same_catalog()) return CHANGED;
    const uint32_t index = u32(request + 8);
    if (index >= s_snapshot.count) return NOT_FOUND;
    const pk_airband_recording_entry_t *entry = &s_snapshot.entries[index];
    if (entry->file_bytes > UINT32_MAX) return INVALID;
    const bool read = request[1] == 0x12;
    const uint32_t offset = read ? u32(request + 12) : 0;
    if (read && offset >= entry->file_bytes) return INVALID;
    if (!pk_sdcard_io_acquire()) return NO_SD;
    uint8_t status = CHANGED;
    struct stat st;
    if (same_catalog() && stat(entry->path, &st) == 0 &&
        (uint64_t)st.st_size == entry->file_bytes && st.st_mtime == entry->mtime_sec) {
        if (!read) {
            put32(value, entry->name.channel_khz);
            put32(value + 4, entry->name.carrier_hz);
            put32(value + 8, (uint32_t)entry->file_bytes);
            value[12] = entry->id.interrupted;
            *payload = 13;
            status = OK;
        } else {
            FILE *fp = fopen(entry->path, "rb");
            size_t len = request[16];
            if (len > mtu - 6u) len = mtu - 6u;
            if (len > entry->file_bytes - offset) len = entry->file_bytes - offset;
            status = IO_ERROR;
            if (fp != NULL) {
                if (fseeko(fp, (off_t)offset, SEEK_SET) == 0 &&
                    fread(value, 1, len, fp) == len) {
                    *payload = len;
                    status = OK;
                }
                fclose(fp);
            }
        }
    }
    if (!same_catalog() || (status == OK &&
        (stat(entry->path, &st) != 0 || (uint64_t)st.st_size != entry->file_bytes ||
         st.st_mtime != entry->mtime_sec))) status = CHANGED;
    pk_sdcard_io_release();
    return status;
}

static void worker(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        uint8_t request[17];
        uint8_t response[245];
        portENTER_CRITICAL(&s_mux);
        const uint32_t epoch = s_epoch;
        const uint16_t mtu = s_mtu;
        memcpy(request, s_request, sizeof(request));
        const bool pending = s_response[4] == PENDING;
        portEXIT_CRITICAL(&s_mux);
        if (s_snapshot_epoch != epoch) {
            pk_airband_recording_snapshot_release(&s_snapshot);
            s_snapshot_epoch = epoch;
            s_mount = 0;
        }
        if (!pending) continue;
        memcpy(response, request, 4);
        size_t payload = 8;
        switch (request[1]) {
        case 1:
        case 2: response[4] = tune(request, response + 5, epoch); break;
        case 0x10: response[4] = read_catalog(response + 5); break;
        default: response[4] = recording(request, response + 5, mtu, &payload); break;
        }
        ESP_LOGI("airband_remote", "opcode=0x%02x status=%u", request[1], response[4]);
        size_t length = 5 + (response[4] == OK ? payload : 0);
        portENTER_CRITICAL(&s_mux);
        if (s_epoch == epoch) {
            memcpy(s_response, response, length);
            s_size = length;
        }
        portEXIT_CRITICAL(&s_mux);
    }
}

bool pk_airband_remote_start(void)
{
    return s_task != NULL ||
           xTaskCreateWithCaps(
               worker, "airband_remote", 6144, NULL, 3, &s_task,
               MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT) == pdPASS;
}

void pk_airband_remote_reset(void)
{
    portENTER_CRITICAL(&s_mux);
    s_epoch++;
    memset(s_response + 1, 0, 4);
    s_size = 5;
    portEXIT_CRITICAL(&s_mux);
    if (s_task != NULL) xTaskNotifyGive(s_task);
}

bool pk_airband_remote_request(const uint8_t *bytes, size_t length, uint16_t mtu)
{
    if (s_task == NULL || mtu < 23 || length < 4 || bytes[0] != 1 ||
        (bytes[2] == 0 && bytes[3] == 0)) return false;
    switch (bytes[1]) {
    case 1: case 0x10: if (length != 4) return false; break;
    case 2: if (length != 8) return false; break;
    case 0x11: if (length != 12) return false; break;
    case 0x12:
        if (length != 17 || bytes[16] == 0 || bytes[16] > 240) return false;
        break;
    default: return false;
    }
    portENTER_CRITICAL(&s_mux);
    const bool busy = s_response[4] == PENDING;
    if (!busy) {
        memcpy(s_request, bytes, length);
        s_mtu = mtu;
        memcpy(s_response, bytes, 4);
        s_response[4] = PENDING;
        s_size = 5;
    }
    portEXIT_CRITICAL(&s_mux);
    if (!busy) xTaskNotifyGive(s_task);
    return !busy;
}

size_t pk_airband_remote_response(uint8_t out[245])
{
    portENTER_CRITICAL(&s_mux);
    const size_t length = s_size;
    memcpy(out, s_response, length);
    portEXIT_CRITICAL(&s_mux);
    return length;
}
