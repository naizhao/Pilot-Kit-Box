#include "pk_mvt.h"

#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

enum { TILE_PIXELS = 256,
       PIXEL_COUNT = TILE_PIXELS * TILE_PIXELS,
       MAX_ZOOM = 30, MAX_POINTS = 65536, MAX_CLASS_VALUES = 16384,
       MAX_GROUP_PAINTS = 8 };

typedef struct { const uint8_t *p, *end; } Bytes;
typedef struct { unsigned number, wire; uint64_t value; Bytes data; } Field;
typedef struct { float x, y; bool move; } Point;
typedef struct { float x, y, slope; int end, next; } Edge;
typedef struct { float zoom, width; } Stop;
typedef enum { PAINT_FILL, PAINT_LINE, PAINT_ROAD_CASING } PaintMode;
typedef struct {
    const char *layer;
    const char *classes[4];
    bool negate;
    unsigned geometry, min_zoom;
    PaintMode mode;
    uint32_t day, night;
    unsigned alpha;
    bool dashed;
    unsigned stop_count;
    Stop stops[6];
} Paint;

#include "pk_mvt_paint.inc"

typedef struct {
    uint32_t inv_rb;
    uint32_t inv_g;
    uint32_t rb_pre;
    uint32_t sg;
} Blend565;

typedef struct {
    const uint8_t *geo_p;
    uint32_t geo_len;
    int32_t next;
    uint8_t type;
    uint8_t bridge;
} FeatureRef;

typedef struct {
    uint16_t *pixels; /* Direct 1x1 256x256 RGB565 output (128 KiB, L2-cache resident). */
    uint8_t painted[PIXEL_COUNT / 8];
    int starts[TILE_PIXELS];
    uint8_t match_masks[MAX_CLASS_VALUES];
    uint8_t bridge_values[MAX_CLASS_VALUES / 8];
    Point *points;
    Edge *edges;
    float *cuts;
    FeatureRef *refs;
    size_t point_count, point_capacity, edge_capacity, ref_count, ref_capacity;
    float min_x, max_x, min_y, max_y;
    unsigned delta, scale, offset_x, offset_y;
    pk_mvt_cancel_fn cancel;
    void *ctx;
} Work;

