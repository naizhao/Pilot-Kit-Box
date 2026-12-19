/*
 * test_pk_tools_input.c — Host proof for pk_tools_page preventive input validation.
 *
 * Build & run:
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I firmware/main -DPK_TOOLS_HOST_TEST \
 *      -o /tmp/test_pk_tools_input firmware/test/test_pk_tools_input.c -lm \
 *      && /tmp/test_pk_tools_input
 */
#include <stdio.h>
#include <string.h>

#include "../main/pk_tools_page.c"

static int g_fail = 0;

static void chk_bool(const char *name, bool got, bool want)
{
    if (got != want) {
        printf("FAIL %s: got %d want %d\n", name, (int)got, (int)want);
        g_fail++;
    }
}

static void chk_str(const char *name, const char *got, const char *want)
{
    if (strcmp(got, want) != 0) {
        printf("FAIL %s: got \"%s\" want \"%s\"\n", name, got, want);
        g_fail++;
    }
}

static void test_heading_0_360(void)
{
    const pk_tools_numpad_cfg_t cfg = { 0, 360, false, false, 0 };
    char buf[16] = "20";
    bool pristine = true;

    /* Typing "888": '8' ok ("8"), '8' ok ("88"), third '8' BLOCKED! */
    chk_bool("hdg 1st 8", pk_tools_input_apply_key(buf, sizeof(buf), &pristine, "8", &cfg), true);
    chk_str("hdg buf 8", buf, "8");
    chk_bool("hdg 8+00 blocked (800>360)", pk_tools_input_can_accept(buf, pristine, "00", &cfg), false);
    chk_bool("hdg 2nd 8", pk_tools_input_apply_key(buf, sizeof(buf), &pristine, "8", &cfg), true);
    chk_str("hdg buf 88", buf, "88");
    chk_bool("hdg 3rd 8 BLOCKED (888>360)", pk_tools_input_apply_key(buf, sizeof(buf), &pristine, "8", &cfg), false);
    chk_bool("hdg 88+0 BLOCKED (880>360)", pk_tools_input_can_accept(buf, pristine, "0", &cfg), false);
    chk_str("hdg buf stayed 88", buf, "88");

    /* Typing "360" vs "361" */
    snprintf(buf, sizeof(buf), "0"); pristine = true;
    chk_bool("hdg 3", pk_tools_input_apply_key(buf, sizeof(buf), &pristine, "3", &cfg), true);
    chk_bool("hdg 3+00 ok (300<=360)", pk_tools_input_can_accept(buf, pristine, "00", &cfg), true);
    chk_bool("hdg 36", pk_tools_input_apply_key(buf, sizeof(buf), &pristine, "6", &cfg), true);
    chk_bool("hdg 36+1 BLOCKED (361>360)", pk_tools_input_can_accept(buf, pristine, "1", &cfg), false);
    chk_bool("hdg 36+0 ok (360)", pk_tools_input_apply_key(buf, sizeof(buf), &pristine, "0", &cfg), true);
    chk_str("hdg buf 360", buf, "360");
    chk_bool("hdg 360+0 BLOCKED", pk_tools_input_can_accept(buf, pristine, "0", &cfg), false);
    chk_bool("hdg decimal BLOCKED", pk_tools_input_can_accept(buf, pristine, ".", &cfg), false);
    chk_bool("hdg neg BLOCKED", pk_tools_input_can_accept(buf, pristine, "+/-", &cfg), false);
}

static void test_qnh_hpa_900_1080(void)
{
    const pk_tools_numpad_cfg_t cfg = { 900, 1080, false, false, 0 };
    char buf[16] = "1013";
    bool pristine = true;

    /* On pristine, only '1' (1000..1080) and '9' (900..999) can reach [900, 1080]! */
    chk_bool("qnh pristine 1 ok", pk_tools_input_can_accept(buf, pristine, "1", &cfg), true);
    chk_bool("qnh pristine 9 ok", pk_tools_input_can_accept(buf, pristine, "9", &cfg), true);
    chk_bool("qnh pristine 2 BLOCKED", pk_tools_input_can_accept(buf, pristine, "2", &cfg), false);
    chk_bool("qnh pristine 8 BLOCKED", pk_tools_input_can_accept(buf, pristine, "8", &cfg), false);
    chk_bool("qnh pristine 0 BLOCKED", pk_tools_input_can_accept(buf, pristine, "0", &cfg), false);

    chk_bool("qnh 1", pk_tools_input_apply_key(buf, sizeof(buf), &pristine, "1", &cfg), true);
    chk_bool("qnh 1+1 BLOCKED (11xx>1080)", pk_tools_input_can_accept(buf, pristine, "1", &cfg), false);
    chk_bool("qnh 1+0 ok", pk_tools_input_apply_key(buf, sizeof(buf), &pristine, "0", &cfg), true);
    chk_bool("qnh 10+9 BLOCKED (109x>1080)", pk_tools_input_can_accept(buf, pristine, "9", &cfg), false);
    chk_bool("qnh 10+8 ok", pk_tools_input_apply_key(buf, sizeof(buf), &pristine, "8", &cfg), true);
    chk_bool("qnh 108+1 BLOCKED (1081>1080)", pk_tools_input_can_accept(buf, pristine, "1", &cfg), false);
    chk_bool("qnh 108+0 ok (1080)", pk_tools_input_apply_key(buf, sizeof(buf), &pristine, "0", &cfg), true);
    chk_str("qnh buf 1080", buf, "1080");
}

