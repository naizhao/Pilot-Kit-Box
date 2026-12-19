/*
 * test_pk_fpl.c — Host unit tests for pk_fpl_store (PKFPL1 codec + atomic
 * persistence) and pk_fpl_nav (DTK/BRG/XTK/DIS/ETE/auto-sequence/Direct-To).
 *
 * Build & run from repo root:
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I firmware/main \
 *      firmware/test/test_pk_fpl.c firmware/main/pk_fpl_store.c \
 *      firmware/main/pk_fpl_nav.c firmware/main/geo.c firmware/main/mag_var.c \
 *      -lm -o /tmp/test_pk_fpl && /tmp/test_pk_fpl
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "pk_fpl_nav.h"
#include "pk_fpl_store.h"

static int g_fail;

static void chk(const char *what, bool ok)
{
    if (!ok) {
        printf("FAIL: %s\n", what);
        g_fail++;
    }
}

/* 构建 55 腿 ZGGG -> ZBAA 计划，覆盖 DEP / SID / ENR / STAR / IAP / DEST */
static void make_zggg_zbaa_55_plan(pk_fpl_plan_t *p, uint32_t rev)
{
    memset(p, 0, sizeof(*p));
    p->flags = PK_FPL_FLAG_IS_IFR;
    const uint8_t uuid[16] = {
        0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x47, 0x88,
        0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff, 0x01
    };
    memcpy(p->plan_uuid, uuid, 16);
    p->revision           = rev;
    snprintf(p->dep_icao, sizeof(p->dep_icao), "ZGGG");
    snprintf(p->dest_icao, sizeof(p->dest_icao), "ZBAA");
    snprintf(p->dep_rwy, sizeof(p->dep_rwy), "02R");
    snprintf(p->arr_rwy, sizeof(p->arr_rwy), "36R");
    p->cruise_alt_100ft   = 311;
    p->cruise_tas_kt      = 450;
    p->leg_count          = 55;
    p->initial_active_leg = 1;

    const double lat0 = 23.3924000, lon0 = 113.2988000; /* ZGGG */
    const double lat1 = 40.0799000, lon1 = 116.6031000; /* ZBAA */
    for (uint16_t i = 0; i < 55; ++i) {
        pk_fpl_leg_t *l = &p->legs[i];
        double t = (double)i / 54.0;
        l->lat_e7 = (int32_t)llround((lat0 + (lat1 - lat0) * t) * 1e7);
        l->lon_e7 = (int32_t)llround((lon0 + (lon1 - lon0) * t) * 1e7);
        if (i == 0) {
            snprintf(l->ident, sizeof(l->ident), "ZGGG");
            snprintf(l->via, sizeof(l->via), "DEP");
            l->leg_phase = PK_FPL_PHASE_DEP;
            l->alt_desc  = PK_FPL_ALT_DESC_NONE;
            l->alt1_100ft = PK_FPL_ALT_NONE;
            l->alt2_100ft = PK_FPL_ALT_NONE;
        } else if (i <= 5) {
            snprintf(l->ident, sizeof(l->ident), "SID%02u", (unsigned)i);
            snprintf(l->via, sizeof(l->via), "MIKIP9");
            l->leg_phase = PK_FPL_PHASE_SID;
            l->alt_desc  = PK_FPL_ALT_DESC_AT_OR_ABOVE;
            l->alt1_100ft = (int16_t)(20 * i);
            l->alt2_100ft = PK_FPL_ALT_NONE;
            l->spd_limit_kt_div2 = 125; /* 250 kt */
        } else if (i <= 44) {
            snprintf(l->ident, sizeof(l->ident), "ENR%02u", (unsigned)i);
            snprintf(l->via, sizeof(l->via), "A461");
            l->leg_phase = PK_FPL_PHASE_ENR;
            l->alt_desc  = PK_FPL_ALT_DESC_NONE;
            l->alt1_100ft = PK_FPL_ALT_NONE;
            l->alt2_100ft = PK_FPL_ALT_NONE;
        } else if (i <= 50) {
            snprintf(l->ident, sizeof(l->ident), "STR%02u", (unsigned)i);
            snprintf(l->via, sizeof(l->via), "OSUB7X");
            l->leg_phase = PK_FPL_PHASE_STAR;
            l->alt_desc  = PK_FPL_ALT_DESC_BETWEEN;
            l->alt1_100ft = 100;
            l->alt2_100ft = 180;
            l->spd_limit_kt_div2 = 110; /* 220 kt */
        } else if (i <= 53) {
            snprintf(l->ident, sizeof(l->ident), "IAP%02u", (unsigned)i);
            snprintf(l->via, sizeof(l->via), "RWY36R");
            l->leg_phase = PK_FPL_PHASE_IAP;
            l->alt_desc  = PK_FPL_ALT_DESC_AT;
            l->alt1_100ft = 30;
            l->alt2_100ft = PK_FPL_ALT_NONE;
            if (i == 53) l->flags |= PK_FPL_LEG_FLAG_FLY_OVER;
        } else {
            snprintf(l->ident, sizeof(l->ident), "ZBAA");
            snprintf(l->via, sizeof(l->via), "DEST");
            l->leg_phase = PK_FPL_PHASE_DEST;
            l->alt_desc  = PK_FPL_ALT_DESC_NONE;
            l->alt1_100ft = PK_FPL_ALT_NONE;
            l->alt2_100ft = PK_FPL_ALT_NONE;
        }
        l->dtk_d10     = PK_FPL_DTK_NONE;
        l->dist_nm_x10 = (i == 0) ? 0u : 195u; /* 19.5 NM */
        l->ete_min     = (i == 0) ? 0u : 3u;
    }
}

