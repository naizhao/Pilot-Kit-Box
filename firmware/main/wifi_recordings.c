#include "wifi_sta.h"
#include "airband.h"
#include "airband_scan.h"
#include "airband_frequency_input.h"
#include "esp_attr.h"
#include <inttypes.h>
#include <strings.h>
#include "airband_ble_codec.h"
#include "gdl90_wifi.h"
#include "pk_inst_ctrl.h"
#include "wifi_flight_plan.h"
#include "wifi_mdns.h"
#include "wifi_storage_db.h"
#include "airband_recording_store.h"
#include "pk_sdcard.h"
#include "esp_http_server.h"
#include "esp_heap_caps.h"
#include "esp_netif.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include <stdatomic.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "lwip/sockets.h"
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define DIRECTORY_URI "/api/v1/recordings"
#define FILE_URI DIRECTORY_URI "/"
#define ID_LEN 16
#define TAG "wifi_recordings"
static uint32_t s_boot_version;
static atomic_bool s_ready;
/* Match the existing recording catalog retry cadence. */
#define HTTP_RETRY_US (10LL * 1000 * 1000)
#define HTTP_PEER_TTL_US (90LL * 1000 * 1000)

typedef struct {
    uint32_t ipv4_be;
    bool     live_audio;
    int64_t  last_seen_us;
} http_peer_slot_t;

static portMUX_TYPE s_http_peers_lock = portMUX_INITIALIZER_UNLOCKED;
static http_peer_slot_t s_http_peers[PK_WIFI_HTTP_MAX_PEERS];
static size_t s_http_peer_count;

static void http_peer_touch(uint32_t ipv4_be, int set_live)
{
    if (ipv4_be == 0) return;
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_http_peers_lock);
    size_t idx = s_http_peer_count;
    for (size_t i = 0; i < s_http_peer_count; ++i) {
        if (s_http_peers[i].ipv4_be == ipv4_be) { idx = i; break; }
    }
    if (idx == s_http_peer_count) {
        if (s_http_peer_count < PK_WIFI_HTTP_MAX_PEERS) {
            idx = s_http_peer_count++;
            memset(&s_http_peers[idx], 0, sizeof(s_http_peers[idx]));
        } else {
            /* Evict oldest non-live slot */
            idx = 0;
            for (size_t i = 1; i < PK_WIFI_HTTP_MAX_PEERS; ++i) {
                if (!s_http_peers[i].live_audio &&
                    (s_http_peers[idx].live_audio ||
                     s_http_peers[i].last_seen_us < s_http_peers[idx].last_seen_us)) {
                    idx = i;
                }
            }
            memset(&s_http_peers[idx], 0, sizeof(s_http_peers[idx]));
        }
        s_http_peers[idx].ipv4_be = ipv4_be;
    }
    s_http_peers[idx].last_seen_us = now;
    if (set_live > 0) s_http_peers[idx].live_audio = true;
    else if (set_live < 0) s_http_peers[idx].live_audio = false;
    portEXIT_CRITICAL(&s_http_peers_lock);
}

static void http_peer_clear(void)
{
    portENTER_CRITICAL(&s_http_peers_lock);
    s_http_peer_count = 0;
    memset(s_http_peers, 0, sizeof(s_http_peers));
    portEXIT_CRITICAL(&s_http_peers_lock);
}

size_t pk_wifi_http_peers(pk_wifi_http_peer_t *out, size_t capacity)
{
    const int64_t now = esp_timer_get_time();
    http_peer_slot_t snap[PK_WIFI_HTTP_MAX_PEERS];
    size_t n = 0;
    portENTER_CRITICAL(&s_http_peers_lock);
    for (size_t i = 0; i < s_http_peer_count; ) {
        const http_peer_slot_t *p = &s_http_peers[i];
        if (!p->live_audio && (now - p->last_seen_us) > HTTP_PEER_TTL_US) {
            for (size_t j = i + 1; j < s_http_peer_count; ++j)
                s_http_peers[j - 1] = s_http_peers[j];
            s_http_peer_count--;
        } else {
            snap[n++] = *p;
            ++i;
        }
    }
    portEXIT_CRITICAL(&s_http_peers_lock);

    for (size_t i = 0; out && i < capacity && i < n; ++i) {
        out[i].ipv4_be     = snap[i].ipv4_be;
        out[i].live_audio  = snap[i].live_audio;
        out[i].http_recent = true;
        out[i].last_seen_s = (now > snap[i].last_seen_us)
                                 ? (uint32_t)((now - snap[i].last_seen_us) / 1000000LL) : 0u;
    }
    return n;
}

typedef struct {
    uint32_t generation, local, peer;
} request_link_t;

