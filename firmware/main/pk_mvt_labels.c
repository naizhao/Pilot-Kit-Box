#include "pk_mvt_labels.h"
#include "pfd_aa_font.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

typedef struct { const uint8_t *p, *end; } Bytes;
typedef struct { unsigned number, wire; uint64_t value; Bytes data; } Field;

static bool varint(Bytes *b, uint64_t *out)
{
    uint64_t value = 0;
    for (unsigned shift = 0; shift < 64 && b->p < b->end; shift += 7) {
        unsigned byte = *b->p++;
        if (shift == 63 && byte > 1) return false;
        value |= (uint64_t)(byte & 127) << shift;
        if (!(byte & 128)) {
            *out = value;
            return true;
        }
    }
    return false;
}

static bool field(Bytes *b, Field *f)
{
    uint64_t tag, size;
    if (!varint(b, &tag) || tag < 8 || tag > UINT32_MAX) return false;
    *f = (Field){ .number = tag >> 3, .wire = tag & 7 };
    switch (f->wire) {
    case 0: return varint(b, &f->value);
    case 1: size = 8; break;
    case 2: if (!varint(b, &size)) return false; break;
    case 5: size = 4; break;
    default: return false;
    }
    if (size > (size_t)(b->end - b->p)) return false;
    f->data = (Bytes){b->p, b->p + (size_t)size};
    b->p = f->data.end;
    return true;
}

static bool equal(Bytes b, const char *s)
{
    size_t len = strlen(s);
    return b.p && (size_t)(b.end - b.p) == len && memcmp(b.p, s, len) == 0;
}

static int64_t signed_delta(uint64_t v)
{
    return (int64_t)(v >> 1) ^ -(int64_t)(v & 1);
}

/* c14 candidate symbol layers. Coordinates are local to the requested tile. */
typedef struct {
    const char *layer, *class_name;
    uint8_t minzoom, maxzoom, minrank, maxrank, type, color, priority;
    bool ref_only;
} Rule;

static const Rule rules[] = {
    {"place","city",0,31,1,2,1,0,0,false},
    {"place","city",4,31,3,4,1,0,0,false},
    {"place","city",10,31,5,7,1,0,0,false},
    {"place","city",12,31,8,255,1,0,0,false},
    {"place","town",14,31,0,255,1,1,12,false},
    {"transportation_name","motorway",12,31,0,255,2,1,20,false},
    {"transportation_name","primary",13,31,0,255,2,1,24,false},
    {"transportation_name","secondary",14,31,0,255,2,1,28,false},
    {"transportation_name","street",16,31,0,255,2,1,32,false},
    {"aerodrome_label",NULL,10,14,0,255,1,2,10,false},
    {"aeroway","runway",12,31,0,255,2,2,16,true},
    {"poi","aerodrome",14,31,0,255,1,2,10,false},
    {"poi","airport",14,31,0,255,1,2,10,false},
    {"poi",NULL,17,31,0,255,1,1,40,false},
};

enum { KEY_CLASS, KEY_RANK, KEY_ZH, KEY_ZH_ALIAS, KEY_LATIN, KEY_EN,
       KEY_NAME, KEY_NONLATIN, KEY_IATA, KEY_REF, KEY_COUNT };
static const char *const key_names[] = {
    "class","rank","name:zh","name_zh","name:latin","name:en",
    "name","name:nonlatin","iata","ref",
};

typedef struct {
    unsigned zoom;
    double scale, origin_x, origin_y;
    bool (*cancel)(void *);
    void *ctx;
} Tile;

static bool anchor(Bytes geom, unsigned type, const Tile *tile, float *out_x, float *out_y)
{
    int64_t x = 0, y = 0;
    double old_x = 0, old_y = 0, best = 0;
    bool have_start = false, found = false;
    unsigned poll = 0;
    while (geom.p < geom.end) {
        uint64_t cmd;
        if (!varint(&geom, &cmd)) return false;
        unsigned op = cmd & 7;
        if ((op != 1 && (type != 2 || op != 2)) || cmd >> 3 == 0 ||
            (op == 2 && !have_start) || (type == 2 && op == 1 && cmd >> 3 != 1))
            return false;
        for (uint64_t n = cmd >> 3; n; --n) {
            uint64_t dx, dy;
            if ((poll++ & 63) == 0 && tile->cancel && tile->cancel(tile->ctx)) return false;
            if (!varint(&geom, &dx) || !varint(&geom, &dy) ||
                dx > UINT32_MAX || dy > UINT32_MAX) return false;
            x += signed_delta(dx);
            y += signed_delta(dy);
            if (x < INT32_MIN || x > INT32_MAX || y < INT32_MIN || y > INT32_MAX) return false;
            double px = x * tile->scale - tile->origin_x;
            double py = y * tile->scale - tile->origin_y;
            double ax = type == 1 ? px : (px + old_x) * 0.5;
            double ay = type == 1 ? py : (py + old_y) * 0.5;
            double lx = px - old_x, ly = py - old_y;
            double score = type == 1 ? 1 : lx * lx + ly * ly;
            if ((type == 1 || op == 2) && ax >= 0 && ax < 256 && ay >= 0 && ay < 256 &&
                score > best && (type == 1 || score >= 64)) {
                *out_x = ax;
                *out_y = ay;
                found = true;
                best = score;
            }
            if (op == 1) have_start = true;
            old_x = px;
            old_y = py;
        }
    }
    return found;
}

