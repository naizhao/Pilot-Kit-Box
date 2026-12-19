/*
 * test_pk_inst_ctrl.c — Host unit tests for App-delegated Instrument Control
 * protocol (BLE 0x0A binary wire codec + Wi-Fi HTTP /api/v1/instruments JSON).
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I firmware/main \
 *      firmware/test/test_pk_inst_ctrl.c -lm -o /tmp/test_pk_inst_ctrl \
 *      && /tmp/test_pk_inst_ctrl
 */
#include <stdio.h>
#include <string.h>

#include "pk_inst_ctrl.h"

static int g_fail;

static void chk(const char *what, bool ok)
{
    if (!ok) {
        printf("FAIL: %s\n", what);
        g_fail++;
    }
}

static void test_ble_cmd_codec(void)
{
    pk_inst_cmd_t in = { .op = PK_INST_CMD_SET_QNH_MANUAL, .seq = 7, .arg_u32 = 101850u };
    uint8_t wire[PK_INST_CMD_MAX_LEN];
    size_t n = pk_inst_cmd_encode(&in, wire);
    chk("qnh manual wire len=7", n == 7);

    pk_inst_cmd_t out = {0};
    chk("qnh manual decode ok", pk_inst_cmd_decode(wire, n, &out));
    chk("qnh manual fields", out.op == in.op && out.seq == 7 && out.arg_u32 == 101850u);

    /* Out-of-range QNH rejected */
    pk_inst_cmd_t bad_low = { .op = PK_INST_CMD_SET_QNH_MANUAL, .seq = 1, .arg_u32 = 94999u };
    pk_inst_cmd_encode(&bad_low, wire);
    chk("qnh < 950 rejected", !pk_inst_cmd_decode(wire, 7, &out));

    pk_inst_cmd_t bad_hi = { .op = PK_INST_CMD_SET_QNH_MANUAL, .seq = 2, .arg_u32 = 105001u };
    pk_inst_cmd_encode(&bad_hi, wire);
    chk("qnh > 1050 rejected", !pk_inst_cmd_decode(wire, 7, &out));

    /* Wrong version rejected */
    pk_inst_cmd_encode(&in, wire);
    wire[0] = 2;
    chk("wrong version rejected", !pk_inst_cmd_decode(wire, 7, &out));

    /* 3-byte commands: QNH AUTO, IMU LEVEL TARE, IMU YAW RESET */
    pk_inst_cmd_t c_auto = { .op = PK_INST_CMD_SET_QNH_AUTO, .seq = 11 };
    chk("qnh auto len=3", pk_inst_cmd_encode(&c_auto, wire) == 3);
    chk("qnh auto decode ok", pk_inst_cmd_decode(wire, 3, &out) && out.op == PK_INST_CMD_SET_QNH_AUTO && out.seq == 11);
    chk("qnh auto extra bytes rejected", !pk_inst_cmd_decode(wire, 7, &out));

    pk_inst_cmd_t c_lvl = { .op = PK_INST_CMD_IMU_LEVEL_TARE, .seq = 12 };
    chk("level tare len=3", pk_inst_cmd_encode(&c_lvl, wire) == 3);
    chk("level tare decode ok", pk_inst_cmd_decode(wire, 3, &out) && out.op == PK_INST_CMD_IMU_LEVEL_TARE);

    pk_inst_cmd_t c_yaw = { .op = PK_INST_CMD_IMU_YAW_RESET, .seq = 13 };
    chk("yaw reset len=3", pk_inst_cmd_encode(&c_yaw, wire) == 3);
    chk("yaw reset decode ok", pk_inst_cmd_decode(wire, 3, &out) && out.op == PK_INST_CMD_IMU_YAW_RESET);

    /* Factory reset requires exact magic guard */
    pk_inst_cmd_t c_rst = { .op = PK_INST_CMD_IMU_FACTORY_RST, .seq = 14, .arg_u32 = PK_INST_FACTORY_RESET_MAGIC };
    chk("factory reset len=7", pk_inst_cmd_encode(&c_rst, wire) == 7);
    chk("factory reset decode ok", pk_inst_cmd_decode(wire, 7, &out) && out.arg_u32 == PK_INST_FACTORY_RESET_MAGIC);

    c_rst.arg_u32 = 0x12345678u;
    pk_inst_cmd_encode(&c_rst, wire);
    chk("factory reset wrong magic rejected", !pk_inst_cmd_decode(wire, 7, &out));

    /* Unknown opcode rejected */
    wire[0] = PK_INST_PROTO_VERSION; wire[1] = 0x7F; wire[2] = 0;
    chk("unknown opcode rejected", !pk_inst_cmd_decode(wire, 3, &out));
}

