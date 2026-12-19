/*
 * pk_conn_clients.h — Pure connection client table & formatting helpers
 * shared by Wi-Fi SoftAP client tracking (wifi_sta.c) and Connect UI (pk_shell.c).
 * Zero OS dependencies; host-tested in firmware/test/test_pk_conn_clients.c.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PK_CONN_AP_MAX_CLIENTS 8
#define PK_CONN_HOSTNAME_MAX   32

typedef struct {
    uint8_t  mac[6];
    uint32_t ipv4_be;
    uint16_t aid;
    int8_t   rssi;
    bool     rssi_valid;
    int64_t  connected_at_us;
    char     hostname[PK_CONN_HOSTNAME_MAX];
} pk_conn_ap_slot_t;

typedef struct {
    pk_conn_ap_slot_t slots[PK_CONN_AP_MAX_CLIENTS];
    size_t            count;
} pk_conn_ap_table_t;

static inline int pk_conn_ap_find_mac(const pk_conn_ap_table_t *tbl,
                                      const uint8_t mac[6])
{
    if (!tbl || !mac) return -1;
    for (size_t i = 0; i < tbl->count && i < PK_CONN_AP_MAX_CLIENTS; ++i) {
        if (memcmp(tbl->slots[i].mac, mac, 6) == 0) return (int)i;
    }
    return -1;
}

/* Insert or update an associated SoftAP station. Returns slot index or -1 if full. */
static inline int pk_conn_ap_on_assoc(pk_conn_ap_table_t *tbl,
                                      const uint8_t mac[6],
                                      uint16_t aid, int64_t now_us)
{
    if (!tbl || !mac) return -1;
    int idx = pk_conn_ap_find_mac(tbl, mac);
    if (idx >= 0) {
        tbl->slots[idx].aid = aid;
        if (tbl->slots[idx].connected_at_us == 0) {
            tbl->slots[idx].connected_at_us = now_us;
        }
        return idx;
    }
    if (tbl->count >= PK_CONN_AP_MAX_CLIENTS) return -1;
    idx = (int)tbl->count++;
    memset(&tbl->slots[idx], 0, sizeof(tbl->slots[idx]));
    memcpy(tbl->slots[idx].mac, mac, 6);
    tbl->slots[idx].aid = aid;
    tbl->slots[idx].connected_at_us = now_us;
    return idx;
}

/* Attach DHCP-assigned IPv4 (and optional hostname) to a client by MAC.
 * Inserts the slot if IP event arrived before assoc event. */
static inline int pk_conn_ap_on_ip(pk_conn_ap_table_t *tbl,
                                   const uint8_t mac[6],
                                   uint32_t ipv4_be,
                                   const char *hostname,
                                   int64_t now_us)
{
    if (!tbl || !mac) return -1;
    int idx = pk_conn_ap_find_mac(tbl, mac);
    if (idx < 0) {
        idx = pk_conn_ap_on_assoc(tbl, mac, 0, now_us);
        if (idx < 0) return -1;
    }
    tbl->slots[idx].ipv4_be = ipv4_be;
    if (hostname && hostname[0]) {
        size_t n = 0;
        while (n + 1 < sizeof(tbl->slots[idx].hostname) && hostname[n] != '\0') {
            tbl->slots[idx].hostname[n] = hostname[n];
            n++;
        }
        tbl->slots[idx].hostname[n] = '\0';
    }
    return idx;
}

/* Update RSSI for an existing slot by MAC. */
static inline bool pk_conn_ap_set_rssi(pk_conn_ap_table_t *tbl,
                                       const uint8_t mac[6], int8_t rssi)
{
    int idx = pk_conn_ap_find_mac(tbl, mac);
    if (idx < 0) return false;
    tbl->slots[idx].rssi = rssi;
    tbl->slots[idx].rssi_valid = true;
    return true;
}

/* Remove a disconnected client by MAC, preserving order of remaining clients. */
static inline bool pk_conn_ap_remove_mac(pk_conn_ap_table_t *tbl,
                                         const uint8_t mac[6])
{
    int idx = pk_conn_ap_find_mac(tbl, mac);
    if (idx < 0) return false;
    for (size_t i = (size_t)idx + 1; i < tbl->count; ++i) {
        tbl->slots[i - 1] = tbl->slots[i];
    }
    tbl->count--;
    memset(&tbl->slots[tbl->count], 0, sizeof(tbl->slots[0]));
    return true;
}

