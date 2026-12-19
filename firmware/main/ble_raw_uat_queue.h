#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

/* Same queue depth as the BLE UAT uplink queue. Caller serializes access. */
#define BLE_UAT_QUEUE_DEPTH 4

typedef struct {
    uint8_t len;
    uint8_t bytes[34];
} ble_raw_uat_frame_t;

typedef struct {
    ble_raw_uat_frame_t frames[BLE_UAT_QUEUE_DEPTH];
    unsigned head;
    unsigned count;
    uint32_t full_drops;
    uint32_t cleared;
} ble_raw_uat_queue_t;

static inline bool ble_raw_uat_push(ble_raw_uat_queue_t *queue,
                                   const uint8_t *bytes, size_t len)
{
    if (queue->count == BLE_UAT_QUEUE_DEPTH) {
        ++queue->full_drops;
        return false;
    }
    unsigned tail = (queue->head + queue->count) % BLE_UAT_QUEUE_DEPTH;
    queue->frames[tail].len = (uint8_t)len;
    memcpy(queue->frames[tail].bytes, bytes, len);
    ++queue->count;
    return true;
}

static inline bool ble_raw_uat_pop(ble_raw_uat_queue_t *queue,
                                  ble_raw_uat_frame_t *frame)
{
    if (queue->count == 0) return false;
    *frame = queue->frames[queue->head];
    queue->head = (queue->head + 1) % BLE_UAT_QUEUE_DEPTH;
    --queue->count;
    return true;
}

static inline void ble_raw_uat_clear(ble_raw_uat_queue_t *queue)
{
    queue->cleared += queue->count;
    queue->head = queue->count = 0;
}

typedef struct {
    uint16_t handle;
    uint32_t epoch;
} ble_raw_uat_peer_t;

static inline bool ble_raw_uat_same_peer(ble_raw_uat_peer_t sent,
                                        ble_raw_uat_peer_t current)
{
    return sent.handle == current.handle && sent.epoch == current.epoch;
}