static bool link_live(const request_link_t *link)
{
    const pk_wifi_sta_status_t sta = pk_wifi_sta_status();
    const bool ok = atomic_load(&s_ready) && sta.state == PK_WIFI_STA_CONNECTED &&
                    sta.generation == link->generation &&
                    sta.ipv4_be == link->local &&
                    pk_gdl90_wifi_ip_allowed(link->peer);
    if (ok) http_peer_touch(link->peer, 0);
    return ok;
}

static uint32_t endpoint_ipv4(const struct sockaddr_storage *endpoint)
{
    if (endpoint->ss_family == AF_INET)
        return ((const struct sockaddr_in *)endpoint)->sin_addr.s_addr;
#if CONFIG_LWIP_IPV6
    if (endpoint->ss_family == AF_INET6) {
        const struct sockaddr_in6 *v6 = (const struct sockaddr_in6 *)endpoint;
        if (IN6_IS_ADDR_V4MAPPED(&v6->sin6_addr)) {
            uint32_t address;
            memcpy(&address, v6->sin6_addr.s6_addr + 12, sizeof(address));
            return address;
        }
    }
#endif
    return 0;
}

static esp_netif_t *socket_sta(int fd, request_link_t *link)
{
    struct sockaddr_storage local = {0}, peer = {0};
    socklen_t local_len = sizeof(local), peer_len = sizeof(peer);
    if (getsockname(fd, (struct sockaddr *)&local, &local_len) ||
        getpeername(fd, (struct sockaddr *)&peer, &peer_len)) return NULL;
    const uint32_t local_ip = endpoint_ipv4(&local), peer_ip = endpoint_ipv4(&peer);
    const pk_wifi_sta_status_t sta = pk_wifi_sta_status();
    esp_netif_t *netif = esp_netif_get_handle_from_ifkey(sta.hotspot ? "WIFI_AP_DEF" : "WIFI_STA_DEF");
    esp_netif_ip_info_t info;
    if (!netif || !local_ip || !peer_ip || sta.state != PK_WIFI_STA_CONNECTED ||
        sta.ipv4_be != local_ip || esp_netif_get_ip_info(netif, &info) != ESP_OK ||
        !info.netmask.addr || info.ip.addr != local_ip ||
        ((peer_ip ^ local_ip) & info.netmask.addr)) return NULL;
    *link = (request_link_t){sta.generation, local_ip, peer_ip};
    return netif;
}

static esp_err_t bind_session(httpd_handle_t server, int fd)
{
    (void)server;
    request_link_t link;
    esp_netif_t *netif = socket_sta(fd, &link);
    struct ifreq iface = {0};
    return atomic_load(&s_ready) && netif && esp_netif_get_netif_impl_name(netif, iface.ifr_name) == ESP_OK &&
        setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, &iface, sizeof(iface)) == 0 ?
        ESP_OK : ESP_FAIL;
}

static esp_err_t response(httpd_req_t *req, const char *status)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, NULL, 0);
}

static bool token_equal(pk_airband_recording_store_token_t a,
                        pk_airband_recording_store_token_t b)
{
    return a.mounted && b.mounted && a.mount_generation == b.mount_generation &&
        a.revision == b.revision;
}

static bool version_live(pk_airband_recording_store_token_t token, uint32_t change)
{
    return token_equal(token, pk_airband_recording_store_token()) &&
           change == pk_airband_recording_store_change();
}

static bool snapshot(pk_airband_recording_snapshot_t *out,
                     pk_airband_recording_store_token_t *token, uint32_t *change)
{
    if (!pk_sdcard_io_acquire()) return false;
    *token = pk_airband_recording_store_token();
    *change = pk_airband_recording_store_change();
    char path[PK_AIRBAND_RECORDING_PATH_MAX];
    const int n = snprintf(path, sizeof(path), "%s/airband", pk_sdcard_mount_point());
    const pk_airband_recording_scan_result_t status =
        n < 0 || (size_t)n >= sizeof(path) ? PK_AIRBAND_RECORDING_SCAN_INVALID :
        pk_airband_recording_scan_directory(path, NULL, out);
    const bool current = version_live(*token, *change);
    pk_sdcard_io_release();
    return current && (status == PK_AIRBAND_RECORDING_SCAN_OK ||
                       status == PK_AIRBAND_RECORDING_SCAN_NOT_FOUND);
}

static void entry_id(const pk_airband_recording_entry_t *entry, char out[ID_LEN + 2])
{
    snprintf(out, ID_LEN + 2, "%08lx%08lx%u", (unsigned long)entry->id.session,
             (unsigned long)entry->id.volume, (unsigned)entry->id.interrupted);
}

static void entry_etag(const pk_airband_recording_entry_t *entry,
                       pk_airband_recording_store_token_t token, char out[96])
{
    char id[ID_LEN + 2];
    entry_id(entry, id);
    snprintf(out, 96, "%s-%08lx-%lx-%llx-%llx", id, (unsigned long)s_boot_version,
             (unsigned long)token.mount_generation,
             (unsigned long long)entry->file_bytes, (unsigned long long)entry->mtime_sec);
}

