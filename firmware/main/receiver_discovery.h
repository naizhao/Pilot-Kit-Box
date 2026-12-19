#pragma once
#include "gdl90_udp.h"

#define PK_DISCOVERY_PORT 49190
#define PK_DISCOVERY_PEERS 8

typedef struct {
    gdl90_udp_target_t target;
    uint64_t cookie;
    int64_t challenge_until, lease_until, last_sent_us;
} pk_discovery_peer_t;
typedef struct { pk_discovery_peer_t peers[PK_DISCOVERY_PEERS]; } pk_discovery_t;

bool pk_discovery_live(const pk_discovery_peer_t *peer, int64_t now);
bool pk_discovery_reply(pk_discovery_t *state, const char *id, int64_t now,
                        uint16_t data_port, gdl90_udp_target_t sender,
                        const char *msg, size_t len, bool allowed, uint64_t random,
                        char *reply, size_t capacity);
bool pk_discovery_reply_named(pk_discovery_t *state, const char *id,
                              const char *device_name, int64_t now,
                              uint16_t data_port, gdl90_udp_target_t sender,
                              const char *msg, size_t len, bool allowed, uint64_t random,
                              char *reply, size_t capacity);
