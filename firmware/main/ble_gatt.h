/*
 * ble_gatt.h — Pilot Kit Box BLE GATT server.
 *
 * Brings up NimBLE on top of ESP-Hosted's virtual HCI (controller on
 * the on-board ESP32-C6, host on the ESP32-P4) and publishes a custom
 * "Pilot Kit" primary service. UUIDs 01..04 retain the deployed GDL90/time
 * contract; UUIDs 05..06 add versioned AIRBAND program audio and route control:
 *
 *   Service                   1090AD5B-0000-1000-8000-1090AD5B0000
 *   ├─ Traffic Report (NOTIFY) 1090AD5B-0000-1000-8000-1090AD5B0001
 *   │     GDL90 Msg ID 20 frames, one per tracked aircraft @ 1 Hz
 *   ├─ Heartbeat     (NOTIFY)  1090AD5B-0000-1000-8000-1090AD5B0002
 *   │     GDL90 Msg ID 00 frame @ 1 Hz; required by ForeFlight-style
 *   │     EFB apps as a keep-alive
 *   └─ Raw ts-line   (NOTIFY)  1090AD5B-0000-1000-8000-1090AD5B0003
 *         "<ts_ms> *<HEX>;" — the same shape the file/uart sinks emit;
 *         convenient fallback for clients without a GDL90 parser
 *   ├─ Time Sync     (R/W)     1090AD5B-0000-1000-8000-1090AD5B0004
 *   ├─ AIRBAND Audio (NOTIFY)  1090AD5B-0000-1000-8000-1090AD5B0005
 *   └─ Audio Control (R/W)     1090AD5B-0000-1000-8000-1090AD5B0006
 *
 * Audio is 16 kHz mono IMA-ADPCM, versioned and explicitly fragmented when
 * the negotiated ATT MTU cannot carry its 176-byte frame. Subscriptions are
 * tracked per characteristic so absent clients consume no encoder/radio time.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "airband_ble_stream.h"

typedef struct {
    bool connected, subscribed, mtu_paused;
    uint16_t mtu, stream_id, frame_seq;
    uint32_t sample_clock, encoded, sent, dropped, congested, mtu_paused_count;
    uint32_t queue_drops, current_age_ms, max_age_ms;
    pk_airband_ble_route_t route;
    uint8_t last_error;
} pk_ble_airband_status_t;

/*
 * Initialise ESP-Hosted (Bluetooth controller on C6), bring up NimBLE
 * host, register the Pilot Kit GATT service, and spawn the GDL90
 * emitter task. Safe to call only once.
 *
 * Returns ESP_OK if both hosted and NimBLE came up. On failure the
 * function logs the cause and the rest of the firmware keeps running
 * without BLE (UART + file sinks unaffected).
 */
esp_err_t ble_gatt_init(void);

/*
 * Queue a raw ts-format line (no trailing newline, NUL-terminated) for
 * notification on the Raw ts-line characteristic. Drops silently if
 * the queue is full or no peer is currently subscribed. Safe to call
 * from any task.
 *
 * The string is copied into the queue, so the caller may reuse its
 * buffer immediately after returning.
 */
void ble_gatt_notify_raw_line(const char *line);

/* Queue one corrected UAT uplink message for GDL90 Message ID 7 pass-through.
 * Exact length is required; non-blocking and bounded. Returns false when no
 * peer subscribes to the traffic stream or the queue is full. */
esp_err_t pk_gdl90_flight_start(void);

bool ble_gatt_notify_uat_uplink(const uint8_t *payload, size_t len);

/* Raw corrected MDB telemetry, controlled by the local and remote setting. */
void ble_gatt_offer_uat_mdb(const uint8_t *mdb, size_t len);
bool ble_gatt_raw_uat_enabled(void);
void ble_gatt_raw_uat_set(bool enabled);

/*
 * True if at least one BLE peer is currently connected. Cheap; safe to
 * poll from dashboard tasks.
 */