static void test_ble_status_roundtrip(void)
{
    pk_inst_status_t st = {
        .flags = PK_INST_FLAG_BARO_VALID | PK_INST_FLAG_QNH_MANUAL |
                 PK_INST_FLAG_IMU_READY | PK_INST_FLAG_IMU_VALID |
                 PK_INST_FLAG_MOUNT_YAW_LOCKED | PK_INST_FLAG_GNSS_HAE_VALID,
        .last_cmd        = PK_INST_CMD_IMU_LEVEL_TARE,
        .last_seq        = 42,
        .last_result     = PK_INST_RES_OK,
        .imu_accuracy    = 3,
        .qnh_hpa_x100    = 101850u,
        .pressure_pa     = 101325u,
        .baro_alt_ft     = -120,
        .press_alt_ft    = 478,
        .vs_fpm          = -350,
        .mount_yaw_d10   = -125,
        .mount_align_cnt = 14,
        .gnss_hae_ft     = 512,
        .device_id       = "80f1b2d78f8e",
        .device_name     = "N123AB",
    };
    uint8_t wire[PK_INST_STATUS_WIRE_LEN];
    pk_inst_status_encode(&st, wire);
    chk("wire version=1", wire[0] == PK_INST_PROTO_VERSION);

    pk_inst_status_t back = {0};
    chk("status decode ok", pk_inst_status_decode(wire, &back));
    chk("status flags", back.flags == st.flags);
    chk("status last_cmd/seq/res", back.last_cmd == st.last_cmd && back.last_seq == 42 && back.last_result == 0);
    chk("status imu_accuracy", back.imu_accuracy == 3);
    chk("status qnh", back.qnh_hpa_x100 == 101850u);
    chk("status pressure", back.pressure_pa == 101325u);
    chk("status baro_alt signed", back.baro_alt_ft == -120);
    chk("status press_alt", back.press_alt_ft == 478);
    chk("status vs_fpm signed", back.vs_fpm == -350);
    chk("status mount_yaw signed", back.mount_yaw_d10 == -125);
    chk("status mount_align_cnt", back.mount_align_cnt == 14);
    chk("status gnss_hae", back.gnss_hae_ft == 512);

    /* JSON formatter check */
    char json[512];
    size_t jn = pk_inst_format_json_status(&st, json, sizeof(json));
    chk("json non-empty", jn > 50 && jn < sizeof(json));
    chk("json has qnhHpa", strstr(json, "\"qnhHpa\":1018.50") != NULL);
    chk("json has deviceId", strstr(json, "\"deviceId\":\"80f1b2d78f8e\"") != NULL);
    chk("json has deviceName", strstr(json, "\"deviceName\":\"N123AB\"") != NULL);
    chk("json has manual", strstr(json, "\"qnhMode\":\"manual\"") != NULL);
    chk("json has gnssHaeFt", strstr(json, "\"gnssHaeFt\":512") != NULL);
    chk("json has mountYawDeg", strstr(json, "\"mountYawDeg\":-12.5") != NULL);
}

static void test_http_json_cmd_parser(void)
{
    pk_inst_cmd_t cmd;
    chk("json set_qnh", pk_inst_parse_json_cmd("{\"cmd\":\"set_qnh\",\"qnhHpa\":1013.25,\"seq\":5}", &cmd) &&
        cmd.op == PK_INST_CMD_SET_QNH_MANUAL && cmd.arg_u32 == 101325u && cmd.seq == 5);
    chk("json set_qnh out of range rejected",
        !pk_inst_parse_json_cmd("{\"cmd\":\"set_qnh\",\"qnhHpa\":1200.0}", &cmd));
    chk("json set_qnh_auto",
        pk_inst_parse_json_cmd("{\"cmd\":\"set_qnh_auto\"}", &cmd) && cmd.op == PK_INST_CMD_SET_QNH_AUTO);
    chk("json imu_level",
        pk_inst_parse_json_cmd("{\"cmd\":\"imu_level\",\"seq\":9}", &cmd) &&
        cmd.op == PK_INST_CMD_IMU_LEVEL_TARE && cmd.seq == 9);
    chk("json imu_yaw_reset",
        pk_inst_parse_json_cmd("{\"cmd\":\"imu_yaw_reset\"}", &cmd) && cmd.op == PK_INST_CMD_IMU_YAW_RESET);
    chk("json factory reset missing confirm rejected",
        !pk_inst_parse_json_cmd("{\"cmd\":\"imu_factory_reset\"}", &cmd));
    chk("json factory reset wrong confirm rejected",
        !pk_inst_parse_json_cmd("{\"cmd\":\"imu_factory_reset\",\"confirm\":\"YES\"}", &cmd));
    chk("json factory reset ok",
        pk_inst_parse_json_cmd("{\"cmd\":\"imu_factory_reset\",\"confirm\":\"RESET\"}", &cmd) &&
        cmd.op == PK_INST_CMD_IMU_FACTORY_RST && cmd.arg_u32 == PK_INST_FACTORY_RESET_MAGIC);
}

int main(void)
{
    test_ble_cmd_codec();
    test_ble_status_roundtrip();
    test_http_json_cmd_parser();
    printf("%s (%d fail)\n", g_fail ? "FAILED" : "PASSED", g_fail);
    return g_fail ? 1 : 0;
}