static esp_err_t list_recordings(httpd_req_t *req, const request_link_t *link,
    const pk_airband_recording_snapshot_t *list, pk_airband_recording_store_token_t token,
    uint32_t change)
{
    httpd_resp_set_type(req, "application/json");
    if (httpd_resp_sendstr_chunk(req, "{\"version\":1,\"recordings\":[") != ESP_OK)
        return ESP_FAIL;
    for (size_t i = 0; i < list->count; ++i) {
        if (!link_live(link) || !version_live(token, change)) return ESP_FAIL;
        const pk_airband_recording_entry_t *entry = &list->entries[i];
        char id[ID_LEN + 2], etag[96], json[256];
        entry_id(entry, id);
        entry_etag(entry, token, etag);
        snprintf(json, sizeof(json), "%s{\"id\":\"%s\",\"etag\":\"%s\","
                 "\"channelKhz\":%lu,\"carrierHz\":%lu,\"wavBytes\":%llu,\"interrupted\":%s}",
                 i ? "," : "", id, etag, (unsigned long)entry->name.channel_khz,
                 (unsigned long)entry->name.carrier_hz, (unsigned long long)entry->file_bytes,
                 entry->id.interrupted ? "true" : "false");
        if (httpd_resp_sendstr_chunk(req, json) != ESP_OK) return ESP_FAIL;
    }
    return link_live(link) && version_live(token, change) &&
           httpd_resp_sendstr_chunk(req, "]}") == ESP_OK ?
           httpd_resp_sendstr_chunk(req, NULL) : ESP_FAIL;
}

static bool decimal(const char **input, uint64_t *out)
{
    const char *p = *input;
    if (*p < '0' || *p > '9') return false;
    uint64_t n = 0;
    while (*p >= '0' && *p <= '9') {
        const unsigned digit = *p++ - '0';
        if (n > (UINT64_MAX - digit) / 10) return false;
        n = n * 10 + digit;
    }
    *input = p;
    *out = n;
    return true;
}

static bool parse_range(const char *input, uint64_t size, uint64_t *first, uint64_t *last)
{
    if (strncmp(input, "bytes=", 6)) return false;
    input += 6;
    if (!decimal(&input, first) || *first >= size || *input++ != '-') return false;
    if (*input && (!decimal(&input, last) || *input || *last < *first)) return false;
    if (*last >= size) *last = size - 1;
    return true;
}

static bool current_file(const pk_airband_recording_entry_t *entry)
{
    struct stat info;
    return stat(entry->path, &info) == 0 && (uint64_t)info.st_size == entry->file_bytes &&
           (int64_t)info.st_mtime == entry->mtime_sec;
}

static esp_err_t download(httpd_req_t *req, const request_link_t *link,
    const pk_airband_recording_entry_t *entry, pk_airband_recording_store_token_t token,
    uint32_t change)
{
    char etag[96], quoted[100], request[128], interval[96];
    entry_etag(entry, token, etag);
    snprintf(quoted, sizeof(quoted), "\"%s\"", etag);
    if (httpd_req_get_hdr_value_len(req, "If-Match") &&
        (httpd_req_get_hdr_value_str(req, "If-Match", request, sizeof(request)) != ESP_OK ||
         strcmp(request, quoted))) return response(req, "412 Precondition Failed");

    uint64_t first = 0, last = entry->file_bytes - 1;
    if (httpd_req_get_hdr_value_len(req, "Range")) {
        if (httpd_req_get_hdr_value_str(req, "Range", request, sizeof(request)) != ESP_OK ||
            !parse_range(request, entry->file_bytes, &first, &last)) {
            snprintf(interval, sizeof(interval), "bytes */%llu", (unsigned long long)entry->file_bytes);
            httpd_resp_set_hdr(req, "Content-Range", interval);
            return response(req, "416 Range Not Satisfiable");
        }
        httpd_resp_set_status(req, "206 Partial Content");
        snprintf(interval, sizeof(interval), "bytes %llu-%llu/%llu",
                 (unsigned long long)first, (unsigned long long)last,
                 (unsigned long long)entry->file_bytes);
        httpd_resp_set_hdr(req, "Content-Range", interval);
    }
    httpd_resp_set_type(req, "audio/wav");
    httpd_resp_set_hdr(req, "Accept-Ranges", "bytes");
    httpd_resp_set_hdr(req, "ETag", quoted);
    char bytes[2048];
    for (uint64_t offset = first; offset <= last;) {
        if (!link_live(link) || !pk_sdcard_io_acquire()) return ESP_FAIL;
        size_t length = last - offset + 1 > sizeof(bytes) ? sizeof(bytes) : last - offset + 1;
        bool valid = version_live(token, change) && current_file(entry);
        FILE *file = valid ? fopen(entry->path, "rb") : NULL;
        valid = file && !fseeko(file, (off_t)offset, SEEK_SET) &&
                fread(bytes, 1, length, file) == length && version_live(token, change);
        if (file) fclose(file);
        pk_sdcard_io_release();
        if (!valid) return offset == first ? response(req, "412 Precondition Failed") : ESP_FAIL;
        if (!link_live(link) || !version_live(token, change) ||
            httpd_resp_send_chunk(req, bytes, length) != ESP_OK) return ESP_FAIL;
        offset += length;
    }
    return link_live(link) && version_live(token, change) ?
        httpd_resp_send_chunk(req, NULL, 0) : ESP_FAIL;
}

