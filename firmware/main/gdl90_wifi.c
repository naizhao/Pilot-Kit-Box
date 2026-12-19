#include "gdl90_wifi.h"
#include "ble_gatt.h"
#include "receiver_discovery.h"
#include "esp_mac.h"
#include "esp_random.h"
#include <stdio.h>
#include "wifi_sta.h"
#include "network_nvs.h"
#include "esp_log.h"
#include "gdl90.h"
#include "ble_raw_uat_queue.h"

#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "lwip/sockets.h"
#include <unistd.h>

static StaticSemaphore_t s_lock_storage;
static SemaphoreHandle_t s_lock;
static atomic_bool s_configured;
static pk_gdl90_wifi_endpoint_t *s_targets;
static size_t s_count;
static atomic_bool s_whitelist;
typedef struct {
    uint32_t *ips;
    size_t count;
} ip_list_t;
static ip_list_t s_blacklist, s_allowlist;
static int s_socket = -1;
static int s_control = -1;
static pk_discovery_t s_discovery;
static char s_id[13];
static uint32_t s_generation;
static uint16_t s_port;
static uint32_t s_address;
static esp_netif_t *s_netif;
static atomic_bool s_raw_enabled;
static ble_raw_uat_queue_t s_raw_queue;
static uint32_t s_raw_generation;
static uint32_t s_raw_ip;

static void close_socket(void)
{
    if (s_socket >= 0) close(s_socket);
    s_socket = -1;
    s_port = 0;
    if (s_control >= 0) close(s_control);
    s_control = -1;
    memset(&s_discovery, 0, sizeof s_discovery);
    s_address = 0;
    s_netif = NULL;
}

static bool same_endpoint(gdl90_udp_target_t a, gdl90_udp_target_t b)
{
    return a.ipv4_be == b.ipv4_be && a.port == b.port;
}

static bool manual_target(gdl90_udp_target_t target)
{
    for (size_t i = 0; i < s_count; ++i)
        if (same_endpoint(target, s_targets[i].target)) return true;
    return false;
}

static ip_list_t *rules(bool whitelist)
{
    return whitelist ? &s_allowlist : &s_blacklist;
}

static size_t find_ip(const ip_list_t *list, uint32_t ip)
{
    size_t i = 0;
    while (i < list->count && list->ips[i] != ip) ++i;
    return i;
}

static bool ip_allowed(uint32_t ip)
{
    const bool whitelist = atomic_load(&s_whitelist);
    const ip_list_t *list = rules(whitelist);
    return (find_ip(list, ip) < list->count) == whitelist;
}

static void update_configured(void)
{
    bool enabled = false;
    for (size_t i = 0; i < s_count; ++i)
        enabled |= ip_allowed(s_targets[i].target.ipv4_be);
    const int64_t now = esp_timer_get_time();
    for (size_t i = 0; i < PK_DISCOVERY_PEERS; ++i)
        enabled |= pk_discovery_live(&s_discovery.peers[i], now) &&
                   ip_allowed(s_discovery.peers[i].target.ipv4_be);
    atomic_store(&s_configured, enabled);
    if (!enabled) {
        ble_raw_uat_clear(&s_raw_queue);
    }
}

/* Store only configured destinations, never transient discovery leases or send times. */
static esp_err_t save_targets(void)
{
    gdl90_udp_target_t *values = calloc(s_count, sizeof(*values));
    if (!values) return ESP_ERR_NO_MEM;
    for (size_t i = 0; i < s_count; ++i) {
        values[i].ipv4_be = s_targets[i].target.ipv4_be;
        values[i].port = s_targets[i].target.port;
    }
    esp_err_t err = pk_net_write("targets1", values, s_count * sizeof(*values));
    free(values);
    return err;
}

