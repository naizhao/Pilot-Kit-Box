#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define BLE_GDL90_ENVELOPE_HEADER 7u
#define BLE_GDL90_ENVELOPE_MIN_WIRE 26u
#define BLE_GDL90_ENVELOPE_MAX_WIRE 82u

/* Return the number of ATT payload bytes written, including the header. */
static inline size_t ble_gdl90_fragment(uint8_t *out, size_t capacity,
                                        uint16_t sequence,
                                        const uint8_t *wire, size_t length,
                                        size_t offset)
{
    if (wire == NULL || capacity <= BLE_GDL90_ENVELOPE_HEADER ||
        length < BLE_GDL90_ENVELOPE_MIN_WIRE ||
        length > BLE_GDL90_ENVELOPE_MAX_WIRE || offset >= length) return 0;

    size_t count = length - offset;
    if (count > capacity - BLE_GDL90_ENVELOPE_HEADER)
        count = capacity - BLE_GDL90_ENVELOPE_HEADER;

    out[0] = 1;
    out[1] = (uint8_t)sequence;
    out[2] = (uint8_t)(sequence >> 8);
    out[3] = (uint8_t)offset;
    out[4] = (uint8_t)(offset >> 8);
    out[5] = (uint8_t)length;
    out[6] = (uint8_t)(length >> 8);
    memcpy(out + BLE_GDL90_ENVELOPE_HEADER, wire + offset, count);
    return BLE_GDL90_ENVELOPE_HEADER + count;
}
