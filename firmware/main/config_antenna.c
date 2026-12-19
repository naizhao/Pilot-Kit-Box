/*
 * config_antenna.c — 见 config_antenna.h。
 *
 * 结构照 config_demo.c（volatile + portMUX + ensure_nvs + get/set/load），
 * NVS 类型 u8、两个 key 一个 namespace。与那边的实质差别只有一点：set 之后
 * 还要把配置推给 RP2040，因为真正接天线的开关在它那一侧。
 */
#include "config_antenna.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "adsb_link.h"
#include "adsb_link_task.h"
#include "gps.h"

static const char *TAG = "cfg_ant";

#define ANT_NVS_NAMESPACE  "pk_ant"
#define ANT_NVS_KEY_1090   "ant1090"
#define ANT_NVS_KEY_GNSS   "antgnss"
#define ANT_NVS_KEY_THRESH "th1090"
#define ANT_NVS_KEY_GNSS_MODE "gnssmode"
#define ANT_NVS_KEY_978 "ant978"

/* 默认 0/0 = 开机安全默认（板载 IFA / 外接 J2），与 rf_safety 的上电向量
 * 同一个状态——见头文件里为什么这条对齐是必需的。 */
static volatile uint8_t s_ant_1090;
static volatile uint8_t s_ant_978;
static volatile uint8_t s_ant_gnss;
static uint8_t s_gnss_mode;
static uint8_t s_actual_gnss;
static bool s_actual_gnss_known;
static uint8_t s_gnss_pending;
/* 门限按**协议编码值**存（0=用固件默认，1..100=10..1000‰），不存 permille：
 * 存原始值就得在 NVS、payload 两处各维护一次标度换算，迟早漂。 */
static volatile uint8_t s_thresh_val;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static rf_v5_config_t s_rf_v5_config;
static bool s_rf_v5_config_known;

bool pk_rf_v5_config_get(rf_v5_config_t *out)
{
    if (!out) return false;
    portENTER_CRITICAL(&s_mux);
    bool known=s_rf_v5_config_known;
    if (known) *out=s_rf_v5_config;
    portEXIT_CRITICAL(&s_mux);
    return known;
}

bool pk_rf_v5_config_set(const rf_v5_config_t *config)
{
    if (!rf_v5_config_valid(config)) return false;
    const uint8_t blob[5]={1,config->source_bits,config->gain_bits,config->bias_gnss,config->bias1090};
    nvs_handle_t h;
    esp_err_t err=nvs_open("pk_rf_v5",NVS_READWRITE,&h);
    if (err==ESP_OK) {
        err=nvs_set_blob(h,"settings",blob,sizeof blob);
        if (err==ESP_OK) err=nvs_commit(h);
        nvs_close(h);
    }
    if (err!=ESP_OK) {
        ESP_LOGW(TAG,"V5 RF save failed: %s",esp_err_to_name(err));
        return false;
    }
    portENTER_CRITICAL(&s_mux);
    s_rf_v5_config=*config;s_rf_v5_config_known=true;
    portEXIT_CRITICAL(&s_mux);
    pk_adsb_link_push_config();
    return true;
}