static void test_codec_55_legs_and_corrupt(void)
{
    static pk_fpl_plan_t in_plan, out_plan;
    static uint8_t wire[PK_FPL_MAX_WIRE_LEN];

    make_zggg_zbaa_55_plan(&in_plan, 7);
    size_t wire_len = 0;
    uint32_t plan_crc = 0;
    chk("encode 55 legs ok",
        pk_fpl_encode(&in_plan, wire, sizeof(wire), &wire_len, &plan_crc) == PK_FPL_RES_OK);
    chk("55 legs wire len == 2264", wire_len == 64u + 55u * 40u);
    chk("magic PKFPL1", memcmp(wire, "PKFPL1", 6) == 0);
    chk("version == 1", wire[6] == 1);

    chk("decode 55 legs ok", pk_fpl_decode(wire, wire_len, &out_plan) == PK_FPL_RES_OK);
    chk("decode plan_crc32 match", out_plan.plan_crc32 == plan_crc);
    chk("decode revision == 7", out_plan.revision == 7);
    chk("decode dep/dest", strcmp(out_plan.dep_icao, "ZGGG") == 0 && strcmp(out_plan.dest_icao, "ZBAA") == 0);
    chk("decode rwys", strcmp(out_plan.dep_rwy, "02R") == 0 && strcmp(out_plan.arr_rwy, "36R") == 0);
    chk("decode cruise", out_plan.cruise_alt_100ft == 311 && out_plan.cruise_tas_kt == 450);
    chk("decode leg_count == 55", out_plan.leg_count == 55 && out_plan.initial_active_leg == 1);
    chk("decode leg[53] fly_over",
        (out_plan.legs[53].flags & PK_FPL_LEG_FLAG_FLY_OVER) != 0 &&
        out_plan.legs[53].leg_phase == PK_FPL_PHASE_IAP &&
        strcmp(out_plan.legs[53].via, "RWY36R") == 0);
    chk("decode leg[50] BETWEEN alt",
        out_plan.legs[50].alt_desc == PK_FPL_ALT_DESC_BETWEEN &&
        out_plan.legs[50].alt1_100ft == 100 && out_plan.legs[50].alt2_100ft == 180);

    /* Corrupt a payload byte -> CRC mismatch */
    wire[PK_FPL_HEADER_SIZE + 10] ^= 0x01;
    chk("corrupt payload rejected with CRC_MISMATCH",
        pk_fpl_decode(wire, wire_len, &out_plan) == PK_FPL_RES_CRC_MISMATCH);
    wire[PK_FPL_HEADER_SIZE + 10] ^= 0x01;

    /* Bad magic */
    wire[0] = 'X';
    chk("bad magic rejected", pk_fpl_decode(wire, wire_len, &out_plan) == PK_FPL_RES_INVALID_ARG);
    wire[0] = 'P';

    /* Truncated length */
    chk("truncated rejected", pk_fpl_decode(wire, wire_len - 1, &out_plan) == PK_FPL_RES_INVALID_ARG);

    /* UUID roundtrip */
    char ustr[37];
    uint8_t uback[16];
    pk_fpl_uuid_to_str(in_plan.plan_uuid, ustr);
    chk("uuid str format", strcmp(ustr, "11223344-5566-4788-99aa-bbccddeeff01") == 0);
    chk("uuid parse ok", pk_fpl_uuid_from_str(ustr, uback) && memcmp(uback, in_plan.plan_uuid, 16) == 0);
    chk("uuid bad rejected", !pk_fpl_uuid_from_str("not-a-uuid", uback));
}