bool ble_gatt_is_connected(void);

typedef struct {
    bool     connected;
    uint16_t conn_handle;
    uint8_t  addr[6];        /* MSB-first human-readable order */
    uint8_t  addr_type;
    char     name[32];       /* GAP 0x2A00 peer device name if discovered */
    int8_t   rssi;           /* cached 1 Hz RSSI in dBm */
    bool     rssi_valid;
    uint16_t mtu;
    bool     encrypted;
    bool     bonded;
    bool     is_owner;       /* matches enrolled Airband control owner */
    bool     sub_traffic;
    bool     sub_audio;
    uint32_t connected_s;    /* elapsed seconds since connect */
} pk_ble_peer_info_t;

/* Non-blocking snapshot of the currently connected BLE peer (if any).
 * Returns true if connected, false otherwise (out is still zeroed). */
bool ble_gatt_peer_info(pk_ble_peer_info_t *out);

/* Disconnect/kick the currently connected BLE peer (Remote User Terminated).
 * Returns ESP_OK if termination was requested, ESP_ERR_INVALID_STATE if none. */
esp_err_t ble_gatt_disconnect_peer(void);

/*
 * True while the device is actively BLE advertising (i.e. after a
 * successful ble_gap_adv_start() and before the first peer connects or
 * the stack resets). Returns false once a peer has connected (NimBLE
 * stops advertising automatically on connect) or if advertising has
 * not started yet. Use ble_gatt_is_connected() to check the connected
 * state; the two flags are mutually exclusive in normal operation.
 */
bool ble_gatt_is_advertising(void);

/*
 * 当前**完整**的广播名，形如 "Pilot Kit Box-AABBCC" 或 "<用户串>-AABBCC"。
 *
 * 设置页显示的就是这一串——用户关心的是「手机上会扫到什么」，而不是自己在
 * NVS 里存了半截什么（那半截在 config_devname.h）。控制器还没同步出 MAC 时
 * 返回的是不带后缀的前缀，不会是空串。
 *
 * 返回的是内部静态缓冲。它只在 on_sync() 与 pk_ble_device_name_apply() 里被
 * 改写，两者都在 NimBLE host 任务上下文，渲染任务读到的最坏情况是「上一版
 * 的名字」，不会读到半截——名字整串由一次 snprintf 写成。
 */
const char *pk_ble_device_name(void);

/* 12-char lowercase hex P4 eFuse base MAC (shared across BLE & Wi-Fi discovery). */
const char *pk_ble_device_id(void);

/*
 * 按当前 NVS 设置重拼广播名，并把广播重开一遍让改动立刻生效。
 *
 * 设置页改完名字调它。不必重启整机：断连路径本来就会复用 start_advertising()
 * （见 ble_gatt.c 的 gap_event_cb），运行时重开广播是这个模块的既有能力。
 *
 * BLE 关闭或控制器尚未同步时是安全的空操作。
 */
void pk_ble_device_name_apply(void);

/* Capture-task hot path: bounded zero-wait copy only. pcm is the 16k mono
 * program tap after squelch and before speaker mute/test tone. */
bool ble_gatt_airband_submit(const int16_t *pcm, size_t frames, bool valid);
void ble_gatt_airband_stream_break(void);
bool ble_gatt_airband_status(pk_ble_airband_status_t *out);

/* Explicit physical authorization for owner enrollment/replacement.
 * Called only by the on-device AIRBAND page.  A tap opens the 60-second
 * window; another tap while it is active cancels it instead of extending it.
 * Returns the state after the toggle. */
bool ble_gatt_airband_owner_window_toggle(void);
uint32_t ble_gatt_airband_owner_window_remaining_s(void);

/* Request immediate 32-byte flight-plan status notification on 0x000B
 * (called on local Box UI leg change / Direct-To / HTTP update). Safe from any task. */
void ble_gatt_notify_flight_plan(void);