static esp_err_t recordings(httpd_req_t *req)
{
    request_link_t link;
    if (!socket_sta(httpd_req_to_sockfd(req), &link) || !link_live(&link)) return response(req, "403 Forbidden");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    pk_airband_recording_snapshot_t list = {0};
    pk_airband_recording_store_token_t token;
    uint32_t change;
    const bool ready = snapshot(&list, &token, &change);
    esp_err_t result;
    if (!link_live(&link)) result = response(req, "403 Forbidden");
    else if (!ready) result = response(req, "503 Service Unavailable");
    else if (!strcmp(req->uri, DIRECTORY_URI))
        result = list_recordings(req, &link, &list, token, change);
    else {
        size_t i = 0;
        for (; i < list.count; ++i) {
            char id[ID_LEN + 2];
            entry_id(&list.entries[i], id);
            if (!strcmp(req->uri + sizeof(FILE_URI) - 1, id)) break;
        }
        result = i == list.count ? response(req, "404 Not Found") :
            download(req, &link, &list.entries[i], token, change);
    }
    pk_airband_recording_snapshot_release(&list);
    return result;
}

#define RADIO_URI "/api/v1/radio"
#define LIVE_URI RADIO_URI "/live"
#define INSTRUMENTS_URI "/api/v1/instruments"
#define LIVE_BUFFER_BYTES (PK_AIRBAND_BLE_FRAME_SAMPLES * sizeof(int16_t) * 4)
static StaticStreamBuffer_t s_live_storage;
static uint8_t s_live_bytes[LIVE_BUFFER_BYTES + 1];
static StreamBufferHandle_t s_live;
static atomic_bool s_live_active, s_live_overrun, s_tune_active;
static StaticSemaphore_t s_capture_storage;
static SemaphoreHandle_t s_capture_lock;
static bool s_capture_enabled;

void pk_wifi_radio_submit(const int16_t *pcm, size_t frames)
{
    if (!frames || !atomic_load(&s_live_active) || !xSemaphoreTake(s_capture_lock, 0)) return;
    if (s_capture_enabled && !atomic_load(&s_live_overrun)) {
        const size_t bytes = frames * sizeof(*pcm);
        if (xStreamBufferSpacesAvailable(s_live) < bytes ||
            xStreamBufferSend(s_live, pcm, bytes, 0) != bytes)
            atomic_store(&s_live_overrun, true);
    }
    xSemaphoreGive(s_capture_lock);
}

static esp_err_t radio_status(httpd_req_t *req)
{
    request_link_t link;
    if (!socket_sta(httpd_req_to_sockfd(req), &link) || !link_live(&link))
        return response(req, "403 Forbidden");
    uint32_t channel, carrier;
    if (!pk_airband_get_confirmed_channel(&channel, &carrier))
        return response(req, "503 Service Unavailable");
    char json[96];
    snprintf(json, sizeof(json), "{\"version\":1,\"channelKhz\":%lu,\"carrierHz\":%lu}",
             (unsigned long)channel, (unsigned long)carrier);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, json);
}