void pk_rf_v5_config_load(void)
{
    uint8_t blob[5]={0};size_t len=sizeof blob;
    nvs_handle_t h;
    esp_err_t err=nvs_open("pk_rf_v5",NVS_READONLY,&h);
    if (err==ESP_OK) {err=nvs_get_blob(h,"settings",blob,&len);nvs_close(h);}
    rf_v5_config_t config={blob[1],blob[2],blob[3],blob[4]};
    bool known=err==ESP_OK && len==sizeof blob && blob[0]==1 && rf_v5_config_valid(&config);
    portENTER_CRITICAL(&s_mux);
    s_rf_v5_config_known=known;
    if (known) s_rf_v5_config=config;
    portEXIT_CRITICAL(&s_mux);
    if (known || err!=ESP_ERR_NVS_NOT_FOUND) return;

    /* 2026-11-13 user-approved first configuration only. Hardware still boots
     * bias/gain OFF; RP gates the requested gain by its 100ms startup delay.
     * No V5 blob is different from a corrupt/unsupported blob or an I/O error:
     * those must never turn a previously manual OFF preference back to AUTO. */
    config=(rf_v5_config_t){.source_bits=0,.gain_bits=7,
        .bias_gnss=RF_V5_BIAS_AUTO,.bias1090=RF_V5_BIAS_AUTO};
    err=nvs_open(ANT_NVS_NAMESPACE,NVS_READONLY,&h);
    if (err==ESP_OK) {
        const char *keys[]={ANT_NVS_KEY_GNSS,ANT_NVS_KEY_1090,ANT_NVS_KEY_978};
        const uint8_t bits[]={RF_V5_GNSS_BIT,RF_V5_1090_BIT,RF_V5_978_BIT};
        for (unsigned i=0;i<3;i++) {
            uint8_t value=0;
            esp_err_t read=nvs_get_u8(h,keys[i],&value);
            if (read==ESP_ERR_NVS_NOT_FOUND) continue;
            if (read!=ESP_OK || value>1) {err=read==ESP_OK?ESP_ERR_INVALID_ARG:read;break;}
            if (i==0 ? value==0 : value==1) config.source_bits|=bits[i];
        }
        nvs_close(h);
    } else if (err==ESP_ERR_NVS_NOT_FOUND) {
        err=ESP_OK; /* No old keys: all three sources default to internal. */
    }
    if (err==ESP_OK) (void)pk_rf_v5_config_set(&config);
}

/* 幂等 NVS init，照 config_ble.c:ensure_nvs */
static void ensure_nvs(void)
{
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }
}

pk_ant_1090_t pk_ant_1090_get(void)
{
    portENTER_CRITICAL(&s_mux);
    const uint8_t v = s_ant_1090;
    portEXIT_CRITICAL(&s_mux);
    return v ? PK_ANT_1090_EXTERNAL : PK_ANT_1090_ONBOARD;
}

const char *pk_ant_1090_health_name(bool reported, bool external)
{
    if (reported) return external ? "EXT-J6" : "ONBOARD-IFA";
#if defined(CONFIG_PK_BOARD_PROFILE_V5)
    return "UNKNOWN";
#else
    return pk_ant_1090_get() == PK_ANT_1090_EXTERNAL ? "EXT-J6" : "ONBOARD-IFA";
#endif
}

pk_ant_gnss_t pk_ant_gnss_get(void)
{
    portENTER_CRITICAL(&s_mux);
    const uint8_t v = s_ant_gnss;
    portEXIT_CRITICAL(&s_mux);
    return v ? PK_ANT_GNSS_ONBOARD : PK_ANT_GNSS_EXTERNAL;
}

void pk_ant_gnss_status_get(pk_ant_gnss_status_t *out)
{
    if (!out) return;
#if defined(CONFIG_PK_BOARD_PROFILE_V5)
    pk_rf_v5_status_t rf;
    pk_adsb_rf_v5_status_get(&rf);
    out->requested = !rf.requested_known ? PK_ANT_GNSS_UNKNOWN :
        (rf.requested.source_bits & RF_V5_GNSS_BIT) ? PK_ANT_GNSS_EXTERNAL : PK_ANT_GNSS_ONBOARD;
    out->actual_known = rf.applied;
    out->actual = !rf.applied ? PK_ANT_GNSS_UNKNOWN :
        (rf.state.source_bits & RF_V5_GNSS_BIT) ? PK_ANT_GNSS_EXTERNAL : PK_ANT_GNSS_ONBOARD;
    out->request_pending = rf.pending;
#else
    portENTER_CRITICAL(&s_mux);
    out->requested = s_ant_gnss ? PK_ANT_GNSS_ONBOARD : PK_ANT_GNSS_EXTERNAL;
    out->actual = s_actual_gnss ? PK_ANT_GNSS_ONBOARD : PK_ANT_GNSS_EXTERNAL;
    out->actual_known = s_actual_gnss_known;
    out->request_pending = s_gnss_pending != 0;
    portEXIT_CRITICAL(&s_mux);
#endif
}

void pk_ant_gnss_apply_started(pk_ant_gnss_t source)
{
    bool invalidate;
    portENTER_CRITICAL(&s_mux);
    invalidate = !s_actual_gnss_known || s_actual_gnss != (uint8_t)source;
    if (s_gnss_pending != UINT8_MAX) s_gnss_pending++;
    if (invalidate) s_actual_gnss_known = false;
    portEXIT_CRITICAL(&s_mux);
    if (invalidate) pk_gps_antenna_switch_started();
}

