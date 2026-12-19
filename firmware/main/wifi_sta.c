#include "wifi_sta.h"
#include "network_nvs.h"
#include "pk_conn_clients.h"
#include "esp_timer.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_hosted.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

static const char *TAG = "wifi_sta";
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static pk_wifi_sta_status_t s_status;
static TaskHandle_t s_task;
static StaticSemaphore_t s_barrier_storage;
static SemaphoreHandle_t s_barrier;
static StaticSemaphore_t s_submission_storage;
static SemaphoreHandle_t s_submission;
static uint32_t s_generation;
static bool s_associated;
static bool s_busy;
static bool s_leave;
static bool s_accept_events;
static wifi_config_t s_pending;
#define SCAN_RESULT_LIMIT 24
static bool s_scan_pending;
static bool s_scan_cancelled;
static pk_wifi_scan_status_t s_scan;
static pk_wifi_scan_network_t s_networks[SCAN_RESULT_LIMIT];

/* These resources belong to the worker. BLE shares Hosted, not the STA driver. */
static esp_netif_t *s_sta, *s_ap;
static bool s_ap_mode;
static bool s_remembered;
static bool s_desired_hotspot;
static bool s_join_pending;
static int64_t s_retry_at_us;
static unsigned s_retry_s;
static char s_active_ssid[PK_WIFI_STA_SSID_MAX + 1];
static pk_conn_ap_table_t s_ap_clients;
static bool s_kick_pending;
static bool s_kick_all;
static uint8_t s_kick_mac[6];
static uint16_t s_kick_aid;
static bool s_clients_sync_pending;
typedef struct {
    uint8_t paused, hotspot, has_bssid, bssid[6];
    char ssid[PK_WIFI_STA_SSID_MAX + 1];
    char password[PK_WIFI_STA_PASSWORD_MAX + 1];
} wifi_profile_t;

/* Caller holds s_lock. Leave interrupts the wait immediately. */
static void schedule_retry(esp_err_t err, unsigned reason)
{
    s_accept_events = false;
    s_associated = false;
    s_scan_cancelled = true;
    if (s_leave || !s_pending.sta.ssid[0]) return;
    s_retry_s = !s_retry_s ? 1 : s_retry_s < 16 ? s_retry_s * 2 : 30;
    s_retry_at_us = esp_timer_get_time() + (int64_t)s_retry_s * 1000000;
    s_status = (pk_wifi_sta_status_t){.state = PK_WIFI_STA_CONNECTING,
        .hotspot = s_desired_hotspot, .error = err, .disconnect_reason = reason};
}
static bool s_wifi_initialized;
static bool s_started;
static esp_event_handler_instance_t s_wifi_events, s_ip_events;

ESP_EVENT_DEFINE_BASE(PK_WIFI_STA_EVENT);
enum { STA_EVENT_BARRIER };

static void event_barrier(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)id;
    (void)data;
    xSemaphoreGive(s_barrier);
}

static void clear_credentials(wifi_config_t *config)
{
    volatile unsigned char *data = (volatile unsigned char *)config;
    for (size_t i = 0; i < sizeof(*config); ++i) data[i] = 0;
}

