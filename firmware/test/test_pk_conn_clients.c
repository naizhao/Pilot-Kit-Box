/*
 * test_pk_conn_clients.c — Host unit tests for SoftAP client table & formatting
 * helpers used by Wi-Fi / BLE Connect page.
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I firmware/main \
 *      firmware/test/test_pk_conn_clients.c -o /tmp/test_pk_conn_clients \
 *      && /tmp/test_pk_conn_clients
 */
#include <stdio.h>
#include <string.h>

#include "pk_conn_clients.h"

static int g_fail;

static void chk_int(const char *what, int got, int want)
{
    if (got != want) {
        printf("FAIL %s: got %d want %d\n", what, got, want);
        g_fail++;
    }
}

static void chk_str(const char *what, const char *got, const char *want)
{
    if (!got || strcmp(got, want) != 0) {
        printf("FAIL %s: got \"%s\" want \"%s\"\n", what, got ? got : "(null)", want);
        g_fail++;
    }
}

static void test_table_lifecycle(void)
{
    pk_conn_ap_table_t t;
    pk_conn_ap_clear(&t);
    chk_int("empty count", (int)t.count, 0);

    const uint8_t m1[6] = {0xA4, 0x83, 0xE7, 0x11, 0x22, 0x33};
    const uint8_t m2[6] = {0x10, 0x20, 0x30, 0x40, 0x50, 0x60};
    const uint8_t m3[6] = {0xDE, 0xAD, 0xBE, 0xEF, 0x01, 0x02};

    /* Normal assoc -> IP -> RSSI */
    chk_int("assoc m1", pk_conn_ap_on_assoc(&t, m1, 1, 1000000LL), 0);
    chk_int("count=1", (int)t.count, 1);
    chk_int("ip m1", pk_conn_ap_on_ip(&t, m1, 0x0204A8C0u, "iPhone-Sam", 1500000LL), 0);
    chk_str("m1 hostname", t.slots[0].hostname, "iPhone-Sam");
    chk_int("m1 aid", (int)t.slots[0].aid, 1);
    chk_int("m1 rssi ok", pk_conn_ap_set_rssi(&t, m1, -48) ? 1 : 0, 1);
    chk_int("m1 rssi val", (int)t.slots[0].rssi, -48);

    /* Duplicate assoc updates AID without losing IP or timestamp */
    chk_int("reassoc m1", pk_conn_ap_on_assoc(&t, m1, 2, 5000000LL), 0);
    chk_int("still count=1", (int)t.count, 1);
    chk_int("m1 new aid", (int)t.slots[0].aid, 2);
    chk_int("m1 kept ip", (int)(t.slots[0].ipv4_be == 0x0204A8C0u), 1);

    /* IP arrives before assoc event */
    chk_int("ip-first m2", pk_conn_ap_on_ip(&t, m2, 0x0304A8C0u, "", 2000000LL), 1);
    chk_int("assoc-after-ip m2", pk_conn_ap_on_assoc(&t, m2, 3, 2100000LL), 1);
    chk_int("count=2", (int)t.count, 2);
    chk_int("m2 aid updated", (int)t.slots[1].aid, 3);

    /* Third client + remove middle (m2) preserves order m1, m3 */
    chk_int("assoc m3", pk_conn_ap_on_assoc(&t, m3, 4, 3000000LL), 2);
    chk_int("remove m2", pk_conn_ap_remove_mac(&t, m2) ? 1 : 0, 1);
    chk_int("count=2 after remove", (int)t.count, 2);
    chk_int("m1 still at 0", pk_conn_ap_find_mac(&t, m1), 0);
    chk_int("m3 shifted to 1", pk_conn_ap_find_mac(&t, m3), 1);
    chk_int("m2 absent", pk_conn_ap_find_mac(&t, m2), -1);
    chk_int("double remove false", pk_conn_ap_remove_mac(&t, m2) ? 1 : 0, 0);

    /* Fill to capacity and verify overflow rejected cleanly */
    pk_conn_ap_clear(&t);
    for (int i = 0; i < PK_CONN_AP_MAX_CLIENTS; ++i) {
        uint8_t mx[6] = {0x02, 0x00, 0x00, 0x00, 0x00, (uint8_t)i};
        chk_int("fill slot", pk_conn_ap_on_assoc(&t, mx, (uint16_t)(i + 1), 100LL), i);
    }
    uint8_t overflow[6] = {0x02, 0, 0, 0, 0, 99};
    chk_int("overflow returns -1", pk_conn_ap_on_assoc(&t, overflow, 99, 100LL), -1);
    chk_int("count stays max", (int)t.count, PK_CONN_AP_MAX_CLIENTS);
}