static void radio_tune_worker(void *arg)
{
    httpd_req_t *req = arg;
    request_link_t link;
    uint32_t channel, carrier;
    char content_type[32];
    uint8_t body[4];
    if (!socket_sta(httpd_req_to_sockfd(req), &link) || !link_live(&link)) {
        response(req, "403 Forbidden");
        goto done;
    }
    if (req->content_len != sizeof(body) ||
        httpd_req_get_hdr_value_str(req, "Content-Type", content_type, sizeof(content_type)) != ESP_OK ||
        strcmp(content_type, "application/octet-stream")) {
        response(req, "400 Bad Request");
        goto done;
    }
    for (size_t done_bytes = 0; done_bytes < sizeof(body);) {
        const int n = httpd_req_recv(req, (char *)body + done_bytes, sizeof(body) - done_bytes);
        if (n <= 0) goto done;
        done_bytes += n;
    }
    const uint32_t target = body[0] | (uint32_t)body[1] << 8 |
        (uint32_t)body[2] << 16 | (uint32_t)body[3] << 24;
    if (!pk_airband_get_confirmed_channel(&channel, &carrier)) {
        response(req, "503 Service Unavailable");
        goto done;
    }
    if (!link_live(&link)) {
        response(req, "403 Forbidden");
        goto done;
    }
    if (!pk_airband_set_channel(target)) {
        response(req, "400 Bad Request");
        goto done;
    }
    for (unsigned attempt = 0; attempt < 100 && link_live(&link); ++attempt) {
        if (pk_airband_get_confirmed_channel(&channel, &carrier) && channel == target) {
            char json[96];
            snprintf(json, sizeof(json),
                "{\"version\":1,\"channelKhz\":%lu,\"carrierHz\":%lu}",
                (unsigned long)channel, (unsigned long)carrier);
            httpd_resp_set_type(req, "application/json");
            httpd_resp_set_hdr(req, "Cache-Control", "no-store");
            httpd_resp_sendstr(req, json);
            goto done;
        }
        pk_airband_control_status_t state;
        if (!pk_airband_control_get(&state) || state.scanning ||
            state.requested_channel_khz != target) break;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    response(req, link_live(&link) ? "409 Conflict" : "403 Forbidden");
done:
    shutdown(httpd_req_to_sockfd(req), SHUT_RDWR);
    httpd_req_async_handler_complete(req);
    atomic_store(&s_tune_active, false);
    vTaskDeleteWithCaps(NULL);
}

static void radio_live_worker(void *arg)
{
    httpd_req_t *req = arg;
    const int fd = httpd_req_to_sockfd(req);
    request_link_t link;
    if (!socket_sta(fd, &link) || !link_live(&link)) {
        response(req, "403 Forbidden");
        goto done;
    }
    http_peer_touch(link.peer, 1);
    httpd_resp_set_type(req, "application/octet-stream");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    char pcm[PK_AIRBAND_BLE_FRAME_SAMPLES * sizeof(int16_t)];
    while (link_live(&link) && !atomic_load(&s_live_overrun)) {
        char probe;
        if (recv(fd, &probe, sizeof(probe), MSG_PEEK | MSG_DONTWAIT) == 0) break;
        const size_t bytes = xStreamBufferReceive(s_live, pcm, sizeof(pcm), pdMS_TO_TICKS(20));
        if (bytes && (!link_live(&link) || atomic_load(&s_live_overrun) ||
                      httpd_resp_send_chunk(req, pcm, bytes) != ESP_OK))
            break;
    }
    http_peer_touch(link.peer, -1);
done:
    xSemaphoreTake(s_capture_lock, portMAX_DELAY);
    s_capture_enabled = false;
    xSemaphoreGive(s_capture_lock);
    shutdown(fd, SHUT_RDWR);
    httpd_req_async_handler_complete(req);
    atomic_store(&s_live_active, false);
    vTaskDeleteWithCaps(NULL);
}

static esp_err_t start_radio_request(httpd_req_t *req)
{
    request_link_t link;
    if (!socket_sta(httpd_req_to_sockfd(req), &link) || !link_live(&link))
        return response(req, "403 Forbidden");
    const bool live = req->method == HTTP_GET;
    atomic_bool *active = live ? &s_live_active : &s_tune_active;
    if (atomic_load(active)) return response(req, "503 Service Unavailable");
    if (live) {
        uint32_t channel, carrier;
        if (!s_live || !pk_airband_get_confirmed_channel(&channel, &carrier))
            return response(req, "503 Service Unavailable");
        xSemaphoreTake(s_capture_lock, portMAX_DELAY);
        /* Discard samples from the previous stream before enabling capture. */
        char discard[256];
        while (xStreamBufferReceive(s_live, discard, sizeof(discard), 0)) {}
        atomic_store(&s_live_overrun, false);
        xSemaphoreGive(s_capture_lock);
    }
    atomic_store(active, true);
    if (!link_live(&link)) {
        atomic_store(active, false);
        return response(req, "403 Forbidden");
    }
    httpd_req_t *job = NULL;
    if (httpd_req_async_handler_begin(req, &job) != ESP_OK) {
        atomic_store(active, false);
        return response(req, "503 Service Unavailable");
    }
    if (live) {
        xSemaphoreTake(s_capture_lock, portMAX_DELAY);
        s_capture_enabled = true;
        xSemaphoreGive(s_capture_lock);
    }
    if (xTaskCreateWithCaps(live ? radio_live_worker : radio_tune_worker, "wifi_radio", 4096,
                            job, 3, NULL,
                            MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT) != pdPASS) {
        if (live) {
            xSemaphoreTake(s_capture_lock, portMAX_DELAY);
            s_capture_enabled = false;
            xSemaphoreGive(s_capture_lock);
        }
        response(job, "503 Service Unavailable");
        shutdown(httpd_req_to_sockfd(job), SHUT_RDWR);
        httpd_req_async_handler_complete(job);
        atomic_store(active, false);
    }
    return ESP_OK;
}

/* 端点只接受两个已定义字段；限定长度和数值范围，拒绝重复字段。 */
static void scan_skip_space(const char **cursor)
{
    *cursor += strspn(*cursor, " \t\r\n");
}

static bool scan_take(const char **cursor, const char *token)
{
    scan_skip_space(cursor);
    size_t n = strlen(token);
    if (strncmp(*cursor, token, n)) return false;
    *cursor += n;
    return true;
}

static bool scan_uint(const char **cursor, uint32_t *value)
{
    const char *p = *cursor;
    if (*p < '0' || *p > '9') return false;
    if (*p == '0' && p[1] >= '0' && p[1] <= '9') return false;
    uint32_t result = 0;
    do {
        uint32_t digit = (unsigned)(*p++ - '0');
        if (result > (UINT32_MAX - digit) / 10u) return false;
        result = result * 10u + digit;
    } while (*p >= '0' && *p <= '9');
    *cursor = p;
    *value = result;
    return true;
}

typedef enum { SCAN_BAD, SCAN_START, SCAN_STOP, SCAN_TUNE } scan_command_t;

static scan_command_t scan_command(const char *p, uint32_t *channel)
{
    scan_command_t action = SCAN_BAD;
    bool has_channel = false;
    if (!scan_take(&p, "{")) return SCAN_BAD;
    do {
        if (scan_take(&p, "\"action\"") && !action && scan_take(&p, ":")) {
            if (scan_take(&p, "\"start\"")) action = SCAN_START;
            else if (scan_take(&p, "\"stop\"")) action = SCAN_STOP;
            else if (scan_take(&p, "\"tune\"")) action = SCAN_TUNE;
            else return SCAN_BAD;
        } else if (scan_take(&p, "\"channelKhz\"") && !has_channel && scan_take(&p, ":")) {
            scan_skip_space(&p);
            if (!scan_uint(&p, channel)) return SCAN_BAD;
            has_channel = true;
        } else return SCAN_BAD;
    } while (scan_take(&p, ","));
    if (!scan_take(&p, "}") || (action == SCAN_TUNE) != has_channel) return SCAN_BAD;
    scan_skip_space(&p);
    return *p ? SCAN_BAD : action;
}

static esp_err_t radio_scan_get(httpd_req_t *req)
{
    request_link_t link;
    if (!socket_sta(httpd_req_to_sockfd(req), &link) || !link_live(&link))
        return response(req, "403 Forbidden");
    uint32_t after = 0;
    if (httpd_req_get_url_query_len(req)) {
        char query[32];
        if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
            strncmp(query, "after=", 6)) return response(req, "400 Bad Request");
        const char *cursor = query + 6;
        if (!scan_uint(&cursor, &after) || *cursor) return response(req, "400 Bad Request");
    }
    /* httpd 单线程串行调用，较大的批次不占 handler 任务栈。 */
    static EXT_RAM_BSS_ATTR pk_airband_scan_sample_t batch[32];
    pk_airband_scan_status_t st;
    size_t n = pk_airband_scan_read(after, batch, 32, &st);
    char json[420];
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    snprintf(json, sizeof(json),
        "{\"version\":1,\"bootId\":%"PRIu32",\"session\":%"PRIu32",\"round\":%"PRIu32
        ",\"scanning\":%s,\"nowMs\":%"PRId64",\"oldestSeq\":%"PRIu32",\"latestSeq\":%"PRIu32
        ",\"startHz\":%"PRIu32",\"endHz\":%"PRIu32",\"stepHz\":%"PRIu32",\"dwellMs\":%"PRIu32
        ",\"gap\":%s,\"samples\":[",
        s_boot_version, st.session, st.round, st.scanning ? "true" : "false", st.now_ms,
        st.oldest_seq, st.latest_seq, st.start_hz, st.end_hz, st.step_hz, st.dwell_ms,
        st.gap ? "true" : "false");
    if (httpd_resp_sendstr_chunk(req, json) != ESP_OK) return ESP_FAIL;
    for (size_t i = 0; i < n; ++i) {
        const pk_airband_scan_sample_t *s = &batch[i];
        char signal[12] = "null";
        if (s->valid) snprintf(signal, sizeof(signal), "%d", s->rssi_dbm_x2);
        snprintf(json, sizeof(json),
            "%s{\"seq\":%"PRIu32",\"round\":%"PRIu32",\"timeMs\":%"PRId64
            ",\"carrierHz\":%"PRIu32",\"channelKhz\":%"PRIu32",\"valid\":%s,\"rssiDbmX2\":%s}",
            i ? "," : "", s->seq, s->round, s->time_ms, s->carrier_hz, s->channel_khz,
            s->valid ? "true" : "false", signal);
        if (!link_live(&link) || httpd_resp_sendstr_chunk(req, json) != ESP_OK) return ESP_FAIL;
    }
    if (httpd_resp_sendstr_chunk(req, "]}") != ESP_OK) return ESP_FAIL;
    return httpd_resp_send_chunk(req, NULL, 0);
}

