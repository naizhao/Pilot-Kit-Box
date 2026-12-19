/*
 * pk_inst_ctrl.c — Runtime executor for App-delegated Box instrument controls
 * (QNH manual/auto + IMU 1s level tare / 3D mount yaw reset / factory reset).
 *
 * BLE GATT write callbacks run on the NimBLE host task and MUST NOT block on
 * NVS flash commits or BNO085 hard resets; BLE therefore calls
 * pk_inst_ctrl_enqueue_async(), which gdl90_emit (internal SRAM stack) drains
 * via pk_inst_ctrl_poll_async(). Wi-Fi httpd handlers run on an internal SRAM
 * task and call pk_inst_ctrl_exec_sync() directly.
 */
#include "pk_inst_ctrl.h"

#include <math.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "baro.h"
#include "ble_gatt.h"
#include "config_qnh.h"
#include "gps.h"
#include "imu_task.h"

static const char *TAG = "inst_ctrl";

static portMUX_TYPE     s_mux = portMUX_INITIALIZER_UNLOCKED;
static bool             s_pending;
static bool             s_busy;
static pk_inst_cmd_t    s_pending_cmd;
static uint8_t          s_last_cmd;
static uint8_t          s_last_seq;
static uint8_t          s_last_res;

static pk_inst_result_t execute_cmd_impl(const pk_inst_cmd_t *cmd)
{
    if (!cmd) return PK_INST_RES_INVALID_ARG;

    switch (cmd->op) {
    case PK_INST_CMD_SET_QNH_MANUAL: {
        if (cmd->arg_u32 < PK_INST_QNH_MIN_X100 || cmd->arg_u32 > PK_INST_QNH_MAX_X100) {
            return PK_INST_RES_INVALID_ARG;
        }
        const float hpa = (float)cmd->arg_u32 / 100.0f;
        pk_qnh_set(hpa);
        ESP_LOGI(TAG, "App set QNH MANUAL %.2f hPa (seq=%u)",
                 (double)hpa, (unsigned)cmd->seq);
        return PK_INST_RES_OK;
    }
    case PK_INST_CMD_SET_QNH_AUTO:
        pk_qnh_set_mode(PK_QNH_MODE_AUTO);
        ESP_LOGI(TAG, "App set QNH AUTO (seq=%u)", (unsigned)cmd->seq);
        return PK_INST_RES_OK;

    case PK_INST_CMD_IMU_LEVEL_TARE: {
        esp_err_t e = pk_imu_tare_persist();
        ESP_LOGI(TAG, "App IMU level tare persist -> %s (seq=%u)",
                 esp_err_to_name(e), (unsigned)cmd->seq);
        if (e == ESP_OK) return PK_INST_RES_OK;
        return (e == ESP_ERR_INVALID_STATE) ? PK_INST_RES_NOT_READY : PK_INST_RES_HW_ERROR;
    }
    case PK_INST_CMD_IMU_YAW_RESET: {
        esp_err_t e = pk_imu_mount_yaw_reset();
        ESP_LOGI(TAG, "App IMU mount yaw reset -> %s (seq=%u)",
                 esp_err_to_name(e), (unsigned)cmd->seq);
        if (e == ESP_OK) return PK_INST_RES_OK;
        return (e == ESP_ERR_INVALID_STATE) ? PK_INST_RES_NOT_READY : PK_INST_RES_HW_ERROR;
    }
    case PK_INST_CMD_IMU_FACTORY_RST: {
        if (cmd->arg_u32 != PK_INST_FACTORY_RESET_MAGIC) return PK_INST_RES_INVALID_ARG;
        esp_err_t e = pk_imu_factory_reset();
        ESP_LOGW(TAG, "App IMU factory reset -> %s (seq=%u)",
                 esp_err_to_name(e), (unsigned)cmd->seq);
        if (e == ESP_OK) return PK_INST_RES_OK;
        return (e == ESP_ERR_INVALID_STATE) ? PK_INST_RES_NOT_READY : PK_INST_RES_HW_ERROR;
    }
    default:
        return PK_INST_RES_INVALID_ARG;
    }
}