static void *work_resize(void *p, size_t size)
{
#ifdef ESP_PLATFORM
    return heap_caps_realloc(p, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    return realloc(p, size);
#endif
}

static inline bool cancelled(const Work *work)
{
    return work->cancel && work->cancel(work->ctx);
}

static inline uint16_t rgb888_to_565(uint32_t c)
{
    return (uint16_t)(((c >> 8) & 0xF800u) | ((c >> 5) & 0x07E0u) | ((c >> 3) & 0x001Fu));
}

static inline Blend565 make_blend565(uint32_t fg, unsigned alpha)
{
    uint32_t inv = 255u - alpha;
    uint32_t inv_rb = (inv * 32u + 15u) / 31u;
    uint32_t inv_g  = (inv * 64u + 31u) / 63u;
    uint32_t sr = (((fg >> 16) * alpha + 128u) * 32u) / 255u;
    uint32_t sb = (((fg & 255u) * alpha + 128u) * 32u) / 255u;
    uint32_t sg = ((((fg >> 8) & 255u) * alpha + 128u) * 64u) / 255u;
    return (Blend565){ inv_rb, inv_g, (sr << 16) | sb, sg };
}

static inline uint16_t blend565(uint16_t dst, const Blend565 *b)
{
    uint32_t rb_d = (((uint32_t)dst & 0xF800u) << 5) | ((uint32_t)dst & 0x001Fu);
    uint32_t rb = (b->rb_pre + rb_d * b->inv_rb) >> 8;
    uint32_t g = (b->sg + (((uint32_t)dst >> 5) & 63u) * b->inv_g) >> 8;
    return (uint16_t)(((rb >> 5) & 0xF800u) | ((g << 5) & 0x07E0u) | (rb & 0x001Fu));
}

static inline bool varint(Bytes *b, uint64_t *out)
{
    if (b->p < b->end && !(*b->p & 128)) {
        *out = *b->p++;
        return true;
    }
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

static inline bool field(Bytes *b, Field *f)
{
    uint64_t tag, size;
    if (!varint(b, &tag) || tag < 8 || tag > UINT32_MAX) return false;
    *f = (Field){ .number = (unsigned)(tag >> 3), .wire = (unsigned)(tag & 7) };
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

static inline bool equal(Bytes b, const char *s)
{
    size_t len = strlen(s);
    return b.p && (size_t)(b.end - b.p) == len && memcmp(b.p, s, len) == 0;
}

static inline int64_t signed_delta(uint64_t v)
{
    return (int64_t)(v >> 1) ^ -(int64_t)(v & 1);
}

static inline pk_mvt_result_t point(Work *w, Point p)
{
    if (w->point_count == w->point_capacity) {
        if (w->point_capacity == MAX_POINTS) return PK_MVT_INVALID;
        size_t capacity = w->point_capacity ? 2 * w->point_capacity : 128;
        Point *points = work_resize(w->points, capacity * sizeof(*points));
        if (!points) return PK_MVT_NO_MEMORY;
        w->points = points;
        w->point_capacity = capacity;
    }
    w->points[w->point_count++] = p;
    return PK_MVT_OK;
}

static pk_mvt_result_t push_ref(Work *w, int32_t *head, int32_t *tail,
                                const uint8_t *geo_p, uint32_t geo_len,
                                uint8_t type, uint8_t bridge)
{
    if (w->ref_count == w->ref_capacity) {
        size_t capacity = w->ref_capacity ? 2 * w->ref_capacity : 256;
        FeatureRef *refs = work_resize(w->refs, capacity * sizeof(*refs));
        if (!refs) return PK_MVT_NO_MEMORY;
        w->refs = refs;
        w->ref_capacity = capacity;
    }
    int32_t idx = (int32_t)w->ref_count++;
    w->refs[idx] = (FeatureRef){
        .geo_p = geo_p,
        .geo_len = geo_len,
        .next = -1,
        .type = type,
        .bridge = bridge,
    };
    if (*tail >= 0) w->refs[*tail].next = idx;
    else *head = idx;
    *tail = idx;
    return PK_MVT_OK;
}

/* Fast integer-only geometry scan for overzoomed child tiles: validates syntax
 * and rejects features whose bounding box lies completely outside the child
 * tile before doing any float math or point buffer writes. */
static pk_mvt_result_t precheck_overzoom_bbox(Work *w, Bytes geo, unsigned extent,
                                              unsigned type, float pad_px, bool *visible)
{
    int64_t origin_x = (int64_t)w->offset_x * extent;
    int64_t origin_y = (int64_t)w->offset_y * extent;
    int64_t pad_ext = (int64_t)ceilf(pad_px * (float)extent / (float)TILE_PIXELS) + 2;
    unsigned delta = w->delta;
    int64_t vis_min_x = ((origin_x - pad_ext) >> delta) - 1;
    int64_t vis_max_x = ((origin_x + (int64_t)extent + pad_ext) >> delta) + 1;
    int64_t vis_min_y = ((origin_y - pad_ext) >> delta) - 1;
    int64_t vis_max_y = ((origin_y + (int64_t)extent + pad_ext) >> delta) + 1;

    int64_t x = 0, y = 0;
    int64_t min_x = INT64_MAX, max_x = INT64_MIN;
    int64_t min_y = INT64_MAX, max_y = INT64_MIN;
    size_t total_points = 0, path_points = 0;
    while (geo.p < geo.end) {
        uint64_t cmd;
        if (!varint(&geo, &cmd) || cmd > UINT32_MAX) return PK_MVT_INVALID;
        unsigned id = (unsigned)(cmd & 7), count = (unsigned)(cmd >> 3);
        if (!count) return PK_MVT_INVALID;
        if (id == 7) {
            if (type != 3 || count != 1 || path_points < 3) return PK_MVT_INVALID;
            path_points = 0;
            continue;
        }
        if (id == 1) {
            if (count != 1 || (type == 3 && path_points) ||
                (type == 2 && path_points == 1)) return PK_MVT_INVALID;
            path_points = 0;
        } else if (id != 2 || !path_points) {
            return PK_MVT_INVALID;
        }
        for (unsigned i = 0; i < count; ++i) {
            uint64_t dx, dy;
            if ((total_points & 63) == 0 && cancelled(w)) return PK_MVT_CANCELLED;
            if (total_points == MAX_POINTS) return PK_MVT_INVALID;
            if (!varint(&geo, &dx) || !varint(&geo, &dy) ||
                dx > UINT32_MAX || dy > UINT32_MAX) return PK_MVT_INVALID;
            x += signed_delta(dx);
            y += signed_delta(dy);
            if (x < INT32_MIN || x > INT32_MAX || y < INT32_MIN || y > INT32_MAX)
                return PK_MVT_INVALID;
            if (x < min_x) min_x = x;
            if (x > max_x) max_x = x;
            if (y < min_y) min_y = y;
            if (y > max_y) max_y = y;
            ++total_points;
            ++path_points;
        }
    }
    if (!total_points || (type == 3 && path_points) || (type == 2 && path_points < 2))
        return PK_MVT_INVALID;
    *visible = !(max_x < vis_min_x || min_x > vis_max_x ||
                 max_y < vis_min_y || min_y > vis_max_y);
    return PK_MVT_OK;
}

static pk_mvt_result_t decode_geometry(Work *w, Bytes geo, unsigned extent,
                                       unsigned type, float pad_px)
{
    w->point_count = 0;
    if (w->scale > 1) {
        bool visible = true;
        pk_mvt_result_t pre = precheck_overzoom_bbox(w, geo, extent, type, pad_px, &visible);
        if (pre != PK_MVT_OK || !visible) return pre;
    }

    int64_t origin_x = (int64_t)w->offset_x * extent;
    int64_t origin_y = (int64_t)w->offset_y * extent;
    float units = (float)TILE_PIXELS / (float)extent;
    int64_t x = 0, y = 0;
    size_t path_points = 0;
    float min_x = 1e9f, max_x = -1e9f, min_y = 1e9f, max_y = -1e9f;
    const bool native = (w->scale == 1);

    while (geo.p < geo.end) {
        uint64_t cmd;
        if (!varint(&geo, &cmd) || cmd > UINT32_MAX) return PK_MVT_INVALID;
        unsigned id = (unsigned)(cmd & 7), count = (unsigned)(cmd >> 3);
        if (!count) return PK_MVT_INVALID;
        if (id == 7) {
            if (type != 3 || count != 1 || path_points < 3) return PK_MVT_INVALID;
            path_points = 0;
            continue;
        }
        if (id == 1) {
            if (count != 1 || (type == 3 && path_points) ||
                (type == 2 && path_points == 1)) return PK_MVT_INVALID;
            path_points = 0;
        } else if (id != 2 || !path_points) {
            return PK_MVT_INVALID;
        }
        for (unsigned i = 0; i < count; ++i) {
            uint64_t dx, dy;
            if ((w->point_count & 63) == 0 && cancelled(w)) return PK_MVT_CANCELLED;
            if (!varint(&geo, &dx) || !varint(&geo, &dy) ||
                dx > UINT32_MAX || dy > UINT32_MAX) return PK_MVT_INVALID;
            x += signed_delta(dx);
            y += signed_delta(dy);
            if (x < INT32_MIN || x > INT32_MAX || y < INT32_MIN || y > INT32_MAX)
                return PK_MVT_INVALID;
            float px, py;
            if (native) {
                px = (float)(int32_t)x * units;
                py = (float)(int32_t)y * units;
            } else {
                int64_t sx64 = x * (int64_t)w->scale - origin_x;
                int64_t sy64 = y * (int64_t)w->scale - origin_y;
                px = (sx64 >= INT32_MIN && sx64 <= INT32_MAX)
                    ? ((float)(int32_t)sx64 * units) : ((float)sx64 * units);
                py = (sy64 >= INT32_MIN && sy64 <= INT32_MAX)
                    ? ((float)(int32_t)sy64 * units) : ((float)sy64 * units);
            }
            if (px < min_x) min_x = px;
            if (px > max_x) max_x = px;
            if (py < min_y) min_y = py;
            if (py > max_y) max_y = py;
            pk_mvt_result_t result = point(w, (Point){px, py, id == 1});
            if (result != PK_MVT_OK) return result;
            ++path_points;
        }
    }
    if (!w->point_count || (type == 3 && path_points) || (type == 2 && path_points < 2))
        return PK_MVT_INVALID;
    w->min_x = min_x; w->max_x = max_x;
    w->min_y = min_y; w->max_y = max_y;
    return PK_MVT_OK;
}

/* Exact branch-free replacement for ceilf(x - 0.5f) clamped to [0, 256]
 * for 1x1 pixel centers at (i + 0.5f). */
static inline int sample_index(float x)
{
    if (x <= 0.5f) return 0;
    if (x >= (float)TILE_PIXELS - 0.5f) return TILE_PIXELS;
    float u = x - 0.5f;
    int i = (int)u;
    return (u > (float)i) ? (i + 1) : i;
}

static pk_mvt_result_t fill(Work *w, uint32_t color_rgb, unsigned alpha)
{
    if (!w->point_count) return PK_MVT_OK;
    if (w->max_x <= 0.5f || w->min_x >= (float)TILE_PIXELS - 0.5f ||
        w->max_y <= 0.5f || w->min_y >= (float)TILE_PIXELS - 0.5f)
        return PK_MVT_OK;
    /* Skip sub-pixel polygons that cover no pixel center in X or Y. */
    if (sample_index(w->min_x) >= sample_index(w->max_x) ||
        sample_index(w->min_y) >= sample_index(w->max_y))
        return PK_MVT_OK;

    if (w->edge_capacity < w->point_count) {
        Edge *edges = work_resize(w->edges, w->point_capacity * sizeof(*edges));
        if (!edges) return PK_MVT_NO_MEMORY;
        w->edges = edges;
        float *cuts = work_resize(w->cuts, w->point_capacity * sizeof(*cuts));
        if (!cuts) return PK_MVT_NO_MEMORY;
        w->cuts = cuts;
        w->edge_capacity = w->point_capacity;
    }
    size_t first = 0, edges = 0;
    int low = TILE_PIXELS, high = 0;
    for (size_t i = 0; i < w->point_count; ++i) {
        if ((i & 63) == 0 && cancelled(w)) {
            if (low < high) memset(w->starts + low, 0, (size_t)(high - low) * sizeof(*w->starts));
            return PK_MVT_CANCELLED;
        }
        Point a = w->points[i];
        if (a.move) first = i;
        size_t next = i + 1;
        Point b = w->points[next < w->point_count && !w->points[next].move ? next : first];
        if (a.y > b.y) { Point swap = a; a = b; b = swap; }
        int begin = sample_index(a.y), end = sample_index(b.y);
        if (begin >= end) continue;
        w->edges[edges] = (Edge){a.x, a.y, (b.x - a.x) / (b.y - a.y), end, w->starts[begin]};
        w->starts[begin] = (int)++edges;
        if (begin < low) low = begin;
        if (end > high) high = end;
    }
    if (!edges) return PK_MVT_OK;

    int active = 0;
    const bool opaque = (alpha == 255);
    const uint16_t color565 = rgb888_to_565(color_rgb);
    const Blend565 b565 = opaque ? (Blend565){0} : make_blend565(color_rgb, alpha);

    for (int y = low; y < high; ++y) {
        if ((y & 7) == 0 && cancelled(w)) {
            memset(w->starts + y, 0, (size_t)(high - y) * sizeof(*w->starts));
            return PK_MVT_CANCELLED;
        }
        int pending = w->starts[y];
        w->starts[y] = 0;
        while (pending) {
            Edge *e = &w->edges[pending - 1];
            int next = e->next;
            e->next = active;
            active = pending;
            pending = next;
        }
        size_t count = 0;
        const float sy = (float)y + 0.5f;
        for (int *link = &active; *link;) {
            Edge *e = &w->edges[*link - 1];
            if (y >= e->end) *link = e->next;
            else {
                w->cuts[count++] = e->x + (sy - e->y) * e->slope;
                link = &e->next;
            }
        }
        if (count < 2) continue;
        if (count == 2) {
            if (w->cuts[0] > w->cuts[1]) {
                float swap = w->cuts[0]; w->cuts[0] = w->cuts[1]; w->cuts[1] = swap;
            }
        } else {
            float *cuts = w->cuts;
            for (size_t i = 1; i < count; ++i) {
                float key = cuts[i];
                size_t j = i;
                while (j > 0 && cuts[j - 1] > key) {
                    cuts[j] = cuts[j - 1];
                    --j;
                }
                cuts[j] = key;
            }
        }
        uint16_t *row = w->pixels + (size_t)y * TILE_PIXELS;
        if (opaque) {
            for (size_t i = 0; i + 1 < count; i += 2) {
                int x = sample_index(w->cuts[i]);
                int end = sample_index(w->cuts[i + 1]);
                for (; x < end; ++x) row[x] = color565;
            }
        } else {
            for (size_t i = 0; i + 1 < count; i += 2) {
                int x = sample_index(w->cuts[i]);
                int end = sample_index(w->cuts[i + 1]);
                for (; x < end; ++x) row[x] = blend565(row[x], &b565);
            }
        }
    }
    return PK_MVT_OK;
}

static inline float smaller(float a, float b) { return a < b ? a : b; }
static inline float greater(float a, float b) { return a > b ? a : b; }

/* Liang-Barsky clip of segment (x0,y0)-(x1,y1) to [0, 255.999]. */
static bool clip_segment(float *x0, float *y0, float *x1, float *y1)
{
    const float lo = 0.0f, hi = 255.999f;
    float dx = *x1 - *x0, dy = *y1 - *y0;
    float t0 = 0.0f, t1 = 1.0f;
    const float p[4] = { -dx, dx, -dy, dy };
    const float q[4] = { *x0 - lo, hi - *x0, *y0 - lo, hi - *y0 };
    for (int i = 0; i < 4; ++i) {
        if (p[i] == 0.0f) {
            if (q[i] < 0.0f) return false;
        } else {
            float r = q[i] / p[i];
            if (p[i] < 0.0f) {
                if (r > t1) return false;
                if (r > t0) t0 = r;
            } else {
                if (r < t0) return false;
                if (r < t1) t1 = r;
            }
        }
    }
    float nx0 = *x0 + t0 * dx, ny0 = *y0 + t0 * dy;
    float nx1 = *x0 + t1 * dx, ny1 = *y0 + t1 * dy;
    *x0 = nx0; *y0 = ny0; *x1 = nx1; *y1 = ny1;
    return true;
}

/* Fast gap-free integer Bresenham for thin opaque 1px lines (width < 1.44). */
static void stroke_thin_opaque(uint16_t *pixels, Point a, Point b, uint16_t color565)
{
    float fx0 = a.x, fy0 = a.y, fx1 = b.x, fy1 = b.y;
    if (!clip_segment(&fx0, &fy0, &fx1, &fy1)) return;
    int x0 = (int)fx0, y0 = (int)fy0;
    int x1 = (int)fx1, y1 = (int)fy1;
    if (x0 < 0) x0 = 0; else if (x0 >= TILE_PIXELS) x0 = TILE_PIXELS - 1;
    if (y0 < 0) y0 = 0; else if (y0 >= TILE_PIXELS) y0 = TILE_PIXELS - 1;
    if (x1 < 0) x1 = 0; else if (x1 >= TILE_PIXELS) x1 = TILE_PIXELS - 1;
    if (y1 < 0) y1 = 0; else if (y1 >= TILE_PIXELS) y1 = TILE_PIXELS - 1;

    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        pixels[(size_t)y0 * TILE_PIXELS + (size_t)x0] = color565;
        if (x0 == x1 && y0 == y1) break;
        int e2 = err * 2;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static pk_mvt_result_t stroke_segment(Work *w, Point a, Point b, float width,
                                      uint16_t color565, const Blend565 *b565,
                                      unsigned alpha, bool dashed, float *phase)
{
    if (alpha == 255 && !dashed && width < 1.44f) {
        stroke_thin_opaque(w->pixels, a, b, color565);
        return PK_MVT_OK;
    }

    float radius = width * 0.5f;
    if (radius < 0.55f) radius = 0.55f;
    float radius2 = radius * radius;
    float dx = b.x - a.x, dy = b.y - a.y;
    float length2 = dx * dx + dy * dy;
    float length = dashed ? sqrtf(length2) : 0.0f;
    float period = width * 6.0f;
    float start_phase = *phase;
    if (dashed) *phase = fmodf(*phase + length, period);

    float seg_min_x = smaller(a.x, b.x), seg_max_x = greater(a.x, b.x);
    if (seg_max_x + radius < 0.0f || seg_min_x - radius >= (float)TILE_PIXELS)
        return PK_MVT_OK;
    int y0 = sample_index(smaller(a.y, b.y) - radius);
    int y1 = sample_index(greater(a.y, b.y) + radius + 0.001f);
    if (y0 >= y1) return PK_MVT_OK;

    const float inverse = length2 > 0.0f ? (1.0f / length2) : 0.0f;
    const float inv_dy  = (dy != 0.0f) ? (1.0f / dy) : 0.0f;
    const float t_step  = dx * inverse;
    const bool fast_opaque = (alpha == 255 && !dashed);

    for (int y = y0; y < y1; ++y) {
        if ((y & 15) == 0 && cancelled(w)) return PK_MVT_CANCELLED;
        const float sy = (float)y + 0.5f - a.y;
        float left = seg_min_x, right = seg_max_x;
        if (dy != 0.0f) {
            float t0 = (sy - radius) * inv_dy, t1 = (sy + radius) * inv_dy;
            float first = greater(0.0f, smaller(t0, t1));
            float last  = smaller(1.0f, greater(t0, t1));
            if (first > last) continue;
            float x0 = a.x + dx * first, x1 = a.x + dx * last;
            left = smaller(x0, x1);
            right = greater(x0, x1);
        }
        int x_start = sample_index(left - radius);
        int x_end   = sample_index(right + radius + 0.001f);
        if (x_start >= x_end) continue;

        float sx = (float)x_start + 0.5f - a.x;
        float t_raw = (sx * dx + sy * dy) * inverse;
        uint16_t *row = w->pixels + (size_t)y * TILE_PIXELS;

        if (fast_opaque) {
            bool hit = false;
            for (int x = x_start; x < x_end; ++x, sx += 1.0f, t_raw += t_step) {
                float t = (t_raw <= 0.0f) ? 0.0f : (t_raw >= 1.0f ? 1.0f : t_raw);
                float rx = sx - t * dx, ry = sy - t * dy;
                if (rx * rx + ry * ry <= radius2) {
                    row[x] = color565;
                    hit = true;
                } else if (hit) {
                    break;
                }
            }
        } else {
            const float dash_on = width * 4.0f;
            const unsigned row_base = (unsigned)y * TILE_PIXELS;
            for (int x = x_start; x < x_end; ++x, sx += 1.0f, t_raw += t_step) {
                float t = (t_raw <= 0.0f) ? 0.0f : (t_raw >= 1.0f ? 1.0f : t_raw);
                float rx = sx - t * dx, ry = sy - t * dy;
                if (rx * rx + ry * ry > radius2) continue;
                if (dashed && fmodf(start_phase + t * length, period) >= dash_on) continue;
                if (alpha == 255) {
                    row[x] = color565;
                } else {
                    unsigned i = row_base + (unsigned)x;
                    unsigned mask = 1u << (i & 7u);
                    if (w->painted[i >> 3] & mask) continue;
                    w->painted[i >> 3] |= (uint8_t)mask;
                    row[x] = blend565(row[x], b565);
                }
            }
        }
    }
    return PK_MVT_OK;
}

static pk_mvt_result_t stroke(Work *w, unsigned type, float width, uint32_t color_rgb,
                              unsigned alpha, bool dashed)
{
    if (!w->point_count) return PK_MVT_OK;
    const float radius = greater(width * 0.5f, 0.55f);
    if (w->max_x + radius < 0.0f || w->min_x - radius >= (float)TILE_PIXELS ||
        w->max_y + radius < 0.0f || w->min_y - radius >= (float)TILE_PIXELS)
        return PK_MVT_OK;

    const uint16_t color565 = rgb888_to_565(color_rgb);
    const Blend565 b565 = (alpha == 255) ? (Blend565){0} : make_blend565(color_rgb, alpha);

    if (alpha != 255) {
        int py0 = sample_index(w->min_y - radius);
        int py1 = sample_index(w->max_y + radius + 0.001f);
        if (py0 < 0) py0 = 0;
        if (py1 > TILE_PIXELS) py1 = TILE_PIXELS;
        if (py0 < py1) {
            memset(w->painted + (size_t)py0 * (TILE_PIXELS / 8), 0,
                   (size_t)(py1 - py0) * (TILE_PIXELS / 8));
        }
    }
    float phase = 0;
    Point first = w->points[0];
    for (size_t i = 0; i < w->point_count; ++i) {
        if ((i & 63) == 0 && cancelled(w)) return PK_MVT_CANCELLED;
        Point a = w->points[i];
        if (a.move) {
            first = a;
            phase = 0;
        }
        size_t next = i + 1;
        bool close_path = next == w->point_count || w->points[next].move;
        if (close_path && type != 3) continue;
        Point b = close_path ? first : w->points[next];
        pk_mvt_result_t result = stroke_segment(w, a, b, width, color565, &b565,
                                                alpha, dashed, &phase);
        if (result != PK_MVT_OK) return result;
    }
    return PK_MVT_OK;
}

static float line_width(const Paint *p, unsigned zoom)
{
    for (unsigned i = 1; i < p->stop_count; ++i) {
        Stop a = p->stops[i - 1], b = p->stops[i];
        if (zoom <= b.zoom)
            return a.width + (b.width - a.width) * (zoom - a.zoom) / (b.zoom - a.zoom);
    }
    return p->stops[p->stop_count - 1].width;
}

typedef struct {
    Bytes bytes;
    const uint8_t *first_value;
    unsigned extent, class_key, brunnel_key, keys, values;
} Layer;

static bool value_matches_group(Bytes value, const Paint *const *group, unsigned gcount,
                                uint8_t *mask_out, bool *bridge_out)
{
    uint8_t mask = 0;
    bool bridge = false;
    while (value.p < value.end) {
        Field f;
        if (!field(&value, &f)) return false;
        if (f.number == 1 && f.wire == 2) {
            if (equal(f.data, "bridge")) bridge = true;
            for (unsigned g = 0; g < gcount; ++g) {
                const Paint *p = group[g];
                for (unsigned i = 0; i < 4 && p->classes[i]; ++i) {
                    if (equal(f.data, p->classes[i])) {
                        mask |= (uint8_t)(1u << g);
                        break;
                    }
                }
            }
        }
    }
    *mask_out = mask;
    *bridge_out = bridge;
    return true;
}

static pk_mvt_result_t render_feature(Work *w, Bytes geo, unsigned extent, unsigned type,
                                      const Paint *paint, float width, uint32_t color,
                                      bool bridge, bool night)
{
    float pad = (paint->mode != PAINT_FILL) ? greater(width * 0.5f, 0.55f) : 0.0f;
    pk_mvt_result_t result = decode_geometry(w, geo, extent, type, pad);
    if (result != PK_MVT_OK) return result;
    uint32_t feature_color = bridge ? (night ? 0xB8AB89 : 0xA08A64) : color;
    return paint->mode != PAINT_FILL
        ? stroke(w, type, width, feature_color, paint->alpha, paint->dashed)
        : fill(w, feature_color, paint->alpha);
}

/* Single-pass multi-paint layer processor: scans layer values and features
 * ONCE per unique MVT layer instead of once per paint rule (cuts protobuf
 * parsing 3-8x on landuse/landcover/water/transportation/aeroway). */
static pk_mvt_result_t paint_layer_group(Work *w, const Layer *source,
                                         const Paint *const *group, unsigned gcount,
                                         unsigned zoom, bool night)
{
    unsigned keys = source->keys, values = source->values;
    unsigned class_key = source->class_key;
    bool need_values = false;
    bool need_brunnel = false;
    bool need_tags = false;
    uint8_t paint_has_class = 0;
    uint8_t paint_negate = 0;
    uint8_t paint_road_surface = 0;
    uint32_t colors[MAX_GROUP_PAINTS];
    float widths[MAX_GROUP_PAINTS];

    for (unsigned g = 0; g < gcount; ++g) {
        const Paint *p = group[g];
        colors[g] = night ? p->night : p->day;
        widths[g] = (p->mode != PAINT_FILL) ? line_width(p, zoom) : 0.0f;
        if (p->classes[0]) {
            paint_has_class |= (uint8_t)(1u << g);
            need_values = true;
            need_tags = true;
            if (p->negate) paint_negate |= (uint8_t)(1u << g);
            if (p->mode == PAINT_LINE && strcmp(p->layer, "transportation") == 0 &&
                strcmp(p->classes[0], "rail") != 0) {
                paint_road_surface |= (uint8_t)(1u << g);
                need_brunnel = true;
            }
        }
    }

    unsigned brunnel_key = need_brunnel ? source->brunnel_key : UINT_MAX;
    uint8_t live_mask = (uint8_t)((1u << gcount) - 1u);

    if (need_values) {
        if (values > MAX_CLASS_VALUES) return PK_MVT_INVALID;
        if (class_key == UINT_MAX) {
            /* Positive class paints cannot match when layer has no "class" key. */
            live_mask &= (uint8_t)(~paint_has_class | paint_negate);
            if (!live_mask) return PK_MVT_OK;
        }
        uint8_t any_val_match = 0;
        if (values > 0) {
            if (brunnel_key != UINT_MAX) memset(w->bridge_values, 0, (values + 7) / 8);
            unsigned i = 0, fpoll = 0;
            for (Bytes scan = {source->first_value, source->bytes.end}; i < values;) {
                if ((fpoll++ & 63) == 0 && cancelled(w)) return PK_MVT_CANCELLED;
                Field f;
                if (!field(&scan, &f)) return PK_MVT_INVALID;
                if (f.number != 4 || f.wire != 2) continue;
                uint8_t vmask = 0;
                bool is_bridge = false;
                if (!value_matches_group(f.data, group, gcount, &vmask, &is_bridge))
                    return PK_MVT_INVALID;
                w->match_masks[i] = vmask;
                any_val_match |= vmask;
                if (brunnel_key != UINT_MAX && is_bridge)
                    w->bridge_values[i >> 3] |= (uint8_t)(1u << (i & 7));
                ++i;
            }
        }
        /* Prune positive class paints that matched zero values in this layer. */
        uint8_t positive_class = (uint8_t)(paint_has_class & ~paint_negate);
        live_mask &= (uint8_t)(~positive_class | any_val_match);
        if (!live_mask) return PK_MVT_OK;
    }

    /* Count how many paints remain live; if only 1, stream directly without bucketing. */
    unsigned live_count = 0, single_g = 0;
    for (unsigned g = 0; g < gcount; ++g) {
        if (live_mask & (1u << g)) { ++live_count; single_g = g; }
    }

    int32_t head[MAX_GROUP_PAINTS], tail[MAX_GROUP_PAINTS];
    for (unsigned g = 0; g < gcount; ++g) head[g] = tail[g] = -1;
    w->ref_count = 0;

    Bytes layer = source->bytes;
    unsigned n = 0;
    while (layer.p < layer.end) {
        Field item;
        if (!field(&layer, &item)) return PK_MVT_INVALID;
        if (item.number != 2 || item.wire != 2) continue;
        if ((n++ & 31) == 0 && cancelled(w)) return PK_MVT_CANCELLED;
        Bytes tags = {0}, geo = {0};
        unsigned type = 0;
        Bytes feature = item.data;
        while (feature.p < feature.end) {
            Field f;
            if (!field(&feature, &f)) return PK_MVT_INVALID;
            if (f.number == 2 && f.wire == 2) tags = f.data;
            if (f.number == 3 && f.wire == 0 && f.value <= 3) type = (unsigned)f.value;
            if (f.number == 4 && f.wire == 2) geo = f.data;
        }
        if (type < 2) continue;

        /* Pre-filter by geometry type across live paints. */
        uint8_t geom_mask = 0;
        for (unsigned g = 0; g < gcount; ++g) {
            if (!(live_mask & (1u << g))) continue;
            if (!group[g]->geometry || type == group[g]->geometry)
                geom_mask |= (uint8_t)(1u << g);
        }
        if (!geom_mask) continue;

        uint8_t hit_mask = (uint8_t)(geom_mask & ~paint_has_class);
        bool bridge = false;
        if (need_tags && (geom_mask & paint_has_class)) {
            uint8_t cls_mask = 0;
            while (tags.p && tags.p < tags.end) {
                uint64_t key, value;
                if (!varint(&tags, &key) || !varint(&tags, &value) ||
                    key >= keys || value >= values) return PK_MVT_INVALID;
                if (key == class_key) cls_mask = w->match_masks[value];
                if (key == brunnel_key)
                    bridge = (w->bridge_values[value >> 3] & (1u << (value & 7))) != 0;
            }
            uint8_t matched_class = (uint8_t)((cls_mask ^ paint_negate) & paint_has_class);
            hit_mask |= (uint8_t)(geom_mask & matched_class);
        }
        if (!hit_mask) continue;
        if (!geo.p) return PK_MVT_INVALID;

        if (live_count == 1) {
            bool is_bridge = bridge && ((paint_road_surface & (1u << single_g)) != 0);
            pk_mvt_result_t r = render_feature(w, geo, source->extent, type,
                                               group[single_g], widths[single_g],
                                               colors[single_g], is_bridge, night);
            if (r != PK_MVT_OK) return r;
        } else {
            uint32_t geo_len = (uint32_t)(geo.end - geo.p);
            for (unsigned g = 0; g < gcount; ++g) {
                if (!(hit_mask & (1u << g))) continue;
                uint8_t br = (bridge && (paint_road_surface & (1u << g))) ? 1u : 0u;
                pk_mvt_result_t r = push_ref(w, &head[g], &tail[g],
                                             geo.p, geo_len, (uint8_t)type, br);
                if (r != PK_MVT_OK) return r;
            }
        }
    }

    if (live_count > 1) {
        for (unsigned g = 0; g < gcount; ++g) {
            if (head[g] < 0) continue;
            const Paint *p = group[g];
            float width = widths[g];
            uint32_t color = colors[g];
            unsigned rn = 0;
            for (int32_t idx = head[g]; idx >= 0; idx = w->refs[idx].next) {
                if ((rn++ & 31) == 0 && cancelled(w)) return PK_MVT_CANCELLED;
                const FeatureRef *ref = &w->refs[idx];
                Bytes geo = { ref->geo_p, ref->geo_p + ref->geo_len };
                pk_mvt_result_t r = render_feature(w, geo, source->extent, ref->type,
                                                   p, width, color, ref->bridge != 0, night);
                if (r != PK_MVT_OK) return r;
            }
        }
    }
    return PK_MVT_OK;
}

static pk_mvt_result_t draw(Work *w, Bytes packet, unsigned zoom, bool night)
{
    enum { PAINT_COUNT = sizeof(paints) / sizeof(*paints) };
    Layer active[PAINT_COUNT] = {0};
    while (packet.p < packet.end) {
        Field f;
        if (!field(&packet, &f)) return PK_MVT_INVALID;
        if (f.number != 3 || f.wire != 2) continue;
        if (cancelled(w)) return PK_MVT_CANCELLED;
        Bytes name = {0}, layer = f.data;
        Layer source = {.bytes = f.data, .extent = 4096,
                        .class_key = UINT_MAX, .brunnel_key = UINT_MAX};
        bool valid_extent = true;
        unsigned version = 0;
        unsigned fields = 0;
        while (layer.p < layer.end) {
            if ((fields++ & 63) == 0 && cancelled(w)) return PK_MVT_CANCELLED;
            const uint8_t *start = layer.p;
            Field item;
            if (!field(&layer, &item)) return PK_MVT_INVALID;
            if (item.number == 3 && item.wire == 2) {
                if (equal(item.data, "class")) source.class_key = source.keys;
                if (equal(item.data, "brunnel")) source.brunnel_key = source.keys;
                ++source.keys;
            }
            if (item.number == 4 && item.wire == 2) {
                if (!source.values) source.first_value = start;
                ++source.values;
            }
            if (item.number == 5 && item.wire == 0) {
                if (!item.value || item.value > INT32_MAX) valid_extent = false;
                source.extent = (unsigned)item.value;
            }
            if (item.number == 1 && item.wire == 2) name = item.data;
            if (item.number == 15 && item.wire == 0 && item.value <= 2)
                version = (unsigned)item.value;
        }
        if (!name.p || !version) return PK_MVT_INVALID;
        for (unsigned i = 0; i < PAINT_COUNT; ++i) {
            if (zoom < paints[i].min_zoom || !equal(name, paints[i].layer)) continue;
            if (active[i].bytes.p || !valid_extent) return PK_MVT_INVALID;
            active[i] = source;
        }
    }

    uint16_t bg565 = rgb888_to_565(night ? 0x202C30 : 0xEEEEDA);
    uint32_t bg_pair = (uint32_t)bg565 | ((uint32_t)bg565 << 16);
    uint32_t *dst32 = (uint32_t *)w->pixels;
    for (size_t i = 0; i < PIXEL_COUNT / 2; ++i) dst32[i] = bg_pair;
    memset(w->starts, 0, sizeof(w->starts));

    /* Process contiguous paints sharing the same layer in one single pass. */
    for (unsigned i = 0; i < PAINT_COUNT; ) {
        if (!active[i].bytes.p) { ++i; continue; }
        const Paint *group[MAX_GROUP_PAINTS];
        unsigned gcount = 0;
        const char *layer_name = paints[i].layer;
        const Layer *src = &active[i];
        unsigned j = i;
        while (j < PAINT_COUNT && gcount < MAX_GROUP_PAINTS &&
               strcmp(paints[j].layer, layer_name) == 0) {
            if (active[j].bytes.p) group[gcount++] = &paints[j];
            ++j;
        }
        pk_mvt_result_t result = paint_layer_group(w, src, group, gcount, zoom, night);
        if (result != PK_MVT_OK) return result;
        i = j;
    }
    return PK_MVT_OK;
}

pk_mvt_result_t pk_mvt_render(const uint8_t *pbf, size_t pbf_size,
                              unsigned z, unsigned x, unsigned y,
                              unsigned source_z, unsigned source_x, unsigned source_y,
                              bool night, uint16_t *rgb565,
                              pk_mvt_cancel_fn cancel, void *ctx)
{
    if (!pbf || pbf_size > PTRDIFF_MAX || !rgb565 || z > MAX_ZOOM || source_z > z ||
        x >= (1u << z) || y >= (1u << z)) return PK_MVT_INVALID;
    unsigned delta = z - source_z;
    if ((x >> delta) != source_x || (y >> delta) != source_y) return PK_MVT_INVALID;
    if (cancel && cancel(ctx)) return PK_MVT_CANCELLED;
    Work *w = work_resize(NULL, sizeof(*w));
    if (!w) return PK_MVT_NO_MEMORY;
    w->pixels = rgb565;
    w->points = NULL;
    w->edges = NULL;
    w->cuts = NULL;
    w->refs = NULL;
    w->point_capacity = w->edge_capacity = w->ref_capacity = 0;
    w->delta = delta;
    w->scale = 1u << delta;
    w->offset_x = x - (source_x << delta);
    w->offset_y = y - (source_y << delta);
    w->cancel = cancel;
    w->ctx = ctx;
    pk_mvt_result_t result = draw(w, (Bytes){pbf, pbf + pbf_size}, z, night);
    free(w->refs);
    free(w->cuts);
    free(w->edges);
    free(w->points);
    free(w);
    return result;
}