static inline void pk_conn_ap_clear(pk_conn_ap_table_t *tbl)
{
    if (!tbl) return;
    memset(tbl, 0, sizeof(*tbl));
}

/* Format MAC as "AA:BB:CC:DD:EE:FF". */
static inline void pk_conn_format_mac(char *out, size_t cap, const uint8_t mac[6])
{
    if (!out || cap == 0) return;
    if (!mac) { out[0] = '\0'; return; }
    snprintf(out, cap, "%02X:%02X:%02X:%02X:%02X:%02X",
             (unsigned)mac[0], (unsigned)mac[1], (unsigned)mac[2],
             (unsigned)mac[3], (unsigned)mac[4], (unsigned)mac[5]);
}

/* Format IPv4 (network byte order / lwIP esp_ip4_addr_t.addr on little-endian). */
static inline void pk_conn_format_ipv4(char *out, size_t cap, uint32_t ipv4_be)
{
    if (!out || cap == 0) return;
    if (ipv4_be == 0) {
        snprintf(out, cap, "--");
        return;
    }
    snprintf(out, cap, "%u.%u.%u.%u",
             (unsigned)(ipv4_be & 0xFFu),
             (unsigned)((ipv4_be >> 8) & 0xFFu),
             (unsigned)((ipv4_be >> 16) & 0xFFu),
             (unsigned)((ipv4_be >> 24) & 0xFFu));
}

/* Format compact elapsed connection duration: "42s", "05:18", "1h22m". */
static inline void pk_conn_format_elapsed(char *out, size_t cap, uint32_t sec)
{
    if (!out || cap == 0) return;
    if (sec < 60u) {
        snprintf(out, cap, "%lus", (unsigned long)sec);
    } else if (sec < 3600u) {
        snprintf(out, cap, "%02lu:%02lu",
                 (unsigned long)(sec / 60u), (unsigned long)(sec % 60u));
    } else {
        snprintf(out, cap, "%luh%02lum",
                 (unsigned long)(sec / 3600u), (unsigned long)((sec % 3600u) / 60u));
    }
}

/* ── Unified Wi-Fi Peer Aggregator (AP L2 + GDL90 UDP + HTTP/Audio + Deny rules) ── */
#define PK_CONN_NET_PEER_MAX 12

typedef struct {
    uint32_t ipv4_be;          /* 0 if AP station hasn't received DHCP IP yet */
    uint8_t  mac[6];
    bool     has_mac;          /* true for SoftAP L2 associated stations */
    int8_t   rssi;
    bool     rssi_valid;
    uint32_t elapsed_s;        /* connected_s (AP) or last_seen_s (LAN) */
    uint16_t gdl90_port;       /* non-zero if GDL90 endpoint */
    bool     is_ap_l2;         /* associated to SoftAP */
    bool     has_gdl90;        /* active or configured GDL90 UDP peer */
    bool     has_http;         /* recent HTTP API / recordings client */
    bool     has_audio;        /* live Wi-Fi radio audio stream */
    bool     blocked;          /* denied by GDL90/HTTP IP policy */
    char     hostname[PK_CONN_HOSTNAME_MAX];
} pk_conn_net_peer_t;

typedef struct {
    uint32_t ipv4_be;
    uint16_t port;
    bool     allowed;
} pk_conn_gdl90_in_t;

typedef struct {
    uint32_t ipv4_be;
    bool     live_audio;
    bool     http_recent;
    uint32_t last_seen_s;
} pk_conn_http_in_t;

typedef struct {
    uint8_t  mac[6];
    uint32_t ipv4_be;
    int8_t   rssi;
    bool     rssi_valid;
    uint32_t connected_s;
    char     hostname[PK_CONN_HOSTNAME_MAX];
} pk_conn_ap_in_t;

/* Merge AP L2 stations (if hotspot), GDL90 endpoints, HTTP/audio peers, and
 * blocked IP rules into a deduplicated list. Returns number of entries written.
 * `*out_active_cnt` counts non-blocked live peers (shown in tab badges). */
