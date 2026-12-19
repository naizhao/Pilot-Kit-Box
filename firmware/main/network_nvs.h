#pragma once
#include "nvs.h"

/* Each key is owned by one subsystem. Version keys when changing its wire format. */
static inline esp_err_t pk_net_read(const char *key, void *out, size_t *size)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open("pk_network", NVS_READONLY, &handle);
    if (err != ESP_OK) return err;
    err = nvs_get_blob(handle, key, out, size);
    nvs_close(handle);
    return err;
}

static inline esp_err_t pk_net_write(const char *key, const void *value, size_t size)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open("pk_network", NVS_READWRITE, &handle);
    if (err != ESP_OK) return err;
    err = size ? nvs_set_blob(handle, key, value, size) : nvs_erase_key(handle, key);
    if (!size && err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
    return err;
}