static esp_err_t load_network_list(const char *key, ip_list_t *rules_out)
{
    const size_t stride = rules_out ? sizeof(uint32_t) : sizeof(gdl90_udp_target_t);
    size_t bytes = 0;
    esp_err_t err = pk_net_read(key, NULL, &bytes);
    if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (err != ESP_OK) return err;
    if (!bytes || bytes % stride) return ESP_ERR_INVALID_SIZE;
    void *values = malloc(bytes);
    if (!values) return ESP_ERR_NO_MEM;
    size_t actual = bytes;
    err = pk_net_read(key, values, &actual);
    size_t count = bytes / stride;
    if (err == ESP_OK && actual != bytes) err = ESP_ERR_INVALID_SIZE;
    for (size_t i = 0; err == ESP_OK && i < count; ++i) {
        const gdl90_udp_target_t target = rules_out ?
            (gdl90_udp_target_t){((uint32_t *)values)[i], 1} : ((gdl90_udp_target_t *)values)[i];
        if (!gdl90_udp_is_unicast(target)) err = ESP_ERR_INVALID_ARG;
    }
    if (err == ESP_OK && rules_out) {
        *rules_out = (ip_list_t){values, count};
        return ESP_OK;
    }
    if (err == ESP_OK) {
        s_targets = calloc(count, sizeof(*s_targets));
        if (!s_targets) err = ESP_ERR_NO_MEM;
        else {
            for (size_t i = 0; i < count; ++i)
                s_targets[i].target = ((gdl90_udp_target_t *)values)[i];
            s_count = count;
        }
    }
    free(values);
    return err;
}

void pk_gdl90_wifi_init(void)
{
    uint8_t mode = 0;
    size_t size = sizeof(mode);
    esp_err_t err = pk_net_read("allow_mode1", &mode, &size);
    if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    else if (err == ESP_OK && (size != sizeof(mode) || mode > 1)) err = ESP_ERR_INVALID_ARG;
    if (err == ESP_OK) err = load_network_list("deny1", &s_blacklist);
    if (err == ESP_OK) err = load_network_list("allow1", &s_allowlist);
    if (err == ESP_OK) err = load_network_list("targets1", NULL);
    if (err != ESP_OK) {
        ESP_LOGE("gdl90_wifi", "Network policy unavailable: %s", esp_err_to_name(err));
        return;
    }
    atomic_store(&s_whitelist, mode != 0);
    update_configured();
    s_lock = xSemaphoreCreateMutexStatic(&s_lock_storage);
}

static esp_netif_t *sta_with_ip(esp_netif_ip_info_t *info)
{
    const pk_wifi_sta_status_t status = pk_wifi_sta_status();
    if (status.state != PK_WIFI_STA_CONNECTED) return NULL;
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey(status.hotspot ? "WIFI_AP_DEF" : "WIFI_STA_DEF");
    return sta && esp_netif_is_netif_up(sta) &&
        esp_netif_get_ip_info(sta, info) == ESP_OK && info->ip.addr ? sta : NULL;
}

size_t pk_gdl90_wifi_endpoints(size_t offset, pk_gdl90_wifi_endpoint_t *out,
                              size_t capacity, bool *sta_ready)
{
    esp_netif_ip_info_t info;
    if (sta_ready) *sta_ready = s_lock && sta_with_ip(&info);
    if (!s_lock) return 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    size_t total = s_count;
    const int64_t now = esp_timer_get_time();
    for (size_t i = offset; out && i < s_count && i - offset < capacity; ++i) {
        out[i - offset] = s_targets[i];
        out[i - offset].allowed = ip_allowed(s_targets[i].target.ipv4_be);
    }
    for (size_t i = 0; i < PK_DISCOVERY_PEERS; ++i) {
        const pk_discovery_peer_t *peer = &s_discovery.peers[i];
        if (!pk_discovery_live(peer, now)) continue;
        if (manual_target(peer->target)) continue;
        if (out && total >= offset && total - offset < capacity)
            out[total - offset] = (pk_gdl90_wifi_endpoint_t){
                .target = peer->target, .allowed = ip_allowed(peer->target.ipv4_be),
                .last_sent_us = peer->last_sent_us,
            };
        ++total;
    }
    xSemaphoreGive(s_lock);
    return total;
}

esp_err_t pk_gdl90_wifi_add_target(const char *ip, const char *port)
{
    struct in_addr addr;
    if (!ip || !port || !*port || inet_pton(AF_INET, ip, &addr) != 1 ||
        strspn(port, "0123456789") != strlen(port) || strlen(port) > 5)
        return ESP_ERR_INVALID_ARG;
    const unsigned long number = strtoul(port, NULL, 10);
    if (number == 0 || number > UINT16_MAX) return ESP_ERR_INVALID_ARG;
    const gdl90_udp_target_t target = {addr.s_addr, (uint16_t)number};
    if (!gdl90_udp_is_unicast(target)) return ESP_ERR_INVALID_ARG;
    if (!s_lock) return ESP_ERR_INVALID_STATE;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (size_t i = 0; i < s_count; ++i) {
        if (same_endpoint(target, s_targets[i].target)) {
            xSemaphoreGive(s_lock);
            return ESP_ERR_INVALID_STATE;
        }
    }
    if (s_count == SIZE_MAX / sizeof(*s_targets)) {
        xSemaphoreGive(s_lock);
        return ESP_ERR_NO_MEM;
    }
    pk_gdl90_wifi_endpoint_t *next = realloc(s_targets, (s_count + 1) * sizeof(*next));
    if (!next) {
        xSemaphoreGive(s_lock);
        return ESP_ERR_NO_MEM;
    }
    s_targets = next;
    s_targets[s_count++] = (pk_gdl90_wifi_endpoint_t){.target = target};
    const esp_err_t err = save_targets();
    if (err != ESP_OK) --s_count;
    else update_configured();
    xSemaphoreGive(s_lock);
    return err;
}

