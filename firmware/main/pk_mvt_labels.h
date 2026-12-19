#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { PK_MVT_LABEL_LIMIT = 12, PK_MVT_LABEL_TEXT = 40, PK_MVT_LABEL_VIEW_LIMIT = 96 };
typedef struct {
    float x, y;
    uint32_t tile_x, tile_y;
    uint8_t priority, color;
    char text[PK_MVT_LABEL_TEXT];
} pk_mvt_label_t;

typedef struct {
    unsigned count;
    pk_mvt_label_t items[PK_MVT_LABEL_LIMIT];
} pk_mvt_labels_t;

bool pk_mvt_labels_extract(const uint8_t *data, size_t size, unsigned zoom,
                           unsigned source_zoom, uint32_t x, uint32_t y,
                           pk_mvt_labels_t *out, bool (*cancel)(void *), void *ctx);
unsigned pk_tile_loader_map_labels(unsigned zoom, int left, int top, int right,
                                   int bottom, pk_mvt_label_t *out, unsigned limit);