static void test_persistence_idempotency_and_rollback(void)
{
    char tmpl[] = "/tmp/pk_fpl_test_XXXXXX";
    char *dir = mkdtemp(tmpl);
    chk("mkdtemp ok", dir != NULL);
    if (!dir) return;

    pk_fpl_store_reset_for_test();
    pk_fpl_store_init(dir);

    pk_fpl_summary_t sum;
    pk_fpl_store_get_summary(&sum);
    chk("initially empty", !sum.has_plan);

    static pk_fpl_plan_t plan;
    static uint8_t wire[PK_FPL_MAX_WIRE_LEN];
    make_zggg_zbaa_55_plan(&plan, 1);
    size_t wlen = 0;
    uint32_t wcrc = 0;
    chk("encode ok", pk_fpl_encode(&plan, wire, sizeof(wire), &wlen, &wcrc) == PK_FPL_RES_OK);

    bool idem = false;
    chk("apply wire rev1 ok", pk_fpl_store_apply_wire(wire, wlen, &idem) == PK_FPL_RES_OK && !idem);

    /* Advance leg then re-send same UUID + same rev -> must be idempotent & keep leg! */
    chk("set active leg 5", pk_fpl_store_set_active_leg(5) == PK_FPL_RES_OK);
    chk("apply same wire idempotent", pk_fpl_store_apply_wire(wire, wlen, &idem) == PK_FPL_RES_OK && idem);
    pk_fpl_store_get_summary(&sum);
    chk("idempotent keeps active_leg=5", sum.has_plan && sum.active_leg_idx == 5);

    /* Corrupt wire must NOT overwrite existing active plan */
    wire[PK_FPL_HEADER_SIZE + 5] ^= 0xFF;
    chk("corrupt apply rejected", pk_fpl_store_apply_wire(wire, wlen, &idem) == PK_FPL_RES_CRC_MISMATCH);
    wire[PK_FPL_HEADER_SIZE + 5] ^= 0xFF;
    pk_fpl_store_get_summary(&sum);
    chk("existing plan intact after bad apply", sum.has_plan && sum.revision == 1 && sum.active_leg_idx == 5);

    /* Simulate reboot: reset RAM and init again -> restores from active.bin */
    pk_fpl_store_reset_for_test();
    pk_fpl_store_init(dir);
    pk_fpl_store_get_summary(&sum);
    chk("reboot restores plan", sum.has_plan && sum.leg_count == 55 && sum.plan_crc32 == wcrc);
    chk("reboot dep/dest", strcmp(sum.dep_icao, "ZGGG") == 0 && strcmp(sum.dest_icao, "ZBAA") == 0);

    /* Clear removes active.bin */
    chk("clear ok", pk_fpl_store_clear() == PK_FPL_RES_OK);
    char bin_path[256];
    snprintf(bin_path, sizeof(bin_path), "%s/active.bin", dir);
    struct stat st;
    chk("active.bin removed on clear", stat(bin_path, &st) != 0);
    rmdir(dir);
}