static void test_inhg_decimal_27_32(void)
{
    const pk_tools_numpad_cfg_t cfg = { 27.0, 32.0, false, true, 2 };
    char buf[16] = "29.92";
    bool pristine = true;

    chk_bool("inhg pristine 2 ok", pk_tools_input_can_accept(buf, pristine, "2", &cfg), true);
    chk_bool("inhg pristine 3 ok", pk_tools_input_can_accept(buf, pristine, "3", &cfg), true);
    chk_bool("inhg pristine 4 BLOCKED", pk_tools_input_can_accept(buf, pristine, "4", &cfg), false);
    chk_bool("inhg 2", pk_tools_input_apply_key(buf, sizeof(buf), &pristine, "2", &cfg), true);
    chk_bool("inhg 2+6 BLOCKED (26.xx<27)", pk_tools_input_can_accept(buf, pristine, "6", &cfg), false);
    chk_bool("inhg 2+9 ok", pk_tools_input_apply_key(buf, sizeof(buf), &pristine, "9", &cfg), true);
    chk_bool("inhg 29+dot ok", pk_tools_input_apply_key(buf, sizeof(buf), &pristine, ".", &cfg), true);
    chk_bool("inhg 29.+9 ok", pk_tools_input_apply_key(buf, sizeof(buf), &pristine, "9", &cfg), true);
    chk_bool("inhg 29.9+2 ok", pk_tools_input_apply_key(buf, sizeof(buf), &pristine, "2", &cfg), true);
    chk_bool("inhg 29.92+1 BLOCKED (>max_dec)", pk_tools_input_can_accept(buf, pristine, "1", &cfg), false);
    chk_str("inhg buf 29.92", buf, "29.92");
}

static void test_oat_neg_40_to_55(void)
{
    const pk_tools_numpad_cfg_t cfg = { -40, 55, true, false, 0 };
    char buf[16] = "15";
    bool pristine = true;

    chk_bool("oat neg ok", pk_tools_input_apply_key(buf, sizeof(buf), &pristine, "+/-", &cfg), true);
    chk_str("oat buf -", buf, "-");
    chk_bool("oat -4 ok", pk_tools_input_apply_key(buf, sizeof(buf), &pristine, "4", &cfg), true);
    chk_bool("oat -4+1 BLOCKED (-41<-40)", pk_tools_input_can_accept(buf, pristine, "1", &cfg), false);
    chk_bool("oat -4+0 ok (-40)", pk_tools_input_apply_key(buf, sizeof(buf), &pristine, "0", &cfg), true);
    chk_str("oat buf -40", buf, "-40");

    /* Flipping 50 -> -50 must be BLOCKED because -50 < -40 */
    snprintf(buf, sizeof(buf), "50"); pristine = false;
    chk_bool("oat 50 flip to -50 BLOCKED", pk_tools_input_can_accept(buf, pristine, "+/-", &cfg), false);
    /* Flipping 35 -> -35 must be ALLOWED because -35 >= -40 */
    snprintf(buf, sizeof(buf), "35"); pristine = false;
    chk_bool("oat 35 flip to -35 ok", pk_tools_input_can_accept(buf, pristine, "+/-", &cfg), true);
}

int main(void)
{
    test_heading_0_360();
    test_qnh_hpa_900_1080();
    test_inhg_decimal_27_32();
    test_oat_neg_40_to_55();
    if (g_fail) {
        printf("FAILED (%d failures)\n", g_fail);
        return 1;
    }
    printf("test_pk_tools_input: ALL PASSED (0 fail)\n");
    return 0;
}
