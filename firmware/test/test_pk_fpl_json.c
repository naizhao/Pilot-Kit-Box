/*
 * test_pk_fpl_json.c — Host unit tests for Wi-Fi HTTP /api/v1/flight-plan
 * JSON <-> PKFPL1 parser, formatter, idempotency, and active-leg command parser.
 *
 * Build & run from repo root:
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I firmware/main \
 *      firmware/test/test_pk_fpl_json.c firmware/main/pk_fpl_json.c \
 *      firmware/main/pk_fpl_store.c firmware/main/pk_fpl_nav.c \
 *      firmware/main/geo.c firmware/main/mag_var.c \
 *      -lm -o /tmp/test_pk_fpl_json && /tmp/test_pk_fpl_json
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "pk_fpl_json.h"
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

static void test_plan_json_parse_and_idempotency(void)
{
    const char *json =
        "{"
        "\"planUuid\":\"11223344-5566-4788-99aa-bbccddeeff01\","
        "\"revision\":4,"
        "\"isIfr\":true,"
        "\"depIcao\":\"ZGGG\","
        "\"destIcao\":\"ZBAA\","
        "\"depRwy\":\"02R\","
        "\"arrRwy\":\"36R\","
        "\"cruiseAltFt\":31100,"
        "\"cruiseTasKt\":450,"
        "\"initialActiveLeg\":1,"
        "\"unknownExtra\":{\"nested\":[1,2,true,null,\"ok\"]},"
        "\"legs\":["
        "  {\"ident\":\"ZGGG\",\"via\":\"DEP\",\"lat\":23.3924,\"lon\":113.2988,\"legPhase\":\"DEP\"},"
        "  {\"ident\":\"MIKIP\",\"via\":\"MIKIP9\",\"lat\":24.1234567,\"lon\":113.654321,\"legPhase\":\"SID\","
        "   \"altDesc\":\"AT_OR_ABOVE\",\"alt1Ft\":6000,\"speedLimitKt\":250,\"flyOver\":true,"
        "   \"dtkDeg\":18.5,\"distNm\":48.2,\"eteMin\":9},"
        "  {\"ident\":\"ZBAA\",\"via\":\"RWY36R\",\"lat\":40.0799,\"lon\":116.6031,\"legPhase\":\"IAP\","
        "   \"altDesc\":\"BETWEEN\",\"alt1Ft\":3000,\"alt2Ft\":6000,\"distNm\":968.4,\"eteMin\":129}"
        "]"
        "}";

    static pk_fpl_plan_t plan;
    chk("parse valid plan JSON ok", pk_fpl_json_parse_plan(json, &plan) == PK_FPL_RES_OK);
    chk("revision == 4", plan.revision == 4);
    chk("dep/dest", strcmp(plan.dep_icao, "ZGGG") == 0 && strcmp(plan.dest_icao, "ZBAA") == 0);
    chk("rwys", strcmp(plan.dep_rwy, "02R") == 0 && strcmp(plan.arr_rwy, "36R") == 0);
    chk("cruise 311/450", plan.cruise_alt_100ft == 311 && plan.cruise_tas_kt == 450);
    chk("3 legs init=1", plan.leg_count == 3 && plan.initial_active_leg == 1);
    chk("leg1 MIKIP fields",
        strcmp(plan.legs[1].ident, "MIKIP") == 0 &&
        plan.legs[1].leg_phase == PK_FPL_PHASE_SID &&
        plan.legs[1].alt_desc == PK_FPL_ALT_DESC_AT_OR_ABOVE &&
        plan.legs[1].alt1_100ft == 60 &&
        plan.legs[1].spd_limit_kt_div2 == 125 &&
        (plan.legs[1].flags & PK_FPL_LEG_FLAG_FLY_OVER) != 0 &&
        plan.legs[1].dtk_d10 == 185 &&
        plan.legs[1].dist_nm_x10 == 482 &&
        plan.legs[1].ete_min == 9);
    chk("leg2 IAP BETWEEN",
        plan.legs[2].leg_phase == PK_FPL_PHASE_IAP &&
        plan.legs[2].alt_desc == PK_FPL_ALT_DESC_BETWEEN &&
        plan.legs[2].alt1_100ft == 30 && plan.legs[2].alt2_100ft == 60);

    /* Apply to store twice -> second is idempotent */
    pk_fpl_store_reset_for_test();
    pk_fpl_store_init("");
    bool idem = false;
    chk("first apply not idempotent",
        pk_fpl_store_apply_plan(&plan, &idem) == PK_FPL_RES_OK && !idem);
    chk("second apply idempotent",
        pk_fpl_store_apply_plan(&plan, &idem) == PK_FPL_RES_OK && idem);

    /* Format response head & leg */
    pk_fpl_nav_input_t nin = { .pos_valid = true, .lat_deg = 23.7, .lon_deg = 113.5, .gs_valid = true, .gs_kt = 180.0f };
    pk_fpl_nav_t nav;
    pk_fpl_nav_step(&nin, &nav);

    pk_fpl_summary_t sum;
    pk_fpl_store_get_summary(&sum);
    char head[768], leg_s[320];
    size_t hn = pk_fpl_json_format_head(&sum, &nav, true, true, head, sizeof(head));
    size_t ln = pk_fpl_json_format_leg(&plan.legs[1], 1, leg_s, sizeof(leg_s));
    chk("head json formatted", hn > 100 && strstr(head, "\"idempotent\":true") != NULL &&
                               strstr(head, "\"depIcao\":\"ZGGG\"") != NULL);
    chk("leg json formatted", ln > 60 && strstr(leg_s, "\"ident\":\"MIKIP\"") != NULL &&
                              strstr(leg_s, "\"legPhase\":\"SID\"") != NULL);

    /* Invalid JSON cases */
    chk("missing uuid rejected",
        pk_fpl_json_parse_plan("{\"legs\":[{\"lat\":1,\"lon\":2}]}", &plan) == PK_FPL_RES_INVALID_ARG);
    chk("empty legs rejected",
        pk_fpl_json_parse_plan("{\"planUuid\":\"11223344-5566-4788-99aa-bbccddeeff01\",\"legs\":[]}", &plan) == PK_FPL_RES_INVALID_ARG);
    chk("bad lat rejected",
        pk_fpl_json_parse_plan("{\"planUuid\":\"11223344-5566-4788-99aa-bbccddeeff01\",\"legs\":[{\"lat\":95,\"lon\":10}]}", &plan) == PK_FPL_RES_INVALID_ARG);
}

