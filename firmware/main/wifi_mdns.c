#include "wifi_mdns.h"

#include <stdio.h>
#include <string.h>

bool pk_wifi_mdns_format_hostname(const uint8_t mac[6], char *out, size_t cap)
{
    if (!mac || !out || cap < PK_MDNS_HOSTNAME_BUF_SIZE) return false;
    int n = snprintf(out, cap, "pilotkit-%02x%02x%02x",
                     (unsigned)mac[3], (unsigned)mac[4], (unsigned)mac[5]);
    return n > 0 && (size_t)n < cap;
}

bool pk_wifi_mdns_format_id(const uint8_t mac[6], char *out, size_t cap)
{
    if (!mac || !out || cap < PK_MDNS_ID_BUF_SIZE) return false;
    int n = snprintf(out, cap, "%02x%02x%02x%02x%02x%02x",
                     (unsigned)mac[0], (unsigned)mac[1], (unsigned)mac[2],
                     (unsigned)mac[3], (unsigned)mac[4], (unsigned)mac[5]);
    return n == 12 && (size_t)n < cap;
}

#ifndef WIFI_MDNS_HOST_TEST

#include "ble_gatt.h"
#include "config_devname.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "mdns.h"
#include "receiver_discovery.h"

static const char *TAG = "wifi_mdns";
static const int64_t MDNS_RETRY_US = 5000000;

static bool s_running;
static uint32_t s_generation;
static uint32_t s_attempted_generation;
static int64_t s_retry_after_us;
static char s_hostname[PK_MDNS_HOSTNAME_BUF_SIZE];
static char s_id[PK_MDNS_ID_BUF_SIZE];
static char s_instance[PK_DEVNAME_BUF_SIZE];

static void stop_mdns(void)
{
    if (!s_running) return;
    mdns_free();
    s_running = false;
    s_generation = 0;
    s_instance[0] = '\0';
    ESP_LOGI(TAG, "mDNS stopped");
}

static bool ensure_identity(void)
{
    if (s_hostname[0] && s_id[0]) return true;
    uint8_t mac[6] = {0};
    if (esp_efuse_mac_get_default(mac) != ESP_OK) return false;
    return pk_wifi_mdns_format_hostname(mac, s_hostname, sizeof s_hostname) &&
           pk_wifi_mdns_format_id(mac, s_id, sizeof s_id);
}

static void start_mdns(uint32_t generation)
{
    if (!ensure_identity()) {
        ESP_LOGW(TAG, "mDNS identity unavailable");
        s_retry_after_us = esp_timer_get_time() + MDNS_RETRY_US;
        return;
    }

    const char *raw_name = pk_ble_device_name();
    char devname[PK_DEVNAME_BUF_SIZE];
    snprintf(devname, sizeof devname, "%s",
             (raw_name && raw_name[0]) ? raw_name : s_hostname);

    esp_err_t err = mdns_init();
    if (err == ESP_OK) err = mdns_hostname_set(s_hostname);
    if (err == ESP_OK) err = mdns_instance_name_set(devname);
    if (err == ESP_OK) {
        mdns_txt_item_t txt[4] = {
            {"id", s_id},
            {"ver", "2"},
            {"proto", "pkd2"},
            {"name", devname},
        };
        err = mdns_service_add(devname, PK_MDNS_SERVICE_TYPE,
                               PK_MDNS_SERVICE_PROTO, PK_DISCOVERY_PORT,
                               txt, sizeof(txt) / sizeof(txt[0]));
    }

    if (err != ESP_OK) {
        mdns_free();
        s_retry_after_us = esp_timer_get_time() + MDNS_RETRY_US;
        ESP_LOGW(TAG, "mDNS start failed: %s", esp_err_to_name(err));
        return;
    }

    s_running = true;
    s_generation = generation;
    snprintf(s_instance, sizeof s_instance, "%s", devname);
    ESP_LOGI(TAG, "mDNS started: %s.local %s.%s:%u id=%s name=\"%s\"",
             s_hostname, PK_MDNS_SERVICE_TYPE, PK_MDNS_SERVICE_PROTO,
             (unsigned)PK_DISCOVERY_PORT, s_id, s_instance);
}

void pk_wifi_mdns_sync(const pk_wifi_sta_status_t *sta)
{
    if (!sta || sta->state != PK_WIFI_STA_CONNECTED) {
        stop_mdns();
        return;
    }

    if (s_running && sta->generation != s_generation) {
        stop_mdns();
    }

    if (!s_running) {
        const int64_t now = esp_timer_get_time();
        if (sta->generation != s_attempted_generation || now >= s_retry_after_us) {
            s_attempted_generation = sta->generation;
            start_mdns(sta->generation);
        }
        return;
    }

    /* 用户在设置页改名后，同步刷新 mDNS 实例名与 TXT name 字段。 */
    const char *raw_name = pk_ble_device_name();
    const char *next = (raw_name && raw_name[0]) ? raw_name : s_hostname;
    if (strncmp(next, s_instance, sizeof s_instance) != 0) {
        char devname[PK_DEVNAME_BUF_SIZE];
        snprintf(devname, sizeof devname, "%s", next);
        esp_err_t e1 = mdns_instance_name_set(devname);
        esp_err_t e2 = mdns_service_instance_name_set(
            PK_MDNS_SERVICE_TYPE, PK_MDNS_SERVICE_PROTO, devname);
        esp_err_t e3 = mdns_service_txt_item_set(
            PK_MDNS_SERVICE_TYPE, PK_MDNS_SERVICE_PROTO, "name", devname);
        if (e1 == ESP_OK && e2 == ESP_OK && e3 == ESP_OK) {
            snprintf(s_instance, sizeof s_instance, "%s", devname);
            ESP_LOGI(TAG, "mDNS name updated: \"%s\"", s_instance);
        } else {
            ESP_LOGW(TAG, "mDNS name update failed: %s / %s / %s",
                     esp_err_to_name(e1), esp_err_to_name(e2), esp_err_to_name(e3));
        }
    }
}

#endif /* WIFI_MDNS_HOST_TEST */