void pk_ant_gnss_apply_confirmed(pk_ant_gnss_t source)
{
    bool changed;
    bool superseded;
    portENTER_CRITICAL(&s_mux);
    if (s_gnss_pending) s_gnss_pending--;
    superseded = s_gnss_pending != 0 &&
                 (!s_actual_gnss_known || s_actual_gnss != (uint8_t)source);
    if (superseded) {
        /* 后面还有另一帧完整配置在途，当前 ACK 只证明一个已经被后续请求
         * 覆盖的中间态；不能让 GPS 在两个 ACK 的缝隙里接纳 RF 证据。 */
        portEXIT_CRITICAL(&s_mux);
        return;
    }
    changed = !s_actual_gnss_known || s_actual_gnss != (uint8_t)source;
    s_actual_gnss = (uint8_t)source;
    s_actual_gnss_known = true;
    portEXIT_CRITICAL(&s_mux);
    if (changed) {
        pk_gps_antenna_source_confirmed(source == PK_ANT_GNSS_ONBOARD
            ? PK_GPS_SOURCE_ONBOARD : PK_GPS_SOURCE_EXTERNAL);
    }
}

void pk_ant_gnss_apply_failed(pk_ant_gnss_t source)
{
    (void)source;
    portENTER_CRITICAL(&s_mux);
    if (s_gnss_pending) s_gnss_pending--;
    s_actual_gnss_known = false;
    portEXIT_CRITICAL(&s_mux);
    pk_gps_antenna_switch_started();
}

void pk_ant_config_link_reset(void)
{
    portENTER_CRITICAL(&s_mux);
    s_actual_gnss_known = false;
    s_gnss_pending = 0;
    portEXIT_CRITICAL(&s_mux);
    pk_gps_antenna_switch_started();
}

static void save_u8(const char *key, uint8_t v)
{
    ensure_nvs();
    nvs_handle_t h;
    esp_err_t err = nvs_open(ANT_NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "nvs_open failed (%s)", esp_err_to_name(err));
        return;
    }
    err = nvs_set_u8(h, key, v);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err != ESP_OK)
        ESP_LOGW(TAG, "save %s failed (%s)", key, esp_err_to_name(err));
}

void pk_ant_1090_set(pk_ant_1090_t sel)
{
    const uint8_t v = (sel == PK_ANT_1090_EXTERNAL) ? 1 : 0;
    portENTER_CRITICAL(&s_mux);
    s_ant_1090 = v;
    portEXIT_CRITICAL(&s_mux);
    save_u8(ANT_NVS_KEY_1090, v);
    ESP_LOGI(TAG, "1090 antenna -> %s", v ? "EXTERNAL J6" : "ONBOARD IFA");
    pk_adsb_link_push_config();
}

pk_ant_978_t pk_ant_978_get(void)
{
    portENTER_CRITICAL(&s_mux);
    const uint8_t v=s_ant_978;
    portEXIT_CRITICAL(&s_mux);
    return v==1 ? PK_ANT_978_EXTERNAL : PK_ANT_978_ONBOARD;
}

void pk_ant_978_set(pk_ant_978_t sel)
{
    if (sel!=PK_ANT_978_ONBOARD && sel!=PK_ANT_978_EXTERNAL) return;
    portENTER_CRITICAL(&s_mux);
    s_ant_978=(uint8_t)sel;
    portEXIT_CRITICAL(&s_mux);
    save_u8(ANT_NVS_KEY_978,(uint8_t)sel);
    pk_adsb_link_push_config();
}

pk_gnss_mode_t pk_ant_gnss_mode_get(void)
{
    portENTER_CRITICAL(&s_mux);
    uint8_t v=s_gnss_mode;
    portEXIT_CRITICAL(&s_mux);
    return (pk_gnss_mode_t)v;
}
void pk_ant_gnss_request_get(uint8_t *source, uint8_t *mode)
{
    portENTER_CRITICAL(&s_mux);
    *source=s_ant_gnss; *mode=s_gnss_mode;
    portEXIT_CRITICAL(&s_mux);
}
void pk_ant_gnss_selection_set(pk_ant_gnss_t source, pk_gnss_mode_t mode)
{
    if (mode<PK_GNSS_AUTO || mode>PK_GNSS_PASSIVE) return;
    uint8_t v=source==PK_ANT_GNSS_ONBOARD?1:0;
    portENTER_CRITICAL(&s_mux);
    s_ant_gnss=v; s_gnss_mode=(uint8_t)mode;
    portEXIT_CRITICAL(&s_mux);
    save_u8(ANT_NVS_KEY_GNSS,v);
    save_u8(ANT_NVS_KEY_GNSS_MODE,(uint8_t)mode);
    /* Explicit action, including reselecting AUTO, starts a fresh operation. */
    pk_adsb_link_gnss_reapply();
    pk_adsb_link_push_config();
}
void pk_ant_gnss_set(pk_ant_gnss_t sel)
{
    pk_ant_gnss_selection_set(sel,pk_ant_gnss_mode_get());
}

