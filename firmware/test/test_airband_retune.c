/* Run the production capture loop against a serial BK register model and
 * injected I2S success->retune->timeout, then inspect its public snapshot.
 * cc -std=c11 -Wall -Wextra -Werror -O2 -pthread \
 * -I firmware/test/record_stubs -I firmware/test/host_stubs -I firmware/main \
 * -o /tmp/test_airband_retune firmware/test/test_airband_retune.c \
 * firmware/main/airband_bk4819.c firmware/main/airband_audio.c \
 * firmware/main/airband_pcm16.c firmware/main/airband_am_gain.c \
 * firmware/main/airband_frequency_input.c firmware/main/airband_speaker_policy.c \
 * -lm && /tmp/test_airband_retune
 */
#include <stdio.h>
#include <string.h>
#include <setjmp.h>
#include "driver/gpio.h"
#include "airband.h"
#include "airband_scan.h"
static int model_set_level(int pin,int level);
static int model_get_level(int pin);
static int model_set_direction(int pin,int mode);
static int model_set_pull_mode(int pin,int mode) { (void)pin;(void)mode;return ESP_OK; }
#define gpio_set_level model_set_level
#define gpio_get_level model_get_level
#define gpio_set_direction model_set_direction
#define gpio_set_pull_mode model_set_pull_mode
#define GPIO_PULLUP_ONLY 1
#define GPIO_NUM_29 29
#define GPIO_NUM_30 30
#define GPIO_NUM_47 47
#define GPIO_NUM_5 5
#define GPIO_NUM_22 22
#define GPIO_NUM_52 52
#define GPIO_NUM_48 48
#include "../main/airband_task.c"
static uint16_t regs[128];
static uint32_t command;
static unsigned bits,read_bit;
static int clk,data,direction;
static bool selected;
static bool reject_carrier_readback;
static int model_set_level(int pin,int level)
{
    if(pin==29) {
        if(!level) { selected=true;command=0;bits=0;read_bit=0; }
        else { if(selected && bits==24 && !(command&0x800000))regs[(command>>16)&127]=(uint16_t)command;selected=false; }
    } else if(pin==47) data=level;
    else if(pin==30) {
        if(selected && !clk && level && direction==GPIO_MODE_OUTPUT) { command=(command<<1)|(unsigned)data;bits++; }
        clk=level;
    }
    return ESP_OK;
}
static int model_get_level(int pin)
{
    (void)pin;
    const unsigned addr = command & 127u;
    const uint16_t value = regs[addr] ^ (reject_carrier_readback && addr == 0x38u ? 1u : 0u);
    return (value >> (15 - read_bit++)) & 1u;
}
static int model_set_direction(int pin,int mode) { (void)pin;direction=mode;return ESP_OK; }
static int64_t now_us;
static unsigned reads,disabled,scan_reads;
static bool fail_scan_rf;
static bool model_record_active;
static jmp_buf done;
int64_t esp_timer_get_time(void) { return now_us; }
esp_err_t i2s_channel_disable(i2s_chan_handle_t rx) { (void)rx;disabled++;return ESP_OK; }
esp_err_t i2s_channel_read(i2s_chan_handle_t rx,void *dst,size_t capacity,size_t *got,unsigned wait_ms)
{
    (void)rx;(void)wait_ms;
    if (scan_reads) {
        *got = 0;
        now_us += 250000;
        if (fail_scan_rf) reject_carrier_readback = true;
        if (--scan_reads == 0) longjmp(done, 1);
        return ESP_ERR_TIMEOUT;
    }
    if(++reads==3)longjmp(done,1);
    if(reads==1) {
        uint32_t *w=dst;
        for(size_t i=0;i<capacity/4;i+=2) { w[i]=0x00100000u; w[i+1]=0x00200000u; }
        *got=capacity;now_us=100000;
        (void)pk_airband_set_frequency(122000000u);
        return ESP_OK;
    }
    *got=0;now_us=1100000;return ESP_ERR_TIMEOUT;
}
esp_err_t pk_airband_speaker_start(void) { return ESP_OK; }
/* display.c 不在本测试的链接集里；underrun 观测计数在 host 上恒 0。 */
uint32_t pk_display_underrun_count(void) { return 0; }
bool pk_airband_speaker_submit(const int16_t *p,size_t n,bool play) { (void)p;(void)n;(void)play;return true; }
void pk_airband_speaker_set_program_playable(bool play) { (void)play; }
bool pk_airband_speaker_get(pk_airband_speaker_status_t *s) { memset(s,0,sizeof(*s));return true; }
void pk_airband_speaker_set_muted(bool muted) { (void)muted; }
bool pk_airband_speaker_is_muted(void) { return false; }
void pk_airband_speaker_set_volume(uint8_t volume) { (void)volume; }
pk_airband_speaker_test_click_t pk_airband_speaker_test_tone_action(void) { return 0; }
bool pk_airband_speaker_test_tone_active(void) { return false; }
bool pk_airband_speaker_test_tone(void) { return false; }
bool pk_airband_record_init(void) { return true; }
bool pk_airband_recording_store_start(void) { return true; }
bool pk_airband_playback_start(void) { return true; }
bool pk_airband_record_submit(const int16_t *p,size_t n,bool rf,bool sq,uint32_t channel,uint32_t carrier)
{ (void)p;(void)n;(void)rf;(void)sq;(void)channel;(void)carrier;return true; }
void pk_airband_record_get(pk_airband_record_status_t *out)
{ if(out) *out=(pk_airband_record_status_t){.active = model_record_active}; }
static const int16_t *ble_program;
static size_t ble_frames, wifi_calls;
static bool wifi_matches_ble = true;
bool ble_gatt_airband_submit(const int16_t *p,size_t n,bool valid)
{
    ble_program = valid ? p : NULL;
    ble_frames = valid ? n : 0;
    return true;
}
void pk_wifi_radio_submit(const int16_t *p, size_t n)
{
    ++wifi_calls;
    wifi_matches_ble = wifi_matches_ble && p == ble_program && n == ble_frames && n != 0;
}
void ble_gatt_airband_stream_break(void) { }
void pk_airband_config_load(void) { }
pk_airband_config_t pk_airband_config_get(void) { return (pk_airband_config_t){0}; }
void pk_airband_config_tuned(uint32_t channel,uint32_t carrier) { (void)channel;(void)carrier; }
void pk_airband_config_volume(uint8_t v) { (void)v; }
void pk_airband_config_muted(bool muted) { (void)muted; }
void pk_airband_config_squelch(bool e,int16_t t,uint16_t h) { (void)e;(void)t;(void)h; }
bool pk_airband_config_start(void) { return true; }
static int failed;
#define CHECK(c,m) do { if(!(c)){puts("FAIL: " m);failed++;} }while(0)
static int test_local_tune_completion(void)
{
    pk_airband_local_tune_status_t status;
    if (pk_airband_request_local_channel(1) != 0) return 1;
    uint32_t a = pk_airband_request_local_channel(121500);
    airband_control_t first = control_snapshot();
    if (!publish_tune_result(&first, true, first.requested_hz, true)) return 1;
    uint32_t b = pk_airband_request_local_channel(123450);
    airband_control_t second = control_snapshot();
    if (!a || !b || a == b ||
        publish_tune_result(&first, true, first.requested_hz, true) ||
        publish_tune_result(&first, false, 0, true) ||
        !pk_airband_get_local_tune_status(&status) || status.request_id != b ||
        status.state != PK_AIRBAND_LOCAL_TUNE_PENDING) return 1;
    if (publish_tune_result(&second, false, 0, true) ||
        !pk_airband_get_local_tune_status(&status) ||
        status.state != PK_AIRBAND_LOCAL_TUNE_FAILED ||
        status.confirmed_channel_khz != 121500) return 1;
    pk_airband_request_local_channel(123450);
    if (!pk_airband_set_channel(121500) ||
        !pk_airband_get_local_tune_status(&status) ||
        status.state != PK_AIRBAND_LOCAL_TUNE_SUPERSEDED) return 1;
    return 0;
}

