#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define PK_WIFI_STA_SSID_MAX 32
#define PK_WIFI_STA_PASSWORD_MAX 64

typedef enum {
    PK_WIFI_STA_DISCONNECTED,
    PK_WIFI_STA_CONNECTING,
    PK_WIFI_STA_CONNECTED,
    PK_WIFI_STA_FAILED,
} pk_wifi_sta_state_t;

typedef struct {
    pk_wifi_sta_state_t state;
    uint32_t ipv4_be;
    uint32_t generation;
    esp_err_t error;
    uint8_t disconnect_reason;
    bool hotspot;
    char ssid[PK_WIFI_STA_SSID_MAX + 1];
    int8_t rssi;
} pk_wifi_sta_status_t;

#define PK_WIFI_AP_MAX_CLIENTS 8

typedef struct {
    uint8_t  mac[6];
    uint32_t ipv4_be;        /* 0 if DHCP lease not yet observed */
    uint16_t aid;
    int8_t   rssi;           /* dBm */
    bool     rssi_valid;
    uint32_t connected_s;    /* seconds since association */
    char     hostname[32];   /* optional DHCP hostname */
} pk_wifi_ap_client_t;

/* For trusted local UI. Copies inputs before returning. Empty password selects
 * an open network. While active, leave before requesting another network. */
esp_err_t pk_wifi_restore(void);
bool pk_wifi_remembered(void);
esp_err_t pk_wifi_resume(void);
esp_err_t pk_wifi_forget(void);
esp_err_t pk_wifi_sta_join(const char *ssid, const char *password);
esp_err_t pk_wifi_sta_leave(void);
esp_err_t pk_wifi_hotspot_start(const char *ssid, const char *password);
pk_wifi_sta_status_t pk_wifi_sta_status(void);

/* Snapshot currently associated SoftAP clients (non-blocking).
 * Returns total connected count; copies up to `capacity` entries into `out`. */
size_t pk_wifi_ap_clients(pk_wifi_ap_client_t *out, size_t capacity);
/* Deauthenticate one SoftAP client by MAC (async on sta_worker). */
esp_err_t pk_wifi_ap_kick_client(const uint8_t mac[6]);
/* Deauthenticate all SoftAP clients (async on sta_worker). */
esp_err_t pk_wifi_ap_kick_all(void);

/* Hold across one nonblocking UDP submission. Never call STA control while held. */
bool pk_wifi_sta_submission_begin(uint32_t generation, uint32_t ipv4_be);
void pk_wifi_sta_submission_end(void);

typedef enum {
    PK_WIFI_SCAN_IDLE, PK_WIFI_SCAN_RUNNING, PK_WIFI_SCAN_READY, PK_WIFI_SCAN_FAILED,
} pk_wifi_scan_state_t;

typedef struct {
    char ssid[PK_WIFI_STA_SSID_MAX + 1];
    uint8_t bssid[6];
    int8_t rssi;
    uint8_t authmode; /* ESP-IDF wifi_auth_mode_t numeric value */
    bool open;
} pk_wifi_scan_network_t;

typedef struct {
    pk_wifi_scan_state_t state;
    esp_err_t error;
    size_t count;
    bool truncated;
    const char *error_stage;
    esp_err_t stop_error;
} pk_wifi_scan_status_t;

/* Starts on the STA worker, with or without an IPv4 address. */
esp_err_t pk_wifi_sta_scan_start(void);
pk_wifi_scan_status_t pk_wifi_sta_scan_results(size_t offset,
    pk_wifi_scan_network_t *out, size_t capacity);
/* Connect to the selected advertisement, including its BSSID. */
esp_err_t pk_wifi_sta_join_network(const pk_wifi_scan_network_t *network,
                                  const char *password);

void pk_wifi_recordings_start(void);

#define PK_WIFI_HTTP_MAX_PEERS 8

typedef struct {
    uint32_t ipv4_be;
    bool     live_audio;     /* currently streaming live radio audio */
    bool     http_recent;    /* accessed HTTP API within recent window */
    uint32_t last_seen_s;    /* seconds since last activity */
} pk_wifi_http_peer_t;

/* Non-blocking snapshot of recently active HTTP / live-audio Wi-Fi clients. */
size_t pk_wifi_http_peers(pk_wifi_http_peer_t *out, size_t capacity);

void pk_wifi_radio_submit(const int16_t *pcm, size_t frames);
