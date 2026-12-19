/*
 * touch_gt911.c — GT911 capacitive touch driver (zero-LVGL, direct pk_i2c0_bus).
 *
 * Why direct pk_i2c0_bus instead of esp_lcd_panel_io_i2c + esp_lcd_touch_gt911:
 *   esp_lcd_panel_io_i2c bypasses pk_i2c0_bus's board-level mutex AND passes
 *   timeout = -1 (portMAX_DELAY) to i2c_master_transmit_receive(). Whenever
 *   pk_i2c0_recover_request() calls i2c_master_bus_reset() concurrently with a
 *   GT911 poll (common on bare/degraded boards without IMU/baro), the in-flight
 *   panel_io transaction loses its ISR and deadlocks pfd_task permanently.
 *
 *   Going directly through pk_i2c0_bus_transmit[_receive]() serializes every
 *   GT911 transfer against pk_i2c0_bus_reset() with a bounded 20 ms timeout.
 *
 * Hardware (ESP32-P4 4.3" board):
 *   SDA GPIO7 / SCL GPIO8 (shared I2C0 via pk_i2c0_bus)
 *   RESET GPIO23 (active-low), INT unpopulated -> polling mode, auto-probe 0x5D / 0x14.
 */
#include "touch_gt911.h"

#include <string.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "display.h"
#include "pk_i2c0_bus.h"

static const char *TAG = "touch";

#define TOUCH_RST_GPIO        GPIO_NUM_23
#define TOUCH_PROBE_MS        50
#define TOUCH_I2C_TIMEOUT_MS  20
#define TOUCH_NATIVE_W        480
#define TOUCH_NATIVE_H        800

#define GT911_ADDR_PRIMARY    0x5D
#define GT911_ADDR_BACKUP     0x14

#define GT911_REG_CONFIG      0x8047u
#define GT911_REG_PRODUCT_ID  0x8140u
#define GT911_REG_STATUS      0x814Eu
#define GT911_REG_POINT0      0x814Fu

static i2c_master_dev_handle_t s_dev;
static bool     s_last_pressed;
static int      s_last_x;
static int      s_last_y;
static uint32_t s_err_streak;

/* Native portrait (480x800) -> logical landscape (800x480, 90° CCW inverse of PPA 90° CW). */
static inline void native_to_logical(uint16_t px, uint16_t py, int *lx, int *ly)
{
    *lx = py;
    *ly = (PK_DISPLAY_H - 1) - px;
    if (*lx < 0) *lx = 0;
    if (*ly < 0) *ly = 0;
    if (*lx > PK_DISPLAY_W - 1) *lx = PK_DISPLAY_W - 1;
    if (*ly > PK_DISPLAY_H - 1) *ly = PK_DISPLAY_H - 1;
}

static esp_err_t gt911_read_reg(uint16_t reg, uint8_t *buf, size_t len)
{
    if (s_dev == NULL) return ESP_ERR_INVALID_STATE;
    const uint8_t reg_be[2] = { (uint8_t)(reg >> 8), (uint8_t)(reg & 0xFFu) };
    return pk_i2c0_bus_transmit_receive(s_dev, reg_be, sizeof(reg_be),
                                        buf, len, TOUCH_I2C_TIMEOUT_MS);
}

static esp_err_t gt911_write_u8(uint16_t reg, uint8_t val)
{
    if (s_dev == NULL) return ESP_ERR_INVALID_STATE;
    const uint8_t pkt[3] = { (uint8_t)(reg >> 8), (uint8_t)(reg & 0xFFu), val };
    return pk_i2c0_bus_transmit(s_dev, pkt, sizeof(pkt), TOUCH_I2C_TIMEOUT_MS);
}

bool pk_touch_poll(int *out_x, int *out_y)
{
    if (s_dev == NULL || !pk_display_screen_awake()) {
        s_last_pressed = false;
        return false;
    }

    uint8_t status = 0;
    esp_err_t err = gt911_read_reg(GT911_REG_STATUS, &status, 1);
    if (err != ESP_OK) {
        if (++s_err_streak == 5) {
            ESP_LOGW(TAG, "GT911 poll error (%s); clearing pressed state", esp_err_to_name(err));
            s_last_pressed = false;
        }
        if (s_last_pressed) {
            if (out_x) *out_x = s_last_x;
            if (out_y) *out_y = s_last_y;
            return true;
        }
        return false;
    }
    s_err_streak = 0;

    if ((status & 0x80u) == 0u) {
        /* Scan not yet updated since last clear — preserve current press state
         * so fast 60 Hz polling never fabricates false release edges mid-touch. */
        if (s_last_pressed) {
            if (out_x) *out_x = s_last_x;
            if (out_y) *out_y = s_last_y;
            return true;
        }
        return false;
    }

    const uint8_t cnt = status & 0x0Fu;
    if (cnt > 0u && cnt <= 5u) {
        uint8_t pt[8] = {0};
        err = gt911_read_reg(GT911_REG_POINT0, pt, sizeof(pt));
        (void)gt911_write_u8(GT911_REG_STATUS, 0u);
        if (err == ESP_OK) {
            const uint16_t px = (uint16_t)pt[1] | ((uint16_t)pt[2] << 8);
            const uint16_t py = (uint16_t)pt[3] | ((uint16_t)pt[4] << 8);
            int lx = 0, ly = 0;
            native_to_logical(px, py, &lx, &ly);
            if (!s_last_pressed) {
                ESP_LOGI(TAG, "touch down: native(%u,%u) -> logical(%d,%d)", px, py, lx, ly);
            }
            s_last_pressed = true;
            s_last_x = lx;
            s_last_y = ly;
            if (out_x) *out_x = lx;
            if (out_y) *out_y = ly;
            return true;
        }
    } else {
        (void)gt911_write_u8(GT911_REG_STATUS, 0u);
        s_last_pressed = false;
    }
    return false;
}