static esp_err_t radio_scan_post(httpd_req_t *req)
{
    request_link_t link;
    if (!socket_sta(httpd_req_to_sockfd(req), &link) || !link_live(&link))
        return response(req, "403 Forbidden");
    char body[96], type[64];
    if (!req->content_len || req->content_len >= sizeof(body) ||
        httpd_req_get_hdr_value_str(req, "Content-Type", type, sizeof(type)) != ESP_OK ||
        (strncasecmp(type, "application/json", 16) || (type[16] && type[16] != ';'))) return response(req, "400 Bad Request");
    size_t used = 0;
    while (used < req->content_len) {
        int n = httpd_req_recv(req, body + used, req->content_len - used);
        if (n <= 0) return ESP_FAIL;
        used += n;
    }
    if (memchr(body, 0, used)) return response(req, "400 Bad Request");
    body[used] = 0;
    uint32_t channel = 0, carrier = 0;
    scan_command_t action = scan_command(body, &channel);
    if (!action || (action == SCAN_TUNE && !pk_airband_channel_to_carrier_hz(channel, &carrier)))
        return response(req, "400 Bad Request");
    if (!link_live(&link)) return response(req, "403 Forbidden");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    if (action == SCAN_START) {
        if (!pk_airband_get_confirmed_channel(&channel, &carrier))
            return response(req, "503 Service Unavailable");
        if (!pk_airband_scan_start_default()) return response(req, "409 Conflict");
        return httpd_resp_sendstr(req, "{\"version\":1,\"scanning\":true}");
    }
    uint32_t id = action == SCAN_STOP
        ? pk_airband_scan_request_stop(&channel, &carrier)
        : pk_airband_scan_tune(channel);
    for (unsigned attempt = 0; id && attempt < 100; ++attempt) {
        if (!link_live(&link)) return response(req, "403 Forbidden");
        pk_airband_local_tune_status_t tune;
        if (!pk_airband_get_local_tune_status(&tune) || tune.request_id != id) break;
        if (tune.state == PK_AIRBAND_LOCAL_TUNE_CONFIRMED &&
            tune.confirmed_channel_khz == channel && tune.confirmed_carrier_hz == carrier) {
            char json[110];
            snprintf(json, sizeof(json), "{\"version\":1,\"scanning\":false,\"channelKhz\":%"PRIu32
                     ",\"carrierHz\":%"PRIu32"}", channel, carrier);
            return httpd_resp_sendstr(req, json);
        }
        if (tune.state != PK_AIRBAND_LOCAL_TUNE_PENDING) break;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return response(req, "409 Conflict");
}

static esp_err_t instruments_get(httpd_req_t *req)
{
    request_link_t link;
    if (!socket_sta(httpd_req_to_sockfd(req), &link) || !link_live(&link))
        return response(req, "403 Forbidden");
    pk_inst_status_t st;
    pk_inst_ctrl_snapshot(&st);
    char json[512];
    pk_inst_format_json_status(&st, json, sizeof(json));
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, json);
}

