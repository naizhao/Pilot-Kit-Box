/*
 * test_ble_fpl_rx.c — Host unit tests for BLE GATT 0x000B flight-plan transfer
 * state machine and 32 B status Read/Notify codec (Spec §5.4).
 *
 * Build & run from repo root:
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I firmware/main \
 *      firmware/test/test_ble_fpl_rx.c firmware/main/ble_fpl_rx.c \
 *      firmware/main/pk_fpl_store.c firmware/main/pk_fpl_nav.c \
 *      firmware/main/geo.c firmware/main/mag_var.c \
 *      -lm -o /tmp/test_ble_fpl_rx && /tmp/test_ble_fpl_rx
 */
#include <stdio.h>
#include <string.h>

#include "ble_fpl_rx.h"

static int g_fail;

static void chk(const char *what, bool ok)
{
    if (!ok) {
        printf("FAIL: %s\n", what);
        g_fail++;
    }
}

static void put_u16(uint8_t *b, size_t o, uint16_t v)
{
    b[o] = (uint8_t)(v & 0xFFu);
    b[o + 1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void put_u32(uint8_t *b, size_t o, uint32_t v)
{
    b[o]     = (uint8_t)(v & 0xFFu);
    b[o + 1] = (uint8_t)((v >> 8) & 0xFFu);
    b[o + 2] = (uint8_t)((v >> 16) & 0xFFu);
    b[o + 3] = (uint8_t)((v >> 24) & 0xFFu);
}

static size_t build_sample_wire(uint32_t rev, uint16_t legs, uint8_t *wire, size_t cap, uint32_t *out_crc)
{
    static pk_fpl_plan_t p;
    memset(&p, 0, sizeof(p));
    p.flags = PK_FPL_FLAG_IS_IFR;
    p.plan_uuid[0] = 0xAA; p.plan_uuid[15] = (uint8_t)rev;
    p.revision = rev;
    snprintf(p.dep_icao, sizeof(p.dep_icao), "ZGGG");
    snprintf(p.dest_icao, sizeof(p.dest_icao), "ZBAA");
    p.leg_count = legs;
    p.initial_active_leg = legs > 1 ? 1 : 0;
    for (uint16_t i = 0; i < legs; ++i) {
        p.legs[i].lat_e7 = 230000000 + (int32_t)i * 300000;
        p.legs[i].lon_e7 = 1130000000 + (int32_t)i * 60000;
        snprintf(p.legs[i].ident, sizeof(p.legs[i].ident), "W%03u", (unsigned)i);
        snprintf(p.legs[i].via, sizeof(p.legs[i].via), "A461");
        p.legs[i].leg_phase = PK_FPL_PHASE_ENR;
        p.legs[i].alt1_100ft = PK_FPL_ALT_NONE;
        p.legs[i].alt2_100ft = PK_FPL_ALT_NONE;
        p.legs[i].dtk_d10 = PK_FPL_DTK_NONE;
    }
    size_t n = 0;
    chk("encode sample wire", pk_fpl_encode(&p, wire, cap, &n, out_crc) == PK_FPL_RES_OK);
    return n;
}

static void send_full_transfer(pk_ble_fpl_rx_t *rx, const uint8_t *wire, size_t len,
                               uint32_t crc, uint32_t rev, size_t mtu, bool defer)
{
    uint8_t seq = 1;
    uint8_t begin[13] = { PK_BLE_FPL_PROTO_VERSION, PK_BLE_FPL_CMD_BEGIN, seq++ };
    put_u16(begin, 3, (uint16_t)len);
    put_u32(begin, 5, crc);
    put_u32(begin, 9, rev);
    chk("BEGIN ok", pk_ble_fpl_rx_handle_write(rx, begin, sizeof(begin), defer, false, 0, 0) == PK_FPL_RES_OK);
    chk("rx_in_progress true", rx->rx_in_progress && rx->rx_next_offset == 0);

    /* ATT payload = mtu - 3; chunk header = 5 bytes */
    const size_t max_chunk = (mtu > 8) ? (mtu - 3u - 5u) : 15u;
    uint8_t pkt[256];
    for (size_t off = 0; off < len; off += max_chunk) {
        size_t n = (len - off > max_chunk) ? max_chunk : (len - off);
        pkt[0] = PK_BLE_FPL_PROTO_VERSION;
        pkt[1] = PK_BLE_FPL_CMD_CHUNK;
        pkt[2] = seq++;
        put_u16(pkt, 3, (uint16_t)off);
        memcpy(pkt + 5, wire + off, n);
        chk("CHUNK ok", pk_ble_fpl_rx_handle_write(rx, pkt, 5u + n, defer, false, 0, 0) == PK_FPL_RES_OK);
        chk("rx_next_offset advances", rx->rx_next_offset == off + n);
    }

    uint8_t commit[7] = { PK_BLE_FPL_PROTO_VERSION, PK_BLE_FPL_CMD_COMMIT, seq++ };
    put_u32(commit, 3, crc);
    chk("COMMIT ok", pk_ble_fpl_rx_handle_write(rx, commit, sizeof(commit), defer, false, 0, 0) == PK_FPL_RES_OK);
    if (defer) {
        chk("deferred commit executes", pk_ble_fpl_rx_poll_pending(rx));
        chk("deferred commit result OK", rx->last_result == PK_FPL_RES_OK);
    }
}

static void test_mtu247_transfer_and_error_recovery(void)
{
    static pk_ble_fpl_rx_t rx;
    static uint8_t wire1[PK_FPL_MAX_WIRE_LEN];
    static uint8_t wire2[PK_FPL_MAX_WIRE_LEN];

    pk_fpl_store_reset_for_test();
    pk_fpl_store_init("");
    pk_fpl_nav_reset();
    pk_ble_fpl_rx_init(&rx);

    /* 1. Full 55-leg transfer over MTU 247 (2264 bytes -> 10 chunks) with defer_sd_io=true */
    uint32_t crc1 = 0;
    size_t len1 = build_sample_wire(1, 55, wire1, sizeof(wire1), &crc1);
    send_full_transfer(&rx, wire1, len1, crc1, 1, 247, true);

    pk_fpl_summary_t sum;
    pk_fpl_store_get_summary(&sum);
    chk("plan rev1 activated (55 legs)", sum.has_plan && sum.revision == 1 && sum.leg_count == 55 && sum.plan_crc32 == crc1);

    /* 2. Oversized BEGIN (> PK_FPL_MAX_WIRE_LEN) rejected with TOO_LARGE; active plan untouched */
    uint8_t bad_begin[13] = { PK_BLE_FPL_PROTO_VERSION, PK_BLE_FPL_CMD_BEGIN, 20 };
    put_u16(bad_begin, 3, (uint16_t)(PK_FPL_MAX_WIRE_LEN + 1u));
    put_u32(bad_begin, 5, 0x12345678u);
    put_u32(bad_begin, 9, 2);
    chk("oversize BEGIN -> TOO_LARGE",
        pk_ble_fpl_rx_handle_write(&rx, bad_begin, sizeof(bad_begin), false, false, 0, 0) == PK_FPL_RES_TOO_LARGE);
    pk_fpl_store_get_summary(&sum);
    chk("active plan untouched after TOO_LARGE", sum.has_plan && sum.revision == 1);

    /* 3. Out-of-order chunk rejected, then bad CRC commit rejected -> active plan untouched */
    uint32_t crc2 = 0;
    size_t len2 = build_sample_wire(2, 5, wire2, sizeof(wire2), &crc2);
    uint8_t b2[13] = { PK_BLE_FPL_PROTO_VERSION, PK_BLE_FPL_CMD_BEGIN, 30 };
    put_u16(b2, 3, (uint16_t)len2);
    put_u32(b2, 5, crc2);
    put_u32(b2, 9, 2);
    chk("BEGIN rev2 ok", pk_ble_fpl_rx_handle_write(&rx, b2, sizeof(b2), false, false, 0, 0) == PK_FPL_RES_OK);

    /* Out-of-order jump to offset 100 -> rejected */
    uint8_t ooo[15] = { PK_BLE_FPL_PROTO_VERSION, PK_BLE_FPL_CMD_CHUNK, 31 };
    put_u16(ooo, 3, 100);
    chk("out-of-order chunk rejected",
        pk_ble_fpl_rx_handle_write(&rx, ooo, sizeof(ooo), false, false, 0, 0) == PK_FPL_RES_INVALID_ARG);

    /* Send all bytes with 1 bit flipped -> COMMIT returns CRC_MISMATCH */
    wire2[PK_FPL_HEADER_SIZE + 3] ^= 0x80;
    uint8_t pkt[256];
    for (size_t off = 0; off < len2; off += 200) {
        size_t n = (len2 - off > 200) ? 200 : (len2 - off);
        pkt[0] = PK_BLE_FPL_PROTO_VERSION;
        pkt[1] = PK_BLE_FPL_CMD_CHUNK;
        pkt[2] = 32;
        put_u16(pkt, 3, (uint16_t)off);
        memcpy(pkt + 5, wire2 + off, n);
        chk("corrupt chunk accepted into staging",
            pk_ble_fpl_rx_handle_write(&rx, pkt, 5 + n, false, false, 0, 0) == PK_FPL_RES_OK);
    }
    uint8_t cm2[7] = { PK_BLE_FPL_PROTO_VERSION, PK_BLE_FPL_CMD_COMMIT, 33 };
    put_u32(cm2, 3, crc2);
    chk("COMMIT corrupt -> CRC_MISMATCH",
        pk_ble_fpl_rx_handle_write(&rx, cm2, sizeof(cm2), false, false, 0, 0) == PK_FPL_RES_CRC_MISMATCH);
    chk("rx session cleaned after CRC error", !rx.rx_in_progress);
    pk_fpl_store_get_summary(&sum);
    chk("rev1 still active after CRC failure", sum.has_plan && sum.revision == 1 && sum.leg_count == 55);

    /* 4. Disconnect mid-transfer cleans staging, keeps rev1 active */
    chk("BEGIN rev3", pk_ble_fpl_rx_handle_write(&rx, b2, sizeof(b2), false, false, 0, 0) == PK_FPL_RES_OK);
    chk("rx active before disconnect", rx.rx_in_progress);
    pk_ble_fpl_rx_on_disconnect(&rx);
    chk("rx cleared after disconnect", !rx.rx_in_progress && rx.rx_next_offset == 0);
    pk_fpl_store_get_summary(&sum);
    chk("rev1 still active after disconnect", sum.has_plan && sum.revision == 1);

    /* 5. SET_LEG / DIRECT_TO / 32B Status Notify roundtrip / CLEAR */
    uint8_t setleg[5] = { PK_BLE_FPL_PROTO_VERSION, PK_BLE_FPL_CMD_SET_LEG, 40 };
    put_u16(setleg, 3, 12);
    chk("SET_LEG 12 ok", pk_ble_fpl_rx_handle_write(&rx, setleg, sizeof(setleg), false, false, 0, 0) == PK_FPL_RES_OK);
    pk_fpl_store_get_summary(&sum);
    chk("active_leg_idx == 12", sum.active_leg_idx == 12);

    uint8_t dct[19] = { PK_BLE_FPL_PROTO_VERSION, PK_BLE_FPL_CMD_DIRECT_TO, 41 };
    put_u32(dct, 3, (uint32_t)399000000);
    put_u32(dct, 7, (uint32_t)1165000000);
    memcpy(dct + 11, "VYK\0\0\0\0\0", 8);
    chk("DIRECT_TO VYK ok", pk_ble_fpl_rx_handle_write(&rx, dct, sizeof(dct), false, true, 39.0, 116.0) == PK_FPL_RES_OK);

    pk_fpl_nav_input_t nin = { .pos_valid = true, .lat_deg = 39.0, .lon_deg = 116.0, .gs_valid = true, .gs_kt = 150.0f };
    pk_fpl_nav_t nav;
    pk_fpl_nav_step(&nin, &nav);
    pk_fpl_store_get_summary(&sum);

    pk_ble_fpl_status_t st, back;
    uint8_t wire32[PK_BLE_FPL_STATUS_WIRE_LEN];
    pk_ble_fpl_status_build(&rx, &sum, &nav, &st);
    pk_ble_fpl_status_encode(&st, wire32);
    chk("status wire decode ok", pk_ble_fpl_status_decode(wire32, &back));
    chk("status flags HAS_PLAN|DIRECT_TO|NAV_VALID|AUTO_SEQ",
        (back.flags & (PK_BLE_FPL_FLAG_HAS_PLAN | PK_BLE_FPL_FLAG_DIRECT_TO |
                       PK_BLE_FPL_FLAG_NAV_VALID | PK_BLE_FPL_FLAG_AUTO_SEQ)) ==
                      (PK_BLE_FPL_FLAG_HAS_PLAN | PK_BLE_FPL_FLAG_DIRECT_TO |
                       PK_BLE_FPL_FLAG_NAV_VALID | PK_BLE_FPL_FLAG_AUTO_SEQ));
    chk("status last_cmd/seq/res",
        back.last_cmd == PK_BLE_FPL_CMD_DIRECT_TO && back.last_seq == 41 && back.last_result == PK_FPL_RES_OK);
    chk("status rev & crc & leg",
        back.revision == 1 && back.plan_crc32 == crc1 && back.leg_count == 55 && back.active_leg_idx == 12);
    chk("status nav values valid",
        back.dtk_d10 != PK_FPL_DTK_NONE && back.dis_nm_x10 != PK_FPL_DIS_NONE && back.ete_sec != PK_FPL_ETE_NONE);

    /* CLEAR */
    uint8_t clr[3] = { PK_BLE_FPL_PROTO_VERSION, PK_BLE_FPL_CMD_CLEAR, 42 };
    chk("CLEAR ok", pk_ble_fpl_rx_handle_write(&rx, clr, sizeof(clr), false, false, 0, 0) == PK_FPL_RES_OK);
    pk_fpl_store_get_summary(&sum);
    chk("plan cleared", !sum.has_plan && !sum.direct_to.active);
}

int main(void)
{
    test_mtu247_transfer_and_error_recovery();
    if (g_fail == 0) {
        printf("PASS: test_ble_fpl_rx (all assertions passed)\n");
        return 0;
    }
    printf("FAILED: %d assertions failed\n", g_fail);
    return 1;
}
