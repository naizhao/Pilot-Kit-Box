#pragma once

#include "esp_err.h"
#include "gdl90_udp.h"

void pk_gdl90_wifi_init(void);
void pk_gdl90_wifi_discovery_poll(void);

typedef struct {
    gdl90_udp_target_t target;
    bool allowed;
    int64_t last_sent_us;
} pk_gdl90_wifi_endpoint_t;

/* Live snapshot. last_sent_us records local UDP submission, with no peer ACK. */
size_t pk_gdl90_wifi_endpoints(size_t offset, pk_gdl90_wifi_endpoint_t *out,
                              size_t capacity, bool *sta_ready);
/* Trusted local owner action. Registers a destination without changing access rules. */
esp_err_t pk_gdl90_wifi_add_target(const char *ip, const char *port);
/* Change the active list so every configured endpoint for this IPv4 stops/resumes. */
esp_err_t pk_gdl90_wifi_set_stopped(uint32_t ipv4_be, bool stopped);
bool pk_gdl90_wifi_ready(void);
void pk_gdl90_wifi_send(const uint8_t *frame, size_t len);
void pk_gdl90_wifi_raw_uat_set(bool enabled);
void pk_gdl90_wifi_offer_uat_mdb(const uint8_t *mdb, size_t len);
void pk_gdl90_wifi_drain_uat(bool demo);

bool pk_gdl90_wifi_whitelist_mode(void);
esp_err_t pk_gdl90_wifi_set_whitelist_mode(bool whitelist);
size_t pk_gdl90_wifi_rules(bool whitelist, size_t offset, uint32_t *out, size_t capacity);
esp_err_t pk_gdl90_wifi_add_rule(bool whitelist, const char *ip);
esp_err_t pk_gdl90_wifi_remove_rule(bool whitelist, uint32_t ip);

bool pk_gdl90_wifi_ip_allowed(uint32_t ipv4_be);