static esp_err_t instruments_post(httpd_req_t *req)
{
    request_link_t link;
    if (!socket_sta(httpd_req_to_sockfd(req), &link) || !link_live(&link))
        return response(req, "403 Forbidden");
    char body[160], type[64];
    if (!req->content_len || req->content_len >= sizeof(body) ||
        httpd_req_get_hdr_value_str(req, "Content-Type", type, sizeof(type)) != ESP_OK ||
        (strncasecmp(type, "application/json", 16) || (type[16] && type[16] != ';')))
        return response(req, "400 Bad Request");
    size_t used = 0;
    while (used < req->content_len) {
        int n = httpd_req_recv(req, body + used, req->content_len - used);
        if (n <= 0) return ESP_FAIL;
        used += n;
    }
    if (memchr(body, 0, used)) return response(req, "400 Bad Request");
    body[used] = 0;

    pk_inst_cmd_t cmd;
    if (!pk_inst_parse_json_cmd(body, &cmd))
        return response(req, "400 Bad Request");
    if (!link_live(&link)) return response(req, "403 Forbidden");

    pk_inst_result_t res = pk_inst_ctrl_exec_sync(&cmd);
    if (res == PK_INST_RES_BUSY)      return response(req, "409 Conflict");
    if (res == PK_INST_RES_NOT_READY) return response(req, "503 Service Unavailable");
    if (res == PK_INST_RES_HW_ERROR)  return response(req, "500 Internal Server Error");

    pk_inst_status_t st;
    pk_inst_ctrl_snapshot(&st);
    char json[512];
    pk_inst_format_json_status(&st, json, sizeof(json));
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, json);
}