static void sta_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    xSemaphoreTake(s_submission, portMAX_DELAY);
    portENTER_CRITICAL(&s_lock);
    if (s_accept_events && s_status.hotspot && base == WIFI_EVENT &&
        id == WIFI_EVENT_AP_START) {
        portEXIT_CRITICAL(&s_lock);
        esp_netif_ip_info_t info;
        esp_netif_dhcp_status_t dhcp;
        const bool ready = s_ap && esp_netif_is_netif_up(s_ap) &&
            esp_netif_get_ip_info(s_ap, &info) == ESP_OK && info.ip.addr &&
            esp_netif_dhcps_get_status(s_ap, &dhcp) == ESP_OK && dhcp == ESP_NETIF_DHCP_STARTED;
        portENTER_CRITICAL(&s_lock);
        if (s_accept_events && s_status.hotspot) {
            if (ready) {
                s_retry_s = 0;
                s_status = (pk_wifi_sta_status_t){.state = PK_WIFI_STA_CONNECTED,
                    .ipv4_be = info.ip.addr, .generation = ++s_generation, .hotspot = true};
                memcpy(s_status.ssid, s_active_ssid, sizeof(s_status.ssid));
            } else {
                schedule_retry(ESP_FAIL, 0);
                xTaskNotifyGive(s_task);
            }
        }
    } else if (s_accept_events && s_status.hotspot && base == WIFI_EVENT &&
               id == WIFI_EVENT_AP_STACONNECTED) {
        const wifi_event_ap_staconnected_t *ev = data;
        if (ev) {
            (void)pk_conn_ap_on_assoc(&s_ap_clients, ev->mac, ev->aid, esp_timer_get_time());
            s_clients_sync_pending = true;
            xTaskNotifyGive(s_task);
        }
    } else if (s_accept_events && s_status.hotspot && base == WIFI_EVENT &&
               id == WIFI_EVENT_AP_STADISCONNECTED) {
        const wifi_event_ap_stadisconnected_t *ev = data;
        if (ev) {
            (void)pk_conn_ap_remove_mac(&s_ap_clients, ev->mac);
        }
    } else if (s_accept_events && s_status.hotspot && base == IP_EVENT &&
               id == IP_EVENT_ASSIGNED_IP_TO_CLIENT) {
        const ip_event_assigned_ip_to_client_t *ev = data;
        if (ev) {
            (void)pk_conn_ap_on_ip(&s_ap_clients, ev->mac, ev->ip.addr,
                                   ev->hostname, esp_timer_get_time());
        }
    } else if (s_accept_events && s_status.hotspot && base == WIFI_EVENT &&
               id == WIFI_EVENT_AP_STOP) {
        pk_conn_ap_clear(&s_ap_clients);
        schedule_retry(ESP_FAIL, 0);
        xTaskNotifyGive(s_task);
    } else if (s_accept_events && !s_status.hotspot) {
        if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
            const wifi_event_sta_connected_t *ev = data;
            s_associated = true;
            if (ev && ev->ssid_len > 0) {
                size_t n = ev->ssid_len > PK_WIFI_STA_SSID_MAX
                             ? PK_WIFI_STA_SSID_MAX : ev->ssid_len;
                memcpy(s_active_ssid, ev->ssid, n);
                s_active_ssid[n] = '\0';
            }
        } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP && s_associated) {
            const ip_event_got_ip_t *event = data;
            if (event && event->esp_netif == arg && event->ip_info.ip.addr &&
                (s_status.state != PK_WIFI_STA_CONNECTED ||
                 s_status.ipv4_be != event->ip_info.ip.addr)) {
                s_retry_s = 0;
                s_status = (pk_wifi_sta_status_t){.state = PK_WIFI_STA_CONNECTED,
                    .ipv4_be = event->ip_info.ip.addr, .generation = ++s_generation};
                memcpy(s_status.ssid, s_active_ssid, sizeof(s_status.ssid));
                s_clients_sync_pending = true;
                xTaskNotifyGive(s_task);
            }
        } else if (base == IP_EVENT && id == IP_EVENT_STA_LOST_IP) {
            s_status = (pk_wifi_sta_status_t){.state = PK_WIFI_STA_CONNECTING};
        } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
            const wifi_event_sta_disconnected_t *event = data;
            schedule_retry(ESP_FAIL, event ? event->reason : 0);
            portEXIT_CRITICAL(&s_lock);
            xSemaphoreGive(s_submission);
            xTaskNotifyGive(s_task);
            return;
        }
    }
    portEXIT_CRITICAL(&s_lock);
    xSemaphoreGive(s_submission);
}

static esp_err_t create_sta(void)
{
    esp_err_t err;
    if (!s_sta) {
        if ((err = esp_netif_init()) != ESP_OK) return err;
        err = esp_event_loop_create_default();
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;
        s_sta = esp_netif_create_default_wifi_sta();
        if (!s_sta) return ESP_ERR_NO_MEM;
    }
    if (!s_wifi_initialized) {
        if (esp_hosted_connect_to_slave() != 0) return ESP_FAIL;
        const wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
        if ((err = esp_wifi_init(&init)) != ESP_OK) return err;
        s_wifi_initialized = true;
    }
    if (!s_ap) {
        s_ap = esp_netif_create_default_wifi_ap();
        if (!s_ap) return ESP_ERR_NO_MEM;
    }
    if (!s_wifi_events) {
        err = esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                   sta_event, s_sta, &s_wifi_events);
        if (err != ESP_OK) return err;
    }
    if (!s_ip_events) {
        err = esp_event_handler_instance_register(IP_EVENT, ESP_EVENT_ANY_ID,
                                                   sta_event, s_sta, &s_ip_events);
        if (err != ESP_OK) return err;
        err = esp_event_handler_register(PK_WIFI_STA_EVENT, STA_EVENT_BARRIER, event_barrier, NULL);
        if (err != ESP_OK) {
            esp_event_handler_instance_unregister(IP_EVENT, ESP_EVENT_ANY_ID, s_ip_events);
            s_ip_events = NULL;
            return err;
        }
    }
    return ESP_OK;
}

