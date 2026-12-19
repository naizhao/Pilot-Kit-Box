#include "wifi_sta.h"
/*
 * V4.9 AIRBAND 最小闭环：BK4819 RX-only + PCM1808 I2S 采集诊断。
 *
 * V5 uses the explicit HAT mapping in pk_board.h.
 * 实物网表（以下为 V4.9 导出 XML）：
 *   BK4819 U21: SCN=GPIO29, SCK=GPIO30, SDATA=GPIO47，EARO→PCM1808 VINL；
 *   PCM1808 U22: MCLK=GPIO5, BCK=GPIO22, LRCK=GPIO52, DOUT=GPIO48；
 *   MD0/MD1/FMT 全接 GND，因此为 slave / I2S 格式；VCC=VHF_AVCC(5V)，
 *   VDD=3V3_DIG。PAOUT 没有网络，固件还在 REG36/REG30 双重禁用发射路径。
 *
 * BK 三线时序与寄存器初始化的来源/边界见 airband_bk4819.c。PCM1808 时钟
 * 依据 TI PCM1808 Rev.B：48 kHz、SCKI=384fs、24-bit I2S。ESP-IDF 6.0.1
 * 在 ESP32-P4 上把 24-bit RX DMA 暴露为紧凑 3 byte/sample。
 */
#include "airband.h"
#include "airband_scan.h"
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#else
#define EXT_RAM_BSS_ATTR
#endif
#include "pk_board.h"
#include "airband_bk4819.h"
#include "airband_audio.h"
#include "airband_speaker.h"
#include "airband_record.h"
#include "airband_recording_store.h"
#include "airband_playback.h"
#include "airband_frequency_input.h"
#include "ble_gatt.h"
#include "config_airband.h"
#include "display.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>

#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define VHF_SCN_GPIO   GPIO_NUM_29
#define VHF_SCK_GPIO   GPIO_NUM_30
#define VHF_SDATA_GPIO PK_BOARD_VHF_SDATA_PIN
#define VHF_MCLK_GPIO  GPIO_NUM_5
#define VHF_BCK_GPIO   GPIO_NUM_22
#define VHF_LRCK_GPIO PK_BOARD_VHF_LRCK_PIN
#define VHF_DOUT_GPIO PK_BOARD_VHF_DOUT_PIN

#define AIRBAND_HZ 121500000u
#define AUDIO_RATE 48000u
#define DEFAULT_SQUELCH_DBM_X2 (-180)
#define DEFAULT_SQUELCH_HYST_X2 12u
#define BK_RETRY_INTERVAL_US 1000000LL
#define GAIN_CONTROL_INTERVAL_US 10000LL

static const char *TAG = "airband";
static i2s_chan_handle_t s_rx;
static uint32_t s_confirmed_channel;
static uint32_t s_confirmed_carrier;
static pk_airband_local_tune_status_t s_local_tune;
static portMUX_TYPE s_diag_mux = portMUX_INITIALIZER_UNLOCKED;
static pk_airband_state_t s_diag;

typedef struct {
    uint32_t requested_hz;
    uint32_t requested_channel_khz;
    uint32_t local_request_id;
    bool scanning;
    bool restore_readback;
    pk_airband_scan_plan_t scan_plan;
    uint32_t scan_session;
    int64_t scan_advance_at_us;
    uint32_t scan_wraps;
    bool squelch_enabled;
    int16_t squelch_open_dbm_x2;
    uint16_t squelch_hysteresis_db_x2;
} airband_control_t;

static airband_control_t s_control = {
    .requested_hz = AIRBAND_HZ,
    .requested_channel_khz = 121500u,
    .squelch_enabled = true,
    .squelch_open_dbm_x2 = DEFAULT_SQUELCH_DBM_X2,
    .squelch_hysteresis_db_x2 = DEFAULT_SQUELCH_HYST_X2,
};

static void supersede_local_tune_locked(void)
{
    s_control.restore_readback = false;
    s_control.local_request_id = 0;
    if (s_local_tune.state == PK_AIRBAND_LOCAL_TUNE_PENDING)
        s_local_tune.state = PK_AIRBAND_LOCAL_TUNE_SUPERSEDED;
}

static bool publish_tune_result(const airband_control_t *ctl, bool online,
                                uint32_t active_hz, bool attempted)
{
    portENTER_CRITICAL(&s_diag_mux);
    const bool current = ctl->local_request_id == s_control.local_request_id &&
                         ctl->requested_hz == s_control.requested_hz &&
                         ctl->requested_channel_khz == s_control.requested_channel_khz &&
                         ctl->scanning == s_control.scanning;
    const bool confirmed = current && online && active_hz == ctl->requested_hz;
    if (current && !online) {
        s_confirmed_carrier = 0;
        s_confirmed_channel = 0;
    } else if (confirmed) {
        s_confirmed_carrier = active_hz;
        s_confirmed_channel = ctl->requested_channel_khz;
        s_local_tune.confirmed_carrier_hz = active_hz;
        s_local_tune.confirmed_channel_khz = ctl->requested_channel_khz;
    }
    if (current && attempted) s_control.restore_readback = false;
    if (current && ctl->local_request_id &&
        s_local_tune.state == PK_AIRBAND_LOCAL_TUNE_PENDING) {
        if (confirmed)
            s_local_tune.state = PK_AIRBAND_LOCAL_TUNE_CONFIRMED;
        else if (attempted)
            s_local_tune.state = PK_AIRBAND_LOCAL_TUNE_FAILED;
    }
    portEXIT_CRITICAL(&s_diag_mux);
    return confirmed;
}

/* 与上游 BK4819 参考驱动一致：SDA 建立、SCK 高、SCK 低各等待 1 us。 */
static inline void bus_delay(void) { esp_rom_delay_us(1); }

static void write_bits(uint32_t value, unsigned bits)
{
    for (unsigned i = 0; i < bits; i++) {
        gpio_set_level(VHF_SDATA_GPIO, (value & (1u << (bits - 1u))) != 0);
        bus_delay();
        gpio_set_level(VHF_SCK_GPIO, 1);
        bus_delay();
        value <<= 1;
        gpio_set_level(VHF_SCK_GPIO, 0);
        bus_delay();
    }
}