static bool http_req_authorized(httpd_req_t *req)
{
    request_link_t link;
    return req != NULL &&
           socket_sta(httpd_req_to_sockfd(req), &link) != NULL &&
           link_live(&link);
}

static void server_task(void *arg)
{
    (void)arg;
    s_boot_version = esp_random();
    s_capture_lock = xSemaphoreCreateMutexStatic(&s_capture_storage);
    s_live = xStreamBufferCreateStatic(sizeof(s_live_bytes), 1, s_live_bytes, &s_live_storage);
    httpd_handle_t server = NULL;
    uint32_t generation = 0;
    uint32_t attempted_generation = 0;
    int64_t retry_after_us = 0;
    for (;;) {
        const pk_wifi_sta_status_t sta = pk_wifi_sta_status();
        pk_wifi_mdns_sync(&sta);
        if (server && (sta.state != PK_WIFI_STA_CONNECTED || sta.generation != generation)) {
            atomic_store(&s_ready, false);
            if (atomic_load(&s_live_active) || atomic_load(&s_tune_active)) {
                vTaskDelay(pdMS_TO_TICKS(250));
                continue;
            }
            httpd_stop(server);
            server = NULL;
            http_peer_clear();
        }
        if (!server && sta.state == PK_WIFI_STA_CONNECTED &&
            (sta.generation != attempted_generation || esp_timer_get_time() >= retry_after_us)) {
            attempted_generation = sta.generation;
            httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
            cfg.open_fn = bind_session;
            cfg.uri_match_fn = httpd_uri_match_wildcard;
            cfg.stack_size = 8192;
            cfg.max_uri_handlers = 20;
            cfg.lru_purge_enable = false;
            const httpd_uri_t dir = {.uri = DIRECTORY_URI, .method = HTTP_GET, .handler = recordings};
            const httpd_uri_t file = {.uri = FILE_URI "*", .method = HTTP_GET, .handler = recordings};
            const httpd_uri_t radio = {.uri = RADIO_URI, .method = HTTP_GET, .handler = radio_status};
            const httpd_uri_t tune = {.uri = RADIO_URI, .method = HTTP_POST, .handler = start_radio_request};
            const httpd_uri_t live = {.uri = LIVE_URI, .method = HTTP_GET, .handler = start_radio_request};
            const httpd_uri_t scan = {.uri = RADIO_URI "/scan", .method = HTTP_GET, .handler = radio_scan_get};
            const httpd_uri_t command = {.uri = RADIO_URI "/scan", .method = HTTP_POST, .handler = radio_scan_post};
            const httpd_uri_t inst_g = {.uri = INSTRUMENTS_URI, .method = HTTP_GET, .handler = instruments_get};
            const httpd_uri_t inst_p = {.uri = INSTRUMENTS_URI, .method = HTTP_POST, .handler = instruments_post};
            httpd_handle_t candidate = NULL;
            esp_err_t err = httpd_start(&candidate, &cfg);
            if (err == ESP_OK) err = httpd_register_uri_handler(candidate, &dir);
            if (err == ESP_OK) err = httpd_register_uri_handler(candidate, &file);
            if (err == ESP_OK) err = httpd_register_uri_handler(candidate, &radio);
            if (err == ESP_OK) err = httpd_register_uri_handler(candidate, &tune);
            if (err == ESP_OK) err = httpd_register_uri_handler(candidate, &live);
            if (err == ESP_OK) err = httpd_register_uri_handler(candidate, &scan);
            if (err == ESP_OK) err = httpd_register_uri_handler(candidate, &command);
            if (err == ESP_OK) err = httpd_register_uri_handler(candidate, &inst_g);
            if (err == ESP_OK) err = httpd_register_uri_handler(candidate, &inst_p);
            if (err == ESP_OK) err = pk_wifi_flight_plan_register(candidate, http_req_authorized);
            if (err == ESP_OK) err = pk_wifi_storage_db_register(candidate, http_req_authorized);
            if (err == ESP_OK) {
                server = candidate;
                generation = sta.generation;
                atomic_store(&s_ready, true);
            } else {
                if (candidate) httpd_stop(candidate);
                retry_after_us = esp_timer_get_time() + HTTP_RETRY_US;
                ESP_LOGW(TAG, "Recording HTTP start failed on TCP 80: %s", esp_err_to_name(err));
            }
        }
        vTaskDelay(pdMS_TO_TICKS(250));
    }
}

void pk_wifi_recordings_start(void)
{
    if (xTaskCreateWithCaps(server_task, "wifi_recordings", 4096, NULL, 3, NULL,
                            MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT) != pdPASS)
        ESP_LOGW(TAG, "HTTP worker unavailable");
}