static void test_nav_engine_auto_seq_and_direct_to(void)
{
    pk_fpl_store_reset_for_test();
    pk_fpl_store_init(""); /* RAM-only for nav math test */
    pk_fpl_nav_reset();

    /* 4-leg north-bound route along lon=113.0°:
     * leg 0: (23.0, 113.0) DEP
     * leg 1: (24.0, 113.0) ENR (fly-by)
     * leg 2: (25.0, 113.0) IAP (fly-over)
     * leg 3: (26.0, 113.0) DEST */
    static pk_fpl_plan_t plan;
    memset(&plan, 0, sizeof(plan));
    plan.flags = PK_FPL_FLAG_IS_IFR;
    plan.revision = 10;
    snprintf(plan.dep_icao, sizeof(plan.dep_icao), "ZGGG");
    snprintf(plan.dest_icao, sizeof(plan.dest_icao), "ZBAA");
    plan.leg_count = 4;
    plan.initial_active_leg = 1;

    const char *idents[4] = { "DEP0", "WPT1", "WPT2", "DST3" };
    const uint8_t phases[4] = { PK_FPL_PHASE_DEP, PK_FPL_PHASE_ENR, PK_FPL_PHASE_IAP, PK_FPL_PHASE_DEST };
    for (int i = 0; i < 4; ++i) {
        plan.legs[i].lat_e7      = (23 + i) * 10000000;
        plan.legs[i].lon_e7      = 113 * 10000000;
        snprintf(plan.legs[i].ident, sizeof(plan.legs[i].ident), "%s", idents[i]);
        snprintf(plan.legs[i].via, sizeof(plan.legs[i].via), "A461");
        plan.legs[i].leg_phase   = phases[i];
        plan.legs[i].alt1_100ft  = PK_FPL_ALT_NONE;
        plan.legs[i].alt2_100ft  = PK_FPL_ALT_NONE;
        plan.legs[i].dtk_d10     = PK_FPL_DTK_NONE;
        plan.legs[i].dist_nm_x10 = (i == 0) ? 0 : 600;
    }
    plan.legs[2].flags |= PK_FPL_LEG_FLAG_FLY_OVER;

    chk("apply 4-leg nav plan", pk_fpl_store_apply_plan(&plan, NULL) == PK_FPL_RES_OK);

    /* Position halfway on leg 0->1, displaced EAST (+lon -> positive XTK = right of course) */
    pk_fpl_nav_input_t in = {
        .pos_valid = true, .lat_deg = 23.5, .lon_deg = 113.02,
        .gs_valid = true, .gs_kt = 120.0f,
    };
    pk_fpl_nav_t nav;
    pk_fpl_nav_step(&in, &nav);
    chk("nav valid", nav.nav_valid && nav.has_plan && !nav.direct_to);
    chk("active ident WPT1", strcmp(nav.active_ident, "WPT1") == 0);
    chk("ENR full scale 2.0 NM", fabsf(nav.cdi_full_scale_nm - 2.0f) < 0.01f && !nav.is_approach);
    chk("dis ~30 NM", nav.dis_nm > 29.0f && nav.dis_nm < 31.0f);
    chk("xtk right-positive (~1.1 NM)", nav.xtk_nm > 0.9f && nav.xtk_nm < 1.3f);
    chk("ete ~900s at 120 kt", nav.ete_sec > 850u && nav.ete_sec < 950u);
    chk("cum_dis ~150 NM", nav.cum_dis_nm > 148.0f && nav.cum_dis_nm < 152.0f);

    /* Low groundspeed < 15 kt -> ETE sentinel 0xFFFF */
    in.gs_kt = 14.9f;
    pk_fpl_nav_step(&in, &nav);
    chk("gs < 15 kt -> ete 0xFFFF", nav.ete_sec == PK_FPL_ETE_NONE);

    /* West displacement -> negative XTK */
    in.lon_deg = 112.98;
    in.gs_kt = 120.0f;
    pk_fpl_nav_step(&in, &nav);
    chk("xtk left-negative", nav.xtk_nm < -0.9f && nav.xtk_nm > -1.3f);

    /* Fly-by arrival at WPT1 (0.4 NM south of 24.0) -> auto-sequence to WPT2 (IAP) */
    in.lat_deg = 24.0 - (0.4 / 60.0);
    in.lon_deg = 113.0;
    pk_fpl_nav_step(&in, &nav);
    chk("fly-by auto-sequenced to leg 2", nav.auto_sequenced && nav.active_leg_idx == 2);
    chk("now active WPT2 IAP ±0.3 NM",
        strcmp(nav.active_ident, "WPT2") == 0 && nav.is_approach &&
        fabsf(nav.cdi_full_scale_nm - 0.3f) < 0.01f);

    /* Fly-over at WPT2: 0.4 NM BEFORE waypoint must NOT sequence yet */
    in.lat_deg = 25.0 - (0.4 / 60.0);
    in.lon_deg = 113.0;
    pk_fpl_nav_step(&in, &nav);
    chk("fly-over 0.4 NM before does NOT sequence", !nav.auto_sequenced && nav.active_leg_idx == 2);

    /* Fly-over at WPT2: 0.2 NM PAST waypoint -> sequences to DST3 */
    in.lat_deg = 25.0 + (0.2 / 60.0);
    in.lon_deg = 113.0;
    pk_fpl_nav_step(&in, &nav);
    chk("fly-over past waypoint sequences to leg 3", nav.auto_sequenced && nav.active_leg_idx == 3);

    /* Direct-To override */
    chk("set direct-to VYK",
        pk_fpl_store_set_direct_to(25.0, 113.0, true, 25.0, 114.0, "VYK") == PK_FPL_RES_OK);
    in.lat_deg = 25.0;
    in.lon_deg = 113.0;
    pk_fpl_nav_step(&in, &nav);
    chk("direct-to active", nav.direct_to && nav.nav_valid && strcmp(nav.active_ident, "VYK") == 0);
    chk("direct-to eastbearing ~90°", nav.dtk_mag_deg > 80.0f && nav.dtk_mag_deg < 105.0f);
    chk("direct-to dis ~54 NM", nav.dis_nm > 50.0f && nav.dis_nm < 60.0f);

    /* Cancel Direct-To returns to leg 3 */
    chk("cancel direct-to", pk_fpl_store_cancel_direct_to() == PK_FPL_RES_OK);
    pk_fpl_nav_step(&in, &nav);
    chk("back to leg 3 DST3", !nav.direct_to && nav.active_leg_idx == 3 && strcmp(nav.active_ident, "DST3") == 0);
}