static void test_formatters(void)
{
    char buf[32];
    const uint8_t mac[6] = {0x0A, 0xBC, 0x12, 0x34, 0x56, 0xEF};
    pk_conn_format_mac(buf, sizeof(buf), mac);
    chk_str("mac fmt", buf, "0A:BC:12:34:56:EF");

    pk_conn_format_ipv4(buf, sizeof(buf), 0x0204A8C0u);
    chk_str("ipv4 fmt", buf, "192.168.4.2");
    pk_conn_format_ipv4(buf, sizeof(buf), 0u);
    chk_str("ipv4 zero", buf, "--");

    pk_conn_format_elapsed(buf, sizeof(buf), 9u);
    chk_str("elapsed 9s", buf, "9s");
    pk_conn_format_elapsed(buf, sizeof(buf), 125u);
    chk_str("elapsed 02:05", buf, "02:05");
    pk_conn_format_elapsed(buf, sizeof(buf), 3665u);
    chk_str("elapsed 1h01m", buf, "1h01m");
}

static void test_merge_hotspot_dedup(void)
{
    const uint32_t ip1 = 0x0204A8C0u; /* 192.168.4.2 */
    pk_conn_ap_in_t ap[2] = {
        { .mac = {0xAA, 0xBB, 0xCC, 0x01, 0x02, 0x03}, .ipv4_be = ip1,
          .rssi = -46, .rssi_valid = true, .connected_s = 120, .hostname = "iPad-Pro" },
        { .mac = {0xAA, 0xBB, 0xCC, 0x04, 0x05, 0x06}, .ipv4_be = 0u,
          .rssi = -62, .rssi_valid = true, .connected_s = 5, .hostname = "" },
    };
    pk_conn_gdl90_in_t gdl[2] = {
        { .ipv4_be = ip1, .port = 4000, .allowed = true },
        { .ipv4_be = 0u,  .port = 4000, .allowed = true }, /* zero IP ignored */
    };
    pk_conn_http_in_t http[1] = {
        { .ipv4_be = ip1, .live_audio = true, .http_recent = true, .last_seen_s = 3 },
    };

    pk_conn_net_peer_t out[PK_CONN_NET_PEER_MAX];
    size_t active = 99;
    size_t n = pk_conn_merge_wifi_peers(true, ap, 2, gdl, 2, http, 1, NULL, 0,
                                        out, PK_CONN_NET_PEER_MAX, &active);
    chk_int("ap merge total", (int)n, 2);
    chk_int("ap merge active", (int)active, 2);
    chk_int("row0 is_ap_l2", out[0].is_ap_l2 ? 1 : 0, 1);
    chk_int("row0 has_gdl90", out[0].has_gdl90 ? 1 : 0, 1);
    chk_int("row0 port", (int)out[0].gdl90_port, 4000);
    chk_int("row0 has_http", out[0].has_http ? 1 : 0, 1);
    chk_int("row0 has_audio", out[0].has_audio ? 1 : 0, 1);
    chk_int("row0 elapsed kept AP", (int)out[0].elapsed_s, 120);
    chk_str("row0 hostname", out[0].hostname, "iPad-Pro");
    chk_int("row1 pending dhcp", (int)(out[1].ipv4_be == 0u && out[1].is_ap_l2), 1);
    chk_int("row1 no gdl90", out[1].has_gdl90 ? 1 : 0, 0);
}

