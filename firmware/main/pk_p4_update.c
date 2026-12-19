#include "pk_p4_update.h"
#include "fw_identity.h"
#include "pk_boot_health.h"
#include "pk_fw_identity.h"
#include "pk_fw_manifest.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef PK_P4_UPDATE_HOST_TEST
#include "adsb_link_task.h"
#include "display.h"
#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_chip_info.h"
#include "esp_heap_caps.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "pk_board.h"
#include "pk_firmware_update_internal.h"
#include "pk_sdcard.h"
#include "psa/crypto.h"
typedef esp_partition_t update_partition_t;
typedef psa_hash_operation_t update_hash_t;
static portMUX_TYPE s_update_lock = portMUX_INITIALIZER_UNLOCKED;
#define UPDATE_LOCK() portENTER_CRITICAL(&s_update_lock)
#define UPDATE_UNLOCK() portEXIT_CRITICAL(&s_update_lock)
static esp_ota_handle_t s_ota_handle;
static bool update_platform_hash_start(update_hash_t *h) {
    *h = (psa_hash_operation_t)PSA_HASH_OPERATION_INIT;
    return psa_crypto_init() == PSA_SUCCESS &&
           psa_hash_setup(h, PSA_ALG_SHA_256) == PSA_SUCCESS;
}
static bool update_platform_hash_add(update_hash_t *h, const void *p,
                                     size_t n) {
    return psa_hash_update(h, p, n) == PSA_SUCCESS;
}
static bool update_platform_hash_end(update_hash_t *h, uint8_t out[32]) {
    size_t n = 0;
    return psa_hash_finish(h, out, 32, &n) == PSA_SUCCESS && n == 32;
}
static void update_platform_hash_abort(update_hash_t *h) {
    (void)psa_hash_abort(h);
}
static bool update_platform_supported(void) {
    return pk_board_profile() == PK_BOARD_PROFILE_V5;
}
static bool update_platform_claim(void) {
    return pk_firmware_update_claim(PK_UPDATE_OWNER_P4);
}
static void update_platform_unclaim(void) {
    pk_firmware_update_release(PK_UPDATE_OWNER_P4);
}
static bool update_platform_acquire(void) {
    return pk_sdcard_io_acquire();
}
static void update_platform_release(void) {
    pk_sdcard_io_release();
}
static uint32_t update_platform_generation(void) {
    return pk_sdcard_mount_generation();
}
static bool update_platform_available(uint32_t gen) {
    return pk_sdcard_is_mounted() && pk_sdcard_mount_generation() == gen;
}
static bool update_platform_scan(void) {
    return pk_sweep_running();
}
static const update_partition_t *update_platform_slot(void) {
    return esp_ota_get_next_update_partition(NULL);
}
static const update_partition_t *update_platform_bad(void) {
    return esp_ota_get_last_invalid_partition();
}
static bool update_platform_read(const update_partition_t *p, uint32_t at,
                                 void *data, size_t n) {
    return esp_partition_read(p, at, data, n) == ESP_OK;
}
static FILE *update_platform_open(uint8_t component) {
    const char *path = component == 255 ? PK_FW_MANIFEST_PATH
                       : component == 0 ? PK_FW_P4_PATH
                       : component == 1 ? PK_FW_RP_PATH
                                        : PK_FW_CC13_PATH;
    return fopen(path, "rb");
}
static bool update_platform_header(const uint8_t *p, size_t n,
                                   const pk_fw_manifest_entry_t *entry) {
    if (n < sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t) +
                sizeof(esp_app_desc_t))
        return false;
    esp_image_header_t header;
    memcpy(&header, p, sizeof header);
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    if (header.magic != ESP_IMAGE_HEADER_MAGIC ||
        header.chip_id != ESP_CHIP_ID_ESP32P4 ||
        chip.revision < header.min_chip_rev_full ||
        (header.max_chip_rev_full && chip.revision > header.max_chip_rev_full))
        return false;
    esp_app_desc_t desc;
    memcpy(&desc, p + sizeof header + sizeof(esp_image_segment_header_t),
           sizeof desc);
    if (desc.magic_word != ESP_APP_DESC_MAGIC_WORD ||
        !memchr(desc.version, 0, sizeof desc.version))
        return false;
    pk_fw_semver_t version, want = {entry->version.major, entry->version.minor,
                                    entry->version.patch};
    return pk_fw_semver_parse(desc.version, strlen(desc.version), &version) &&
           pk_fw_semver_compare(&version, &want) == 0;
}
static bool update_platform_begin(const update_partition_t *p, size_t n) {
    return esp_ota_begin(p, n, &s_ota_handle) == ESP_OK;
}
static bool update_platform_write(const void *p, size_t n) {
    return esp_ota_write(s_ota_handle, p, n) == ESP_OK;
}
static bool update_platform_end(void) {
    return esp_ota_end(s_ota_handle) == ESP_OK;
}
static void update_platform_abort(void) {
    (void)esp_ota_abort(s_ota_handle);
}
static bool update_platform_set_boot(const update_partition_t *p) {
    return esp_ota_set_boot_partition(p) == ESP_OK;
}
static void update_platform_reboot(void) {
    pk_display_panel_off();
    esp_restart();
}
static void update_platform_yield(void) {
    vTaskDelay(1);
}
static void update_task(void *arg);
static bool update_platform_spawn(void) {
    /* Pin OTA-writer stack to HP-DRAM (ESP-IDF #19020); paired with
     * vTaskDeleteWithCaps(NULL) at update_task exit. */
    return xTaskCreateWithCaps(
               update_task, "p4_update", 6144, NULL, 4, NULL,
               MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT) == pdPASS;
}
#else
#define UPDATE_LOCK() ((void)0)
#define UPDATE_UNLOCK() ((void)0)
#endif