static esp_err_t stop_sta(void)
{
    if (!s_started) return ESP_OK;
    wifi_config_t blank = {0};
    esp_err_t cleared = ESP_OK;
    if (!s_ap_mode) {
        (void)esp_wifi_disconnect();
        cleared = esp_wifi_set_config(WIFI_IF_STA, &blank);
    }
    esp_err_t err = esp_wifi_stop();
    if (err != ESP_OK) return err;
    s_started = false;
    portENTER_CRITICAL(&s_lock);
    pk_conn_ap_clear(&s_ap_clients);
    s_active_ssid[0] = '\0';
    portEXIT_CRITICAL(&s_lock);
    if (s_ap_mode) {
        /* Use a valid empty-secret template only after stopping the radio. */
        blank.ap = (wifi_ap_config_t){.ssid = "Pilot Kit", .ssid_len = 9,
            .channel = 1, .authmode = WIFI_AUTH_OPEN, .max_connection = 1};
        cleared = esp_wifi_set_config(WIFI_IF_AP, &blank);
    }
    /* Drain the old default event loop before another association is accepted. */
    err = esp_event_post(PK_WIFI_STA_EVENT, STA_EVENT_BARRIER, NULL, 0, portMAX_DELAY);
    if (err == ESP_OK) (void)xSemaphoreTake(s_barrier, portMAX_DELAY);
    return err == ESP_OK ? cleared : err;
}

static esp_err_t start_radio(void)
{
    esp_err_t err = create_sta();
    if (err != ESP_OK) return err;
    if (s_started) return ESP_OK;
    if ((err = esp_wifi_set_storage(WIFI_STORAGE_RAM)) != ESP_OK) return err;
    if ((err = esp_wifi_set_mode(WIFI_MODE_STA)) != ESP_OK) return err;
    if ((err = esp_wifi_start()) != ESP_OK) return err;
    s_started = true;
    s_ap_mode = false;
    return ESP_OK;
}

static esp_err_t start_hotspot(wifi_config_t *config)
{
    esp_err_t err = create_sta();
    if (err != ESP_OK) return err;
    if ((err = esp_wifi_set_storage(WIFI_STORAGE_RAM)) != ESP_OK) return err;
    if ((err = esp_wifi_set_mode(WIFI_MODE_AP)) != ESP_OK) return err;
    if ((err = esp_wifi_set_config(WIFI_IF_AP, config)) != ESP_OK) return err;
    char ap_ssid[PK_WIFI_STA_SSID_MAX + 1] = {0};
    size_t slen = config->ap.ssid_len;
    if (slen > PK_WIFI_STA_SSID_MAX) slen = PK_WIFI_STA_SSID_MAX;
    memcpy(ap_ssid, config->ap.ssid, slen);
    ap_ssid[slen] = '\0';
    clear_credentials(config);
    portENTER_CRITICAL(&s_lock);
    const bool start = !s_leave;
    s_accept_events = start;
    if (start) {
        memcpy(s_active_ssid, ap_ssid, sizeof(s_active_ssid));
        pk_conn_ap_clear(&s_ap_clients);
    }
    portEXIT_CRITICAL(&s_lock);
    if (start) err = esp_wifi_start();
    if (start && err == ESP_OK) {
        s_started = true;
        s_ap_mode = true;
    } else {
        wifi_config_t blank = {.ap = {.ssid = "Pilot Kit", .ssid_len = 9,
            .channel = 1, .authmode = WIFI_AUTH_OPEN, .max_connection = 1}};
        (void)esp_wifi_set_config(WIFI_IF_AP, &blank);
    }
    return err;
}

static esp_err_t start_sta(wifi_config_t *config)
{
    esp_err_t err = start_radio();
    if (err != ESP_OK) return err;
    if ((err = esp_wifi_set_config(WIFI_IF_STA, config)) != ESP_OK) return err;
    char sta_ssid[PK_WIFI_STA_SSID_MAX + 1] = {0};
    memcpy(sta_ssid, config->sta.ssid, PK_WIFI_STA_SSID_MAX);
    sta_ssid[PK_WIFI_STA_SSID_MAX] = '\0';
    clear_credentials(config);
    portENTER_CRITICAL(&s_lock);
    s_associated = false;
    s_accept_events = !s_leave;
    const bool connect = s_accept_events;
    if (connect) memcpy(s_active_ssid, sta_ssid, sizeof(s_active_ssid));
    portEXIT_CRITICAL(&s_lock);
    return connect ? esp_wifi_connect() : ESP_OK;
}

