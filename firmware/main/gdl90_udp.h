#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t ipv4_be;
    uint16_t port;
} gdl90_udp_target_t;

bool gdl90_udp_is_unicast(gdl90_udp_target_t target);
size_t gdl90_udp_send(int fd, const gdl90_udp_target_t *targets, size_t count,
                      const uint8_t *frame, size_t len);