static pk_p4_update_status_t s_update_status;
static bool s_update_cancel, s_update_confirmed, s_update_initialized;
static bool s_update_have_expected;
static pk_fw_manifest_entry_t s_update_expected;
static void update_state(pk_p4_update_state_t state, const char *error) {
    UPDATE_LOCK();
    s_update_status.state = state;
    snprintf(s_update_status.error, sizeof s_update_status.error, "%s",
             error ? error : "");
    UPDATE_UNLOCK();
}
void pk_p4_update_status(pk_p4_update_status_t *out) {
    if (!out)
        return;
    UPDATE_LOCK();
    *out = s_update_status;
    UPDATE_UNLOCK();
}
void pk_p4_update_cancel(void) {
    UPDATE_LOCK();
    s_update_cancel = true;
    UPDATE_UNLOCK();
}
void pk_p4_update_pre_unmount(void) {
    pk_p4_update_cancel();
}
static bool update_continue(uint32_t gen) {
    UPDATE_LOCK();
    bool cancel = s_update_cancel;
    UPDATE_UNLOCK();
    return !cancel && update_platform_available(gen);
}
bool pk_p4_update_init(void) {
    if (!update_platform_supported())
        return false;
    /* All FILE handles close before the short-lived SD I/O lease is released.
     */
    UPDATE_LOCK();
    memset(&s_update_status, 0, sizeof s_update_status);
    s_update_cancel = false;
    s_update_initialized = true;
    UPDATE_UNLOCK();
    return true;
}
bool pk_p4_update_start(bool confirmed) {
    if (confirmed)
        return false;
    return pk_p4_update_start_candidate(NULL, false);
}
bool pk_p4_update_start_candidate(const pk_fw_manifest_entry_t *expected,
                                  bool confirmed) {
    if ((confirmed && !expected) ||
        (expected && expected->component != PK_FW_COMPONENT_P4))
        return false;
    if (!s_update_initialized || update_platform_scan() ||
        pk_boot_health_status() != PK_BOOT_HEALTH_VALID)
        return false;
    if (!update_platform_claim())
        return false;
    UPDATE_LOCK();
    if (s_update_status.state == PK_P4_UPDATE_CHECKING ||
        s_update_status.state == PK_P4_UPDATE_WRITING ||
        s_update_status.state == PK_P4_UPDATE_READY) {
        UPDATE_UNLOCK();
        update_platform_unclaim();
        return false;
    }
    memset(&s_update_status, 0, sizeof s_update_status);
    s_update_status.state = PK_P4_UPDATE_CHECKING;
    s_update_cancel = false;
    s_update_confirmed = confirmed;
    s_update_have_expected = expected != NULL;
    if (expected)
        s_update_expected = *expected;
    UPDATE_UNLOCK();
    if (!update_platform_spawn()) {
        update_state(PK_P4_UPDATE_ERROR, "task creation failed");
        update_platform_unclaim();
        return false;
    }
    return true;
}
/* Exact raw-file hash, not esp_partition_get_sha256's image-format digest. */
static int update_failed_hash(const update_partition_t *p, uint32_t length,
                              const uint8_t expected[32], uint32_t gen) {
    if (!p || length > p->size)
        return 0;
    update_hash_t h;
    if (!update_platform_hash_start(&h))
        return -1;
    uint8_t buf[1024], digest[32];
    bool ok = true;
    for (uint32_t at = 0; at < length;) {
        size_t n = length - at;
        if (n > sizeof buf)
            n = sizeof buf;
        if (!update_continue(gen) || !update_platform_read(p, at, buf, n) ||
            !update_platform_hash_add(&h, buf, n)) {
            ok = false;
            break;
        }
        at += (uint32_t)n;
        update_platform_yield();
    }
    if (ok)
        ok = update_platform_hash_end(&h, digest);
    update_platform_hash_abort(&h);
    return !ok ? -1 : memcmp(digest, expected, 32) == 0;
}
static void update_run(void) {
    FILE *manifest = NULL, *image = NULL;
    bool leased = false, ota_open = false;
    uint32_t gen = 0;
    pk_p4_update_state_t result = PK_P4_UPDATE_ERROR;
    const char *error = "SD unavailable";
    update_hash_t hash;
    bool hash_open = false;
    if (!update_platform_acquire())
        goto done;
    leased = true;
    gen = update_platform_generation();
    pk_fw_manifest_entry_t entries[3];
    manifest = update_platform_open(255);
    if (!manifest || !pk_fw_manifest_read_file(manifest, entries)) {
        error = "invalid manifest";
        goto done;
    }
    fclose(manifest);
    manifest = NULL;
    /* A partial package is never silently treated as a complete release. */
    for (uint8_t i = 1; i < 3; i++) {
        FILE *part = update_platform_open(i);
        if (!part) {
            error = "incomplete package";
            goto done;
        }
        fclose(part);
    }
    pk_fw_manifest_entry_t *entry = &entries[0];
    if (s_update_have_expected &&
        !pk_fw_manifest_entry_equal(entry, &s_update_expected)) {
        error = "confirmed candidate changed";
        goto done;
    }
    pk_fw_version_t current = pk_fw_current_version();
    pk_fw_semver_t current_semver = {current.major, current.minor,
                                     current.patch};
    if (pk_fw_semver_compare(&current_semver, &entry->min_p4) < 0) {
        error = "minimum P4 incompatible";
        goto done;
    }
    image = update_platform_open(0);
    if (!image || fseek(image, 0, SEEK_END)) {
        error = "candidate open failed";
        goto done;
    }
    long file_size = ftell(image);
    const update_partition_t *slot = update_platform_slot();
    if (file_size < 288 || !slot || (unsigned long)file_size > slot->size ||
        (unsigned long)file_size > UINT32_MAX) {
        error = "candidate exceeds slot";
        goto done;
    }
    uint32_t total = (uint32_t)file_size;
    UPDATE_LOCK();
    s_update_status.total = total;
    UPDATE_UNLOCK();
    if (fseek(image, 0, SEEK_SET)) {
        error = "candidate seek failed";
        goto done;
    }
    if (!update_platform_hash_start(&hash)) {
        error = "SHA initialization failed";
        goto done;
    }
    hash_open = true;
    uint8_t buf[1024], digest[32];
    uint32_t read_total = 0;
    pk_fw_identity_scan_t identity;
    pk_fw_identity_scan_init(&identity);
    const char *board = pk_board_build_identity;
    const size_t board_len = strlen(board) + 1;
    size_t board_prefix = 0;
    unsigned board_count = 0;
    while (read_total < total) {
        if (!update_continue(gen)) {
            error = "cancelled or card removed";
            result = PK_P4_UPDATE_CANCELLED;
            goto done;
        }
        size_t want = total - read_total;
        if (want > sizeof buf)
            want = sizeof buf;
        if (fread(buf, 1, want, image) != want ||
            !update_platform_hash_add(&hash, buf, want)) {
            error = "candidate read failed";
            goto done;
        }
        if (!read_total && !update_platform_header(buf, want, entry)) {
            error = "invalid chip or app descriptor";
            goto done;
        }
        for (size_t i = 0; i < want; i++) {
            pk_fw_identity_scan_update(&identity, buf + i, 1);
            if (buf[i] == (uint8_t)board[board_prefix])
                board_prefix++;
            else
                board_prefix = buf[i] == (uint8_t)board[0] ? 1 : 0;
            if (board_prefix == board_len) {
                board_count++;
                board_prefix = 0;
            }
        }
        read_total += (uint32_t)want;
        update_platform_yield();
    }
    if (fgetc(image) != EOF || ferror(image) ||
        !update_platform_hash_end(&hash, digest)) {
        error = "candidate size or SHA error";
        goto done;
    }
    hash_open = false;
    if (memcmp(digest, entry->sha256, 32)) {
        error = "candidate SHA mismatch";
        goto done;
    }
    if (!pk_fw_identity_scan_finish(&identity, 0, &entry->version,
                                    &entry->min_p4) ||
        board_count != 1) {
        error = "candidate identity mismatch";
        goto done;
    }
    int failed =
        update_failed_hash(update_platform_bad(), total, entry->sha256, gen);
    if (failed < 0) {
        error = "failed-slot SHA read failed";
        goto done;
    }
    if (failed && !s_update_confirmed) {
        error = "previously failed image requires confirmation";
        result = PK_P4_UPDATE_PREVIOUS_FAILURE;
        goto done;
    }
    if (!s_update_confirmed) {
        error = "P4 replacement requires confirmation";
        result = PK_P4_UPDATE_CONFIRM_REQUIRED;
        goto done;
    }
    if (!update_continue(gen)) {
        result = PK_P4_UPDATE_CANCELLED;
        error = "cancelled or card removed";
        goto done;
    }
    /* Reopen the same fixed candidate and hash the exact bytes passed to OTA.
     */
    fclose(image);
    image = update_platform_open(0);
    if (!image) {
        error = "candidate reopen failed";
        goto done;
    }
    if (!update_platform_hash_start(&hash)) {
        error = "SHA initialization failed";
        goto done;
    }
    hash_open = true;
    if (!update_platform_begin(slot, total)) {
        error = "OTA begin failed";
        goto done;
    }
    ota_open = true;
    update_state(PK_P4_UPDATE_WRITING, NULL);
    for (uint32_t at = 0; at < total;) {
        if (!update_continue(gen)) {
            result = PK_P4_UPDATE_CANCELLED;
            error = "cancelled or card removed";
            goto done;
        }
        size_t n = total - at;
        if (n > sizeof buf)
            n = sizeof buf;
        if (fread(buf, 1, n, image) != n ||
            !update_platform_hash_add(&hash, buf, n) ||
            !update_platform_write(buf, n)) {
            error = "OTA read or write failed";
            goto done;
        }
        at += (uint32_t)n;
        UPDATE_LOCK();
        s_update_status.written = at;
        UPDATE_UNLOCK();
        update_platform_yield();
    }
    if (fgetc(image) != EOF || ferror(image) ||
        !update_platform_hash_end(&hash, digest)) {
        error = "written size or SHA error";
        goto done;
    }
    hash_open = false;
    if (memcmp(digest, entry->sha256, 32)) {
        error = "candidate changed during write";
        goto done;
    }
    if (!update_continue(gen)) {
        result = PK_P4_UPDATE_CANCELLED;
        error = "cancelled or card removed";
        goto done;
    }
    bool ended = update_platform_end();
    ota_open = false;
    if (!ended) {
        error = "OTA image verification failed";
        goto done;
    }
    if (!update_continue(gen)) {
        result = PK_P4_UPDATE_CANCELLED;
        error = "cancelled or card removed";
        goto done;
    }
    if (!update_platform_set_boot(slot)) {
        error = "boot selection failed";
        goto done;
    }
    result = PK_P4_UPDATE_READY;
    error = "";
done:
    if (hash_open)
        update_platform_hash_abort(&hash);
    if (ota_open)
        update_platform_abort();
    if (image)
        fclose(image);
    if (manifest)
        fclose(manifest);
    if (leased)
        update_platform_release();
    update_state(result, error);
    if (result != PK_P4_UPDATE_READY)
        update_platform_unclaim();
    if (result == PK_P4_UPDATE_READY)
        update_platform_reboot();
}
#ifndef PK_P4_UPDATE_HOST_TEST
static void update_task(void *arg) {
    (void)arg;
    update_run();
    vTaskDeleteWithCaps(NULL);
}
#endif
