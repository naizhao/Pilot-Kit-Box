/*
 * cc -std=gnu11 -I firmware/test/host_stubs -I firmware/main \
 *   firmware/test/test_gdl90_udp.c firmware/main/gdl90_udp.c firmware/main/gdl90.c \
 *   -lm -o /tmp/test_pk_gdl90_udp
 */
#include "gdl90.h"
#include "gdl90_udp.h"

#include <arpa/inet.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

int main(void)
{
    int receivers[2];
    gdl90_udp_target_t targets[3] = {{0}};
    const struct timeval timeout = {.tv_sec = 1};
    for (size_t i = 0; i < 2; ++i) {
        receivers[i] = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        assert(receivers[i] >= 0);
        assert(setsockopt(receivers[i], SOL_SOCKET, SO_RCVTIMEO,
                          &timeout, sizeof timeout) == 0);
        struct sockaddr_in name = {
            .sin_family = AF_INET,
            .sin_addr.s_addr = htonl(INADDR_LOOPBACK),
        };
        socklen_t name_len = sizeof name;
        assert(bind(receivers[i], (const struct sockaddr *)&name, sizeof name) == 0);
        assert(getsockname(receivers[i], (struct sockaddr *)&name, &name_len) == 0);
        targets[i + 1] = (gdl90_udp_target_t){name.sin_addr.s_addr, ntohs(name.sin_port)};
    }
    targets[0] = (gdl90_udp_target_t){htonl(0xe0000001u), targets[1].port};
    assert(!gdl90_udp_is_unicast(targets[0]));
    assert(!gdl90_udp_is_unicast((gdl90_udp_target_t){htonl(INADDR_BROADCAST), 1}));

    const int sender = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    assert(sender >= 0);
    uint8_t hb[GDL90_MAX_HEARTBEAT], uat[GDL90_MAX_UPLINK];
    const size_t hb_len = gdl90_encode_heartbeat(hb, sizeof hb, true, true, 0, 0, 0);
    uint8_t payload[GDL90_UPLINK_PAYLOAD_BYTES];
    memset(payload, 0x7e, sizeof payload);
    const size_t uplink_len = gdl90_encode_uplink(
        uat, sizeof uat, 0xffffffu, payload, sizeof payload);
    assert(uplink_len > 850);
    assert(gdl90_udp_send(sender, targets, 3, hb, hb_len) == 2);
    assert(gdl90_udp_send(sender, targets, 3, uat, uplink_len) == 2);
    assert(gdl90_udp_send(sender, targets, 0, hb, hb_len) == 0);
    assert(gdl90_udp_send(sender, targets, 3, hb, hb_len - 1) == 0);

    uint16_t source_port = 0;
    for (size_t i = 0; i < 2; ++i) {
        uint8_t bytes[GDL90_MAX_UPLINK];
        struct sockaddr_in source;
        socklen_t source_len = sizeof source;
        assert(recvfrom(receivers[i], bytes, sizeof bytes, 0,
            (struct sockaddr *)&source, &source_len) == (ssize_t)hb_len);
        assert(memcmp(bytes, hb, hb_len) == 0);
        if (!source_port) source_port = source.sin_port;
        assert(source.sin_port == source_port);
        assert(recvfrom(receivers[i], bytes, sizeof bytes, 0,
            (struct sockaddr *)&source, &source_len) == (ssize_t)uplink_len);
        assert(memcmp(bytes, uat, uplink_len) == 0 && source.sin_port == source_port);
        assert(recv(receivers[i], bytes, sizeof bytes, MSG_DONTWAIT) == -1);
        close(receivers[i]);
    }
    close(sender);
    puts("GDL90 UDP loopback: both receivers got two intact datagrams");
    return 0;
}