static bool label_text(Bytes s, char *out)
{
    if (!s.p || s.p == s.end || (size_t)(s.end - s.p) >= PK_MVT_LABEL_TEXT) return false;
    for (const uint8_t *p = s.p; p < s.end;) {
        unsigned cp = *p++;
        if (cp >= 32 && cp <= 126) continue;
        if (cp < 0xe0 || cp > 0xef || s.end - p < 2 ||
            (p[0] & 0xc0) != 0x80 || (p[1] & 0xc0) != 0x80) return false;
        cp = ((cp & 15) << 12) | ((p[0] & 63) << 6) | (p[1] & 63);
        p += 2;
        unsigned lo = 0, hi = PK_AA_CJK_COUNT;
        while (lo < hi) {
            unsigned mid = lo + (hi - lo)/2;
            if (pk_aa_cjk_codes[mid] < cp) lo = mid + 1;
            else hi = mid;
        }
        if (lo == PK_AA_CJK_COUNT || pk_aa_cjk_codes[lo] != cp) return false;
    }
    size_t n = s.end - s.p;
    memcpy(out, s.p, n);
    out[n] = 0;
    return true;
}

static void insert(pk_mvt_labels_t *out, const pk_mvt_label_t *label)
{
    for (unsigned j = 0; j < out->count; ++j) {
        if (strcmp(out->items[j].text, label->text) != 0) continue;
        if (out->items[j].priority <= label->priority) return;
        --out->count;
        memmove(out->items + j, out->items + j + 1,
                (out->count - j) * sizeof(*label));
        break;
    }
    unsigned i = 0;
    while (i < out->count && out->items[i].priority <= label->priority) ++i;
    if (i == PK_MVT_LABEL_LIMIT) return;
    if (out->count < PK_MVT_LABEL_LIMIT) ++out->count;
    memmove(out->items + i + 1, out->items + i, (out->count - i - 1) * sizeof(*label));
    out->items[i] = *label;
}

static unsigned numeric_rank(Field value)
{
    if (value.wire == 0 && value.number >= 4 && value.number <= 6)
        return value.value <= UINT8_MAX ? (unsigned)value.value : 0;

    if ((value.number != 2 || value.wire != 5) &&
        (value.number != 3 || value.wire != 1)) return 0;
    uint64_t ieee = 0;
    size_t size = value.data.end - value.data.p;
    for (size_t i = 0; i < size; ++i)
        ieee |= (uint64_t)value.data.p[i] << (8 * i);

    double rank;
    if (value.number == 2) {
        uint32_t bits = (uint32_t)ieee;
        float decoded;
        memcpy(&decoded, &bits, sizeof(decoded));
        rank = decoded;
    } else {
        memcpy(&rank, &ieee, sizeof(rank));
    }
    if (!(rank >= 1 && rank <= UINT8_MAX)) return 0;
    unsigned integral = (unsigned)rank;
    return rank == integral ? integral : 0;
}

static bool feature(Bytes bytes, Bytes layer_name, const Tile *tile, const unsigned *indices,
                    const Field *values, unsigned value_count, pk_mvt_labels_t *out)
{
    Bytes tags = {0}, geom = {0};
    unsigned type = 0;
    while (bytes.p < bytes.end) {
        Field f;
        if (!field(&bytes, &f)) return false;
        if (f.number == 2 && f.wire == 2) tags = f.data;
        if (f.number == 3 && f.wire == 0) type = f.value;
        if (f.number == 4 && f.wire == 2) geom = f.data;
    }
    if (!geom.p || !tags.p || (type != 1 && type != 2)) return true;
    Field props[KEY_COUNT] = {0};
    while (tags.p < tags.end) {
        uint64_t key, val;
        if (!varint(&tags, &key) || !varint(&tags, &val) || val >= value_count) return false;
        for (unsigned i = 0; i < KEY_COUNT; ++i)
            if (key == indices[i]) props[i] = values[val];
    }
    unsigned rank = numeric_rank(props[KEY_RANK]);
    for (unsigned i = 0; i < sizeof(rules) / sizeof(*rules); ++i) {
        const Rule *r = &rules[i];
        if (type != r->type || tile->zoom < r->minzoom || tile->zoom >= r->maxzoom ||
            rank < r->minrank || rank > r->maxrank || !equal(layer_name, r->layer) ||
            (r->class_name && !equal(props[KEY_CLASS].data, r->class_name))) continue;
        pk_mvt_label_t item = {.priority = r->priority + (r->priority == 0 ? rank : 0),
                               .color = r->color};
        if (out->count == PK_MVT_LABEL_LIMIT &&
            item.priority >= out->items[PK_MVT_LABEL_LIMIT - 1].priority) return true;
        bool named = !r->ref_only &&
            (label_text(props[KEY_ZH].data, item.text) ||
             label_text(props[KEY_ZH_ALIAS].data, item.text) ||
             label_text(props[KEY_LATIN].data, item.text) ||
             label_text(props[KEY_EN].data, item.text) ||
             label_text(props[KEY_NAME].data, item.text) ||
             label_text(props[KEY_NONLATIN].data, item.text) ||
             (r->color == 2 && label_text(props[KEY_IATA].data, item.text)));
        if (named && type == 1 && r->color == 2) {
            char code[PK_MVT_LABEL_TEXT];
            if (label_text(props[KEY_IATA].data, code) && strcmp(code, item.text) != 0) {
                size_t len = strlen(item.text), code_len = strlen(code);
                if (len + code_len + 3 < sizeof(item.text)) {
                    memcpy(item.text + len, " (", 2);
                    memcpy(item.text + len + 2, code, code_len);
                    item.text[len + 2 + code_len] = ')';
                    item.text[len + 3 + code_len] = 0;
                }
            }
        }
        if ((named || (type == 2 && label_text(props[KEY_REF].data, item.text))) &&
            anchor(geom, type, tile, &item.x, &item.y)) insert(out, &item);
        break;
    }
    return true;
}