/* 打印供 Flutter 对拍的确定性 3 腿 PKFPL1 测试向量 */
static void print_cross_lang_vector(void)
{
    static pk_fpl_plan_t p;
    static uint8_t wire[PK_FPL_MAX_WIRE_LEN];
    memset(&p, 0, sizeof(p));
    p.flags = PK_FPL_FLAG_IS_IFR;
    const uint8_t uuid[16] = {
        0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0x4c, 0xde,
        0x8f, 0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd
    };
    memcpy(p.plan_uuid, uuid, 16);
    p.revision           = 3;
    snprintf(p.dep_icao, sizeof(p.dep_icao), "ZGGG");
    snprintf(p.dest_icao, sizeof(p.dest_icao), "ZBAA");
    snprintf(p.dep_rwy, sizeof(p.dep_rwy), "02R");
    snprintf(p.arr_rwy, sizeof(p.arr_rwy), "36R");
    p.cruise_alt_100ft   = 311;
    p.cruise_tas_kt      = 450;
    p.leg_count          = 3;
    p.initial_active_leg = 1;

    /* Leg 0: ZGGG */
    p.legs[0].lat_e7 = 233924000;
    p.legs[0].lon_e7 = 1132988000;
    snprintf(p.legs[0].ident, sizeof(p.legs[0].ident), "ZGGG");
    snprintf(p.legs[0].via, sizeof(p.legs[0].via), "DEP");
    p.legs[0].leg_phase = PK_FPL_PHASE_DEP;
    p.legs[0].alt_desc = PK_FPL_ALT_DESC_NONE;
    p.legs[0].alt1_100ft = PK_FPL_ALT_NONE;
    p.legs[0].alt2_100ft = PK_FPL_ALT_NONE;
    p.legs[0].dtk_d10 = PK_FPL_DTK_NONE;

    /* Leg 1: MIKIP (SID, AT_OR_ABOVE 6000ft, 250kt) */
    p.legs[1].lat_e7 = 241234567;
    p.legs[1].lon_e7 = 1136543210;
    snprintf(p.legs[1].ident, sizeof(p.legs[1].ident), "MIKIP");
    snprintf(p.legs[1].via, sizeof(p.legs[1].via), "MIKIP9");
    p.legs[1].leg_phase = PK_FPL_PHASE_SID;
    p.legs[1].alt_desc = PK_FPL_ALT_DESC_AT_OR_ABOVE;
    p.legs[1].flags = PK_FPL_LEG_FLAG_FLY_OVER;
    p.legs[1].spd_limit_kt_div2 = 125;
    p.legs[1].alt1_100ft = 60;
    p.legs[1].alt2_100ft = PK_FPL_ALT_NONE;
    p.legs[1].dtk_d10 = 185;
    p.legs[1].dist_nm_x10 = 482;
    p.legs[1].ete_min = 9;

    /* Leg 2: ZBAA (DEST) */
    p.legs[2].lat_e7 = 400799000;
    p.legs[2].lon_e7 = 1166031000;
    snprintf(p.legs[2].ident, sizeof(p.legs[2].ident), "ZBAA");
    snprintf(p.legs[2].via, sizeof(p.legs[2].via), "A461");
    p.legs[2].leg_phase = PK_FPL_PHASE_DEST;
    p.legs[2].alt_desc = PK_FPL_ALT_DESC_NONE;
    p.legs[2].alt1_100ft = PK_FPL_ALT_NONE;
    p.legs[2].alt2_100ft = PK_FPL_ALT_NONE;
    p.legs[2].dtk_d10 = 112;
    p.legs[2].dist_nm_x10 = 9684;
    p.legs[2].ete_min = 129;

    size_t wlen = 0;
    uint32_t plan_crc = 0;
    pk_fpl_result_t rc = pk_fpl_encode(&p, wire, sizeof(wire), &wlen, &plan_crc);
    chk("golden vector encode ok", rc == PK_FPL_RES_OK && wlen == 184);
    uint32_t payload_crc = pk_fpl_crc32(wire + PK_FPL_HEADER_SIZE, wlen - PK_FPL_HEADER_SIZE);
    printf("GOLDEN_PKFPL1 len=%zu payload_crc32=0x%08x plan_crc32=0x%08x\n",
           wlen, payload_crc, plan_crc);
    printf("GOLDEN_PKFPL1_HEX=");
    for (size_t i = 0; i < wlen; ++i) printf("%02x", wire[i]);
    printf("\n");
}