bool pk_gdl90_wifi_ready(void)
{
    return atomic_load(&s_configured);
}

/* Control binds ANY to accept directed/limited broadcasts on this interface. */
static int bound_udp(esp_netif_t *netif, uint32_t ip, uint16_t port)
{
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0) return -1;
    struct ifreq iface = {0};
    struct sockaddr_in local = {.sin_family=AF_INET,.sin_port=htons(port),.sin_addr.s_addr=ip};
    if (esp_netif_get_netif_impl_name(netif, iface.ifr_name) != ESP_OK ||
        setsockopt(fd,SOL_SOCKET,SO_BINDTODEVICE,&iface,sizeof iface) ||
        bind(fd,(struct sockaddr *)&local,sizeof local)) {
        close(fd);
        return -1;
    }
    return fd;
}

static bool data_socket(esp_netif_t *netif, uint32_t ip, uint32_t generation)
{
    if (s_netif != netif || s_address != ip || s_generation != generation) {
        close_socket();
        s_netif = netif;
        s_address = ip;
        s_generation = generation;
        /* Reserve discovery before lwIP chooses a dynamic GDL90 source port. */
        s_control = bound_udp(netif, INADDR_ANY, PK_DISCOVERY_PORT);
    }
    if (s_socket >= 0) return true;
    s_socket = bound_udp(netif,ip,0);
    if (s_socket < 0) return false;
    struct sockaddr_in local = {0};
    socklen_t len = sizeof local;
    if (getsockname(s_socket,(struct sockaddr *)&local,&len) ||
        ntohs(local.sin_port) == PK_DISCOVERY_PORT) {
        close(s_socket);
        s_socket = -1;
        return false;
    }
    s_port = ntohs(local.sin_port);
    return true;
}

void pk_gdl90_wifi_discovery_poll(void)
{
    if (!s_lock || xSemaphoreTake(s_lock,0) != pdTRUE) return;
    const pk_wifi_sta_status_t session = pk_wifi_sta_status();
    esp_netif_ip_info_t info;
    esp_netif_t *netif = sta_with_ip(&info);
    if (!netif || session.ipv4_be != info.ip.addr) {
        close_socket();
        goto done;
    }
    if (s_control < 0 && s_netif == netif && s_address == info.ip.addr &&
        s_generation == session.generation)
        s_control = bound_udp(netif, INADDR_ANY, PK_DISCOVERY_PORT);
    if (!data_socket(netif,info.ip.addr,session.generation) || s_control < 0) goto done;
    if (!s_id[0]) {
        uint8_t mac[6];
        if (esp_efuse_mac_get_default(mac) != ESP_OK) goto done;
        snprintf(s_id,sizeof s_id,"%02x%02x%02x%02x%02x%02x",mac[0],mac[1],mac[2],mac[3],mac[4],mac[5]);
    }
    for (int i = 0; s_control >= 0 && i < 8; ++i) {
        char request[80], response[128];
        struct sockaddr_in src = {0};
        socklen_t size = sizeof src;
        ssize_t n = recvfrom(s_control,request,sizeof request,MSG_DONTWAIT,(struct sockaddr *)&src,&size);
        if (n < 0) break;
        gdl90_udp_target_t sender = {src.sin_addr.s_addr,ntohs(src.sin_port)};
        if (!gdl90_udp_is_unicast(sender) || sender.ipv4_be == info.ip.addr ||
            (sender.ipv4_be & ~info.netmask.addr) == ~info.netmask.addr ||
            ((sender.ipv4_be ^ info.ip.addr) & info.netmask.addr)) continue;
        uint64_t cookie = (uint64_t)esp_random() << 32;
        cookie |= esp_random();
        if (pk_discovery_reply_named(&s_discovery,s_id,pk_ble_device_name(),
                                     esp_timer_get_time(),s_port,sender,
                                     request,n,ip_allowed(sender.ipv4_be),cookie,
                                     response,sizeof response))
            sendto(s_control,response,strlen(response),MSG_DONTWAIT,(struct sockaddr *)&src,size);
    }
done:
    update_configured();
    xSemaphoreGive(s_lock);
}