static void reg_write(uint8_t reg, uint16_t value)
{
    gpio_set_direction(VHF_SDATA_GPIO, GPIO_MODE_OUTPUT);
    gpio_set_level(VHF_SCN_GPIO, 1);
    gpio_set_level(VHF_SCK_GPIO, 0);
    bus_delay();
    gpio_set_level(VHF_SCN_GPIO, 0);
    write_bits(reg, 8);
    bus_delay();
    write_bits(value, 16);
    bus_delay();
    gpio_set_level(VHF_SCN_GPIO, 1);
    bus_delay();
    gpio_set_level(VHF_SCK_GPIO, 1);
    gpio_set_level(VHF_SDATA_GPIO, 1);
}

static uint16_t reg_read(uint8_t reg)
{
    uint16_t value = 0;
    gpio_set_direction(VHF_SDATA_GPIO, GPIO_MODE_OUTPUT);
    gpio_set_level(VHF_SCN_GPIO, 1);
    gpio_set_level(VHF_SCK_GPIO, 0);
    bus_delay();
    gpio_set_level(VHF_SCN_GPIO, 0);
    write_bits((uint8_t)(reg | 0x80u), 8);
    gpio_set_direction(VHF_SDATA_GPIO, GPIO_MODE_INPUT);
    gpio_set_pull_mode(VHF_SDATA_GPIO, GPIO_PULLUP_ONLY);
    bus_delay();
    for (unsigned i = 0; i < 16; i++) {
        value = (uint16_t)((value << 1) | gpio_get_level(VHF_SDATA_GPIO));
        gpio_set_level(VHF_SCK_GPIO, 1);
        bus_delay();
        gpio_set_level(VHF_SCK_GPIO, 0);
        bus_delay();
    }
    gpio_set_direction(VHF_SDATA_GPIO, GPIO_MODE_OUTPUT);
    gpio_set_level(VHF_SCN_GPIO, 1);
    bus_delay();
    gpio_set_level(VHF_SCK_GPIO, 1);
    gpio_set_level(VHF_SDATA_GPIO, 1);
    return value;
}

static bool gain_reg_read(void *context, uint8_t reg, uint16_t *value)
{
    (void)context;
    *value = reg_read(reg);
    return true; /* The three-wire bus has no ACK; exact readback detects errors. */
}

static bool gain_reg_write(void *context, uint8_t reg, uint16_t value)
{
    (void)context;
    reg_write(reg, value);
    return true;
}

static const pk_airband_bk_io_t gain_io = {NULL, gain_reg_read, gain_reg_write};

static bool bk_configure(uint32_t frequency_hz)
{
    size_t n = 0;
    const pk_airband_reg_step_t *seq = pk_airband_rx_init_seq(&n);
    pk_airband_reg_step_t freq[2];
    if (!pk_airband_frequency_steps(frequency_hz, freq)) return false;

    /* 表尾三步是 RX 上电转换；频率必须先落定。 */
    for (size_t i = 0; i < n - 3; i++) {
        reg_write(seq[i].reg, seq[i].val);
        if (i == 1) vTaskDelay(pdMS_TO_TICKS(1));
    }
    reg_write(freq[0].reg, freq[0].val);
    reg_write(freq[1].reg, freq[1].val);
    for (size_t i = n - 3; i < n; i++) reg_write(seq[i].reg, seq[i].val);
    vTaskDelay(pdMS_TO_TICKS(10));

    const uint16_t r38 = reg_read(0x38), r39 = reg_read(0x39);
    const uint16_t r47 = reg_read(0x47), r30 = reg_read(0x30);
    const bool ok = r38 == freq[0].val && r39 == freq[1].val &&
                    r47 == 0x6740u && r30 == 0xBFF1u;
    if (ok) {
        ESP_LOGI(TAG,
                 "BK4819 readback: r38=%04X r39=%04X r47=%04X r30=%04X OK",
                 r38, r39, r47, r30);
    } else {
        ESP_LOGW(TAG,
                 "BK4819 readback: r38=%04X r39=%04X r47=%04X r30=%04X FAIL",
                 r38, r39, r47, r30);
    }
    return ok;
}

static bool bk_tune(uint32_t frequency_hz)
{
    pk_airband_reg_step_t tune[4];
    if (!pk_airband_rx_retune_steps(frequency_hz, tune)) return false;

    /* 只关闭/恢复 RX 链，REG36 的 PA-CTL 与 REG30 的 TX/MIC 位始终为 0。 */
    for (size_t i = 0; i < 4; i++) reg_write(tune[i].reg, tune[i].val);
    vTaskDelay(pdMS_TO_TICKS(10));

    const uint16_t r38 = reg_read(0x38), r39 = reg_read(0x39);
    const uint16_t r30 = reg_read(0x30);
    const bool ok = r38 == tune[1].val && r39 == tune[2].val &&
                    r30 == tune[3].val;
    ESP_LOGI(TAG, "tune freq=%" PRIu32 ".%03" PRIu32
             "MHz r38=%04X r39=%04X r30=%04X %s",
             frequency_hz / 1000000u, (frequency_hz % 1000000u) / 1000u,
             r38, r39, r30, ok ? "OK" : "FAIL");
    return ok;
}

static airband_control_t control_snapshot(void)
{
    airband_control_t out;
    portENTER_CRITICAL(&s_diag_mux);
    out = s_control;
    portEXIT_CRITICAL(&s_diag_mux);
    return out;
}

/* 保存两个完整的默认扫描轮次；只有 RF 任务写入，客户端按序号分批读取。 */
#define SCAN_HISTORY_CAPACITY (761u * 2u)
static EXT_RAM_BSS_ATTR pk_airband_scan_sample_t s_history[SCAN_HISTORY_CAPACITY];
static uint32_t s_sequence, s_count, s_original_hz, s_original_channel;
static const pk_airband_scan_plan_t s_default_plan = {
    .start_hz = 118000000u, .end_hz = 137000000u, .step_hz = 25000u, .dwell_ms = 250u,
};

static uint32_t s_restore_id;

