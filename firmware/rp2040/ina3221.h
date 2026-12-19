/* INA3221 on V5.3: CH1=J2, CH3=J6, 0.5 ohm shunts, CH2 disabled.
 * TI SBOS576C sections 8.2.1-3, 8.2.16, 8.2.19-20. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef enum {
    INA3221_VALID, INA3221_PENDING, INA3221_NOT_READY,
    INA3221_IO_ERROR, INA3221_FULL_SCALE, INA3221_NOT_INITIALIZED,
    INA3221_ID_MISMATCH
} ina3221_status_t;
typedef struct {
    int32_t current_ua, bus_mv;
    bool full_scale; /* ADC endpoint: conservatively not trusted as a measurement. */
} ina3221_channel_t;
typedef struct {
    ina3221_channel_t j2, j6;
    uint32_t sample_ms; /* Acquisition start (first CVRF read), not atomic conversion time. */
    bool valid;
} ina3221_sample_t;
typedef struct {
    bool initialized;
    unsigned phase;
    uint32_t started_ms;
    uint16_t raw[4];
} ina3221_t;
/* Initializes I2C1 GP22/23, verifies identity, writes/readbacks config 0x5127. */
ina3221_status_t ina3221_init(ina3221_t *d);
/* At most one register read per call, each transfer bounded to 1ms.
 * Continuous conversions may advance between reads: not an atomic same-cycle snapshot.
 * Pending/not-ready/error never return a valid stale measurement. */
ina3221_status_t ina3221_read(ina3221_t *d, ina3221_sample_t *out);
