#include "gdl90_udp.h"
#include "gdl90.h"

#ifdef ESP_PLATFORM
#include "lwip/sockets.h"
#else
#include <arpa/inet.h>
#include <sys/socket.h>
#endif

bool gdl90_udp_is_unicast(gdl90_udp_target_t target)
{
    const uint32_t ip = ntohl(target.ipv4_be);
    const unsigned first = ip >> 24;
    return target.port != 0 && first > 0 && first < 224;
}

size_t gdl90_udp_send(int fd, const gdl90_udp_target_t *targets, size_t count,
                      const uint8_t *frame, size_t len)
{
    if (fd < 0 || !targets || !frame || len < 5 || len > GDL90_MAX_UPLINK ||
        frame[0] != GDL90_FLAG || frame[len - 1] != GDL90_FLAG) return 0;

    size_t sent = 0;
    for (size_t i = 0; i < count; ++i) {
        if (!gdl90_udp_is_unicast(targets[i])) continue;
        const struct sockaddr_in destination = {
            .sin_family = AF_INET,
            .sin_port = htons(targets[i].port),
            .sin_addr.s_addr = targets[i].ipv4_be,
        };
        if (sendto(fd, frame, len, MSG_DONTWAIT,
                   (const struct sockaddr *)&destination, sizeof destination)
            == (ssize_t)len) ++sent;
    }
    return sent;
}