static uint32_t request_tune_locked(uint32_t channel_khz, uint32_t carrier_hz)
{
    s_control.restore_readback = false;
    uint32_t id = s_local_tune.request_id + 1u;
    if (id == 0) id = 1;
    s_local_tune.request_id = id;
    s_local_tune.requested_channel_khz = channel_khz;
    s_local_tune.state = PK_AIRBAND_LOCAL_TUNE_PENDING;
    s_control.local_request_id = id;
    s_control.requested_hz = carrier_hz;
    s_control.requested_channel_khz = channel_khz;
    s_control.scanning = false;
    return id;
}

static void restore_scan_locked(void)
{
    s_restore_id = request_tune_locked(s_original_channel, s_original_hz);
    s_control.restore_readback = true;
    s_confirmed_channel = 0;
    s_confirmed_carrier = 0;
}

static void scan_sample(const airband_control_t *ctl, int64_t now, bool valid, int16_t rssi)
{
    if (!ctl->scanning) return;
    portENTER_CRITICAL(&s_diag_mux);
    if (s_control.scanning && s_control.scan_session == ctl->scan_session &&
        s_control.requested_hz == ctl->requested_hz &&
        (!valid || now >= s_control.scan_advance_at_us)) {
        uint32_t hz = ctl->requested_hz, channel = hz / 1000u, carrier = 0;
        if (!pk_airband_channel_to_carrier_hz(channel, &carrier) || carrier != hz)
            channel = 0;
        ++s_sequence;
        s_history[(s_sequence - 1u) % SCAN_HISTORY_CAPACITY] = (pk_airband_scan_sample_t){
            .seq = s_sequence, .round = ctl->scan_wraps + 1, .time_ms = now / 1000,
            .carrier_hz = hz, .channel_khz = channel, .valid = valid, .rssi_dbm_x2 = rssi,
        };
        if (s_count < SCAN_HISTORY_CAPACITY) ++s_count;
        uint32_t next;
        bool wrapped;
        if (valid && pk_airband_scan_next(&ctl->scan_plan, hz, &next, &wrapped)) {
            s_control.requested_hz = next;
            s_control.requested_channel_khz = 0;
            s_control.scan_wraps += wrapped;
            s_control.scan_advance_at_us = now + (int64_t)ctl->scan_plan.dwell_ms * 1000;
        } else {
            restore_scan_locked();
        }
    }
    portEXIT_CRITICAL(&s_diag_mux);
}

size_t pk_airband_scan_read(uint32_t after, pk_airband_scan_sample_t *samples,
                            size_t capacity, pk_airband_scan_status_t *status)
{
    if (!status) return 0;
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_diag_mux);
    uint32_t oldest = s_count ? s_sequence - s_count + 1u : 0;
    const pk_airband_scan_plan_t *p = s_control.scan_session ? &s_control.scan_plan : &s_default_plan;
    *status = (pk_airband_scan_status_t){
        .session = s_control.scan_session, .round = s_control.scan_session ? s_control.scan_wraps + 1 : 0,
        .oldest_seq = oldest, .latest_seq = s_count ? s_sequence : 0,
        .start_hz = p->start_hz, .end_hz = p->end_hz, .step_hz = p->step_hz, .dwell_ms = p->dwell_ms,
        .now_ms = now / 1000, .scanning = s_control.scanning,
        .gap = after && ((s_count && after < oldest - 1u) || after > s_sequence),
    };
    size_t count = 0;
    if (samples && s_count && (after < s_sequence || status->gap)) {
        uint32_t first = after < oldest || status->gap ? oldest : after + 1;
        count = s_sequence - first + 1;
        if (count > capacity) count = capacity;
        if (count > 32) count = 32;
        for (size_t i = 0; i < count; ++i)
            samples[i] = s_history[(first - 1u + i) % SCAN_HISTORY_CAPACITY];
    }
    portEXIT_CRITICAL(&s_diag_mux);
    return count;
}

static void scan_rearm_after_tune(uint32_t frequency_hz, int64_t now)
{
    portENTER_CRITICAL(&s_diag_mux);
    if (s_control.scanning && s_control.requested_hz == frequency_hz) {
        s_control.scan_advance_at_us =
            now + (int64_t)s_control.scan_plan.dwell_ms * 1000;
    }
    portEXIT_CRITICAL(&s_diag_mux);
}

static esp_err_t audio_init(void)
{
    /* 载板 ES8311 明确占 I2S0；PCM1808 固定 I2S1，初始化顺序不再决定端口。 */
    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1,
                                                        I2S_ROLE_MASTER);
    chan.dma_desc_num = 8;
    chan.dma_frame_num = PK_AIRBAND_I2S_DMA_FRAME_NUM;
    esp_err_t err = i2s_new_channel(&chan, NULL, &s_rx);
    if (err != ESP_OK) return err;

    i2s_std_config_t cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(
            I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = VHF_MCLK_GPIO,
            .bclk = VHF_BCK_GPIO,
            .ws = VHF_LRCK_GPIO,
            .dout = I2S_GPIO_UNUSED,
            .din = VHF_DOUT_GPIO,
            .invert_flags = { false, false, false },
        },
    };
    cfg.clk_cfg.clk_src = I2S_CLK_SRC_APLL;
    cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    cfg.slot_cfg.slot_bit_width = I2S_SLOT_BIT_WIDTH_32BIT;
    if ((err = i2s_channel_init_std_mode(s_rx, &cfg)) != ESP_OK) return err;
    return i2s_channel_enable(s_rx);
}