static void test_merge_lan_and_blocked(void)
{
    const uint32_t ip_a = 0x6401A8C0u; /* 192.168.1.100 */
    const uint32_t ip_b = 0x6501A8C0u; /* 192.168.1.101 */
    const uint32_t ip_c = 0x6601A8C0u; /* 192.168.1.102 */
    const uint32_t ip_d = 0x6701A8C0u; /* 192.168.1.103 */

    /* Stale AP list must be ignored when hotspot == false */
    pk_conn_ap_in_t stale_ap[1] = {
        { .mac = {1,2,3,4,5,6}, .ipv4_be = 0x0204A8C0u, .rssi = -50, .rssi_valid = true },
    };
    pk_conn_gdl90_in_t gdl[2] = {
        { .ipv4_be = ip_a, .port = 4000, .allowed = true },
        { .ipv4_be = ip_d, .port = 4000, .allowed = false },
    };
    pk_conn_http_in_t http[2] = {
        { .ipv4_be = ip_a, .live_audio = true,  .http_recent = true, .last_seen_s = 1 },
        { .ipv4_be = ip_b, .live_audio = false, .http_recent = true, .last_seen_s = 17 },
    };
    uint32_t deny[2] = { ip_c, ip_d };

    pk_conn_net_peer_t out[PK_CONN_NET_PEER_MAX];
    size_t active = 99;
    size_t n = pk_conn_merge_wifi_peers(false, stale_ap, 1, gdl, 2, http, 2, deny, 2,
                                        out, PK_CONN_NET_PEER_MAX, &active);
    chk_int("lan merge total", (int)n, 4);
    chk_int("lan merge active", (int)active, 2);

    /* row0 = ip_a (GDL90 + HTTP + Audio, active, elapsed merged from HTTP last_seen_s) */
    chk_int("lan row0 ip", out[0].ipv4_be == ip_a ? 1 : 0, 1);
    chk_int("lan row0 not ap", out[0].is_ap_l2 ? 1 : 0, 0);
    chk_int("lan row0 tags", (out[0].has_gdl90 && out[0].has_http && out[0].has_audio) ? 1 : 0, 1);
    chk_int("lan row0 not blocked", out[0].blocked ? 1 : 0, 0);
    chk_int("lan row0 elapsed", (int)out[0].elapsed_s, 1);

    /* row1 = ip_d (GDL90 + denied, deduplicated, blocked) */
    chk_int("lan row1 ip_d", out[1].ipv4_be == ip_d ? 1 : 0, 1);
    chk_int("lan row1 blocked", out[1].blocked ? 1 : 0, 1);

    /* row2 = ip_b (HTTP only, active, elapsed=17) */
    chk_int("lan row2 ip_b", out[2].ipv4_be == ip_b ? 1 : 0, 1);
    chk_int("lan row2 http only", (out[2].has_http && !out[2].has_gdl90 && !out[2].has_audio) ? 1 : 0, 1);
    chk_int("lan row2 elapsed", (int)out[2].elapsed_s, 17);

    /* row3 = ip_c (deny-only entry stays visible for 1-tap restore) */
    chk_int("lan row3 ip_c", out[3].ipv4_be == ip_c ? 1 : 0, 1);
    chk_int("lan row3 blocked", out[3].blocked ? 1 : 0, 1);

    /* Capacity bound & zero-cap safety */
    size_t cap2_active = 0;
    size_t n2 = pk_conn_merge_wifi_peers(false, NULL, 0, gdl, 2, http, 2, deny, 2,
                                         out, 2, &cap2_active);
    chk_int("cap2 total", (int)n2, 2);
    chk_int("cap2 active", (int)cap2_active, 1);
    size_t n0 = pk_conn_merge_wifi_peers(false, NULL, 0, gdl, 2, http, 2, deny, 2,
                                         NULL, 0, &cap2_active);
    chk_int("null out", (int)n0, 0);
    chk_int("null active", (int)cap2_active, 0);
}

int main(void)
{
    test_table_lifecycle();
    test_formatters();
    test_merge_hotspot_dedup();
    test_merge_lan_and_blocked();
    printf("%s (%d fail)\n", g_fail ? "FAILED" : "PASSED", g_fail);
    return g_fail ? 1 : 0;
}