static void test_leg_cmd_json(void)
{
    pk_fpl_leg_cmd_t cmd;
    chk("set_leg ok", pk_fpl_json_parse_leg_cmd("{\"cmd\":\"set_leg\",\"index\":5}", &cmd) &&
                      cmd.kind == PK_FPL_LEG_CMD_SET_LEG && cmd.index == 5);
    chk("next ok", pk_fpl_json_parse_leg_cmd("{\"cmd\":\"next\"}", &cmd) &&
                   cmd.kind == PK_FPL_LEG_CMD_NEXT);
    chk("prev ok", pk_fpl_json_parse_leg_cmd("{\"cmd\":\"prev\"}", &cmd) &&
                   cmd.kind == PK_FPL_LEG_CMD_PREV);
    chk("direct_to ok",
        pk_fpl_json_parse_leg_cmd("{\"cmd\":\"direct_to\",\"ident\":\"VYK\",\"lat\":39.9,\"lon\":116.5}", &cmd) &&
        cmd.kind == PK_FPL_LEG_CMD_DIRECT_TO && strcmp(cmd.ident, "VYK") == 0 &&
        fabs(cmd.lat - 39.9) < 1e-6 && fabs(cmd.lon - 116.5) < 1e-6);
    chk("cancel_direct_to ok",
        pk_fpl_json_parse_leg_cmd("{\"cmd\":\"cancel_direct_to\"}", &cmd) &&
        cmd.kind == PK_FPL_LEG_CMD_CANCEL_DIRECT_TO);
    chk("set_leg missing index rejected", !pk_fpl_json_parse_leg_cmd("{\"cmd\":\"set_leg\"}", &cmd));
    chk("direct_to missing lon rejected", !pk_fpl_json_parse_leg_cmd("{\"cmd\":\"direct_to\",\"lat\":39.9}", &cmd));
    chk("unknown cmd rejected", !pk_fpl_json_parse_leg_cmd("{\"cmd\":\"explode\"}", &cmd));
}

int main(void)
{
    test_plan_json_parse_and_idempotency();
    test_leg_cmd_json();
    if (g_fail == 0) {
        printf("PASS: test_pk_fpl_json (all assertions passed)\n");
        return 0;
    }
    printf("FAILED: %d assertions failed\n", g_fail);
    return 1;
}