/* Caller holds the target lock across generation validation and submission. */
static void send_locked(const uint8_t *frame, size_t len, pk_wifi_sta_status_t session)
{
    esp_netif_ip_info_t info;
    esp_netif_t *sta = sta_with_ip(&info);
    if (!sta || info.ip.addr != session.ipv4_be) {
        close_socket();
        goto done;
    }
    if (!data_socket(sta,info.ip.addr,session.generation)) goto done;
    const uint32_t broadcast = info.ip.addr | ~info.netmask.addr;
    for (size_t i = 0; i < s_count; ++i) {
        pk_gdl90_wifi_endpoint_t *entry = &s_targets[i];
        if (entry->target.ipv4_be == broadcast ||
            (session.hotspot && ((entry->target.ipv4_be ^ info.ip.addr) & info.netmask.addr)) ||
            !ip_allowed(entry->target.ipv4_be))
            continue;
        /* Target lock precedes the STA submission lock. STA never takes it. */
        if (!pk_wifi_sta_submission_begin(session.generation, session.ipv4_be)) break;
        const bool sent = gdl90_udp_send(s_socket, &entry->target, 1, frame, len) == 1;
        pk_wifi_sta_submission_end();
        if (sent) entry->last_sent_us = esp_timer_get_time();
    }
    const int64_t now = esp_timer_get_time();
    for (size_t i = 0; i < PK_DISCOVERY_PEERS; ++i) {
        pk_discovery_peer_t *peer = &s_discovery.peers[i];
        if (!pk_discovery_live(peer,now) || !ip_allowed(peer->target.ipv4_be)) continue;
        if (manual_target(peer->target)) continue;
        if (!pk_wifi_sta_submission_begin(session.generation,session.ipv4_be)) break;
        bool sent = gdl90_udp_send(s_socket,&peer->target,1,frame,len) == 1;
        pk_wifi_sta_submission_end();
        if (sent) peer->last_sent_us = now;
    }
done:
    return;
}

void pk_gdl90_wifi_send(const uint8_t *frame, size_t len)
{
    if (!pk_gdl90_wifi_ready() || xSemaphoreTake(s_lock, 0) != pdTRUE) return;
    send_locked(frame, len, pk_wifi_sta_status());
    xSemaphoreGive(s_lock);
}

void pk_gdl90_wifi_raw_uat_set(bool enabled)
{
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (atomic_load(&s_raw_enabled) != enabled) {
        atomic_store(&s_raw_enabled, enabled);
        ble_raw_uat_clear(&s_raw_queue);
    }
    xSemaphoreGive(s_lock);
}

void pk_gdl90_wifi_offer_uat_mdb(const uint8_t *mdb, size_t len)
{
    if (!mdb || (len != 18 && len != 34) || !atomic_load(&s_raw_enabled) ||
        !pk_gdl90_wifi_ready() || xSemaphoreTake(s_lock, 0) != pdTRUE) return;
    const pk_wifi_sta_status_t session = pk_wifi_sta_status();
    if (atomic_load(&s_raw_enabled) && pk_gdl90_wifi_ready() &&
        session.state == PK_WIFI_STA_CONNECTED) {
        if (s_raw_generation != session.generation || s_raw_ip != session.ipv4_be) {
            ble_raw_uat_clear(&s_raw_queue);
            s_raw_generation = session.generation;
            s_raw_ip = session.ipv4_be;
        }
        (void)ble_raw_uat_push(&s_raw_queue, mdb, len);
    }
    xSemaphoreGive(s_lock);
}