int pk_thresh_1090_get(void)
{
    portENTER_CRITICAL(&s_mux);
    const uint8_t v = s_thresh_val;
    portEXIT_CRITICAL(&s_mux);
    const int pml = adsb_link_threshold_from_val(v);
    return pml < 0 ? 0 : pml;        /* 存坏了就退回"用固件默认" */
}

void pk_thresh_1090_set(int permille)
{
    const uint8_t v = (permille <= 0) ? 0
                                      : adsb_link_threshold_to_val(permille);
    portENTER_CRITICAL(&s_mux);
    s_thresh_val = v;
    portEXIT_CRITICAL(&s_mux);
    save_u8(ANT_NVS_KEY_THRESH, v);
    ESP_LOGI(TAG, "1090 threshold -> %d permille%s",
             v ? v * 10 : 0, v ? "" : " (RP2040 固件默认)");
    pk_adsb_link_push_config();
}

void pk_config_antenna_load(void)
{
    ensure_nvs();
    nvs_handle_t h;
    if (nvs_open(ANT_NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) {
        s_ant_1090 = 0; s_ant_978 = 0; s_ant_gnss = 0; s_gnss_mode = 0;      /* 没存过 → 开机安全默认 */
        return;
    }
    uint8_t a = 0, g = 0, t = 0, m = 0, u = 0;
    if (nvs_get_u8(h, ANT_NVS_KEY_1090, &a) != ESP_OK) a = 0;
    if (nvs_get_u8(h, ANT_NVS_KEY_GNSS, &g) != ESP_OK) g = 0;
    if (nvs_get_u8(h, ANT_NVS_KEY_THRESH, &t) != ESP_OK) t = 0;
    if (nvs_get_u8(h, ANT_NVS_KEY_GNSS_MODE, &m) != ESP_OK) m = 0;
    if (nvs_get_u8(h, ANT_NVS_KEY_978, &u) != ESP_OK) u = 0;
    nvs_close(h);
    s_ant_978 = u==1 ? 1 : 0;
    s_gnss_mode = m<=PK_GNSS_PASSIVE ? m : PK_GNSS_AUTO;
    s_ant_1090 = a ? 1 : 0;
    s_ant_gnss = g ? 1 : 0;
    /* 存坏的值不要带进运行期：越界一律退回 0（用固件默认），否则会把一个
     * 无效门限一路下发过去，而门限错了的症状是"一个包都收不到"。 */
    s_thresh_val = (adsb_link_threshold_from_val(t) < 0) ? 0 : t;
    ESP_LOGI(TAG, "antenna: 1090=%s gnss=%s thresh=%d permille",
             s_ant_1090 ? "EXTERNAL J6" : "ONBOARD IFA",
             s_ant_gnss ? "ONBOARD" : "EXTERNAL J2",
             s_thresh_val * 10);
}

size_t pk_antenna_build_config_payload(uint8_t *out, size_t cap)
{
    portENTER_CRITICAL(&s_mux);
    const uint8_t th = s_thresh_val;
    portEXIT_CRITICAL(&s_mux);
    /* 门限跟着天线一起走这条路径，握手时才会被一并重推——RP2040 不持久化
     * 配置，漏掉它的话调好的门限活不过对面一次重启。 */
    const adsb_link_cfg_item_t items[3] = {
        { ADSB_LINK_CFG_ANT_1090,  (uint8_t)pk_ant_1090_get() },
        { ADSB_LINK_CFG_ANT_GNSS,  (uint8_t)pk_ant_gnss_get() },
        { ADSB_LINK_CFG_THRESHOLD, th },
    };
    return adsb_link_config_encode(out, cap, items, 3);
}
