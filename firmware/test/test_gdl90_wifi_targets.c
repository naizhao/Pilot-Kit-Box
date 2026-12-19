/*
 * cc -Dsendto=pk_host_sendto -std=gnu11 -Wall -Wextra -Werror -I firmware/test/host_stubs -I firmware/main \
 *   firmware/test/test_gdl90_wifi_targets.c firmware/main/gdl90_wifi.c \
 *   firmware/main/receiver_discovery.c firmware/main/gdl90_udp.c firmware/main/gdl90.c -lm -o /tmp/test_pk_gdl90_wifi_targets
 */
#include "gdl90_wifi.h"
#include "gdl90.h"
#include "nvs.h"
#include "wifi_sta.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "lwip/sockets.h"

#include <assert.h>
#include <stdio.h>
#include <poll.h>
#include <string.h>
#include <unistd.h>

#undef sendto
extern ssize_t sendto(int, const void *, size_t, int, const struct sockaddr *, socklen_t);
static unsigned alternate_sends;
ssize_t pk_host_sendto(int fd, const void *buf, size_t len, int flags,
                       const struct sockaddr *dst, socklen_t size)
{
    assert(size == sizeof(struct sockaddr_in));
    struct sockaddr_in loopback = *(const struct sockaddr_in *)dst;
    if (loopback.sin_addr.s_addr == htonl(0x7f000002)) ++alternate_sends;
    else assert(loopback.sin_addr.s_addr == htonl(INADDR_LOOPBACK));
    loopback.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return sendto(fd, buf, len, flags, (const struct sockaddr *)&loopback, size);
}

struct esp_netif { bool up; };
static struct esp_netif s_sta, s_hotspot;
static bool s_ap_mode;
static uint32_t s_generation = 1;
static bool s_in_submission;
static bool s_reconnect_on_release;
pk_wifi_sta_status_t pk_wifi_sta_status(void)
{
    const bool up = (s_ap_mode ? &s_hotspot : &s_sta)->up;
    return (pk_wifi_sta_status_t){.state = up ? PK_WIFI_STA_CONNECTED :
        PK_WIFI_STA_DISCONNECTED, .ipv4_be = up ? htonl(INADDR_LOOPBACK) : 0,
        .generation = s_generation, .hotspot = s_ap_mode};
}

bool pk_wifi_sta_submission_begin(uint32_t generation, uint32_t ipv4)
{
    assert(!s_in_submission);
    s_in_submission = (s_ap_mode ? &s_hotspot : &s_sta)->up && generation == s_generation &&
        ipv4 == htonl(INADDR_LOOPBACK);
    return s_in_submission;
}

void pk_wifi_sta_submission_end(void)
{
    assert(s_in_submission);
    s_in_submission = false;
    if (s_reconnect_on_release) {
        s_reconnect_on_release = false;
        /* A new connection can reuse the same IPv4. The old batch must stop. */
        ++s_generation;
    }
}
static int64_t s_now;
int64_t esp_timer_get_time(void) { return s_now; }
const char *pk_ble_device_name(void) { return "Pilot Kit Box-TEST"; }

esp_netif_t *esp_netif_get_handle_from_ifkey(const char *key)
{
    assert(strcmp(key, s_ap_mode ? "WIFI_AP_DEF" : "WIFI_STA_DEF") == 0);
    return s_ap_mode ? &s_hotspot : &s_sta;
}

bool esp_netif_is_netif_up(esp_netif_t *netif) { return netif->up; }

esp_err_t esp_netif_get_ip_info(esp_netif_t *netif, esp_netif_ip_info_t *info)
{
    assert(netif->up);
    *info = (esp_netif_ip_info_t){.ip = {htonl(INADDR_LOOPBACK)},
                                 .netmask = {htonl(netif == &s_hotspot ? 0xffffff00 : 0xff000000)}};
    return ESP_OK;
}

esp_err_t esp_netif_get_netif_impl_name(esp_netif_t *netif, char *name)
{
    assert(netif->up);
#ifdef __APPLE__
    strcpy(name, "lo0");
#else
    strcpy(name, "lo");
#endif
    return ESP_OK;
}