static void scan_networks(bool temporary_radio)
{
    const char *stage = "radio";
    esp_err_t err = start_radio();
    wifi_ap_record_t *records = NULL;
    uint16_t count = 0, total = 0;
    if (err == ESP_OK) {
        stage = "scan";
        err = esp_wifi_scan_start(NULL, true);
    }
    if (err == ESP_OK) {
        stage = "count";
        err = esp_wifi_scan_get_ap_num(&total);
    }
    if (err == ESP_OK && total) {
        stage = "records";
        count = total > SCAN_RESULT_LIMIT ? SCAN_RESULT_LIMIT : total;
        records = calloc(count, sizeof(*records));
        err = records ? esp_wifi_scan_get_ap_records(&count, records) : ESP_ERR_NO_MEM;
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Wi-Fi scan %s failed: %s", stage, esp_err_to_name(err));
        if (s_started && !s_ap_mode) (void)esp_wifi_clear_ap_list();
    }
    const esp_err_t stopped = temporary_radio ? stop_sta() : ESP_OK;
    if (stopped != ESP_OK) ESP_LOGW(TAG, "Wi-Fi scan stop: %s", esp_err_to_name(stopped));

    /* ESP-IDF returns records sorted by RSSI. Keep the first of each SSID/security
     * pair, and preserve separately advertised security types for the same SSID. */
    portENTER_CRITICAL(&s_lock);
    s_scan = (pk_wifi_scan_status_t){.state = PK_WIFI_SCAN_READY, .stop_error = stopped};
    if (s_scan_cancelled || s_leave) {
        s_scan.state = PK_WIFI_SCAN_IDLE;
    } else if (err != ESP_OK) {
        s_scan.state = PK_WIFI_SCAN_FAILED;
        s_scan.error = err;
        s_scan.error_stage = stage;
    } else {
        s_scan.truncated = total > count;
        for (size_t i = 0; i < count; ++i) {
            const wifi_ap_record_t *ap = &records[i];
            if (!ap->ssid[0]) continue;
            size_t j = 0;
            for (; j < s_scan.count; ++j)
                if (s_networks[j].authmode == ap->authmode &&
                    strncmp(s_networks[j].ssid, (const char *)ap->ssid,
                            PK_WIFI_STA_SSID_MAX) == 0) break;
            if (j < s_scan.count) continue;
            pk_wifi_scan_network_t *out = &s_networks[s_scan.count++];
            memcpy(out->ssid, ap->ssid, PK_WIFI_STA_SSID_MAX);
            out->ssid[PK_WIFI_STA_SSID_MAX] = 0;
            memcpy(out->bssid, ap->bssid, sizeof(out->bssid));
            out->rssi = ap->rssi;
            out->authmode = ap->authmode;
            out->open = ap->authmode == WIFI_AUTH_OPEN;
        }
    }
    s_busy = s_leave || s_scan_cancelled;
    size_t visible = s_scan.count;
    portEXIT_CRITICAL(&s_lock);
    ESP_LOGI(TAG, "Wi-Fi scan totals: reported=%u fetched=%u visible=%u",
             (unsigned)total, (unsigned)count, (unsigned)visible);
    free(records);
}

static void sync_connected_clients(void)
{
    if (!s_started) return;
    if (s_ap_mode) {
        wifi_sta_list_t list;
        memset(&list, 0, sizeof(list));
        if (esp_wifi_ap_get_sta_list(&list) != ESP_OK) return;

        int n = list.num;
        if (n < 0) n = 0;
        if (n > PK_CONN_AP_MAX_CLIENTS) n = PK_CONN_AP_MAX_CLIENTS;

        esp_netif_pair_mac_ip_t pairs[PK_CONN_AP_MAX_CLIENTS];
        memset(pairs, 0, sizeof(pairs));
        for (int i = 0; i < n; ++i) {
            memcpy(pairs[i].mac, list.sta[i].mac, 6);
        }
        bool have_ips = (n > 0 && s_ap != NULL &&
                         esp_netif_dhcps_get_clients_by_mac(s_ap, n, pairs) == ESP_OK);

        const int64_t now_us = esp_timer_get_time();
        portENTER_CRITICAL(&s_lock);
        /* Prune any slot not present in the authoritative AP station list */
        for (size_t i = 0; i < s_ap_clients.count; ) {
            bool found = false;
            for (int j = 0; j < n; ++j) {
                if (memcmp(s_ap_clients.slots[i].mac, list.sta[j].mac, 6) == 0) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                (void)pk_conn_ap_remove_mac(&s_ap_clients, s_ap_clients.slots[i].mac);
            } else {
                ++i;
            }
        }
        /* Upsert every associated station with live RSSI + DHCP IP */
        for (int i = 0; i < n; ++i) {
            int idx = pk_conn_ap_find_mac(&s_ap_clients, list.sta[i].mac);
            if (idx < 0) {
                idx = pk_conn_ap_on_assoc(&s_ap_clients, list.sta[i].mac, 0, now_us);
            }
            if (idx >= 0) {
                s_ap_clients.slots[idx].rssi = list.sta[i].rssi;
                s_ap_clients.slots[idx].rssi_valid = true;
                if (have_ips && pairs[i].ip.addr != 0) {
                    s_ap_clients.slots[idx].ipv4_be = pairs[i].ip.addr;
                }
            }
        }
        portEXIT_CRITICAL(&s_lock);
    } else if (s_associated) {
        wifi_ap_record_t ap;
        memset(&ap, 0, sizeof(ap));
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
            portENTER_CRITICAL(&s_lock);
            if (s_status.state == PK_WIFI_STA_CONNECTED && !s_status.hotspot) {
                s_status.rssi = ap.rssi;
                if (ap.ssid[0] && !s_status.ssid[0]) {
                    memcpy(s_status.ssid, ap.ssid, PK_WIFI_STA_SSID_MAX);
                    s_status.ssid[PK_WIFI_STA_SSID_MAX] = '\0';
                }
            }
            portEXIT_CRITICAL(&s_lock);
        }
    }
}