static void task(void *arg)
{
    (void)arg;
    bool online = false;
    bool squelch_open = false;
    uint32_t active_hz = 0;
    static uint32_t raw32[PK_AIRBAND_I2S_DMA_FRAME_NUM * 2u];
    static uint8_t samples[PK_AIRBAND_I2S_DMA_FRAME_NUM *
                    PK_AIRBAND_PACKED_STEREO_FRAME_BYTES];
    uint32_t last_raw32_l = 0, last_raw32_r = 0;
    static int16_t speaker_pcm[PK_AIRBAND_I2S_DMA_FRAME_NUM * 2u];
    static int16_t program_pcm[PK_AIRBAND_I2S_DMA_FRAME_NUM / 3u + 1u];
    static pk_airband_pcm16_t pcm16;
    pk_airband_audio_route_t audio_route;
    pk_airband_audio_route_reset(&audio_route);
    pk_airband_pcm16_reset(&pcm16);
    pk_airband_am_gain_t gain;
    pk_airband_am_gain_reset(&gain, PK_AIRBAND_AM_GAIN_MAX_INDEX, 0);
    pk_airband_bk_gain_diag_t gain_regs = {0};
    pk_airband_am_gain_reason_t last_gain_reason = PK_AIRBAND_AM_GAIN_RESET;
    pk_airband_diag_t d = {0};
    int16_t reference_rssi = 0;
    uint16_t r30_before = 0, r30_after = 0;
    uint32_t control_max_us = 0, control_max_late_us = 0, control_overruns = 0;
    int64_t control_at = 0;
    pk_airband_audio_stats_t audio;
    pk_airband_audio_stats_reset(&audio);
    uint32_t read_errors = 0;
    int64_t report_at = esp_timer_get_time() + 1000000;
    int64_t next_configure_at_us = 0;

    for (;;) {
        const int64_t before_read = esp_timer_get_time();

        airband_control_t ctl = control_snapshot();
        const bool reconfigure = !online && before_read >= next_configure_at_us;
        const bool retune = online && (ctl.requested_hz != active_hz || ctl.restore_readback);
        if (reconfigure || retune) {
            /* Retuning is an intentional clean segment boundary, not an RF
             * capture fault. */
            (void)pk_airband_record_submit(NULL,0,true,false,0,0);
            ble_gatt_airband_stream_break();
            /* ESP-IDF disable clears curr_ptr; enable resets RX msg_queue. Stop
             * capture before changing RF, so queued samples cannot be the
             * old station after the FIR has been reset. */
            pk_airband_speaker_set_program_playable(false);
            if (i2s_channel_disable(s_rx) != ESP_OK) read_errors++;
            pk_airband_audio_stats_reset(&audio);
            pk_airband_pcm16_reset(&pcm16);
            pk_airband_audio_route_reset(&audio_route);
            squelch_open = false;
            d = (pk_airband_diag_t){0};
            reference_rssi = 0;
        }
        if (!online) {
            if (before_read >= next_configure_at_us) {
                online = bk_configure(ctl.requested_hz);
                if (online) {
                    active_hz = ctl.requested_hz;
                    scan_rearm_after_tune(active_hz, esp_timer_get_time());
                } else {
                    next_configure_at_us =
                        esp_timer_get_time() + BK_RETRY_INTERVAL_US;
                }
            }
        } else if (retune) {
            online = bk_tune(ctl.requested_hz);
            if (online) {
                active_hz = ctl.requested_hz;
                scan_rearm_after_tune(active_hz, esp_timer_get_time());
            } else {
                next_configure_at_us =
                    esp_timer_get_time() + BK_RETRY_INTERVAL_US;
            }
        }

        if (reconfigure || retune) {
            /* Reset the actual hardware gain before committing the reset
             * index. On failure the previous applied index is retained. */
            if (online) online = pk_airband_bk_apply_gain(&gain_io,
                pk_airband_am_gain_reg13(PK_AIRBAND_AM_GAIN_MAX_INDEX), &gain_regs);
            if (online) {
                pk_airband_am_gain_reset(&gain, PK_AIRBAND_AM_GAIN_MAX_INDEX,
                                          esp_timer_get_time() / 1000);
                last_gain_reason = PK_AIRBAND_AM_GAIN_RESET;
            } else {
                (void)pk_airband_am_gain_update(&gain, false, 0, esp_timer_get_time() / 1000);
                next_configure_at_us = esp_timer_get_time() + BK_RETRY_INTERVAL_US;
            }
            if (i2s_channel_enable(s_rx) != ESP_OK) read_errors++;
            control_at = 0;
        }

        const int64_t control_start = esp_timer_get_time();
        if (control_start >= control_at) {
            if (control_at != 0) {
                const uint32_t late = (uint32_t)(control_start - control_at);
                if (late > control_max_late_us) control_max_late_us = late;
                if (late >= GAIN_CONTROL_INTERVAL_US) control_overruns++;
            }
            /* Keep the original deadline; skip missed slots, never run a
             * burst of release decisions after a long scheduling pause. */
            control_at += GAIN_CONTROL_INTERVAL_US;
            if (control_at <= control_start) control_at = control_start + GAIN_CONTROL_INTERVAL_US;
            if (online) {
                r30_before = reg_read(0x30);
                const uint16_t r67 = reg_read(0x67);
                r30_after = reg_read(0x30);
                online = pk_airband_decode_valid_rf(online, r30_before, r30_after,
                                                    r67, d.noise_raw, d.glitch_raw, &d);
                if (!online) gain_regs.read_errors++;
                if (online) {
                    /* This RSSI was measured at the previously applied gain,
                     * not at a newly requested gain awaiting readback. */
                    reference_rssi = pk_airband_am_reference_rssi_x2(d.rssi_raw, gain.applied_index);
                    squelch_open = pk_airband_squelch_gate(ctl.squelch_enabled,
                        squelch_open, reference_rssi, ctl.squelch_open_dbm_x2,
                        ctl.squelch_hysteresis_db_x2);
                    if (pk_airband_am_gain_update(&gain, true, d.rssi_raw, control_start / 1000)) {
                        if (pk_airband_bk_apply_gain(&gain_io,
                                pk_airband_am_gain_reg13(gain.requested_index), &gain_regs)) {
                            last_gain_reason = gain.reason;
                            pk_airband_am_gain_commit(&gain, gain.requested_index,
                                                       esp_timer_get_time() / 1000);
                        } else {
                            online = false;
                        }
                    }
                }
                if (!online) {
                    squelch_open = false;
                    reference_rssi = 0;
                    d = (pk_airband_diag_t){0};
                    (void)pk_airband_am_gain_update(&gain, false, 0, control_start / 1000);
                    last_gain_reason = PK_AIRBAND_AM_GAIN_INVALID;
                    pk_airband_pcm16_reset(&pcm16);
                    pk_airband_audio_route_reset(&audio_route);
                    pk_airband_speaker_set_program_playable(false);
                    next_configure_at_us = esp_timer_get_time() + BK_RETRY_INTERVAL_US;
                }
            }
            if (ctl.scanning)
                scan_sample(&ctl, control_start, online && active_hz == ctl.requested_hz, reference_rssi);
            const uint32_t duration = (uint32_t)(esp_timer_get_time() - control_start);
            if (duration > control_max_us) control_max_us = duration;
            if (duration >= GAIN_CONTROL_INTERVAL_US) control_overruns++;
        }

        const bool confirmed = publish_tune_result(&ctl, online, active_hz,
                                                   reconfigure || retune);
        /* Scans must never overwrite the last durable station. */
        if (confirmed && !ctl.scanning)
            pk_airband_config_tuned(ctl.requested_channel_khz, active_hz);

        size_t got_raw = 0;
        size_t got = 0;
        /* One 192-frame DMA block is 4ms. Permit it to finish instead of
         * chopping a valid block at the RF deadline (which would reset FIR
         * every 10ms). RF lateness remains bounded by this 5ms read timeout. */
        const uint32_t read_timeout_ms = 5u;
        esp_err_t err = i2s_channel_read(s_rx, raw32, sizeof(raw32), &got_raw,
                                         read_timeout_ms);
        bool pcm_valid = false;
        bool requested_playable = false;
        size_t rendered_frames = 0;
        size_t program_frames = 0;
        const bool program_open = !ctl.squelch_enabled || squelch_open;
        if (err == ESP_OK && got_raw != 0) {
            if ((got_raw % 8u) != 0 || got_raw > sizeof(raw32)) {
                read_errors++;
            } else {
                const size_t n_samples = got_raw / 4u;
                last_raw32_l = raw32[0];
                last_raw32_r = raw32[1];
                for (size_t i = 0; i < n_samples; i++) {
                    const uint32_t w = raw32[i] >> 8;
                    samples[i * 3u + 0u] = (uint8_t)(w & 0xFFu);
                    samples[i * 3u + 1u] = (uint8_t)((w >> 8) & 0xFFu);
                    samples[i * 3u + 2u] = (uint8_t)((w >> 16) & 0xFFu);
                }
                got = n_samples * 3u;
            }
        }
        if (err == ESP_OK && got != 0) {
            if (!pk_airband_audio_accumulate_packed24(samples, got, &audio)) {
                read_errors++;
            } else {
                pcm_valid = true;
                if (online) {
                    const bool muted = pk_airband_speaker_is_muted();
                    const bool had_audio = audio_route.program_gate.level_q15 != 0 &&
                                           audio_route.speaker_gate.level_q15 != 0;
                    program_frames = pk_airband_pcm16_process(&pcm16,
                        samples, got, program_pcm, sizeof(program_pcm)/sizeof(program_pcm[0]),
                        PK_AIRBAND_AUDIO_PROGRAM_GAIN);
                    rendered_frames = pk_airband_audio_route16(&audio_route,
                        program_pcm, program_frames, program_open, muted,
                        speaker_pcm, PK_AIRBAND_I2S_DMA_FRAME_NUM);
                    /* program_pcm is now a 16k mono squelched program tap.
                     * Speaker mute and local test tone cannot change it. */
                    requested_playable = (program_open && !muted) || had_audio;
                }
            }
        } else if (err != ESP_ERR_TIMEOUT) {
            read_errors++;
        }
        const bool read_ok = err == ESP_OK && got != 0;
        /* Record the shared 16k mono program before the speaker/test-tone
         * branch. Every read publishes its gate, including timeout/bad PCM. */
        /* 与扫描开始的录音检测串行。旧台最后一个 DMA 块可能在用户点击后才返回。 */
        portENTER_CRITICAL(&s_diag_mux);
        const bool allow_record = !ctl.scanning && !s_control.scanning &&
            ctl.requested_hz == s_control.requested_hz;
        (void)pk_airband_record_submit(program_pcm, program_frames, online,
            program_open && allow_record, ctl.requested_channel_khz, active_hz);
        portEXIT_CRITICAL(&s_diag_mux);
        (void)ble_gatt_airband_submit(program_pcm, program_frames,
            online && read_ok && pcm_valid && program_frames != 0);
        if (online && read_ok && pcm_valid) pk_wifi_radio_submit(program_pcm, program_frames);
        const bool capture_continuous =
            pk_airband_speaker_capture_continuous(read_ok, pcm_valid,
                                                   rendered_frames);
        if (!capture_continuous) {
            pk_airband_audio_route_reset(&audio_route);
            pk_airband_pcm16_reset(&pcm16);
        }
        const bool capture_playable = pk_airband_speaker_capture_playable(
            read_ok, pcm_valid, rendered_frames, requested_playable);
        pk_airband_speaker_set_program_playable(capture_playable);
        if (rendered_frames != 0) {
            /* 先发布节目门，再入队；关门斜坡结束后的全零块只负责清陈旧队列。 */
            (void)pk_airband_speaker_submit(
                speaker_pcm, rendered_frames, capture_playable);
        }

        const int64_t now = esp_timer_get_time();
        if (now < report_at) continue;
        report_at = now + 1000000;

        const bool rf_valid = online;
        if (online) {
            d.noise_raw = reg_read(0x65) & 0x7Fu;
            d.glitch_raw = reg_read(0x63) & 0xFFu;
        }
        ctl = control_snapshot();
        const uint32_t left_rms =
            pk_airband_audio_rms(audio.left_sum_sq, audio.frames);
        const uint32_t right_rms =
            pk_airband_audio_rms(audio.right_sum_sq, audio.frames);
        pk_airband_speaker_status_t speaker = {0};
        (void)pk_airband_speaker_get(&speaker);
        const pk_airband_state_t snap = {
            .online = online,
            .frequency_hz = online ? active_hz : 0,
            .rf = d,
            .reference_rssi_dbm_x2 = reference_rssi,
            .gain_index = gain.applied_index,
            .gain_db = pk_airband_am_gain_db(gain.applied_index),
            .gain_reason = last_gain_reason,
            .gain_regs = gain_regs,
            .gain_control_max_us = control_max_us,
            .gain_control_max_late_us = control_max_late_us,
            .gain_control_overruns = control_overruns,
            .pcm16 = pcm16.stats,
            .health = pk_airband_assess(online, audio.frames, read_errors),
            .audio_frames = audio.frames,
            .audio_nonzero = audio.left_nonzero,
            .audio_min = audio.frames ? audio.left_min : 0,
            .audio_max = audio.frames ? audio.left_max : 0,
            .audio_rms = left_rms,
            .audio_right_nonzero = audio.right_nonzero,
            .audio_right_min = audio.frames ? audio.right_min : 0,
            .audio_right_max = audio.frames ? audio.right_max : 0,
            .audio_right_rms = right_rms,
            .read_errors = read_errors,
            .speaker_online = speaker.online,
            .speaker_muted = speaker.muted,
            .speaker_tone_active = speaker.tone_active,
            .speaker_pa_enabled = speaker.pa_enabled,
            .speaker_volume = speaker.volume,
            .speaker_test_result = speaker.test_result,
            .speaker_test_expected_frames = speaker.test_expected_frames,
            .speaker_test_written_frames = speaker.test_written_frames,
            .speaker_output_frames = speaker.output_frames,
            .speaker_queue_drops = speaker.queue_drops,
            .speaker_write_errors = speaker.write_errors,
            .speaker_codec_restarts = speaker.codec_restarts,
            .speaker_queued_blocks = speaker.queued_blocks,
            .squelch_enabled = ctl.squelch_enabled,
            .squelch_open = squelch_open,
            .squelch_open_dbm_x2 = ctl.squelch_open_dbm_x2,
            .squelch_hysteresis_db_x2 = ctl.squelch_hysteresis_db_x2,
            .scanning = online && ctl.scanning,
            .scan_plan = ctl.scan_plan,
            .scan_wraps = ctl.scan_wraps,
            .updated_us = now,
        };
        portENTER_CRITICAL(&s_diag_mux);
        s_diag = snap;
        portEXIT_CRITICAL(&s_diag_mux);
        if (rf_valid) {
            ESP_LOGI(TAG,
                     "online=1 actual=%" PRIu32 ".%03" PRIu32
                     "MHz scan=%d sq_enabled=%d sq_open=%d r30=%04X "
                     "rssi=%u(%d.%sdBm) noise=%u glitch=%u frames=%" PRIu32
                     " L[nz=%" PRIu32 " min=%" PRId32 " max=%" PRId32
                     " rms=%" PRIu32 "] R[nz=%" PRIu32 " min=%" PRId32
                     " max=%" PRId32 " rms=%" PRIu32 "] raw=%08" PRIX32 "/%08" PRIX32
                     " rd_err=%" PRIu32
                     " spk=%d mute=%d pa=%d vol=%u%% out=%" PRIu32
                     " q=%" PRIu32 " drop=%" PRIu32 " wr_err=%" PRIu32,
                     snap.frequency_hz / 1000000u,
                     (snap.frequency_hz % 1000000u) / 1000u, snap.scanning,
                     ctl.squelch_enabled, squelch_open, r30_after,
                     d.rssi_raw, d.rssi_dbm_x2 / 2,
                     (d.rssi_dbm_x2 & 1) ? "5" : "0", d.noise_raw,
                     d.glitch_raw, audio.frames, audio.left_nonzero,
                     audio.frames ? audio.left_min : 0,
                     audio.frames ? audio.left_max : 0, left_rms,
                     audio.right_nonzero,
                     audio.frames ? audio.right_min : 0,
                     audio.frames ? audio.right_max : 0, right_rms,
                     last_raw32_l, last_raw32_r,
                     read_errors, speaker.online, speaker.muted,
                     speaker.pa_enabled, speaker.volume, speaker.output_frames,
                     speaker.queued_blocks, speaker.queue_drops,
                     speaker.write_errors);
        } else {
            ESP_LOGI(TAG,
                     "online=0 target=%" PRIu32 ".%03" PRIu32
                     "MHz scan_requested=%d rf=UNAVAILABLE "
                     "sq_enabled=%d sq_open=0 r30=%04X/%04X frames=%" PRIu32
                     " L_rms=%" PRIu32 " R_rms=%" PRIu32
                     " rd_err=%" PRIu32 " spk=%d mute=%d pa=%d vol=%u%%"
                     " drop=%" PRIu32 " wr_err=%" PRIu32,
                     ctl.requested_hz / 1000000u,
                     (ctl.requested_hz % 1000000u) / 1000u, ctl.scanning,
                     ctl.squelch_enabled, r30_before, r30_after,
                     audio.frames, left_rms, right_rms, read_errors,
                     speaker.online, speaker.muted, speaker.pa_enabled,
                     speaker.volume,
                     speaker.queue_drops, speaker.write_errors);
        }
        pk_airband_record_status_t record = {0};
        pk_airband_record_get(&record);
        ESP_LOGI(TAG,
                 "REC enabled=%d active=%d gap=%d q=%" PRIu32 "/%" PRIu32
                 " source_gap=%" PRIu32 " drop=%" PRIu32 "/%" PRIu32
                 " io_max=%" PRIu32 "/%" PRIu32 "us err=%" PRIu32 "/%" PRIu32 "/%" PRIu32,
                 record.enabled, record.active, record.interrupted,
                 record.queued_blocks, record.queue_high_water,
                 record.source_gaps, record.dropped_blocks,
                 record.dropped_samples, record.max_write_us,
                 record.max_sync_us, record.write_errors,
                 record.sync_errors, record.close_errors);
        pk_airband_audio_stats_reset(&audio);
        ESP_LOGI(TAG, "AM gain=%u/%ddB reason=%s obs_x2=%d ref_x2=%d r7e=%04X r13=%04X "
                 "gain_err[w=%" PRIu32 " r=%" PRIu32 "] ctrl[max=%" PRIu32 "us late=%" PRIu32
                 "us over=%" PRIu32 "] PCM16[n=%" PRIu32 " raw/pre/post=%" PRIu32 "/%" PRIu32
                 "/%" PRIu32 " rms=%" PRIu32 "/%" PRIu32 "/%" PRIu32
                 " clip=%" PRIu32 "/%" PRIu32 "/%" PRIu32 "]",
                 gain.applied_index, pk_airband_am_gain_db(gain.applied_index),
                 pk_airband_am_gain_reason_name(last_gain_reason), d.rssi_dbm_x2, reference_rssi,
                 gain_regs.reg7e, gain_regs.reg13, gain_regs.write_errors, gain_regs.read_errors,
                 control_max_us, control_max_late_us, control_overruns, pcm16.stats.output_frames,
                 pcm16.stats.raw_peak, pcm16.stats.pre_peak, pcm16.stats.post_peak,
                 pk_airband_audio_rms(pcm16.stats.raw_sum_sq, pcm16.stats.input_frames),
                 pk_airband_audio_rms(pcm16.stats.pre_sum_sq, pcm16.stats.output_frames),
                 pk_airband_audio_rms(pcm16.stats.post_sum_sq, pcm16.stats.output_frames),
                  pcm16.stats.raw_clips, pcm16.stats.pre_clips, pcm16.stats.post_clips);
        /* 内存与 DSI underrun 同窗观测（§9.5）：psram/内部各报
         * 空闲总量/最大连续块（KB）；und 是桥 ISR 累计的 underrun 次数。 */
        ESP_LOGI(TAG, "mem/underrun: psram=%uK/%uK int=%u/%u und=%lu",
                 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
                 (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) / 1024),
                 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024),
                 (unsigned long)pk_display_underrun_count());
        pk_airband_pcm16_stats_reset(&pcm16);
        control_max_us = 0;
        control_max_late_us = 0;
        read_errors = 0;
    }
}