#ifdef setsockopt
int pk_host_setsockopt(int fd, int level, int option, const void *value, socklen_t size)
{
    assert(fd >= 0 && level == SOL_SOCKET && option == SO_BINDTODEVICE);
    assert(value != NULL && size == sizeof(struct ifreq));
    return 0;
}
#endif

static gdl90_udp_target_t receiver(int *fd)
{
    *fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    assert(*fd >= 0);
    struct sockaddr_in address = {.sin_family = AF_INET,
                                  .sin_addr = {htonl(INADDR_LOOPBACK)}};
    socklen_t length = sizeof(address);
    assert(bind(*fd, (const struct sockaddr *)&address, length) == 0);
    assert(getsockname(*fd, (struct sockaddr *)&address, &length) == 0);
    return (gdl90_udp_target_t){address.sin_addr.s_addr, ntohs(address.sin_port)};
}

static void check_packet_at(int fd, bool expected, int line)
{
    uint8_t frame[16];
    struct pollfd descriptor = {.fd = fd, .events = POLLIN};
    if (expected) assert(poll(&descriptor, 1, 1000) == 1);
    const ssize_t received = recv(fd, frame, sizeof(frame), MSG_DONTWAIT);
    if (received != (expected ? 5 : -1))
        fprintf(stderr, "line %d: expected packet=%d, received=%zd\n", line, expected, received);
    assert(received == (expected ? 5 : -1));
    if (expected) assert(memcmp(frame, (uint8_t[]){0x7e, 0, 0, 0, 0x7e}, 5) == 0);
}

#define check_packet(fd, expected) check_packet_at(fd, expected, __LINE__)

static void check_wire(int fd, const uint8_t *expected, size_t len)
{
    uint8_t got[1024];
    struct pollfd poll_fd = {.fd = fd, .events = POLLIN};
    assert(poll(&poll_fd, 1, 1000) == 1);
    assert(recv(fd, got, sizeof got, 0) == (ssize_t)len);
    assert(memcmp(got, expected, len) == 0);
}

static esp_err_t add(const char *ip, gdl90_udp_target_t target)
{
    char port[6];
    snprintf(port, sizeof(port), "%u", (unsigned)target.port);
    return pk_gdl90_wifi_add_target(ip, port);
}

