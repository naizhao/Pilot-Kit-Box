#include "fw_identity.h"
#include "pk_boot_health.h"
#include "pk_firmware_update_internal.h"
#include "pk_fw_identity.h"
#include "pk_p4_update.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef PK_FIRMWARE_UPDATE_HOST_TEST
#include "adsb_link_task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "pk_board.h"
#include "pk_sdcard.h"
#include "psa/crypto.h"
typedef psa_hash_operation_t fw_hash_t;
static portMUX_TYPE s_fw_lock = portMUX_INITIALIZER_UNLOCKED;
#define FW_LOCK() portENTER_CRITICAL(&s_fw_lock)
#define FW_UNLOCK() portEXIT_CRITICAL(&s_fw_lock)
static uint32_t fw_platform_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000);
}
static uint32_t fw_platform_id(void) {
    uint32_t id;
    do {
        id = esp_random();
    } while (!id);
    return id;
}
static bool fw_platform_supported(void) {
    return pk_board_profile() == PK_BOARD_PROFILE_V5;
}
static bool fw_platform_acquire(void) {
    return pk_sdcard_io_acquire();
}
static void fw_platform_release(void) {
    pk_sdcard_io_release();
}
static uint32_t fw_platform_generation(void) {
    return pk_sdcard_mount_generation();
}
static bool fw_platform_available(uint32_t gen) {
    return pk_sdcard_is_mounted() && pk_sdcard_mount_generation() == gen;
}
static bool fw_platform_scan(void) {
    return pk_sweep_running();
}
static FILE *fw_platform_open(uint8_t component) {
    return fopen(component == 255 ? PK_FW_MANIFEST_PATH
                 : component == 0 ? PK_FW_P4_PATH
                 : component == 1 ? PK_FW_RP_PATH
                                  : PK_FW_CC13_PATH,
                 "rb");
}
static bool fw_platform_hash_start(fw_hash_t *h) {
    *h = (psa_hash_operation_t)PSA_HASH_OPERATION_INIT;
    return psa_crypto_init() == PSA_SUCCESS &&
           psa_hash_setup(h, PSA_ALG_SHA_256) == PSA_SUCCESS;
}
static bool fw_platform_hash_add(fw_hash_t *h, const void *data, size_t n) {
    return psa_hash_update(h, data, n) == PSA_SUCCESS;
}
static bool fw_platform_hash_end(fw_hash_t *h, uint8_t digest[32]) {
    size_t n = 0;
    return psa_hash_finish(h, digest, 32, &n) == PSA_SUCCESS && n == 32;
}
static void fw_platform_hash_abort(fw_hash_t *h) {
    (void)psa_hash_abort(h);
}
static bool fw_platform_send(uint8_t type, const uint8_t *p, size_t n) {
    return pk_adsb_firmware_send(type, p, n);
}
static bool fw_platform_hold(bool enabled) {
    return pk_adsb_rf_v5_maintenance_hold(enabled);
}
static bool fw_platform_safe(void) {
    return pk_adsb_rf_v5_maintenance_safe();
}
static void fw_platform_wait(void) {
    vTaskDelay(pdMS_TO_TICKS(10));
}
static void fw_task(void *arg);
static bool fw_platform_spawn(void) {
    return xTaskCreateWithCaps(
               fw_task, "fw_update", 8192, NULL, 3, NULL,
               MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT) == pdPASS;
}
#else
#define FW_LOCK() ((void)0)
#define FW_UNLOCK() ((void)0)
#endif
static uint8_t s_fw_owner;
static bool s_fw_initialized, s_fw_have_cap, s_fw_cancel, s_fw_queued,
    s_fw_confirmed;
static uint8_t s_fw_target;
static bool s_fw_have_expected;
static pk_fw_manifest_entry_t s_fw_expected;
static pk_fw_cap_t s_fw_cap;
static uint32_t s_fw_cap_ms, s_fw_cap_seq, s_fw_status_seq,
    s_fw_service_request, s_fw_service_boot;
static uint8_t s_fw_service_action;
static pk_fw_status_t s_fw_wire_status;
static pk_fw_service_state_t s_fw_service;
static bool s_fw_have_service;
static pk_firmware_update_status_t s_fw_status;
static uint8_t s_fw_attempt_hash[2][32];
static bool s_fw_attempted[2];

