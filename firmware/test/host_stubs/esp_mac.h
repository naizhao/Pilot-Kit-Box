#pragma once
#include "esp_err.h"
#include <stdint.h>
static inline esp_err_t esp_efuse_mac_get_default(uint8_t mac[6])
{
    for (int i = 0; i < 6; ++i) mac[i] = (uint8_t)(i + 1);
    return ESP_OK;
}