static void test_training_airspace_codec_and_bounds(void)
{
    pk_fpl_plan_t p;
    memset(&p, 0, sizeof(p));
    pk_fpl_uuid_from_str("11111111-2222-3333-4444-555555555555", p.plan_uuid);
    p.revision = 7;
    p.flags = PK_FPL_FLAG_IS_IFR;
    snprintf(p.dep_icao, sizeof(p.dep_icao), "ZGGG");
    snprintf(p.dest_icao, sizeof(p.dest_icao), "ZGGG");
    p.leg_count = 2;
    p.initial_active_leg = 1;
    p.legs[0].lat_e7 = 233924000; p.legs[0].lon_e7 = 1132988000;
    snprintf(p.legs[0].ident, sizeof(p.legs[0].ident), "ZGGG");
    p.legs[1].lat_e7 = 235500000; p.legs[1].lon_e7 = 1135800000;
    snprintf(p.legs[1].ident, sizeof(p.legs[1].ident), "AREA");

    /* 1. 圆形训练空域往返 */
    p.airspace.valid = true;
    p.airspace.shape_type = 0;
    p.airspace.alt_ref = 0;
    p.airspace.vertex_count = 0;
    p.airspace.center_lat_e7 = 235500000;
    p.airspace.center_lon_e7 = 1135800000;
    p.airspace.radius_nm_x100 = 450;
    p.airspace.floor_100ft = 10;
    p.airspace.ceiling_100ft = 45;
    snprintf(p.airspace.name, sizeof(p.airspace.name), "CONGHUA NORTH");

    uint8_t wire[PK_FPL_MAX_WIRE_LEN];
    size_t wlen = 0;
    uint32_t crc = 0;
    chk("airspace circle encode ok",
        pk_fpl_encode(&p, wire, sizeof(wire), &wlen, &crc) == PK_FPL_RES_OK);
    chk("airspace circle wire len", wlen == 64 + 2 * 40 + 48);
    chk("airspace header flag set", (wire[7] & PK_FPL_FLAG_HAS_AIRSPACE) != 0);

    pk_fpl_plan_t dec;
    chk("airspace circle decode ok", pk_fpl_decode(wire, wlen, &dec) == PK_FPL_RES_OK);
    chk("airspace circle valid", dec.airspace.valid && dec.airspace.shape_type == 0);
    chk("airspace circle radius", dec.airspace.radius_nm_x100 == 450);
    chk("airspace circle name", strcmp(dec.airspace.name, "CONGHUA NORTH") == 0);

    /* 2. 多边形训练空域往返 + store 持久化与查询 */
    p.airspace.shape_type = 1;
    p.airspace.alt_ref = 1;
    p.airspace.vertex_count = 4;
    p.airspace.verts[0].lat_e7 = 234000000; p.airspace.verts[0].lon_e7 = 1135500000;
    p.airspace.verts[1].lat_e7 = 235000000; p.airspace.verts[1].lon_e7 = 1135500000;
    p.airspace.verts[2].lat_e7 = 235000000; p.airspace.verts[2].lon_e7 = 1136500000;
    p.airspace.verts[3].lat_e7 = 234000000; p.airspace.verts[3].lon_e7 = 1136500000;
    snprintf(p.airspace.name, sizeof(p.airspace.name), "EAST BOX");

    chk("airspace poly encode ok",
        pk_fpl_encode(&p, wire, sizeof(wire), &wlen, &crc) == PK_FPL_RES_OK);
    chk("airspace poly wire len", wlen == 64 + 2 * 40 + 48 + 4 * 8);
    chk("airspace poly decode ok", pk_fpl_decode(wire, wlen, &dec) == PK_FPL_RES_OK);
    chk("airspace poly verts", dec.airspace.valid && dec.airspace.shape_type == 1 && dec.airspace.vertex_count == 4);
    chk("airspace poly vert2", dec.airspace.verts[2].lat_e7 == 235000000 && dec.airspace.verts[2].lon_e7 == 1136500000);

    bool idem = false;
    chk("store apply wire with airspace ok",
        pk_fpl_store_apply_wire(wire, wlen, &idem) == PK_FPL_RES_OK);
    pk_fpl_airspace_t got_as;
    chk("store get airspace ok", pk_fpl_store_get_airspace(&got_as) && got_as.valid);
    chk("store airspace name matches", strcmp(got_as.name, "EAST BOX") == 0);
    double clat = 0, clon = 0;
    int zoom = 0;
    chk("store bounds with airspace ok", pk_fpl_store_compute_bounds(&clat, &clon, &zoom));
}