bool pk_firmware_update_claim(uint8_t owner) {
    FW_LOCK();
    bool ok = !s_fw_owner;
    if (ok)
        s_fw_owner = owner;
    FW_UNLOCK();
    return ok;
}
void pk_firmware_update_release(uint8_t owner) {
    FW_LOCK();
    if (s_fw_owner == owner)
        s_fw_owner = 0;
    FW_UNLOCK();
}
static void fw_expire_locked(void) {
    if (s_fw_have_cap && (uint32_t)(fw_platform_ms() - s_fw_cap_ms) >= 3000)
        s_fw_have_cap = false;
}
bool pk_firmware_update_capability(pk_fw_cap_t *out) {
    FW_LOCK();
    fw_expire_locked();
    bool ok = s_fw_have_cap;
    if (ok && out)
        *out = s_fw_cap;
    FW_UNLOCK();
    return ok;
}
void pk_firmware_update_receive(uint8_t type, const uint8_t *p, size_t n) {
    if (!fw_platform_supported())
        return;
    if (type == ADSB_LINK_MSG_FW_CAP) {
        pk_fw_cap_t cap;
        if (!pk_fw_cap_decode(&cap, p, n))
            return;
        FW_LOCK();
        bool changed = !s_fw_have_cap ||
            cap.boot != s_fw_cap.boot ||
            cap.known_bits != s_fw_cap.known_bits ||
            cap.caps != s_fw_cap.caps ||
            pk_fw_version_compare(&cap.rp, &s_fw_cap.rp) != 0 ||
            pk_fw_version_compare(&cap.cc13, &s_fw_cap.cc13) != 0;
        s_fw_cap = cap;
        s_fw_have_cap = true;
        s_fw_cap_ms = fw_platform_ms();
        s_fw_cap_seq++;
        FW_UNLOCK();
#ifndef PK_FIRMWARE_UPDATE_HOST_TEST
        if (changed) {
            ESP_LOGI("fw_upd",
                     "FW_CAP boot=%lu known=0x%x caps=0x%x rp=v%u.%u.%u#%lu cc=v%u.%u.%u#%lu",
                     (unsigned long)cap.boot, (unsigned)cap.known_bits,
                     (unsigned)cap.caps,
                     (unsigned)cap.rp.major, (unsigned)cap.rp.minor,
                     (unsigned)cap.rp.patch, (unsigned long)cap.rp.build,
                     (unsigned)cap.cc13.major, (unsigned)cap.cc13.minor,
                     (unsigned)cap.cc13.patch, (unsigned long)cap.cc13.build);
        }
#else
        (void)changed;
#endif
    } else if (type == ADSB_LINK_MSG_FW_ACK ||
               type == ADSB_LINK_MSG_FW_STATUS) {
        pk_fw_status_t status;
        if (!pk_fw_status_decode(&status, p, n))
            return;
        FW_LOCK();
        s_fw_wire_status = status;
        s_fw_status_seq++;
        FW_UNLOCK();
    } else if (type == ADSB_LINK_MSG_SERVICE_STATE) {
        pk_fw_service_state_t state;
        if (!pk_fw_service_state_decode(&state, p, n))
            return;
        FW_LOCK();
        if (state.boot == s_fw_service_boot &&
            state.request == s_fw_service_request &&
            state.action == s_fw_service_action) {
            s_fw_service = state;
            s_fw_have_service = true;
        }
        FW_UNLOCK();
    }
}
bool pk_firmware_update_service_send(uint8_t action, uint32_t request) {
    pk_fw_cap_t cap;
    if (!request || !pk_firmware_update_capability(&cap))
        return false;
    pk_fw_service_request_t req = {cap.boot, request, action};
    uint8_t p[PK_FW_SERVICE_REQ_LEN];
    size_t n = pk_fw_service_request_encode(p, sizeof p, &req);
    if (!n)
        return false;
    FW_LOCK();
    s_fw_service_request = request;
    s_fw_service_boot = cap.boot;
    s_fw_service_action = action;
    s_fw_have_service = false;
    FW_UNLOCK();
    return fw_platform_send(ADSB_LINK_MSG_SERVICE_REQ, p, n);
}
bool pk_firmware_update_service_result(uint32_t request,
                                       pk_fw_service_state_t *out) {
    FW_LOCK();
    bool ok = s_fw_have_service && s_fw_service_request == request;
    if (ok && out)
        *out = s_fw_service;
    FW_UNLOCK();
    return ok;
}
void pk_firmware_update_status(pk_firmware_update_status_t *out) {
    if (!out)
        return;
    FW_LOCK();
    fw_expire_locked();
    *out = s_fw_status;
    out->capability_valid = s_fw_have_cap;
    out->known_bits = s_fw_have_cap ? s_fw_cap.known_bits : 0;
    out->rp_version = s_fw_cap.rp;
    out->cc_version = s_fw_cap.cc13;
    FW_UNLOCK();
}
static void fw_state(pk_firmware_update_state_t state, const char *error) {
    FW_LOCK();
    s_fw_status.state = state;
    snprintf(s_fw_status.error, sizeof s_fw_status.error, "%s",
             error ? error : "");
    FW_UNLOCK();
}
void pk_firmware_update_cancel(void) {
    FW_LOCK();
    s_fw_cancel = true;
    FW_UNLOCK();
}
static bool fw_continue(uint32_t generation) {
    FW_LOCK();
    bool cancelled = s_fw_cancel;
    FW_UNLOCK();
    return !cancelled && fw_platform_available(generation);
}
static bool fw_manifest(pk_fw_manifest_entry_t entries[3]) {
    FILE *file = fw_platform_open(255);
    if (!file)
        return false;
    bool ok = pk_fw_manifest_read_file(file, entries);
    fclose(file);
    for (unsigned i = 0; ok && i < 3; i++) {
        file = fw_platform_open((uint8_t)i);
        if (!file)
            ok = false;
        else
            fclose(file);
    }
    return ok;
}
bool pk_firmware_update_candidate(uint8_t component,
                                  pk_fw_manifest_entry_t *out) {
    if (component > 2 || !out || !fw_platform_acquire())
        return false;
    pk_fw_manifest_entry_t entries[3];
    bool ok = fw_manifest(entries);
    fw_platform_release();
    if (ok)
        *out = entries[component];
    return ok;
}
bool pk_firmware_update_start(uint8_t target, bool confirmed) {
    if (confirmed)
        return false;
    return pk_firmware_update_start_candidate(target, NULL, false);
}
bool pk_firmware_update_start_candidate(uint8_t target,
                                        const pk_fw_manifest_entry_t *expected,
                                        bool confirmed) {
    if ((confirmed && !expected) || (expected && expected->component != target))
        return false;
    if (!s_fw_initialized || fw_platform_scan() ||
        !pk_fw_target_valid(target) ||
        pk_boot_health_status() != PK_BOOT_HEALTH_VALID ||
        !pk_firmware_update_capability(NULL))
        return false;
    if (!pk_firmware_update_claim(PK_UPDATE_OWNER_CHILD))
        return false;
    FW_LOCK();
    s_fw_target = target;
    s_fw_confirmed = confirmed;
    s_fw_cancel = false;
    s_fw_queued = true;
    s_fw_have_expected = expected != NULL;
    if (expected)
        s_fw_expected = *expected;
    s_fw_status = (pk_firmware_update_status_t){.state = PK_FIRMWARE_CHECKING,
                                                .target = target};
    FW_UNLOCK();
    return true;
}
static uint32_t fw_crc(uint32_t crc, const uint8_t *data, size_t n) {
    for (size_t i = 0; i < n; i++) {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8; bit++)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
    }
    return crc;
}
static uint32_t fw_status_sequence(void) {
    FW_LOCK();
    uint32_t seq = s_fw_status_seq;
    FW_UNLOCK();
    return seq;
}
static bool fw_status_next(uint32_t *sequence, pk_fw_status_t *status) {
    FW_LOCK();
    bool changed = *sequence != s_fw_status_seq;
    if (changed) {
        *sequence = s_fw_status_seq;
        *status = s_fw_wire_status;
    }
    FW_UNLOCK();
    return changed;
}
static bool fw_status_matches(const pk_fw_status_t *s, const pk_fw_begin_t *b) {
    return s->boot == b->boot && s->transfer == b->transfer &&
           s->target == b->target && s->received <= b->logical &&
           s->programmed <= b->physical;
}
static bool fw_ack(pk_fw_begin_t *begin, uint32_t *seq, uint32_t expected,
                   uint32_t timeout, uint32_t generation) {
    uint32_t start = fw_platform_ms();
    while ((uint32_t)(fw_platform_ms() - start) < timeout) {
        if (!fw_continue(generation))
            return false;
        pk_fw_status_t s;
        if (fw_status_next(seq, &s) && fw_status_matches(&s, begin)) {
            if (s.result != PK_FW_OK || s.stage == PK_FW_STAGE_ERROR ||
                s.stage == PK_FW_STAGE_ABORTED)
                return false;
            if (s.received == expected) {
                if ((begin->target == 1 && s.programmed) ||
                    (begin->target == 2 &&
                     (s.programmed > PK_FW_CC13_CCFG_OFFSET ||
                      s.programmed > expected)))
                    return false;
                FW_LOCK();
                s_fw_status.received = s.received;
                s_fw_status.programmed = s.programmed;
                FW_UNLOCK();
                return true;
            }
        }
        fw_platform_wait();
    }
    return false;
}
static void fw_abort(const pk_fw_begin_t *begin) {
    pk_fw_command_t cmd = {begin->boot, begin->transfer};
    uint8_t p[PK_FW_COMMAND_LEN];
    size_t n = pk_fw_command_encode(p, sizeof p, &cmd);
    if (n)
        fw_platform_send(ADSB_LINK_MSG_FW_ABORT, p, n);
}
static void fw_run_target(uint8_t target, bool confirmed,
                          const pk_fw_manifest_entry_t *expected) {
    FILE *image = NULL;
    bool leased = false, hash_open = false, begun = false, commit_sent = false;
    bool held = false;
    pk_firmware_update_state_t result = PK_FIRMWARE_ERROR;
    const char *error = "update unavailable";
    fw_hash_t hash;
    uint32_t generation = 0;
    pk_fw_begin_t begin = {0};
    pk_fw_cap_t cap;
    if (!pk_firmware_update_capability(&cap) || !fw_platform_acquire())
        goto done;
    leased = true;
    generation = fw_platform_generation();
    unsigned index = target - 1, bit = 1u << index;
    if (!(cap.known_bits & bit) ||
        !(cap.caps & (target == 1 ? PK_FW_CAP_RP_SELF : PK_FW_CAP_CC_SAFE))) {
        error = "version or update capability unknown";
        goto done;
    }
    pk_fw_manifest_entry_t entries[3];
    if (!fw_manifest(entries)) {
        error = "invalid or incomplete package";
        goto done;
    }
    pk_fw_manifest_entry_t *entry = &entries[target];
    if (expected && !pk_fw_manifest_entry_equal(entry, expected)) {
        error = "confirmed candidate changed";
        goto done;
    }
    pk_fw_version_t installed = target == 1 ? cap.rp : cap.cc13;
    pk_fw_version_t p4 = pk_fw_current_version();
    pk_fw_semver_t semver = {p4.major, p4.minor, p4.patch};
    if (!p4.build || pk_fw_semver_compare(&semver, &entry->min_p4) < 0) {
        error = "P4 version incompatible";
        goto done;
    }
    if (pk_fw_version_compare(&entry->version, &installed) < 0 && !confirmed) {
        result = PK_FIRMWARE_CONFIRM_REQUIRED;
        error = "downgrade requires confirmation";
        goto done;
    }
    if (!confirmed && s_fw_attempted[index] &&
        !memcmp(s_fw_attempt_hash[index], entry->sha256, 32)) {
        error = "same image already attempted";
        goto done;
    }
    s_fw_attempted[index] = true;
    memcpy(s_fw_attempt_hash[index], entry->sha256, 32);
    image = fw_platform_open(target);
    if (!image || fseek(image, 0, SEEK_END)) {
        error = "candidate open failed";
        goto done;
    }
    long length = ftell(image);
    if (length < 264 || (unsigned long)length > UINT32_MAX - 255u ||
        (target == 1 && (unsigned long)length > cap.rp_max_logical) ||
        (target == 2 && (unsigned long)length != PK_FW_CC13_IMAGE_LEN) ||
        fseek(image, 0, SEEK_SET)) {
        error = "candidate size invalid";
        goto done;
    }
    begin = (pk_fw_begin_t){
        .boot = cap.boot,
        .transfer = fw_platform_id(),
        .p4 = p4,
        .target = target,
        .logical = (uint32_t)length,
        .physical = target == 1 ? (((uint32_t)length + 255u) & ~255u)
                                : (uint32_t)length,
        .firmware = entry->version,
        .min_p4 = entry->min_p4};
    FW_LOCK();
    s_fw_status.total = begin.logical;
    FW_UNLOCK();
    if (!fw_platform_hash_start(&hash)) {
        error = "SHA initialization failed";
        goto done;
    }
    hash_open = true;
    uint32_t crc = UINT32_MAX, ccfg_crc = UINT32_MAX;
    pk_fw_identity_scan_t identity;
    pk_fw_identity_scan_init(&identity);
    uint8_t buf[1024], digest[32];
    for (uint32_t at = 0; at < begin.logical;) {
        size_t n = begin.logical - at;
        if (n > sizeof buf)
            n = sizeof buf;
        if (!fw_continue(generation) || fread(buf, 1, n, image) != n ||
            !fw_platform_hash_add(&hash, buf, n)) {
            error = "candidate read or card removed";
            goto done;
        }
        pk_fw_identity_scan_update(&identity, buf, n);
        crc = fw_crc(crc, buf, n);
        if (target == 2 && at + n > PK_FW_CC13_CCFG_OFFSET) {
            size_t skip =
                at < PK_FW_CC13_CCFG_OFFSET ? PK_FW_CC13_CCFG_OFFSET - at : 0;
            ccfg_crc = fw_crc(ccfg_crc, buf + skip, n - skip);
            if (at <= 0x57fd8u && at + n >= 0x57fdcu)
                begin.expected_bl = pk_fw_read32(buf + (0x57fd8u - at));
            if (at <= 0x57fecu && at + n >= 0x57ff0u)
                begin.expected_image = pk_fw_read32(buf + (0x57fecu - at));
        }
        at += (uint32_t)n;
        fw_platform_wait();
    }
    if (fgetc(image) != EOF || ferror(image) ||
        !fw_platform_hash_end(&hash, digest)) {
        error = "candidate SHA read failed";
        goto done;
    }
    hash_open = false;
    if (memcmp(digest, entry->sha256, 32) ||
        !pk_fw_identity_scan_finish(&identity, target, &entry->version,
                                    &entry->min_p4)) {
        error = "candidate SHA or identity mismatch";
        goto done;
    }
    if (target == 1) {
        memset(buf, 0xff, sizeof buf);
        crc = fw_crc(crc, buf, begin.physical - begin.logical);
    }
    begin.physical_crc = ~crc;
    begin.expected_ccfg_crc = target == 2 ? ~ccfg_crc : 0;
    if (!pk_fw_begin_valid(&begin)) {
        error = "image CCFG or shape invalid";
        goto done;
    }
    pk_fw_cap_t fresh;
    if (!pk_firmware_update_capability(&fresh) || fresh.boot != begin.boot ||
        !fw_continue(generation)) {
        error = "capability expired";
        goto done;
    }
    uint8_t payload[PK_FW_CHUNK_HEADER_LEN + PK_FW_CHUNK_MAX];
    if (!fw_platform_hold(true)) {
        error = "RF maintenance capability unavailable";
        goto done;
    }
    held = true;
    uint32_t safety_start = fw_platform_ms();
    while (!fw_platform_safe()) {
        if (!fw_continue(generation) ||
            (uint32_t)(fw_platform_ms() - safety_start) >= 3000) {
            error = "bias OFF not confirmed";
            goto done;
        }
        fw_platform_wait();
    }
    if(!pk_firmware_update_capability(&fresh)||fresh.boot!=begin.boot||!fw_continue(generation)) {
        error="capability expired before BEGIN";goto done;
    }
    size_t n = pk_fw_begin_encode(payload, sizeof payload, &begin);
    uint32_t seq = fw_status_sequence();
    if (!n || !fw_platform_send(ADSB_LINK_MSG_FW_BEGIN, payload, n)) {
        error = "BEGIN transport failed";
        goto done;
    }
    begun = true;
    if (!fw_ack(&begin, &seq, 0, PK_FW_OPERATION_TIMEOUT_MS, generation)) {
        error = "BEGIN rejected or timed out";
        goto done;
    }
    begun = true;
    fw_state(PK_FIRMWARE_RECEIVING, NULL);
    if (fseek(image, 0, SEEK_SET) || !fw_platform_hash_start(&hash)) {
        error = "candidate rewind failed";
        goto done;
    }
    hash_open = true;
    for (uint32_t at = 0; at < begin.logical;) {
        size_t bytes = begin.logical - at;
        size_t chunk_max =
            cap.chunk_max < PK_FW_CHUNK_MAX ? cap.chunk_max : PK_FW_CHUNK_MAX;
        if (bytes > chunk_max)
            bytes = chunk_max;
        if (!fw_continue(generation) || fread(buf, 1, bytes, image) != bytes ||
            !fw_platform_hash_add(&hash, buf, bytes)) {
            error = "candidate read or card removed";
            goto done;
        }
        pk_fw_chunk_t chunk = {begin.boot, begin.transfer, at, buf, bytes};
        n = pk_fw_chunk_encode(payload, sizeof payload, &chunk);
        bool acknowledged = false;
        for (unsigned attempt = 0; attempt < 3 && !acknowledged; attempt++) {
            if (!fw_continue(generation))
                break;
            seq = fw_status_sequence();
            if (fw_platform_send(ADSB_LINK_MSG_FW_CHUNK, payload, n))
                acknowledged = fw_ack(&begin, &seq, at + (uint32_t)bytes,
                                      PK_FW_CHUNK_TIMEOUT_MS, generation);
        }
        if (!acknowledged) {
            error = "CHUNK rejected or retry limit";
            goto done;
        }
        at += (uint32_t)bytes;
    }
    if (fgetc(image) != EOF || ferror(image) ||
        !fw_platform_hash_end(&hash, digest)) {
        error = "transmitted SHA read failed";
        goto done;
    }
    hash_open = false;
    if (memcmp(digest, entry->sha256, 32) || !fw_continue(generation)) {
        error = "candidate changed or cancelled";
        goto done;
    }
    fclose(image);
    image = NULL;
    fw_platform_release();
    leased = false;
    if(!fw_continue(generation)) {error="cancelled before COMMIT";goto done;}
    pk_fw_command_t command = {begin.boot, begin.transfer};
    n = pk_fw_command_encode(payload, sizeof payload, &command);
    seq = fw_status_sequence();
    fw_state(target == 1 ? PK_FIRMWARE_WAIT_REBOOT : PK_FIRMWARE_COMMITTING,
             NULL);
    if (!fw_platform_send(ADSB_LINK_MSG_FW_COMMIT, payload, n)) {
        error = "COMMIT transport failed";
        goto done;
    }
    commit_sent = true;
    uint32_t progress_ms = fw_platform_ms(),
             last_programmed = s_fw_status.programmed;
    uint8_t last_stage = PK_FW_STAGE_READY;
    bool cc_physical_complete = false;
    uint32_t cc_cap_floor = 0;
    while ((uint32_t)(fw_platform_ms() - progress_ms) <
           PK_FW_OPERATION_TIMEOUT_MS + PK_FW_CHUNK_TIMEOUT_MS) {
        if (target == 1) {
            pk_fw_cap_t rebooted;
            if (pk_firmware_update_capability(&rebooted) &&
                rebooted.boot != begin.boot) {
                if ((rebooted.known_bits & 1) &&
                    pk_fw_version_compare(&rebooted.rp, &entry->version) == 0) {
                    FW_LOCK();
                    s_fw_status.programmed = begin.physical;
                    FW_UNLOCK();
                    result = PK_FIRMWARE_COMPLETE;
                    error = "";
                } else
                    error = "rebooted RP version mismatch";
                goto done;
            }
        } else if (cc_physical_complete) {
            pk_fw_cap_t running;
            FW_LOCK();
            uint32_t cap_seq = s_fw_cap_seq;
            FW_UNLOCK();
            if (cap_seq != cc_cap_floor &&
                pk_firmware_update_capability(&running) &&
                running.boot == begin.boot && (running.known_bits & 2) &&
                pk_fw_version_compare(&running.cc13, &entry->version) == 0) {
                result = PK_FIRMWARE_COMPLETE;
                error = "";
                goto done;
            }
        }
        pk_fw_status_t status;
        if (fw_status_next(&seq, &status) &&
            fw_status_matches(&status, &begin)) {
            if (status.result != PK_FW_OK ||
                status.stage == PK_FW_STAGE_ERROR ||
                status.stage == PK_FW_STAGE_ABORTED) {
                error = "device COMMIT failed";
                goto done;
            }
            if (status.programmed < last_programmed) {
                error = "device progress regressed";
                goto done;
            }
            if (status.programmed > last_programmed ||
                status.stage != last_stage)
                progress_ms = fw_platform_ms();
            last_programmed = status.programmed;
            last_stage = status.stage;
            FW_LOCK();
            s_fw_status.received = status.received;
            s_fw_status.programmed = status.programmed;
            FW_UNLOCK();
            if (target == 2 && status.stage == PK_FW_STAGE_COMPLETE &&
                status.received == begin.logical &&
                status.programmed == begin.physical) {
                if (!cc_physical_complete) {
                    cc_physical_complete = true;
                    FW_LOCK();
                    cc_cap_floor = s_fw_cap_seq;
                    FW_UNLOCK();
                    progress_ms = fw_platform_ms();
                    fw_state(PK_FIRMWARE_WAIT_REBOOT, NULL);
                }
            }
        }
        fw_platform_wait();
    }
    error = "COMMIT progress or reboot timed out";
done:
    if (hash_open)
        fw_platform_hash_abort(&hash);
    if (image)
        fclose(image);
    if (leased)
        fw_platform_release();
    if (held)
        fw_platform_hold(false);
    if (begun && !commit_sent && result != PK_FIRMWARE_COMPLETE)
        fw_abort(&begin);
    FW_LOCK();
    bool cancelled = s_fw_cancel;
    FW_UNLOCK();
    if (cancelled && !commit_sent && result == PK_FIRMWARE_ERROR) {
        result = PK_FIRMWARE_CANCELLED;
        error = "cancelled";
    }
    fw_state(result, error);
    pk_firmware_update_release(PK_UPDATE_OWNER_CHILD);
}
static void fw_tick(void) {
    FW_LOCK();
    bool queued = s_fw_queued;
    uint8_t target = s_fw_target;
    bool confirmed = s_fw_confirmed;
    bool have_expected = s_fw_have_expected;
    pk_fw_manifest_entry_t expected = s_fw_expected;
    s_fw_queued = false;
    FW_UNLOCK();
    if (queued) {
        fw_run_target(target, confirmed, have_expected ? &expected : NULL);
        return;
    }
    if (pk_boot_health_status() != PK_BOOT_HEALTH_VALID)
        return;
    pk_fw_cap_t cap;
    if (!pk_firmware_update_capability(&cap))
        return;
    for (uint8_t t = 1; t <= 2; t++) {
        if (!(cap.known_bits & (1u << (t - 1))) ||
            !(cap.caps & (t == 1 ? PK_FW_CAP_RP_SELF : PK_FW_CAP_CC_SAFE)))
            continue;
        pk_fw_manifest_entry_t candidate;
        if (!pk_firmware_update_candidate(t, &candidate))
            continue;
        pk_fw_version_t installed = t == 1 ? cap.rp : cap.cc13;
        if (pk_fw_version_compare(&candidate.version, &installed) > 0 &&
            (!s_fw_attempted[t - 1] ||
             memcmp(candidate.sha256, s_fw_attempt_hash[t - 1], 32))) {
            if (pk_firmware_update_start(t, false))
                return;
        }
    }
}
bool pk_firmware_update_init(void) {
    if (!fw_platform_supported())
        return false;
    if (s_fw_initialized)
        return true;
    if (!fw_platform_spawn())
        return false;
    s_fw_initialized = true;
    return true;
}
#ifndef PK_FIRMWARE_UPDATE_HOST_TEST
static void fw_task(void *arg) {
    (void)arg;
    for (;;) {
        fw_tick();
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
#endif
