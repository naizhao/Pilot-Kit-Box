#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct esp_netif esp_netif_t;
typedef struct { uint32_t addr; } host_ip4_addr_t;
typedef struct { host_ip4_addr_t ip, netmask; } esp_netif_ip_info_t;
esp_netif_t *esp_netif_get_handle_from_ifkey(const char *key);
bool esp_netif_is_netif_up(esp_netif_t *netif);
esp_err_t esp_netif_get_ip_info(esp_netif_t *netif, esp_netif_ip_info_t *info);
esp_err_t esp_netif_get_netif_impl_name(esp_netif_t *netif, char *name);
