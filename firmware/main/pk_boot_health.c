#include "pk_boot_health.h"

#ifndef PK_BOOT_HEALTH_HOST_TEST
#include "adsb_link_task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "pfd.h"
#include "pk_sdcard.h"
static portMUX_TYPE s_health_lock = portMUX_INITIALIZER_UNLOCKED;
#define HEALTH_LOCK() portENTER_CRITICAL(&s_health_lock)
#define HEALTH_UNLOCK() portEXIT_CRITICAL(&s_health_lock)
static int health_platform_pending(void) {
    const esp_partition_t *p = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    if (!p || esp_ota_get_state_partition(p, &state) != ESP_OK)
        return -1;
    return state == ESP_OTA_IMG_PENDING_VERIFY;
}
static uint64_t health_platform_ms(void) {
    return esp_timer_get_time() / 1000;
}
static bool health_platform_live_sd(void) {
    return pk_sdcard_is_mounted();
}
static bool health_platform_live_uart(void) {
    return pk_adsb_link_state_get(NULL) == PK_ADSB_LINK_LINKED;
}
static bool health_platform_live_pfd(void) {
    return pk_pfd_ready();
}
static bool health_platform_valid(void) {
    return esp_ota_mark_app_valid_cancel_rollback() == ESP_OK;
}
static void health_platform_rollback(void) {
    /* This API refuses to invalidate the running image if no valid fallback
     * exists. */
    esp_err_t err = esp_ota_mark_app_invalid_rollback_and_reboot();
    if (err != ESP_OK) {
        /* Do not claim success or blindly reboot into a loop. */
        ESP_LOGE("boot_health", "rollback failed: %s", esp_err_to_name(err));
    }
}
static void health_task(void *arg);
static bool health_platform_spawn(void) {
    /* Pin OTA-verify task stack to HP-DRAM (ESP-IDF #19020); paired with
     * vTaskDeleteWithCaps(NULL) at health_task exit. */
    return xTaskCreateWithCaps(
               health_task, "boot_health", 3072, NULL, 3, NULL,
               MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT) ==
           pdPASS;
}
#else
#define HEALTH_LOCK() ((void)0)
#define HEALTH_UNLOCK() ((void)0)
#endif

static pk_boot_health_state_t s_health_state;
static uint32_t s_health_notes;
static bool s_health_failed;
static uint64_t s_health_started;

pk_boot_health_state_t pk_boot_health_status(void) {
    HEALTH_LOCK();
    pk_boot_health_state_t state = s_health_state;
    HEALTH_UNLOCK();
    return state;
}
static void health_fail(void) {
    HEALTH_LOCK();
    bool fail = s_health_state == PK_BOOT_HEALTH_WAITING;
    if (fail)
        s_health_state = PK_BOOT_HEALTH_FAILED;
    HEALTH_UNLOCK();
    if (fail)
        health_platform_rollback();
}
bool pk_boot_health_start(void) {
    int pending = health_platform_pending();
    HEALTH_LOCK();
    s_health_notes = 0;
    s_health_failed = false;
    s_health_started = health_platform_ms();
    s_health_state = pending < 0 ? PK_BOOT_HEALTH_FAILED
                     : pending   ? PK_BOOT_HEALTH_WAITING
                                 : PK_BOOT_HEALTH_VALID;
    HEALTH_UNLOCK();
    if (pending < 0)
        return false;
    if (pending && !health_platform_spawn()) {
        health_fail();
        return false;
    }
    return true;
}
void pk_boot_health_note(uint32_t mask, bool success) {
    HEALTH_LOCK();
    if (s_health_state == PK_BOOT_HEALTH_WAITING) {
        if (success)
            s_health_notes |= mask;
        else
            s_health_failed = true;
    }
    HEALTH_UNLOCK();
}
static void health_poll(void) {
    HEALTH_LOCK();
    pk_boot_health_state_t state = s_health_state;
    uint32_t notes = s_health_notes;
    bool failed = s_health_failed;
    uint64_t started = s_health_started;
    HEALTH_UNLOCK();
    if (state != PK_BOOT_HEALTH_WAITING)
        return;
    if (failed || health_platform_ms() - started >= 60000) {
        health_fail();
        return;
    }
    if ((notes & 7) != 7 || !health_platform_live_sd() ||
        !health_platform_live_uart() || !health_platform_live_pfd())
        return;
    if (!health_platform_valid()) {
        health_fail();
        return;
    }
    HEALTH_LOCK();
    s_health_state = PK_BOOT_HEALTH_VALID;
    HEALTH_UNLOCK();
}
#ifndef PK_BOOT_HEALTH_HOST_TEST
static void health_task(void *arg) {
    (void)arg;
    while (pk_boot_health_status() == PK_BOOT_HEALTH_WAITING) {
        health_poll();
        vTaskDelay(pdMS_TO_TICKS(250));
    }
    vTaskDeleteWithCaps(NULL);
}
#endif