int main(void)
{
    regs[0x67]=100;
    if(setjmp(done)==0)task(NULL);
    pk_airband_state_t snap;
    CHECK(pk_airband_get(&snap),"timeout after retune produced no snapshot");
    CHECK(disabled==2 && snap.online && snap.frequency_hz==122000000u,"fixture did not perform a real successful retune");
    CHECK(snap.audio_frames==0 && snap.audio_nonzero==0 && snap.audio_right_nonzero==0,"new station retained old raw frames");
    CHECK(snap.audio_rms==0 && snap.audio_right_rms==0,"new station retained old raw RMS");
    CHECK(snap.audio_min==0 && snap.audio_max==0 && snap.audio_right_min==0 && snap.audio_right_max==0,"new station retained old extrema");
    CHECK(snap.health!=PK_AIRBAND_HEALTH_READY,"new station with only a timeout reported READY");
    CHECK(wifi_calls == 1 && wifi_matches_ble, "WiFi must share the valid BLE program tap and skip the post-retune timeout");
    printf("%s: capture retune snapshot frames=%u RMS=%u health=%d\n",failed?"FAILED":"OK",snap.audio_frames,snap.audio_rms,snap.health);
    uint32_t rejected = pk_airband_request_local_channel(123450);
    reject_carrier_readback = true;
    reads = 2;
    if (setjmp(done) == 0) task(NULL);
    pk_airband_local_tune_status_t rejected_status;
    CHECK(pk_airband_get_local_tune_status(&rejected_status) &&
          rejected_status.request_id == rejected &&
          rejected_status.state == PK_AIRBAND_LOCAL_TUNE_FAILED &&
          rejected_status.confirmed_carrier_hz == 122000000u,
          "register readback failure must preserve last confirmed carrier");
    reject_carrier_readback = false;
    CHECK(test_local_tune_completion() == 0, "local tune completion regression");
    pk_airband_set_channel(121500);
    airband_control_t initial = control_snapshot();
    publish_tune_result(&initial, true, initial.requested_hz, true);
    model_record_active = true;
    CHECK(!pk_airband_scan_start_default() && !pk_airband_scan_tune(123450),
          "active recording must reject scan and scan tune");
    model_record_active = false;
    CHECK(pk_airband_scan_start_default(), "default scan start");
    CHECK(!pk_airband_scan_start_default(), "concurrent scan cannot replace the original station");
    pk_airband_scan_status_t scan;
    CHECK(pk_airband_scan_read(0, NULL, 0, &scan) == 0 && scan.scanning &&
          scan.round == 1 && scan.start_hz == 118000000 && scan.step_hz == 25000,
          "initial scan state must describe actual plan and empty samples");
    regs[0x67] = 160;
    scan_reads = 4;
    fail_scan_rf = true;
    if (setjmp(done) == 0) task(NULL);
    pk_airband_scan_sample_t history[3];
    size_t count = pk_airband_scan_read(0, history, 3, &scan);
    CHECK(count == 2 && !scan.scanning && history[0].valid && !history[1].valid,
          "failed second register readback must record a missing sample and abort");
    CHECK(history[0].carrier_hz == 118000000 && history[0].channel_khz == 118000 &&
          history[0].round == 1 && history[0].rssi_dbm_x2 == pk_airband_am_reference_rssi_x2(160, PK_AIRBAND_AM_GAIN_MAX_INDEX - 1) &&
          history[1].carrier_hz == 118025000 && history[0].time_ms < history[1].time_ms,
          "RF samples must carry calibrated measured power, carrier, round and measurement time");
    CHECK(pk_airband_scan_read(history[0].seq, history, 3, &scan) == 1 && !history[0].valid,
          "incremental cursor must exclude the previous sample");
    CHECK(control_snapshot().requested_channel_khz == 121500, "failed scan restores original channel");
    reject_carrier_readback = false;
    initial = control_snapshot();
    publish_tune_result(&initial, true, initial.requested_hz, true);
    CHECK(pk_airband_scan_start_default(), "restart after failure");
    uint32_t original_channel = 0, original_hz = 0;
    uint32_t restore_id = pk_airband_scan_request_stop(&original_channel, &original_hz);
    pk_airband_local_tune_status_t restore_status;
    CHECK(restore_id && original_channel == 121500 && original_hz == 121500000 &&
          pk_airband_get_local_tune_status(&restore_status) && restore_status.request_id == restore_id &&
          restore_status.state == PK_AIRBAND_LOCAL_TUNE_PENDING &&
          !pk_airband_get_confirmed_channel(&original_channel, &original_hz),
          "stop must remain pending and invalidate previous scan confirmation");
    reject_carrier_readback = true;
    scan_reads = 1;
    if (setjmp(done) == 0) task(NULL);
    CHECK(pk_airband_get_local_tune_status(&restore_status) &&
          restore_status.state == PK_AIRBAND_LOCAL_TUNE_FAILED,
          "restore register failure must never confirm stop");
    reject_carrier_readback = false;
    fail_scan_rf = false;
    restore_id = pk_airband_scan_request_stop(&original_channel, &original_hz);
    scan_reads = 1;
    if (setjmp(done) == 0) task(NULL);
    CHECK(pk_airband_get_local_tune_status(&restore_status) && restore_status.request_id == restore_id &&
          restore_status.state == PK_AIRBAND_LOCAL_TUNE_CONFIRMED &&
          restore_status.confirmed_channel_khz == 121500 && restore_status.confirmed_carrier_hz == 121500000,
          "retry must confirm real restored carrier");
    CHECK(control_snapshot().requested_channel_khz == 121500 &&
          control_snapshot().requested_hz == 121500000, "stop restores original station");
    CHECK(pk_airband_scan_start_default(), "restart scan for full-band history replay");
    uint32_t cursor = s_sequence;
    for (unsigned i = 0; i < SCAN_HISTORY_CAPACITY + 3; ++i) {
        airband_control_t ctl = control_snapshot();
        now_us += 250000;
        scan_sample(&ctl, now_us, true, -160);
    }
    count = pk_airband_scan_read(cursor, history, 3, &scan);
    CHECK(count == 3 && scan.gap && scan.round == 3 && scan.oldest_seq == cursor + 4 &&
          history[0].channel_khz == 118075 && history[0].seq == scan.oldest_seq,
          "overwritten cursor must return oldest retained sample and signal gap");
    count = pk_airband_scan_read(scan.latest_seq - 3, history, 3, &scan);
    CHECK(count == 3 && !scan.gap && history[0].channel_khz == 118000 &&
          history[0].round == 3 && history[2].channel_khz == 118050,
          "frequency rollover must advance round and preserve per-frequency values");
    return failed!=0;
}
