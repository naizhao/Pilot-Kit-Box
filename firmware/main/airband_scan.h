#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t seq, round, carrier_hz, channel_khz;
    int64_t time_ms;
    int16_t rssi_dbm_x2;
    bool valid;
} pk_airband_scan_sample_t;

typedef struct {
    uint32_t session, round, oldest_seq, latest_seq;
    uint32_t start_hz, end_hz, step_hz, dwell_ms;
    int64_t now_ms;
    bool scanning, gap;
} pk_airband_scan_status_t;

/* 同一快照下读取序号大于 after 的样本。after=0 从现存最早样本开始。 */
size_t pk_airband_scan_read(uint32_t after, pk_airband_scan_sample_t *samples,
                            size_t capacity, pk_airband_scan_status_t *status);
bool pk_airband_scan_start_default(void);
/* 返回用于硬件回读确认的本地请求号。录音冲突或非法频道返回 0。 */
uint32_t pk_airband_scan_tune(uint32_t channel_khz);
/* 停止后回读原台；用请求号查询本地调谐状态。 */
uint32_t pk_airband_scan_request_stop(uint32_t *channel_khz, uint32_t *carrier_hz);
