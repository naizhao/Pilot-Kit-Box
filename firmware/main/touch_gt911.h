/*
 * touch_gt911.h — GT911 capacitive touch driver (zero-LVGL, frame-leading poll).
 */
#pragma once

#include <stdbool.h>
#include "esp_err.h"

/* Probe GT911 on shared I2C0 (0x5D or 0x14) and initialize driver.
 * Non-fatal on failure: UI still renders cleanly and retries via pk_touch_retry_tick(). */
esp_err_t pk_touch_init(void);

/* Poll one touch point in logical 800x480 landscape coordinates.
 * Returns true if finger is currently touching (and writes *out_x, *out_y).
 * Returns false if released, screen asleep, or touch driver not ready. */
bool pk_touch_poll(int *out_x, int *out_y);

#define PK_TOUCH_RETRY_FIRST_US   (2 * 1000 * 1000)
#define PK_TOUCH_RETRY_MAX_US     (30 * 1000 * 1000)

/* Periodically retry GT911 init if initial probe failed or I2C0 bus recovered. */
void pk_touch_retry_tick(void);