void pk_gdl90_wifi_drain_uat(bool demo)
{
    if (!atomic_load(&s_raw_enabled)) return;
    for (unsigned i = 0; i < BLE_UAT_QUEUE_DEPTH; ++i) {
        if (xSemaphoreTake(s_lock, 0) != pdTRUE) break;
        const pk_wifi_sta_status_t session = pk_wifi_sta_status();
        if (demo || !pk_gdl90_wifi_ready() || session.state != PK_WIFI_STA_CONNECTED ||
            session.generation != s_raw_generation || session.ipv4_be != s_raw_ip)
            ble_raw_uat_clear(&s_raw_queue);
        ble_raw_uat_frame_t item;
        const bool pending = atomic_load(&s_raw_enabled) && ble_raw_uat_pop(&s_raw_queue, &item);
        if (pending) {
            /* Flags plus worst-case escaping for ID, TOR, MDB and CRC. */
            uint8_t frame[2 + 2 * (1 + 3 + sizeof item.bytes + 2)];
            const size_t len = gdl90_encode_uat_mdb(frame, sizeof frame, 0xFFFFFFu, item.bytes, item.len);
            if (len) send_locked(frame, len, session);
        }
        xSemaphoreGive(s_lock);
        if (!pending) break;
    }
}

bool pk_gdl90_wifi_whitelist_mode(void)
{
    return atomic_load(&s_whitelist);
}

esp_err_t pk_gdl90_wifi_set_whitelist_mode(bool whitelist)
{
    if (!s_lock) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint8_t mode = whitelist;
    esp_err_t err = pk_net_write("allow_mode1", &mode, sizeof(mode));
    if (err == ESP_OK) {
        atomic_store(&s_whitelist, whitelist);
        update_configured();
    }
    xSemaphoreGive(s_lock);
    return err;
}

size_t pk_gdl90_wifi_rules(bool whitelist, size_t offset, uint32_t *out, size_t capacity)
{
    if (!s_lock) return 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const ip_list_t *list = rules(whitelist);
    const size_t total = list->count;
    for (size_t i = 0; out && i < capacity && offset < total; ++i, ++offset)
        out[i] = list->ips[offset];
    xSemaphoreGive(s_lock);
    return total;
}

/* Caller holds s_lock. */
static esp_err_t set_rule(bool whitelist, uint32_t ip, bool present)
{
    ip_list_t *list = rules(whitelist);
    const size_t i = find_ip(list, ip);
    if ((i < list->count) == present) return ESP_OK;
    if (present && list->count >= SIZE_MAX / sizeof(ip)) return ESP_ERR_NO_MEM;
    const size_t count = present ? list->count + 1 : list->count - 1;
    uint32_t *next = count ? malloc(count * sizeof(ip)) : NULL;
    if (count && !next) return ESP_ERR_NO_MEM;
    if (i) memcpy(next, list->ips, i * sizeof(ip));
    if (present) next[i] = ip;
    else if (i < count) memcpy(next + i, list->ips + i + 1, (count - i) * sizeof(ip));
    esp_err_t err = pk_net_write(whitelist ? "allow1" : "deny1", next, count * sizeof(ip));
    if (err == ESP_OK) {
        free(list->ips);
        *list = (ip_list_t){next, count};
        update_configured();
    } else free(next);
    return err;
}

esp_err_t pk_gdl90_wifi_set_stopped(uint32_t ipv4_be, bool stopped)
{
    if (!gdl90_udp_is_unicast((gdl90_udp_target_t){ipv4_be, 1})) return ESP_ERR_INVALID_ARG;
    if (!s_lock) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const bool whitelist = atomic_load(&s_whitelist);
    const esp_err_t result = set_rule(whitelist, ipv4_be, whitelist != stopped);
    xSemaphoreGive(s_lock);
    return result;
}

esp_err_t pk_gdl90_wifi_add_rule(bool whitelist, const char *ip)
{
    struct in_addr address;
    if (!ip || inet_pton(AF_INET, ip, &address) != 1 ||
        !gdl90_udp_is_unicast((gdl90_udp_target_t){address.s_addr, 1}))
        return ESP_ERR_INVALID_ARG;
    if (!s_lock) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const esp_err_t result = set_rule(whitelist, address.s_addr, true);
    xSemaphoreGive(s_lock);
    return result;
}

esp_err_t pk_gdl90_wifi_remove_rule(bool whitelist, uint32_t ip)
{
    if (!s_lock) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = set_rule(whitelist, ip, false);
    xSemaphoreGive(s_lock);
    return err;
}

bool pk_gdl90_wifi_ip_allowed(uint32_t ipv4_be)
{
    if (!s_lock || !gdl90_udp_is_unicast((gdl90_udp_target_t){ipv4_be, 1})) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const bool allowed = ip_allowed(ipv4_be);
    xSemaphoreGive(s_lock);
    return allowed;
}