static void perform_pending_kick(bool kick_all, const uint8_t mac[6], uint16_t cached_aid)
{
    if (!s_started || !s_ap_mode) return;
    if (kick_all) {
        esp_err_t err = esp_wifi_deauth_sta(0);
        ESP_LOGI(TAG, "AP kick all clients -> %s", esp_err_to_name(err));
        if (err == ESP_OK) {
            portENTER_CRITICAL(&s_lock);
            pk_conn_ap_clear(&s_ap_clients);
            portEXIT_CRITICAL(&s_lock);
        }
        return;
    }
    uint16_t aid = cached_aid;
    uint16_t live_aid = 0;
    if (esp_wifi_ap_get_sta_aid(mac, &live_aid) == ESP_OK && live_aid != 0) {
        aid = live_aid;
    }
    if (aid == 0) {
        ESP_LOGW(TAG, "AP kick %02X:%02X:%02X:%02X:%02X:%02X skipped: AID unknown",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        return;
    }
    esp_err_t err = esp_wifi_deauth_sta(aid);
    ESP_LOGI(TAG, "AP kick %02X:%02X:%02X:%02X:%02X:%02X (aid=%u) -> %s",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
             (unsigned)aid, esp_err_to_name(err));
    if (err == ESP_OK) {
        portENTER_CRITICAL(&s_lock);
        (void)pk_conn_ap_remove_mac(&s_ap_clients, mac);
        portEXIT_CRITICAL(&s_lock);
    }
}

static void sta_worker(void *arg)
{
    (void)arg;
    for (;;) {
        portENTER_CRITICAL(&s_lock);
        int64_t deadline = s_retry_at_us;
        const bool poll_active = s_started &&
            ((s_ap_mode && s_ap_clients.count > 0) ||
             (!s_ap_mode && s_status.state == PK_WIFI_STA_CONNECTED));
        portEXIT_CRITICAL(&s_lock);
        int64_t remaining = deadline - esp_timer_get_time();
        TickType_t wait = deadline
            ? (remaining <= 0 ? 0 : pdMS_TO_TICKS((remaining + 999) / 1000) + 1)
            : (poll_active ? pdMS_TO_TICKS(4000) : portMAX_DELAY);
        const uint32_t notified = ulTaskNotifyTake(pdTRUE, wait);
        wifi_config_t config = {0};
        portENTER_CRITICAL(&s_lock);
        if (s_kick_pending) {
            const bool kick_all = s_kick_all;
            uint8_t kmac[6];
            memcpy(kmac, s_kick_mac, 6);
            const uint16_t kaid = s_kick_aid;
            s_kick_pending = false;
            portEXIT_CRITICAL(&s_lock);
            perform_pending_kick(kick_all, kmac, kaid);
            sync_connected_clients();
            continue;
        }
        if (s_clients_sync_pending || (notified == 0 && poll_active && !s_leave && !s_join_pending && !s_scan_pending)) {
            s_clients_sync_pending = false;
            portEXIT_CRITICAL(&s_lock);
            sync_connected_clients();
            continue;
        }
        if (s_scan_pending && !s_leave && !s_scan_cancelled) {
            s_scan_pending = false;
            const bool temporary_radio = !s_started;
            portEXIT_CRITICAL(&s_lock);
            scan_networks(temporary_radio);
            continue;
        }
        if (s_scan_pending) {
            s_scan_pending = false;
            s_scan = (pk_wifi_scan_status_t){0};
        }
        const bool hotspot = s_desired_hotspot;
        const bool retry = s_retry_at_us && esp_timer_get_time() >= s_retry_at_us;
        if (!s_leave && !retry && !s_join_pending) {
            portEXIT_CRITICAL(&s_lock);
            continue;
        }
        const bool join = !s_leave;
        s_join_pending = false;
        s_retry_at_us = 0;
        if (join) config = s_pending;
        const bool stop = !join || s_started;
        s_busy = true;
        if (stop) s_accept_events = false;
        portEXIT_CRITICAL(&s_lock);

        esp_err_t err = stop ? stop_sta() : ESP_OK;
        if (join && err == ESP_OK) err = hotspot ? start_hotspot(&config) : start_sta(&config);
        clear_credentials(&config);
        if (err != ESP_OK) {
            xSemaphoreTake(s_submission, portMAX_DELAY);
            portENTER_CRITICAL(&s_lock);
            if (join) schedule_retry(err, 0);
            else s_status = (pk_wifi_sta_status_t){.state = PK_WIFI_STA_FAILED, .error = err};
            portEXIT_CRITICAL(&s_lock);
            xSemaphoreGive(s_submission);
            if (join) (void)stop_sta();
            ESP_LOGW(TAG, "STA operation failed: %s", esp_err_to_name(err));
        }
        portENTER_CRITICAL(&s_lock);
        if (join && s_leave) {
            portEXIT_CRITICAL(&s_lock);
            xTaskNotifyGive(s_task);
            continue;
        }
        s_busy = false;
        s_leave = false;
        portEXIT_CRITICAL(&s_lock);
    }
}

static esp_err_t ensure_worker(void)
{
    if (!s_submission) s_submission = xSemaphoreCreateMutexStatic(&s_submission_storage);
    if (!s_barrier) s_barrier = xSemaphoreCreateBinaryStatic(&s_barrier_storage);
    if (!s_task && xTaskCreateWithCaps(
            sta_worker, "box_sta", 4096, NULL, 3, &s_task,
            MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT) != pdPASS)
        return ESP_ERR_NO_MEM;
    return ESP_OK;
}

esp_err_t pk_wifi_sta_scan_start(void)
{
    const esp_err_t err = ensure_worker();
    if (err != ESP_OK) return err;
    portENTER_CRITICAL(&s_lock);
    if (s_busy || (s_status.hotspot && s_accept_events) || s_status.state == PK_WIFI_STA_CONNECTING) {
        portEXIT_CRITICAL(&s_lock);
        return ESP_ERR_INVALID_STATE;
    }
    s_busy = true;
    s_scan_pending = true;
    s_scan_cancelled = false;
    s_scan = (pk_wifi_scan_status_t){.state = PK_WIFI_SCAN_RUNNING};
    portEXIT_CRITICAL(&s_lock);
    xTaskNotifyGive(s_task);
    return ESP_OK;
}

pk_wifi_scan_status_t pk_wifi_sta_scan_results(size_t offset,
    pk_wifi_scan_network_t *out, size_t capacity)
{
    portENTER_CRITICAL(&s_lock);
    const pk_wifi_scan_status_t status = s_scan;
    for (size_t i = 0; out && i < capacity && offset < status.count; ++i, ++offset)
        out[i] = s_networks[offset];
    portEXIT_CRITICAL(&s_lock);
    return status;
}

static esp_err_t submit_profile(const wifi_profile_t *profile, bool persist)
{
    if (profile->hotspot > 1 || profile->has_bssid > 1) return ESP_ERR_INVALID_ARG;
    size_t ssid_len = strnlen(profile->ssid, sizeof profile->ssid);
    size_t pass_len = strnlen(profile->password, sizeof profile->password);
    if (!ssid_len || ssid_len > PK_WIFI_STA_SSID_MAX ||
        pass_len > PK_WIFI_STA_PASSWORD_MAX || (pass_len && pass_len < 8) ||
        (profile->hotspot && (pass_len < 8 || pass_len == 64 || profile->has_bssid)))
        return ESP_ERR_INVALID_ARG;
    for (size_t i = 0; i < pass_len; ++i) {
        unsigned char ch = (unsigned char)profile->password[i];
        bool hex = (ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'F') ||
                   (ch >= 'a' && ch <= 'f');
        if (ch < 32 || ch > 126 || (pass_len == 64 && !hex)) return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = ensure_worker();
    if (err != ESP_OK) return err;
    xSemaphoreTake(s_submission, portMAX_DELAY);
    portENTER_CRITICAL(&s_lock);
    if (s_busy || s_accept_events || s_join_pending || s_retry_at_us) {
        portEXIT_CRITICAL(&s_lock);
        xSemaphoreGive(s_submission);
        return ESP_ERR_INVALID_STATE;
    }
    s_busy = true;
    portEXIT_CRITICAL(&s_lock);
    if (persist) err = pk_net_write("profile1", profile, sizeof(*profile));
    portENTER_CRITICAL(&s_lock);
    if (err != ESP_OK) s_busy = false;
    else {
        clear_credentials(&s_pending);
        if (profile->hotspot) {
            s_pending.ap.ssid_len = ssid_len;
            s_pending.ap.authmode = WIFI_AUTH_WPA2_PSK;
            s_pending.ap.channel = 1;
            s_pending.ap.max_connection = ESP_WIFI_MAX_CONN_NUM;
            memcpy(s_pending.ap.ssid, profile->ssid, ssid_len);
            memcpy(s_pending.ap.password, profile->password, pass_len);
        } else {
            memcpy(s_pending.sta.ssid, profile->ssid, ssid_len);
            memcpy(s_pending.sta.password, profile->password, pass_len);
            s_pending.sta.threshold.authmode = pass_len ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
            s_pending.sta.bssid_set = profile->has_bssid;
            memcpy(s_pending.sta.bssid, profile->bssid, sizeof(profile->bssid));
        }
        s_remembered = true;
        s_join_pending = true;
        s_desired_hotspot = profile->hotspot;
        s_retry_s = 0;
        s_status = (pk_wifi_sta_status_t){.state = PK_WIFI_STA_CONNECTING, .hotspot = profile->hotspot};
    }
    portEXIT_CRITICAL(&s_lock);
    xSemaphoreGive(s_submission);
    if (err == ESP_OK) xTaskNotifyGive(s_task);
    return err;
}

static void clear_profile(wifi_profile_t *profile)
{
    volatile uint8_t *bytes = (volatile uint8_t *)profile;
    for (size_t i = 0; i < sizeof(*profile); ++i) bytes[i] = 0;
}

static esp_err_t join_wifi(const char *ssid, const char *password, const uint8_t *bssid,
                           bool hotspot)
{
    if (!ssid || !password || strnlen(ssid, PK_WIFI_STA_SSID_MAX + 1) > PK_WIFI_STA_SSID_MAX ||
        strnlen(password, PK_WIFI_STA_PASSWORD_MAX + 1) > PK_WIFI_STA_PASSWORD_MAX)
        return ESP_ERR_INVALID_ARG;
    wifi_profile_t profile = {.hotspot = hotspot, .has_bssid = bssid != NULL};
    memcpy(profile.ssid, ssid, strlen(ssid));
    memcpy(profile.password, password, strlen(password));
    if (bssid) memcpy(profile.bssid, bssid, sizeof(profile.bssid));
    esp_err_t err = submit_profile(&profile, true);
    clear_profile(&profile);
    return err;
}

static esp_err_t load_profile(wifi_profile_t *profile)
{
    size_t len = sizeof(*profile);
    esp_err_t err = pk_net_read("profile1", profile, &len);
    if (err == ESP_OK && (len != sizeof(*profile) || profile->paused > 1))
        err = ESP_ERR_INVALID_SIZE;
    return err;
}

static esp_err_t use_saved_profile(bool resume)
{
    wifi_profile_t profile = {0};
    esp_err_t err = load_profile(&profile);
    if (err == ESP_OK) {
        portENTER_CRITICAL(&s_lock);
        s_remembered = true;
        portEXIT_CRITICAL(&s_lock);
        if (resume || !profile.paused) {
            profile.paused = 0;
            err = submit_profile(&profile, resume);
        }
    }
    clear_profile(&profile);
    if (!resume && err == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    return err;
}

esp_err_t pk_wifi_restore(void) { return use_saved_profile(false); }
esp_err_t pk_wifi_resume(void) { return use_saved_profile(true); }

bool pk_wifi_remembered(void)
{
    portENTER_CRITICAL(&s_lock);
    bool saved = s_remembered;
    portEXIT_CRITICAL(&s_lock);
    return saved;
}

esp_err_t pk_wifi_sta_join(const char *ssid, const char *password)
{
    return join_wifi(ssid, password, NULL, false);
}

esp_err_t pk_wifi_sta_join_network(const pk_wifi_scan_network_t *network,
                                  const char *password)
{
    if (!network || !password || network->open != (password[0] == 0))
        return ESP_ERR_INVALID_ARG;
    switch (network->authmode) {
    case WIFI_AUTH_OPEN:
    case WIFI_AUTH_WPA2_PSK:
    case WIFI_AUTH_WPA_WPA2_PSK:
    case WIFI_AUTH_WPA3_PSK:
    case WIFI_AUTH_WPA2_WPA3_PSK:
        return join_wifi(network->ssid, password, network->bssid, false);
    default:
        return ESP_ERR_NOT_SUPPORTED;
    }
}

esp_err_t pk_wifi_hotspot_start(const char *ssid, const char *password)
{
    return join_wifi(ssid, password, NULL, true);
}

static esp_err_t disable_wifi(bool forget)
{
    esp_err_t err = ensure_worker();
    if (err != ESP_OK) return err;
    xSemaphoreTake(s_submission, portMAX_DELAY);
    if (forget) err = pk_net_write("profile1", NULL, 0);
    else {
        wifi_profile_t profile = {0};
        err = load_profile(&profile);
        if (err == ESP_OK) {
            profile.paused = 1;
            err = pk_net_write("profile1", &profile, sizeof(profile));
        }
        if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
        clear_profile(&profile);
    }
    if (err != ESP_OK) {
        xSemaphoreGive(s_submission);
        return err;
    }
    portENTER_CRITICAL(&s_lock);
    s_accept_events = false;
    s_busy = true;
    s_leave = true;
    if (forget) s_remembered = false;
    s_retry_at_us = 0;
    s_join_pending = false;
    clear_credentials(&s_pending);
    s_scan_cancelled = true;
    s_scan = (pk_wifi_scan_status_t){0};
    s_status = (pk_wifi_sta_status_t){.state = PK_WIFI_STA_DISCONNECTED};
    portEXIT_CRITICAL(&s_lock);
    xSemaphoreGive(s_submission);
    xTaskNotifyGive(s_task);
    return ESP_OK;
}

esp_err_t pk_wifi_sta_leave(void) { return disable_wifi(false); }
esp_err_t pk_wifi_forget(void) { return disable_wifi(true); }

pk_wifi_sta_status_t pk_wifi_sta_status(void)
{
    portENTER_CRITICAL(&s_lock);
    const pk_wifi_sta_status_t status = s_status;
    portEXIT_CRITICAL(&s_lock);
    return status;
}

size_t pk_wifi_ap_clients(pk_wifi_ap_client_t *out, size_t capacity)
{
    pk_conn_ap_table_t snap;
    portENTER_CRITICAL(&s_lock);
    snap = s_ap_clients;
    portEXIT_CRITICAL(&s_lock);

    const int64_t now_us = esp_timer_get_time();
    const size_t n = snap.count < PK_CONN_AP_MAX_CLIENTS ? snap.count : PK_CONN_AP_MAX_CLIENTS;
    for (size_t i = 0; out && i < capacity && i < n; ++i) {
        const pk_conn_ap_slot_t *s = &snap.slots[i];
        memset(&out[i], 0, sizeof(out[i]));
        memcpy(out[i].mac, s->mac, 6);
        out[i].ipv4_be    = s->ipv4_be;
        out[i].aid        = s->aid;
        out[i].rssi       = s->rssi;
        out[i].rssi_valid = s->rssi_valid;
        if (s->connected_at_us > 0 && now_us > s->connected_at_us) {
            out[i].connected_s = (uint32_t)((now_us - s->connected_at_us) / 1000000LL);
        }
        memcpy(out[i].hostname, s->hostname, sizeof(out[i].hostname));
    }
    return n;
}

esp_err_t pk_wifi_ap_kick_client(const uint8_t mac[6])
{
    if (!mac) return ESP_ERR_INVALID_ARG;
    const esp_err_t err = ensure_worker();
    if (err != ESP_OK) return err;
    portENTER_CRITICAL(&s_lock);
    if (!s_started || !s_ap_mode) {
        portEXIT_CRITICAL(&s_lock);
        return ESP_ERR_INVALID_STATE;
    }
    int idx = pk_conn_ap_find_mac(&s_ap_clients, mac);
    s_kick_all = false;
    memcpy(s_kick_mac, mac, 6);
    s_kick_aid = (idx >= 0) ? s_ap_clients.slots[idx].aid : 0;
    s_kick_pending = true;
    portEXIT_CRITICAL(&s_lock);
    xTaskNotifyGive(s_task);
    return ESP_OK;
}

esp_err_t pk_wifi_ap_kick_all(void)
{
    const esp_err_t err = ensure_worker();
    if (err != ESP_OK) return err;
    portENTER_CRITICAL(&s_lock);
    if (!s_started || !s_ap_mode) {
        portEXIT_CRITICAL(&s_lock);
        return ESP_ERR_INVALID_STATE;
    }
    s_kick_all = true;
    memset(s_kick_mac, 0, sizeof(s_kick_mac));
    s_kick_aid = 0;
    s_kick_pending = true;
    portEXIT_CRITICAL(&s_lock);
    xTaskNotifyGive(s_task);
    return ESP_OK;
}

bool pk_wifi_sta_submission_begin(uint32_t generation, uint32_t ipv4_be)
{
    if (xSemaphoreTake(s_submission, 0) != pdTRUE) return false;
    const pk_wifi_sta_status_t status = pk_wifi_sta_status();
    if (status.state == PK_WIFI_STA_CONNECTED && status.generation == generation &&
        status.ipv4_be == ipv4_be) return true;
    xSemaphoreGive(s_submission);
    return false;
}

void pk_wifi_sta_submission_end(void)
{
    xSemaphoreGive(s_submission);
}
