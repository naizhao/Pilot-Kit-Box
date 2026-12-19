#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    PK_MVT_OK,
    PK_MVT_INVALID,
    PK_MVT_NO_MEMORY,
    PK_MVT_CANCELLED,
} pk_mvt_result_t;

typedef bool (*pk_mvt_cancel_fn)(void *ctx);

/* The caller owns the uncompressed PBF and 256x256 native RGB565 output.
 * Addresses use XYZ. Source must equal or cover the requested tile.
 * Render on a worker. Style uses the requested zoom. Discard output on error.
 * An optional cancellation callback runs on the same worker. */
pk_mvt_result_t pk_mvt_render(const uint8_t *pbf, size_t pbf_size,
                              unsigned z, unsigned x, unsigned y,
                              unsigned source_z, unsigned source_x, unsigned source_y,
                              bool night, uint16_t *rgb565,
                              pk_mvt_cancel_fn cancel, void *ctx);