static void gt911_hw_reset(void)
{
    const gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << TOUCH_RST_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    (void)gpio_config(&cfg);
    (void)gpio_set_level(TOUCH_RST_GPIO, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    (void)gpio_set_level(TOUCH_RST_GPIO, 1);
    vTaskDelay(pdMS_TO_TICKS(55));
}

static uint8_t probe_addr(void)
{
    const uint8_t candidates[] = { GT911_ADDR_PRIMARY, GT911_ADDR_BACKUP };
    for (size_t i = 0; i < sizeof(candidates); ++i) {
        if (pk_i2c0_bus_probe(candidates[i], TOUCH_PROBE_MS) == ESP_OK) {
            ESP_LOGI(TAG, "GT911 found at 0x%02X", candidates[i]);
            return candidates[i];
        }
    }
    return 0;
}

esp_err_t pk_touch_init(void)
{
    if (s_dev != NULL) return ESP_OK;

    i2c_master_bus_handle_t bus = pk_i2c0_bus_get();
    if (bus == NULL) {
        ESP_LOGE(TAG, "I2C0 bus not ready — touch disabled");
        return ESP_ERR_INVALID_STATE;
    }

    gt911_hw_reset();

    uint8_t addr = probe_addr();
    if (addr == 0) {
        ESP_LOGE(TAG, "GT911 not responding at 0x5D or 0x14 — touch disabled");
        return ESP_ERR_NOT_FOUND;
    }

    const i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = addr,
        .scl_speed_hz    = 400000,
    };
    i2c_master_dev_handle_t dev = NULL;
    esp_err_t err = i2c_master_bus_add_device(bus, &dev_cfg, &dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2c_master_bus_add_device failed: %s", esp_err_to_name(err));
        return err;
    }
    s_dev = dev;

    uint8_t id[3] = {0};
    uint8_t cfg_ver = 0;
    err = gt911_read_reg(GT911_REG_PRODUCT_ID, id, sizeof(id));
    if (err == ESP_OK) {
        err = gt911_read_reg(GT911_REG_CONFIG, &cfg_ver, 1);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "GT911 ID read failed: %s", esp_err_to_name(err));
        s_dev = NULL;
        (void)i2c_master_bus_rm_device(dev);
        return err;
    }
    (void)gt911_write_u8(GT911_REG_STATUS, 0u);
    s_last_pressed = false;
    s_err_streak   = 0;

    ESP_LOGI(TAG, "GT911 ready (zero-LVGL, pk_i2c0_bus): addr=0x%02X ID=%c%c%c cfg=%u (%dx%d -> %dx%d)",
             addr, id[0], id[1], id[2], cfg_ver,
             TOUCH_NATIVE_W, TOUCH_NATIVE_H, PK_DISPLAY_W, PK_DISPLAY_H);
    return ESP_OK;
}

static uint32_t s_bus_gen_tried;
static int64_t  s_next_retry_us;
static int64_t  s_retry_backoff_us = PK_TOUCH_RETRY_FIRST_US;

void pk_touch_retry_tick(void)
{
    if (s_dev != NULL) return;

    const int64_t  now = esp_timer_get_time();
    const uint32_t gen = pk_i2c0_bus_generation();
    const bool bus_recovered = (gen != s_bus_gen_tried);
    const bool due           = (now >= s_next_retry_us);
    if (!bus_recovered && !due) return;

    s_bus_gen_tried = gen;
    if (bus_recovered) {
        ESP_LOGW(TAG, "I2C0 bus recovered (gen %lu) — retrying GT911 init",
                 (unsigned long)gen);
        s_retry_backoff_us = PK_TOUCH_RETRY_FIRST_US;
    }

    if (pk_touch_init() == ESP_OK) {
        s_retry_backoff_us = PK_TOUCH_RETRY_FIRST_US;
        return;
    }

    s_next_retry_us    = now + s_retry_backoff_us;
    s_retry_backoff_us = (s_retry_backoff_us * 2 > PK_TOUCH_RETRY_MAX_US)
                       ? PK_TOUCH_RETRY_MAX_US
                       : s_retry_backoff_us * 2;
}
