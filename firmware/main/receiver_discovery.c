#include "receiver_discovery.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

bool pk_discovery_live(const pk_discovery_peer_t *peer, int64_t now)
{
    return peer->lease_until > now;
}

static bool hex16(const char *p)
{
    for (int i = 0; i < 16; ++i)
        if (!(p[i] >= '0' && p[i] <= '9') && !(p[i] >= 'a' && p[i] <= 'f')) return false;
    return true;
}

bool pk_discovery_reply_named(pk_discovery_t *state, const char *id,
                              const char *device_name, int64_t now,
                              uint16_t data_port, gdl90_udp_target_t sender,
                              const char *msg, size_t len, bool allowed, uint64_t random,
                              char *reply, size_t capacity)
{
    const bool find1 = len == 26 && !memcmp(msg,"PKD1 FIND ",10) && hex16(msg+10);
    const bool find2 = len == 26 && !memcmp(msg,"PKD2 FIND ",10) && hex16(msg+10);
    const bool sub1  = len == 38 && !memcmp(msg,"PKD1 SUB ",9) && !memcmp(msg+9,id,12)
                    && msg[21] == ' ' && hex16(msg+22);
    const bool sub2  = len == 38 && !memcmp(msg,"PKD2 SUB ",9) && !memcmp(msg+9,id,12)
                    && msg[21] == ' ' && hex16(msg+22);
    const bool find = find1 || find2;
    const bool sub  = sub1  || sub2;
    const char *proto = (find2 || sub2) ? "PKD2" : "PKD1";
    if ((!find && !sub) || !data_port || (find && !allowed)) return false;
    pk_discovery_peer_t *peer = NULL, *unused = NULL;
    for (int i = 0; i < PK_DISCOVERY_PEERS; ++i) {
        pk_discovery_peer_t *p = &state->peers[i];
        if (p->target.ipv4_be == sender.ipv4_be && p->target.port == sender.port) peer = p;
        if (!unused && !pk_discovery_live(p,now) && p->challenge_until <= now) unused = p;
    }
    int n;
    if (find) {
        if (!peer) {
            peer = unused;
            if (!peer) return false;
            *peer = (pk_discovery_peer_t){.target=sender};
        }
        peer->cookie = random;
        peer->challenge_until = now + 15000000;
        if (find2 && device_name && device_name[0]) {
            n = snprintf(reply,capacity,"%s OFFER %.16s %s %u %016" PRIx64 " %s",
                         proto,msg+10,id,(unsigned)data_port,random,device_name);
        } else {
            n = snprintf(reply,capacity,"%s OFFER %.16s %s %u %016" PRIx64,
                         proto,msg+10,id,(unsigned)data_port,random);
        }
    } else {
        if (!peer || now >= peer->challenge_until) return false;
        char expected[17];
        snprintf(expected,sizeof expected,"%016" PRIx64,peer->cookie);
        if (memcmp(expected,msg+22,16)) return false;
        if (allowed) {
            peer->lease_until = now + 35000000;
            n = snprintf(reply,capacity,"%s OK %s %s %u",proto,id,expected,(unsigned)data_port);
        } else {
            peer->lease_until = 0;
            n = snprintf(reply,capacity,"%s DENY %s %s",proto,id,expected);
        }
    }
    return n > 0 && (size_t)n < capacity;
}

bool pk_discovery_reply(pk_discovery_t *state, const char *id, int64_t now,
                        uint16_t data_port, gdl90_udp_target_t sender,
                        const char *msg, size_t len, bool allowed, uint64_t random,
                        char *reply, size_t capacity)
{
    return pk_discovery_reply_named(state, id, NULL, now, data_port, sender,
                                    msg, len, allowed, random, reply, capacity);
}