pk_inst_result_t pk_inst_ctrl_exec_sync(const pk_inst_cmd_t *cmd)
{
    if (!cmd) return PK_INST_RES_INVALID_ARG;

    portENTER_CRITICAL(&s_mux);
    if (s_busy) {
        portEXIT_CRITICAL(&s_mux);
        return PK_INST_RES_BUSY;
    }
    s_busy = true;
    portEXIT_CRITICAL(&s_mux);

    pk_inst_result_t res = execute_cmd_impl(cmd);

    portENTER_CRITICAL(&s_mux);
    s_last_cmd = cmd->op;
    s_last_seq = cmd->seq;
    s_last_res = (uint8_t)res;
    s_busy     = false;
    portEXIT_CRITICAL(&s_mux);
    return res;
}

bool pk_inst_ctrl_enqueue_async(const pk_inst_cmd_t *cmd)
{
    if (!cmd) return false;
    bool accepted = false;
    portENTER_CRITICAL(&s_mux);
    if (!s_pending && !s_busy) {
        s_pending_cmd = *cmd;
        s_pending     = true;
        accepted      = true;
    }
    portEXIT_CRITICAL(&s_mux);
    return accepted;
}

bool pk_inst_ctrl_poll_async(pk_inst_status_t *out_status)
{
    pk_inst_cmd_t cmd;
    bool have = false;
    portENTER_CRITICAL(&s_mux);
    if (s_pending && !s_busy) {
        cmd       = s_pending_cmd;
        s_pending = false;
        s_busy    = true;
        have      = true;
    }
    portEXIT_CRITICAL(&s_mux);
    if (!have) return false;

    pk_inst_result_t res = execute_cmd_impl(&cmd);

    portENTER_CRITICAL(&s_mux);
    s_last_cmd = cmd.op;
    s_last_seq = cmd.seq;
    s_last_res = (uint8_t)res;
    s_busy     = false;
    portEXIT_CRITICAL(&s_mux);

    if (out_status) pk_inst_ctrl_snapshot(out_status);
    return true;
}

void pk_inst_ctrl_snapshot(pk_inst_status_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));

    uint8_t flags = 0;
    const float qnh = pk_qnh_get();
    out->qnh_hpa_x100 = (uint32_t)lroundf(qnh * 100.0f);
    if (pk_qnh_mode_get() == PK_QNH_MODE_MANUAL) {
        flags |= PK_INST_FLAG_QNH_MANUAL;
    }

    pk_baro_state_t baro = {0};
    if (pk_baro_get(&baro) && baro.valid) {
        flags |= PK_INST_FLAG_BARO_VALID;
        out->pressure_pa  = (baro.pressure_pa > 0.0f) ? (uint32_t)lroundf(baro.pressure_pa) : 0u;
        out->baro_alt_ft  = (int32_t)baro.alt_ft;
        out->press_alt_ft = (int32_t)baro.press_alt_ft;
        out->vs_fpm       = (int16_t)baro.vs_fpm;
    }

    pk_gps_state_t gps = {0};
    if (pk_gps_get(&gps) && gps.have_ellipsoid) {
        flags |= PK_INST_FLAG_GNSS_HAE_VALID;
        out->gnss_hae_ft = (int32_t)gps.ellipsoid_ft;
    }

    pk_imu_sample_t imu = {0};
    if (pk_imu_hardware_sample_get(&imu) && imu.valid) {
        flags |= PK_INST_FLAG_IMU_READY | PK_INST_FLAG_IMU_VALID;
        out->imu_accuracy = imu.accuracy;
    }
    pk_imu_mount_status_t mst = {0};
    pk_imu_mount_status_get(&mst);
    if (mst.yaw_locked) {
        flags |= PK_INST_FLAG_MOUNT_YAW_LOCKED;
    }
    out->mount_yaw_d10   = (int16_t)lroundf(mst.mount_yaw_deg * 10.0f);
    out->mount_align_cnt = (int16_t)(mst.align_count > 32767u ? 32767 : mst.align_count);

    portENTER_CRITICAL(&s_mux);
    if (s_busy || s_pending) flags |= PK_INST_FLAG_CMD_BUSY;
    out->last_cmd    = s_last_cmd;
    out->last_seq    = s_last_seq;
    out->last_result = s_last_res;
    portEXIT_CRITICAL(&s_mux);

    out->flags = flags;
    const char *did = pk_ble_device_id();
    const char *dnm = pk_ble_device_name();
    if (did) snprintf(out->device_id, sizeof(out->device_id), "%.12s", did);
    if (dnm) snprintf(out->device_name, sizeof(out->device_name), "%.31s", dnm);
}