esp_err_t pk_airband_start(void)
{
    pk_airband_config_load();
    const pk_airband_config_t saved = pk_airband_config_get();
    portENTER_CRITICAL(&s_diag_mux);
    s_control.requested_hz = saved.carrier_hz;
    s_control.requested_channel_khz = saved.channel_khz;
    s_control.squelch_enabled = saved.squelch_enabled;
    s_control.squelch_open_dbm_x2 = saved.squelch_dbm_x2;
    s_control.squelch_hysteresis_db_x2 = saved.hysteresis_db_x2;
    s_control.scanning = false;
    portEXIT_CRITICAL(&s_diag_mux);
    gpio_config_t io = {
        .pin_bit_mask = (1ULL << VHF_SCN_GPIO) | (1ULL << VHF_SCK_GPIO) |
                        (1ULL << VHF_SDATA_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&io);
    if (err != ESP_OK) return err;
    gpio_set_level(VHF_SCN_GPIO, 1);
    gpio_set_level(VHF_SCK_GPIO, 1);
    gpio_set_level(VHF_SDATA_GPIO, 1);

    if ((err = audio_init()) != ESP_OK) {
        ESP_LOGW(TAG, "PCM1808 I2S init failed: %s", esp_err_to_name(err));
        return err;
    }
    esp_err_t speaker_err = pk_airband_speaker_start();
    if (speaker_err != ESP_OK) {
        ESP_LOGW(TAG, "ES8311 speaker start failed: %s; RX diagnostics continue",
                 esp_err_to_name(speaker_err));
    }
    pk_airband_speaker_set_volume(saved.volume);
    pk_airband_speaker_set_muted(saved.muted);
    if (!pk_airband_record_init()) {
        ESP_LOGE(TAG,"cannot start AIRBAND SD recording task");
    }
    if (!pk_airband_recording_store_start()) {
        ESP_LOGE(TAG, "cannot start AIRBAND recording catalog task");
    }
    if (!pk_airband_playback_start()) {
        ESP_LOGE(TAG, "cannot start AIRBAND recording playback task");
    }
    if (!pk_airband_config_start()) {
        ESP_LOGE(TAG, "cannot start NVS persistence task");
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(task, "airband", 4096, NULL, 4, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "task started: RX-only channel %lu.%03luMHz carrier=%luHz, volume=%u mute=%u, PCM1808 48k/packed-24 stereo",
             (unsigned long)(saved.channel_khz / 1000u),
             (unsigned long)(saved.channel_khz % 1000u),
             (unsigned long)saved.carrier_hz, saved.volume, saved.muted);
    return ESP_OK;
}

bool pk_airband_get(pk_airband_state_t *out)
{
    if (out == NULL) return false;
    portENTER_CRITICAL(&s_diag_mux);
    *out = s_diag;
    portEXIT_CRITICAL(&s_diag_mux);
    if (out->updated_us == 0) {
        *out = (pk_airband_state_t){0};
        return false;
    }
    return true;
}

bool pk_airband_set_frequency(uint32_t frequency_hz)
{
    uint32_t unused;
    if (!pk_airband_frequency_word(frequency_hz, &unused)) return false;
    portENTER_CRITICAL(&s_diag_mux);
    supersede_local_tune_locked();
    s_control.requested_hz = frequency_hz;
    s_control.requested_channel_khz = 0;
    s_control.scanning = false;
    portEXIT_CRITICAL(&s_diag_mux);
    return true;
}

bool pk_airband_get_confirmed_channel(uint32_t *channel_khz, uint32_t *carrier_hz)
{
    portENTER_CRITICAL(&s_diag_mux);
    *channel_khz = s_confirmed_channel;
    *carrier_hz = s_confirmed_carrier;
    portEXIT_CRITICAL(&s_diag_mux);
    return *carrier_hz != 0;
}

static uint32_t request_channel(uint32_t channel_khz, bool protect_recording)
{
    uint32_t carrier_hz = 0;
    if (!pk_airband_channel_to_carrier_hz(channel_khz, &carrier_hz))
        return 0;
    portENTER_CRITICAL(&s_diag_mux);
    if (protect_recording) {
        pk_airband_record_status_t recording;
        pk_airband_record_get(&recording);
        if (recording.active || recording.stopping || recording.queued_blocks) {
            portEXIT_CRITICAL(&s_diag_mux);
            return 0;
        }
    }
    uint32_t id = request_tune_locked(channel_khz, carrier_hz);
    portEXIT_CRITICAL(&s_diag_mux);
    return id;
}

uint32_t pk_airband_request_local_channel(uint32_t channel_khz)
{
    return request_channel(channel_khz, false);
}

uint32_t pk_airband_scan_tune(uint32_t channel_khz)
{
    return request_channel(channel_khz, true);
}

bool pk_airband_get_local_tune_status(pk_airband_local_tune_status_t *out)
{
    if (!out) return false;
    portENTER_CRITICAL(&s_diag_mux);
    *out = s_local_tune;
    portEXIT_CRITICAL(&s_diag_mux);
    return out->request_id != 0;
}

bool pk_airband_set_channel(uint32_t channel_khz)
{
    uint32_t carrier_hz = 0;
    if (!pk_airband_channel_to_carrier_hz(channel_khz, &carrier_hz))
        return false;
    portENTER_CRITICAL(&s_diag_mux);
    supersede_local_tune_locked();
    s_control.requested_hz = carrier_hz;
    s_control.requested_channel_khz = channel_khz;
    s_control.scanning = false;
    portEXIT_CRITICAL(&s_diag_mux);
    return true;
}

bool pk_airband_scan_start(const pk_airband_scan_plan_t *plan)
{
    if (!pk_airband_scan_plan_valid(plan)) return false;
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_diag_mux);
    pk_airband_record_status_t recording;
    pk_airband_record_get(&recording);
    if (recording.active || recording.stopping || recording.queued_blocks ||
        s_control.scanning || !s_confirmed_carrier ||
        s_control.requested_hz != s_confirmed_carrier ||
        s_control.requested_channel_khz != s_confirmed_channel) {
        portEXIT_CRITICAL(&s_diag_mux);
        return false;
    }
    s_original_hz = s_confirmed_carrier;
    s_original_channel = s_confirmed_channel;
    ++s_control.scan_session;
    s_count = 0;
    supersede_local_tune_locked();
    s_control.scan_plan = *plan;
    s_control.requested_hz = plan->start_hz;
    s_control.requested_channel_khz = 0;
    s_control.scan_wraps = 0;
    s_control.scan_advance_at_us =
        now + (int64_t)plan->dwell_ms * 1000;
    s_control.scanning = true;
    portEXIT_CRITICAL(&s_diag_mux);
    return true;
}

bool pk_airband_scan_start_default(void)
{
    return pk_airband_scan_start(&s_default_plan);
}

uint32_t pk_airband_scan_request_stop(uint32_t *channel_khz, uint32_t *carrier_hz)
{
    uint32_t id = 0;
    portENTER_CRITICAL(&s_diag_mux);
    if (s_control.scanning || (s_restore_id && s_control.local_request_id == s_restore_id &&
                               s_local_tune.state != PK_AIRBAND_LOCAL_TUNE_PENDING))
        restore_scan_locked();
    if (s_restore_id && s_control.local_request_id == s_restore_id) {
        id = s_restore_id;
        if (channel_khz) *channel_khz = s_original_channel;
        if (carrier_hz) *carrier_hz = s_original_hz;
    }
    portEXIT_CRITICAL(&s_diag_mux);
    return id;
}

void pk_airband_scan_stop(void)
{
    (void)pk_airband_scan_request_stop(NULL, NULL);
}

bool pk_airband_set_squelch(int16_t open_dbm_x2,
                            uint16_t hysteresis_db_x2)
{
    if (open_dbm_x2 < -280 || open_dbm_x2 > -40 ||
        hysteresis_db_x2 > 80) {
        return false;
    }
    portENTER_CRITICAL(&s_diag_mux);
    s_control.squelch_open_dbm_x2 = open_dbm_x2;
    s_control.squelch_hysteresis_db_x2 = hysteresis_db_x2;
    const bool enabled = s_control.squelch_enabled;
    portEXIT_CRITICAL(&s_diag_mux);
    pk_airband_config_squelch(enabled, open_dbm_x2, hysteresis_db_x2);
    return true;
}

void pk_airband_set_squelch_enabled(bool enabled)
{
    portENTER_CRITICAL(&s_diag_mux);
    s_control.squelch_enabled = enabled;
    const int16_t threshold = s_control.squelch_open_dbm_x2;
    const uint16_t hysteresis = s_control.squelch_hysteresis_db_x2;
    portEXIT_CRITICAL(&s_diag_mux);
    pk_airband_config_squelch(enabled, threshold, hysteresis);
}

bool pk_airband_control_get(pk_airband_control_status_t *out)
{
    if (out == NULL) return false;
    /* Queue inspection may enter the scheduler, so take it outside the
     * s_diag_mux critical section. */
    pk_airband_speaker_status_t speaker = {0};
    const bool speaker_started = pk_airband_speaker_get(&speaker);
    portENTER_CRITICAL(&s_diag_mux);
    *out = (pk_airband_control_status_t){
        .requested_hz = s_control.requested_hz,
        .requested_channel_khz = s_control.requested_channel_khz,
        .scanning = s_control.scanning,
        .scan_plan = s_control.scan_plan,
        .squelch_enabled = s_control.squelch_enabled,
        .squelch_open_dbm_x2 = s_control.squelch_open_dbm_x2,
        .squelch_hysteresis_db_x2 = s_control.squelch_hysteresis_db_x2,
        .speaker_muted = speaker_started ? speaker.muted :
                                           pk_airband_speaker_is_muted(),
        .speaker_volume = speaker_started ? speaker.volume : 0,
    };
    portEXIT_CRITICAL(&s_diag_mux);
    return true;
}

void pk_airband_set_speaker_muted(bool muted)
{
    pk_airband_speaker_set_muted(muted);
    pk_airband_config_muted(muted);
}

void pk_airband_set_speaker_volume(uint8_t volume)
{
    pk_airband_speaker_set_volume(volume);
    pk_airband_config_volume(volume);
}

bool pk_airband_speaker_test(void)
{
    return pk_airband_speaker_test_tone();
}

pk_airband_speaker_test_click_t pk_airband_speaker_test_action(void)
{
    return pk_airband_speaker_test_tone_action();
}

bool pk_airband_speaker_test_active(void)
{
    return pk_airband_speaker_test_tone_active();
}