static inline size_t pk_conn_merge_wifi_peers(
    bool hotspot,
    const pk_conn_ap_in_t *ap_list, size_t n_ap,
    const pk_conn_gdl90_in_t *gdl_list, size_t n_gdl,
    const pk_conn_http_in_t *http_list, size_t n_http,
    const uint32_t *deny_ips, size_t n_deny,
    pk_conn_net_peer_t *out, size_t cap,
    size_t *out_active_cnt)
{
    size_t count = 0;
    if (!out || cap == 0) {
        if (out_active_cnt) *out_active_cnt = 0;
        return 0;
    }
    if (cap > PK_CONN_NET_PEER_MAX) cap = PK_CONN_NET_PEER_MAX;

    /* 1. Seed with SoftAP L2 clients when in hotspot mode */
    if (hotspot && ap_list) {
        for (size_t i = 0; i < n_ap && count < cap; ++i) {
            pk_conn_net_peer_t *p = &out[count++];
            memset(p, 0, sizeof(*p));
            p->ipv4_be    = ap_list[i].ipv4_be;
            memcpy(p->mac, ap_list[i].mac, 6);
            p->has_mac    = true;
            p->is_ap_l2   = true;
            p->rssi       = ap_list[i].rssi;
            p->rssi_valid = ap_list[i].rssi_valid;
            p->elapsed_s  = ap_list[i].connected_s;
            memcpy(p->hostname, ap_list[i].hostname, sizeof(p->hostname));
        }
    }

    /* 2. Merge GDL90 UDP endpoints (auto-discovered + manual targets) */
    if (gdl_list) {
        for (size_t i = 0; i < n_gdl; ++i) {
            const uint32_t ip = gdl_list[i].ipv4_be;
            if (ip == 0) continue;
            size_t idx = count;
            for (size_t j = 0; j < count; ++j) {
                if (out[j].ipv4_be == ip) { idx = j; break; }
            }
            if (idx == count) {
                if (count >= cap) continue;
                idx = count++;
                memset(&out[idx], 0, sizeof(out[idx]));
                out[idx].ipv4_be = ip;
            }
            out[idx].has_gdl90  = true;
            out[idx].gdl90_port = gdl_list[i].port;
            if (!gdl_list[i].allowed) out[idx].blocked = true;
        }
    }

    /* 3. Merge HTTP / Live Radio audio clients */
    if (http_list) {
        for (size_t i = 0; i < n_http; ++i) {
            const uint32_t ip = http_list[i].ipv4_be;
            if (ip == 0) continue;
            size_t idx = count;
            for (size_t j = 0; j < count; ++j) {
                if (out[j].ipv4_be == ip) { idx = j; break; }
            }
            if (idx == count) {
                if (count >= cap) continue;
                idx = count++;
                memset(&out[idx], 0, sizeof(out[idx]));
                out[idx].ipv4_be   = ip;
                out[idx].elapsed_s = http_list[i].last_seen_s;
            } else if (!out[idx].is_ap_l2 && out[idx].elapsed_s == 0) {
                out[idx].elapsed_s = http_list[i].last_seen_s;
            }
            if (http_list[i].http_recent) out[idx].has_http  = true;
            if (http_list[i].live_audio)  out[idx].has_audio = true;
        }
    }

    /* 4. Merge denied/blocked IPs so kicked LAN terminals stay visible & restorable */
    if (deny_ips) {
        for (size_t i = 0; i < n_deny; ++i) {
            const uint32_t ip = deny_ips[i];
            if (ip == 0) continue;
            size_t idx = count;
            for (size_t j = 0; j < count; ++j) {
                if (out[j].ipv4_be == ip) { idx = j; break; }
            }
            if (idx == count) {
                if (count >= cap) continue;
                idx = count++;
                memset(&out[idx], 0, sizeof(out[idx]));
                out[idx].ipv4_be = ip;
            }
            out[idx].blocked = true;
        }
    }

    size_t active = 0;
    for (size_t i = 0; i < count; ++i) {
        if (!out[i].blocked) active++;
    }
    if (out_active_cnt) *out_active_cnt = active;
    return count;
}

#ifdef __cplusplus
}
#endif