int main(void)
{
    const uint8_t frame[] = {0x7e, 0, 0, 0, 0x7e};
    int a, b, c, d;
    const gdl90_udp_target_t first = receiver(&a);
    const gdl90_udp_target_t second = receiver(&b);
    const gdl90_udp_target_t other_ip = receiver(&c);
    const gdl90_udp_target_t third = receiver(&d);
    pk_gdl90_wifi_endpoint_t state[4];
    bool sta;
    pk_gdl90_wifi_init();
    s_sta.up = true;
    assert(!pk_gdl90_wifi_ready());
    assert(pk_gdl90_wifi_ip_allowed(htonl(INADDR_LOOPBACK)));
    pk_gdl90_wifi_send(frame, sizeof(frame));
    check_packet(a, false);

    assert(pk_gdl90_wifi_add_target("127.0.0.1", "65536") == ESP_ERR_INVALID_ARG);
    assert(pk_gdl90_wifi_add_target("127.0.0.1", "4.00") == ESP_ERR_INVALID_ARG);
    assert(pk_gdl90_wifi_add_target("224.0.0.1", "4000") == ESP_ERR_INVALID_ARG);
    assert(add("127.0.0.1", first) == ESP_OK);
    assert(pk_host_nvs_set_blob_calls == 1);
    assert(add("127.0.0.1", second) == ESP_OK);
    assert(add("127.0.0.2", other_ip) == ESP_OK);

    s_sta.up = false;
    assert(pk_gdl90_wifi_endpoints(0, state, 4, &sta) == 3 && !sta);
    pk_gdl90_wifi_send(frame, sizeof(frame));
    check_packet(a, false);
    check_packet(b, false);
    check_packet(c, false);

    s_sta.up = true;
    const uint8_t mdb[34] = {0x7e, 0x7d, 0x34};
    uint8_t small[90], large[90], uplink[1024], traffic[100];
    const uint8_t apdu[GDL90_UPLINK_PAYLOAD_BYTES] = {0};
    const size_t small_len = gdl90_encode_uat_mdb(small, sizeof small, 0xffffff, mdb, 18);
    const size_t large_len = gdl90_encode_uat_mdb(large, sizeof large, 0xffffff, mdb, 34);
    const size_t uplink_len = gdl90_encode_uplink(uplink, sizeof uplink, 0xffffff, apdu,
                                                 sizeof apdu);
    const size_t traffic_len = gdl90_encode_traffic(traffic, sizeof traffic, false, 0x123456,
        true, 1, 1, true, 5000, true, 100, true, 0, true, 0, true, false, 1, "TEST", 4);
    assert(small_len && large_len && uplink_len && traffic_len);
    pk_gdl90_wifi_raw_uat_set(true);
    pk_gdl90_wifi_offer_uat_mdb(mdb, 18);
    pk_gdl90_wifi_offer_uat_mdb(mdb, 34);
    pk_gdl90_wifi_send(traffic, traffic_len);
    pk_gdl90_wifi_drain_uat(false);
    for (int i = 0; i < 3; ++i) {
        const int fd = (int[]){a, b, c}[i];
        check_wire(fd, traffic, traffic_len);
        check_wire(fd, small, small_len);
        check_wire(fd, large, large_len);
    }
    pk_gdl90_wifi_offer_uat_mdb(mdb, 18);
    pk_gdl90_wifi_raw_uat_set(false);
    pk_gdl90_wifi_offer_uat_mdb(mdb, 34);
    pk_gdl90_wifi_send(uplink, uplink_len);
    pk_gdl90_wifi_send(traffic, traffic_len);
    pk_gdl90_wifi_raw_uat_set(true);
    pk_gdl90_wifi_drain_uat(false);
    for (int i = 0; i < 3; ++i) {
        const int fd = (int[]){a, b, c}[i];
        check_wire(fd, uplink, uplink_len);
        check_wire(fd, traffic, traffic_len);
        check_packet(fd, false);
    }
    pk_gdl90_wifi_offer_uat_mdb(mdb, 34);
    ++s_generation;
    pk_gdl90_wifi_drain_uat(false);
    check_packet(a, false);
    check_packet(b, false);
    check_packet(c, false);
    pk_gdl90_wifi_raw_uat_set(false);
    alternate_sends = 0;

    s_ap_mode = true;
    s_sta.up = false;
    s_hotspot.up = true;
    ++s_generation;
    pk_gdl90_wifi_send(frame, sizeof(frame));
    check_packet(a, true);
    check_packet(b, true);
    check_packet(c, true);
    check_packet(d, false);
    assert(pk_gdl90_wifi_set_stopped(first.ipv4_be, true) == ESP_OK);
    pk_gdl90_wifi_send(frame, sizeof(frame));
    check_packet(a, false);
    check_packet(b, false);
    check_packet(c, true);
    check_packet(d, false);
    assert(pk_gdl90_wifi_set_stopped(first.ipv4_be, false) == ESP_OK);
    s_hotspot.up = false;
    pk_gdl90_wifi_send(frame, sizeof(frame));
    check_packet(c, false);
    s_ap_mode = false;
    s_sta.up = true;
    ++s_generation;
    alternate_sends = 0;
    s_now = 100;
    pk_gdl90_wifi_send(frame, sizeof(frame));
    check_packet(a, true);
    check_packet(b, true);
    check_packet(c, true);
    assert(alternate_sends == 1);
    s_reconnect_on_release = true;
    pk_gdl90_wifi_send(frame, sizeof(frame));
    check_packet(a, true);
    check_packet(b, false);
    check_packet(c, false);
    assert(alternate_sends == 1);
    assert(pk_gdl90_wifi_endpoints(0, state, 4, &sta) == 3 && sta);
    assert(state[0].last_sent_us == 100 && state[1].last_sent_us == 100);

    assert(pk_gdl90_wifi_set_stopped(htonl(INADDR_LOOPBACK), true) == ESP_OK);
    assert(add("127.0.0.1", first) == ESP_ERR_INVALID_STATE);
    assert(add("127.0.0.1", third) == ESP_OK);
    s_now = 200;
    pk_gdl90_wifi_send(frame, sizeof(frame));
    check_packet(a, false);
    check_packet(b, false);
    check_packet(c, true);
    check_packet(d, false);
    assert(alternate_sends == 2);
    assert(pk_gdl90_wifi_endpoints(0, state, 4, &sta) == 4 && sta);
    assert(!state[0].allowed && state[0].last_sent_us == 100);
    assert(!state[1].allowed && state[1].last_sent_us == 100);
    assert(state[2].allowed && state[2].last_sent_us == 200);
    assert(!state[3].allowed && state[3].last_sent_us == 0);

    assert(pk_gdl90_wifi_set_stopped(htonl(INADDR_LOOPBACK), false) == ESP_OK);
    assert(pk_gdl90_wifi_set_stopped(htonl(0x7f000002), true) == ESP_OK);
    pk_gdl90_wifi_send(frame, sizeof(frame));
    check_packet(a, true);
    check_packet(b, true);
    check_packet(c, false);
    check_packet(d, true);
    assert(alternate_sends == 2);
    assert(pk_gdl90_wifi_set_stopped(htonl(INADDR_LOOPBACK), true) == ESP_OK);
    assert(!pk_gdl90_wifi_ready());
    assert(!pk_gdl90_wifi_whitelist_mode());
    const uint32_t local_ip = htonl(INADDR_LOOPBACK);
    assert(pk_gdl90_wifi_rules(false, 0, NULL, 0) == 2);
    assert(pk_gdl90_wifi_rules(true, 0, NULL, 0) == 0);
    assert(pk_gdl90_wifi_add_rule(true, "127.0.0.1") == ESP_OK);
    assert(pk_gdl90_wifi_add_rule(true, "127.0.0.1") == ESP_OK);
    assert(pk_gdl90_wifi_add_rule(true, "224.0.0.1") == ESP_ERR_INVALID_ARG);
    uint32_t ip = 0;
    assert(pk_gdl90_wifi_rules(true, 0, &ip, 1) == 1 && ip == local_ip);

    pk_gdl90_wifi_set_whitelist_mode(true);
    assert(pk_gdl90_wifi_ip_allowed(local_ip));
    assert(!pk_gdl90_wifi_ip_allowed(htonl(0x7f000002)));
    pk_gdl90_wifi_send(frame, sizeof(frame));
    check_packet(a, true);
    check_packet(b, true);
    check_packet(c, false);
    check_packet(d, true);

    assert(pk_gdl90_wifi_set_stopped(local_ip, true) == ESP_OK);
    assert(!pk_gdl90_wifi_ready());
    assert(pk_gdl90_wifi_rules(true, 0, NULL, 0) == 0);
    assert(pk_gdl90_wifi_rules(false, 0, NULL, 0) == 2);
    assert(pk_gdl90_wifi_set_stopped(local_ip, false) == ESP_OK);
    pk_gdl90_wifi_set_whitelist_mode(false);
    assert(!pk_gdl90_wifi_ready());
    assert(pk_gdl90_wifi_set_stopped(local_ip, false) == ESP_OK);
    assert(pk_gdl90_wifi_rules(false, 0, NULL, 0) == 1);
    assert(pk_gdl90_wifi_rules(true, 0, &ip, 1) == 1 && ip == local_ip);
    pk_gdl90_wifi_remove_rule(false, htonl(0x7f000002));
    pk_gdl90_wifi_send(frame, sizeof(frame));
    check_packet(a, true);
    check_packet(b, true);
    check_packet(c, true);
    check_packet(d, true);
    pk_gdl90_wifi_set_whitelist_mode(true);
    pk_gdl90_wifi_remove_rule(true, local_ip);
    assert(!pk_gdl90_wifi_ready());
    close(a);
    close(b);
    close(c);
    close(d);
    puts("GDL90 Wi-Fi independent IPv4 lists, mode switching and stop/resume passed");
    return 0;
}