static bool layer(Bytes bytes, Tile tile, pk_mvt_labels_t *out)
{
    enum { VALUE_LIMIT = 16384 };
    Bytes name = {0};
    unsigned keys = 0, value_count = 0;
    unsigned indices[KEY_COUNT];
    for (unsigned i = 0; i < KEY_COUNT; ++i) indices[i] = UINT_MAX;
    unsigned extent = 4096, polled = 0;
    for (Bytes scan = bytes; scan.p < scan.end;) {
        Field f;
        if ((polled++ & 63) == 0 && tile.cancel && tile.cancel(tile.ctx)) return false;
        if (!field(&scan, &f)) return false;
        if (f.number == 1 && f.wire == 2) name = f.data;
        if (f.number == 3 && f.wire == 2) {
            for (unsigned i = 0; i < KEY_COUNT; ++i)
                if (equal(f.data, key_names[i])) indices[i] = keys;
            ++keys;
        }
        if (f.number == 4 && f.wire == 2) ++value_count;
        if (f.number == 5 && f.wire == 0) {
            if (!f.value || f.value > INT_MAX) return false;
            extent = f.value;
        }
    }
    bool active = false;
    for (unsigned i = 0; i < sizeof(rules) / sizeof(*rules); ++i) {
        const Rule *r = &rules[i];
        if (tile.zoom >= r->minzoom && tile.zoom < r->maxzoom && equal(name, r->layer)) {
            active = true;
            break;
        }
    }
    if (!active || !value_count || value_count > VALUE_LIMIT) return true;
#ifdef ESP_PLATFORM
    Field *values = heap_caps_calloc(value_count, sizeof(*values), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    Field *values = calloc(value_count, sizeof(*values));
#endif
    if (!values) return false;
    unsigned n = 0;
    bool ok = true;
    for (Bytes scan = bytes; ok && scan.p < scan.end;) {
        Field f;
        ok = !((polled++ & 63) == 0 && tile.cancel && tile.cancel(tile.ctx)) && field(&scan, &f);
        if (ok && f.number == 4 && f.wire == 2 && f.data.p < f.data.end) {
            ok = field(&f.data, &values[n]);
            if (ok && values[n].number == 6) values[n].value = signed_delta(values[n].value);
        }
        if (ok && f.number == 4 && f.wire == 2) ++n;
    }
    tile.scale /= extent;
    for (Bytes scan = bytes; ok && scan.p < scan.end;) {
        Field f;
        ok = !((polled++ & 63) == 0 && tile.cancel && tile.cancel(tile.ctx)) && field(&scan, &f);
        if (ok && f.number == 2 && f.wire == 2)
            ok = feature(f.data, name, &tile, indices, values, value_count, out);
    }
    free(values);
    return ok;
}

bool pk_mvt_labels_extract(const uint8_t *data, size_t size, unsigned zoom,
                           unsigned source_zoom, uint32_t x, uint32_t y,
                           pk_mvt_labels_t *out, bool (*cancel)(void *), void *ctx)
{
    out->count = 0;
    if (!data || zoom > 30 || source_zoom > zoom || size > PTRDIFF_MAX) return false;
    unsigned children = 1u << (zoom - source_zoom);
    Tile tile = {.zoom = zoom, .scale = 256.0 * children,
                 .origin_x = 256.0 * (x & (children - 1)),
                 .origin_y = 256.0 * (y & (children - 1)), .cancel = cancel, .ctx = ctx};
    Bytes packet = {data, data + size};
    while (packet.p < packet.end) {
        Field f;
        if ((cancel && cancel(ctx)) || !field(&packet, &f) ||
            (f.number == 3 && f.wire == 2 && !layer(f.data, tile, out))) {
            out->count = 0;
            return false;
        }
    }
    if (cancel && cancel(ctx)) {
        out->count = 0;
        return false;
    }
    return true;
}