static void test_terminal_aux_codec_and_go_around(void)
{
    pk_fpl_store_reset_for_test();
    pk_fpl_store_init("");

    pk_fpl_plan_t p;
    memset(&p, 0, sizeof(p));
    p.flags = PK_FPL_FLAG_IS_IFR;
    pk_fpl_uuid_from_str("22222222-3333-4444-8555-666666666666", p.plan_uuid);
    p.revision = 5;
    snprintf(p.dep_icao, sizeof(p.dep_icao), "ZGGG");
    snprintf(p.dest_icao, sizeof(p.dest_icao), "ZBAA");
    snprintf(p.dep_rwy, sizeof(p.dep_rwy), "01L");
    snprintf(p.arr_rwy, sizeof(p.arr_rwy), "01");
    p.cruise_alt_100ft = 120;
    p.cruise_tas_kt = 140;
    p.leg_count = 2;
    p.initial_active_leg = 1;

    p.legs[0].lat_e7 = 233824000; p.legs[0].lon_e7 = 1132908000;
    p.legs[0].leg_phase = PK_FPL_PHASE_DEP;
    p.legs[0].alt1_100ft = PK_FPL_ALT_NONE; p.legs[0].alt2_100ft = PK_FPL_ALT_NONE;
    p.legs[0].dtk_d10 = PK_FPL_DTK_NONE;
    snprintf(p.legs[0].ident, sizeof(p.legs[0].ident), "ZGGG");

    p.legs[1].lat_e7 = 400592000; p.legs[1].lon_e7 = 1166154000;
    p.legs[1].leg_phase = PK_FPL_PHASE_DEST;
    p.legs[1].alt1_100ft = PK_FPL_ALT_NONE; p.legs[1].alt2_100ft = PK_FPL_ALT_NONE;
    p.legs[1].dtk_d10 = PK_FPL_DTK_NONE;
    snprintf(p.legs[1].ident, sizeof(p.legs[1].ident), "ZBAA");

    /* 2 missed approach legs + 1 holding pattern */
    p.missed_count = 2;
    p.missed_legs[0].lat_e7 = 401800000; p.missed_legs[0].lon_e7 = 1166200000;
    p.missed_legs[0].leg_phase = PK_FPL_PHASE_ALT;
    p.missed_legs[0].alt_desc = PK_FPL_ALT_DESC_AT_OR_ABOVE;
    p.missed_legs[0].alt1_100ft = 30;
    p.missed_legs[0].alt2_100ft = PK_FPL_ALT_NONE;
    p.missed_legs[0].dtk_d10 = PK_FPL_DTK_NONE;
    snprintf(p.missed_legs[0].ident, sizeof(p.missed_legs[0].ident), "AA497");
    snprintf(p.missed_legs[0].via, sizeof(p.missed_legs[0].via), "MISSED");

    p.missed_legs[1].lat_e7 = 401200000; p.missed_legs[1].lon_e7 = 1167100000;
    p.missed_legs[1].leg_phase = PK_FPL_PHASE_ALT;
    p.missed_legs[1].alt1_100ft = 60;
    p.missed_legs[1].alt2_100ft = PK_FPL_ALT_NONE;
    p.missed_legs[1].dtk_d10 = PK_FPL_DTK_NONE;
    snprintf(p.missed_legs[1].ident, sizeof(p.missed_legs[1].ident), "PEK");

    p.holding_count = 1;
    p.holdings[0].lat_e7 = 401200000;
    p.holdings[0].lon_e7 = 1167100000;
    snprintf(p.holdings[0].ident, sizeof(p.holdings[0].ident), "PEK");
    p.holdings[0].inbound_course_d10 = 1850;
    p.holdings[0].leg_dist_nm_x10 = 40;
    p.holdings[0].alt1_100ft = 60;
    p.holdings[0].spd_limit_kt_div2 = 100;
    p.holdings[0].flags = (PK_FPL_HOLD_SRC_MISSED << 1);
    p.holdings[0].mag_var_x10 = -68;

    static uint8_t wire[PK_FPL_MAX_WIRE_LEN];
    size_t wlen = 0;
    uint32_t crc = 0;
    chk("pkta encode ok", pk_fpl_encode(&p, wire, sizeof(wire), &wlen, &crc) == PK_FPL_RES_OK);
    chk("pkta header flag set", (wire[7] & PK_FPL_FLAG_HAS_TERM_AUX) != 0);
    chk("pkta wire len exact", wlen == 64 + 2 * 40 + 8 + 2 * 40 + 32);
    chk("pkta validate_wire ok", pk_fpl_validate_wire(wire, wlen) == PK_FPL_RES_OK);

    static pk_fpl_plan_t dec;
    chk("pkta decode ok", pk_fpl_decode(wire, wlen, &dec) == PK_FPL_RES_OK);
    chk("pkta missed_count==2", dec.missed_count == 2 && strcmp(dec.missed_legs[0].ident, "AA497") == 0);
    chk("pkta holding_count==1", dec.holding_count == 1 && strcmp(dec.holdings[0].ident, "PEK") == 0 &&
        dec.holdings[0].inbound_course_d10 == 1850 && dec.holdings[0].mag_var_x10 == -68);

    bool idem = false;
    chk("store apply pkta wire ok", pk_fpl_store_apply_wire(wire, wlen, &idem) == PK_FPL_RES_OK);
    pk_fpl_summary_t sum;
    pk_fpl_store_get_summary(&sum);
    chk("summary reports missed & holding", sum.missed_count == 2 && sum.holding_count == 1 && !sum.missed_active);

    /* One-tap Go-Around + Restore Approach */
    chk("activate missed approach ok", pk_fpl_store_activate_missed_approach() == PK_FPL_RES_OK);
    pk_fpl_store_get_summary(&sum);
    chk("missed_active & can_restore true", sum.missed_active && sum.can_restore_approach && sum.leg_count == 3 && sum.active_leg_idx == 1);
    pk_fpl_leg_t cur;
    chk("active leg is AA497", pk_fpl_store_get_leg(1, &cur) && strcmp(cur.ident, "AA497") == 0);

    chk("restore approach ok", pk_fpl_store_restore_approach() == PK_FPL_RES_OK);
    pk_fpl_store_get_summary(&sum);
    chk("restored to original 2-leg approach", !sum.missed_active && !sum.can_restore_approach && sum.leg_count == 2 && sum.active_leg_idx == 1);
}

int main(void)
{
    test_codec_55_legs_and_corrupt();
    test_persistence_idempotency_and_rollback();
    test_nav_engine_auto_seq_and_direct_to();
    test_training_airspace_codec_and_bounds();
    test_terminal_aux_codec_and_go_around();
    print_cross_lang_vector();
    if (g_fail == 0) {
        printf("PASS: test_pk_fpl (all assertions passed)\n");
        return 0;
    }
    printf("FAILED: %d assertions failed\n", g_fail);
    return 1;
}
