/*
 * pfd_draw.c — shared 2D rasterization primitives. Extracted from pfd.c
 * so the per-widget render files can share them without duplication.
 *
 * All four routines clip against PK_DISPLAY_W / PK_DISPLAY_H. Callers
 * don't have to bounds-check before invoking.
 */

#include "pfd_draw.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "display.h"

static uint16_t rgb565_to_native(uint16_t c)
{
    return (uint16_t)((c >> 8) | (c << 8));
}

static uint16_t native_to_rgb565(uint16_t c)
{
    return (uint16_t)((c >> 8) | (c << 8));
}

static uint8_t clamp_u8(int v)
{
    if (v < 0) return 0;
    if (v > 255) return 255;
    return (uint8_t)v;
}

static int floor_to_int(float v)
{
    return (int)floorf(v);
}

static int ceil_to_int(float v)
{
    return (int)ceilf(v);
}

void pk_pfd_put_pixel(uint16_t *fb, int x, int y, uint16_t c)
{
    if (x < 0 || x >= PK_DISPLAY_W || y < 0 || y >= PK_DISPLAY_H) return;
    fb[y * PK_DISPLAY_W + x] = c;
}

void pk_pfd_blend_pixel(uint16_t *fb, int x, int y, uint16_t c, uint8_t alpha)
{
    if (alpha == 0) return;
    if (x < 0 || x >= PK_DISPLAY_W || y < 0 || y >= PK_DISPLAY_H) return;
    if (alpha == 255) {
        fb[y * PK_DISPLAY_W + x] = c;
        return;
    }

    uint16_t *dstp = fb + y * PK_DISPLAY_W + x;
    uint16_t dst = rgb565_to_native(*dstp);
    uint16_t src = rgb565_to_native(c);

    int sr = (src >> 11) & 0x1F;
    int sg = (src >>  5) & 0x3F;
    int sb =  src        & 0x1F;
    int dr = (dst >> 11) & 0x1F;
    int dg = (dst >>  5) & 0x3F;
    int db =  dst        & 0x1F;

    int a = alpha;
    int ia = 255 - a;
    int rv = sr * a + dr * ia + 127;
    int gv = sg * a + dg * ia + 127;
    int bv = sb * a + db * ia + 127;
    int r = (rv + 1 + (rv >> 8)) >> 8;
    int g = (gv + 1 + (gv >> 8)) >> 8;
    int b = (bv + 1 + (bv >> 8)) >> 8;

    *dstp = native_to_rgb565((uint16_t)((r << 11) | (g << 5) | b));
}

static uint8_t quantize_dither(uint8_t v, int levels, int threshold)
{
    int scaled = (int)v * levels;
    int q = scaled / 255;
    int rem = scaled - q * 255;
    if (q < levels && rem > threshold) ++q;
    return clamp_u8(q);
}

uint16_t pk_pfd_rgb565_dither(uint8_t r, uint8_t g, uint8_t b, int x, int y)
{
    static const uint8_t bayer4[16] = {
         0,  8,  2, 10,
        12,  4, 14,  6,
         3, 11,  1,  9,
        15,  7, 13,  5,
    };
    int cell = ((y & 3) << 2) | (x & 3);
    int threshold = ((int)bayer4[cell] * 255 + 127) / 16;
    int r5 = quantize_dither(r, 31, threshold);
    int g6 = quantize_dither(g, 63, threshold);
    int b5 = quantize_dither(b, 31, threshold);
    return native_to_rgb565((uint16_t)((r5 << 11) | (g6 << 5) | b5));
}

static inline void fill_span_u16(uint16_t *dst, int count, uint16_t c)
{
    if (count <= 0) return;
    if (((uintptr_t)dst & 2u) != 0) {
        *dst++ = c;
        --count;
    }
    const uint32_t pair = (uint32_t)c | ((uint32_t)c << 16);
    uint32_t *dst32 = (uint32_t *)dst;
    int pairs = count >> 1;
    while (pairs >= 4) {
        dst32[0] = pair;
        dst32[1] = pair;
        dst32[2] = pair;
        dst32[3] = pair;
        dst32 += 4;
        pairs -= 4;
    }
    while (pairs-- > 0) *dst32++ = pair;
    if (count & 1) *(uint16_t *)dst32 = c;
}

void pk_pfd_fill_rect(uint16_t *fb, int x0, int y0, int x1, int y1, uint16_t c)
{
    if (x0 < 0) x0 = 0;
    if (x1 > PK_DISPLAY_W) x1 = PK_DISPLAY_W;
    if (y0 < 0) y0 = 0;
    if (y1 > PK_DISPLAY_H) y1 = PK_DISPLAY_H;
    const int span = x1 - x0;
    if (span <= 0 || y1 <= y0) return;
    for (int y = y0; y < y1; ++y) {
        fill_span_u16(fb + y * PK_DISPLAY_W + x0, span, c);
    }
}

/* 4x4 子像素采样角部覆盖率。采样点使用 1/8 像素定点坐标，避免浮点和
 * sqrt；先用整数包围盒快筛全内(=255)与全外(=0)像素，仅圆弧边缘跑 4×4。 */
static inline uint8_t rounded_corner_coverage(int col, int row, int w, int h, int r)
{
    const bool left = col < r, right = col >= w - r;
    const bool top = row < r, bottom = row >= h - r;
    if ((!left && !right) || (!top && !bottom)) return 255;

    const int cx = left ? r : (w - r);
    const int cy = top  ? r : (h - r);
    const int far_dx  = left ? (cx - col) : (col + 1 - cx);
    const int far_dy  = top  ? (cy - row) : (row + 1 - cy);
    const int r2 = r * r;
    if (far_dx * far_dx + far_dy * far_dy <= r2) return 255;
    const int near_dx = far_dx - 1;
    const int near_dy = far_dy - 1;
    if (near_dx > 0 && near_dy > 0 && near_dx * near_dx + near_dy * near_dy >= r2) return 0;

    const int cx8 = cx * 8;
    const int cy8 = cy * 8;
    const int radius8 = r * 8;
    const int radius2 = radius8 * radius8;
    int covered = 0;
    for (int sy = 0; sy < 4; ++sy) {
        const int py8 = row * 8 + sy * 2 + 1;
        const int dy8 = py8 - cy8;
        const int dy2 = dy8 * dy8;
        for (int sx = 0; sx < 4; ++sx) {
            const int px8 = col * 8 + sx * 2 + 1;
            const int dx8 = px8 - cx8;
            covered += dx8 * dx8 + dy2 <= radius2;
        }
    }
    return covered == 16 ? 255 : (uint8_t)((covered * 255 + 8) >> 4);
}

/*
 * 圆角矩形填充（4x4 子像素抗锯齿，FPU 扫描线边界裁剪）：
 *   - 中间 [r, h-r) 整段直接走 32-bit 行填充；
 *   - 顶/底 r 行用单精度 sqrtf 算出每行圆弧精确起止列 [col_out, col_in)：
 *     圆弧内侧直接并入整行 32-bit fill_span_u16，仅 1~3 个边缘像素跑 4×4 AA，
 *     与全角遍历像素级等价，耗时降至 ~1/10。
 */
void pk_pfd_fill_round_rect(uint16_t *fb, int x0, int y0, int x1, int y1,
                            int r, uint16_t c)
{
    if (x1 <= x0 || y1 <= y0) return;
    if (x1 <= 0 || x0 >= PK_DISPLAY_W || y1 <= 0 || y0 >= PK_DISPLAY_H) return;
    const int w = x1 - x0, h = y1 - y0;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (r <= 0) { pk_pfd_fill_rect(fb, x0, y0, x1, y1, c); return; }

    /* Middle opaque band */
    if (h > 2 * r) {
        pk_pfd_fill_rect(fb, x0, y0 + r, x1, y1 - r, c);
    }

    const int r2 = r * r;
    for (int band = 0; band < 2; ++band) {
        const int row_start = (band == 0) ? 0 : (h - r);
        const int row_end   = (band == 0) ? r : h;
        for (int row = row_start; row < row_end; ++row) {
            const int yy = y0 + row;
            if (yy < 0 || yy >= PK_DISPLAY_H) continue;
            uint16_t *dst_row = fb + yy * PK_DISPLAY_W;

            const int k = (band == 0) ? row : (h - 1 - row);
            const int dy_far  = r - k;
            const int dy_near = dy_far - 1;
            const int dx_in  = (int)floorf(sqrtf((float)(r2 - dy_far * dy_far)));
            const int dx_out = (int)ceilf(sqrtf((float)(r2 - dy_near * dy_near)));
            int col_in  = r - dx_in;
            int col_out = r - dx_out;
            if (col_out < 0) col_out = 0;
            if (col_in > r) col_in = r;
            if (col_out > col_in) col_out = col_in;

            /* Left corner AA edge (only 1..3 pixels) */
            for (int col = col_out; col < col_in; ++col) {
                const int xx = x0 + col;
                if (xx < 0 || xx >= PK_DISPLAY_W) continue;
                const uint8_t cov = rounded_corner_coverage(col, row, w, h, r);
                if (cov == 255) dst_row[xx] = c;
                else if (cov > 0) pk_pfd_blend_pixel(fb, xx, yy, c, cov);
            }
            /* Solid interior span (merges inner corner + straight middle) */
            int sx0 = x0 + col_in;
            int sx1 = x1 - col_in;
            if (sx0 < 0) sx0 = 0;
            if (sx1 > PK_DISPLAY_W) sx1 = PK_DISPLAY_W;
            if (sx1 > sx0) {
                fill_span_u16(dst_row + sx0, sx1 - sx0, c);
            }
            /* Right corner AA edge (only 1..3 pixels) */
            const int rc_start = (w - col_in > col_in) ? (w - col_in) : col_in;
            const int rc_end   = w - col_out;
            for (int col = rc_start; col < rc_end; ++col) {
                const int xx = x0 + col;
                if (xx < 0 || xx >= PK_DISPLAY_W) continue;
                const uint8_t cov = rounded_corner_coverage(col, row, w, h, r);
                if (cov == 255) dst_row[xx] = c;
                else if (cov > 0) pk_pfd_blend_pixel(fb, xx, yy, c, cov);
            }
        }
    }
}

void pk_gfx_draw_round_rect_border(uint16_t *fb, int x0, int y0, int x1, int y1,
                                   int r, int thickness, uint16_t c)
{
    if (x1 <= x0 || y1 <= y0 || thickness <= 0) return;
    if (x1 <= 0 || x0 >= PK_DISPLAY_W || y1 <= 0 || y0 >= PK_DISPLAY_H) return;
    const int w = x1 - x0, h = y1 - y0;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (thickness * 2 >= w || thickness * 2 >= h) {
        pk_pfd_fill_round_rect(fb, x0, y0, x1, y1, r, c);
        return;
    }
    if (r <= 0) {
        pk_pfd_fill_rect(fb, x0, y0, x1, y0 + thickness, c);
        pk_pfd_fill_rect(fb, x0, y1 - thickness, x1, y1, c);
        pk_pfd_fill_rect(fb, x0, y0 + thickness, x0 + thickness, y1 - thickness, c);
        pk_pfd_fill_rect(fb, x1 - thickness, y0 + thickness, x1, y1 - thickness, c);
        return;
    }

    /* Straight horizontal & vertical edges */
    pk_pfd_fill_rect(fb, x0 + r, y0, x1 - r, y0 + thickness, c);
    pk_pfd_fill_rect(fb, x0 + r, y1 - thickness, x1 - r, y1, c);
    pk_pfd_fill_rect(fb, x0, y0 + r, x0 + thickness, y1 - r, c);
    pk_pfd_fill_rect(fb, x1 - thickness, y0 + r, x1, y1 - r, c);

    /* Four rounded corner arcs — scanline-bounded to the thin outer..inner arc band */
    const int ir = (r > thickness) ? (r - thickness) : 0;
    const int r2 = r * r;
    const int ir2 = ir * ir;
    const int iw = w - 2 * thickness;
    const int ih = h - 2 * thickness;
    for (int band = 0; band < 2; ++band) {
        const int row_start = (band == 0) ? 0 : (h - r);
        const int row_end   = (band == 0) ? r : h;
        for (int row = row_start; row < row_end; ++row) {
            const int yy = y0 + row;
            if (yy < 0 || yy >= PK_DISPLAY_H) continue;
            const int k = (band == 0) ? row : (h - 1 - row);
            const int dy_near = r - k - 1;
            const int dx_out = (int)ceilf(sqrtf((float)(r2 - dy_near * dy_near)));
            int col_out = r - dx_out;
            if (col_out < 0) col_out = 0;

            int col_stop = r;
            if (k >= thickness) {
                const int ik = k - thickness;
                if (ir == 0 || ik >= ir) {
                    col_stop = thickness;
                } else {
                    const int idy_far = ir - ik;
                    const int idx_in = (int)floorf(sqrtf((float)(ir2 - idy_far * idy_far)));
                    col_stop = r - idx_in;
                }
            }
            if (col_stop > r) col_stop = r;
            if (col_stop < col_out) col_stop = col_out;

            for (int side = 0; side < 2; ++side) {
                const int col_start = (side == 0) ? col_out : (w - col_stop);
                const int col_end   = (side == 0) ? col_stop : (w - col_out);
                for (int col = col_start; col < col_end; ++col) {
                    const int xx = x0 + col;
                    if (xx < 0 || xx >= PK_DISPLAY_W) continue;
                    const uint8_t outer = rounded_corner_coverage(col, row, w, h, r);
                    if (outer == 0) continue;
                    uint8_t inner = 0;
                    const int ic = col - thickness;
                    const int irw = row - thickness;
                    if (ic >= 0 && ic < iw && irw >= 0 && irw < ih) {
                        inner = (ir > 0)
                            ? rounded_corner_coverage(ic, irw, iw, ih, ir)
                            : 255;
                    }
                    if (outer > inner) {
                        pk_pfd_blend_pixel(fb, xx, yy, c, (uint8_t)(outer - inner));
                    }
                }
            }
        }
    }
}

void pk_gfx_draw_accent_card(uint16_t *fb, int x0, int y0, int x1, int y1,
                             int r, int stripe_w, uint16_t accent_col,
                             uint16_t bg_col, uint16_t border_col)
{
    if (x1 <= x0 || y1 <= y0) return;
    if (stripe_w > 0 && x0 + stripe_w < x1) {
        int cap_x1 = x0 + stripe_w + r * 2 + 2;
        if (cap_x1 > x1) cap_x1 = x1;
        pk_pfd_fill_round_rect(fb, x0, y0, cap_x1, y1, r, accent_col);
        pk_pfd_fill_round_rect(fb, x0 + stripe_w, y0, x1, y1, r, bg_col);
    } else {
        pk_pfd_fill_round_rect(fb, x0, y0, x1, y1, r, bg_col);
    }
    pk_gfx_draw_round_rect_border(fb, x0, y0, x1, y1, r, 1, border_col);
}

void pk_gfx_blend_rect(uint16_t *fb, int x0, int y0, int x1, int y1,
                       uint16_t c, uint8_t alpha)
{
    if (alpha == 0) return;
    if (alpha == 255) { pk_pfd_fill_rect(fb, x0, y0, x1, y1, c); return; }
    if (x0 < 0) x0 = 0;
    if (x1 > PK_DISPLAY_W) x1 = PK_DISPLAY_W;
    if (y0 < 0) y0 = 0;
    if (y1 > PK_DISPLAY_H) y1 = PK_DISPLAY_H;
    if (x1 <= x0 || y1 <= y0) return;

    const uint16_t src = rgb565_to_native(c);
    const int sr = (src >> 11) & 0x1F;
    const int sg = (src >>  5) & 0x3F;
    const int sb =  src        & 0x1F;
    const int a  = alpha;
    const int ia = 255 - a;
    for (int y = y0; y < y1; ++y) {
        uint16_t *row = fb + y * PK_DISPLAY_W;
        for (int x = x0; x < x1; ++x) {
            const uint16_t dst = rgb565_to_native(row[x]);
            const int dr = (dst >> 11) & 0x1F;
            const int dg = (dst >>  5) & 0x3F;
            const int db =  dst        & 0x1F;
            const int r = (sr * a + dr * ia + 127) / 255;
            const int g = (sg * a + dg * ia + 127) / 255;
            const int b = (sb * a + db * ia + 127) / 255;
            row[x] = native_to_rgb565((uint16_t)((r << 11) | (g << 5) | b));
        }
    }
}

/* Bresenham line. Cheap, jaggy at fine angles — acceptable; Wu
 * anti-aliasing would be a v3 nicety. */
void pk_pfd_draw_line(uint16_t *fb, int x0, int y0, int x1, int y1, uint16_t c)
{
    int dx =  abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    while (1) {
        pk_pfd_put_pixel(fb, x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void pk_pfd_draw_line_aa(uint16_t *fb,
                         float x0, float y0, float x1, float y1,
                         float width, uint16_t c)
{
    if (width < 1.0f) width = 1.0f;
    const float dx = x1 - x0;
    const float dy = y1 - y0;
    const float len2 = dx * dx + dy * dy;
    const float half = width * 0.5f;
    const float max_r = half + 0.5f;
    const float max_r2 = max_r * max_r;
    const float full_r = (half > 0.5f) ? (half - 0.5f) : 0.0f;
    const float full_r2 = full_r * full_r;
    const float pad = half + 1.0f;

    int xmin = floor_to_int(fminf(x0, x1) - pad);
    int xmax = ceil_to_int (fmaxf(x0, x1) + pad);
    int ymin = floor_to_int(fminf(y0, y1) - pad);
    int ymax = ceil_to_int (fmaxf(y0, y1) + pad);
    if (xmin < 0) xmin = 0;
    if (xmax >= PK_DISPLAY_W) xmax = PK_DISPLAY_W - 1;
    if (ymin < 0) ymin = 0;
    if (ymax >= PK_DISPLAY_H) ymax = PK_DISPLAY_H - 1;

    if (len2 <= 0.0001f) {
        pk_pfd_blend_pixel(fb, (int)(x0 + 0.5f), (int)(y0 + 0.5f), c, 255);
        return;
    }

    const float inv_len2 = 1.0f / len2;
    const float abs_dy = fabsf(dy);
    const bool use_row_span = (abs_dy > 1e-3f);
    const float inv_dy = use_row_span ? (1.0f / dy) : 0.0f;
    const float row_hw = use_row_span ? (pad * sqrtf(len2) / abs_dy + 1.0f) : 0.0f;

    for (int y = ymin; y <= ymax; ++y) {
        const float py = (float)y + 0.5f;
        const float py_dy = (py - y0) * dy;
        int rx0 = xmin, rx1 = xmax;
        if (use_row_span) {
            const float x_hit = x0 + (py - y0) * dx * inv_dy;
            const int lo = floor_to_int(x_hit - row_hw);
            const int hi = ceil_to_int (x_hit + row_hw);
            if (lo > rx0) rx0 = lo;
            if (hi < rx1) rx1 = hi;
            if (rx0 > rx1) continue;
        }
        uint16_t *row = fb + y * PK_DISPLAY_W;
        for (int x = rx0; x <= rx1; ++x) {
            const float px = (float)x + 0.5f;
            float t = ((px - x0) * dx + py_dy) * inv_len2;
            if (t < 0.0f) t = 0.0f;
            else if (t > 1.0f) t = 1.0f;
            const float ex = px - (x0 + t * dx);
            const float ey = py - (y0 + t * dy);
            const float d2 = ex * ex + ey * ey;
            if (d2 >= max_r2) continue;
            if (d2 <= full_r2) {
                row[x] = c;
                continue;
            }
            const float coverage = max_r - sqrtf(d2);
            const uint8_t alpha = coverage >= 1.0f
                                      ? 255
                                      : (uint8_t)(coverage * 255.0f + 0.5f);
            pk_pfd_blend_pixel(fb, x, y, c, alpha);
        }
    }
}

void pk_pfd_draw_arc_aa(uint16_t *fb,
                        float cx, float cy, float radius,
                        float start_deg, float end_deg,
                        float width, uint16_t c)
{
    if (radius <= 0.0f) return;
    if (width < 1.0f) width = 1.0f;
    float span = end_deg - start_deg;
    while (span < 0.0f) span += 360.0f;
    if (span <= 0.0f) return;

    const float half = width * 0.5f;
    const float pad  = half + 0.5f;
    const float r_out = radius + pad;
    const float r_in  = (radius > pad) ? (radius - pad) : 0.0f;
    const float r_out2 = r_out * r_out;
    const float r_in2  = r_in * r_in;
    const float full_d = (half > 0.5f) ? (half - 0.5f) : 0.0f;

    /* For arcs <= 180 deg, precompute endpoint normals for fast half-plane clipping
     * (0° = top (0, -1), clockwise positive: x = cx + R*sin(a), y = cy - R*cos(a)). */
    const bool full_circle = (span >= 359.9f);
    const float a0 = start_deg * (float)M_PI / 180.0f;
    const float a1 = (start_deg + span) * (float)M_PI / 180.0f;
    const float sx0 = sinf(a0), sy0 = -cosf(a0);
    const float sx1 = sinf(a1), sy1 = -cosf(a1);
    const bool reflex = (span > 180.0f);

    int ymin = floor_to_int(cy - r_out);
    int ymax = ceil_to_int (cy + r_out);
    if (ymin < 0) ymin = 0;
    if (ymax >= PK_DISPLAY_H) ymax = PK_DISPLAY_H - 1;

    for (int y = ymin; y <= ymax; ++y) {
        const float dy = ((float)y + 0.5f) - cy;
        const float dy2 = dy * dy;
        if (dy2 > r_out2) continue;
        const float x_outer = sqrtf(r_out2 - dy2);
        const bool has_inner = (dy2 < r_in2);
        const float x_inner = has_inner ? sqrtf(r_in2 - dy2) : 0.0f;

        /* Two horizontal ring spans on this scanline: left and right of inner hole */
        int spans[2][2];
        int nspan = 0;
        if (has_inner) {
            spans[0][0] = floor_to_int(cx - x_outer);
            spans[0][1] = ceil_to_int (cx - x_inner);
            spans[1][0] = floor_to_int(cx + x_inner);
            spans[1][1] = ceil_to_int (cx + x_outer);
            nspan = 2;
        } else {
            spans[0][0] = floor_to_int(cx - x_outer);
            spans[0][1] = ceil_to_int (cx + x_outer);
            nspan = 1;
        }

        uint16_t *row = fb + y * PK_DISPLAY_W;
        for (int s = 0; s < nspan; ++s) {
            int x0 = spans[s][0], x1 = spans[s][1];
            if (x0 < 0) x0 = 0;
            if (x1 >= PK_DISPLAY_W) x1 = PK_DISPLAY_W - 1;
            for (int x = x0; x <= x1; ++x) {
                const float dx = ((float)x + 0.5f) - cx;
                const float d2 = dx * dx + dy2;
                if (d2 >= r_out2 || d2 <= r_in2) continue;

                if (!full_circle) {
                    /* Cross products (clockwise angle >= a0 and <= a1):
                     * s0 = (sx0, sy0) x (dx, dy) = sx0*dy - sy0*dx >= 0 means CW past a0.
                     * s1 = (dx, dy) x (sx1, sy1) = dx*sy1 - dy*sx1 >= 0 means CW before a1. */
                    const float c0 = sx0 * dy - sy0 * dx;
                    const float c1 = dx * sy1 - dy * sx1;
                    const bool inside = reflex ? (c0 >= 0.0f || c1 >= 0.0f)
                                               : (c0 >= 0.0f && c1 >= 0.0f);
                    if (!inside) continue;
                }

                const float dist = fabsf(sqrtf(d2) - radius);
                if (dist >= pad) continue;
                if (dist <= full_d) {
                    row[x] = c;
                    continue;
                }
                const float cov = pad - dist;
                const uint8_t alpha = cov >= 1.0f ? 255 : (uint8_t)(cov * 255.0f + 0.5f);
                pk_pfd_blend_pixel(fb, x, y, c, alpha);
            }
        }
    }
}

/* Darken every pixel toward black by alpha/256 (alpha in [0, 256]).
 * Uses an internal-RAM row bounce buffer + 50% bit-shift fast path for
 * alpha==128 (PFD speed/altitude tapes) to avoid per-pixel PSRAM stalls. */
void pk_pfd_darken_rect(uint16_t *fb, int x0, int y0, int x1, int y1, int alpha)
{
    if (alpha <= 0) return;
    if (alpha > 256) alpha = 256;
    if (x0 < 0) x0 = 0;
    if (x1 > PK_DISPLAY_W) x1 = PK_DISPLAY_W;
    if (y0 < 0) y0 = 0;
    if (y1 > PK_DISPLAY_H) y1 = PK_DISPLAY_H;
    const int span = x1 - x0;
    if (span <= 0 || y1 <= y0) return;

    const int keep = 256 - alpha;
    uint16_t tmp[PK_DISPLAY_W];
    for (int y = y0; y < y1; ++y) {
        uint16_t *row = fb + y * PK_DISPLAY_W + x0;
        memcpy(tmp, row, (size_t)span * sizeof(uint16_t));
        if (alpha == 128) {
            for (int x = 0; x < span; ++x) {
                uint16_t v = (uint16_t)((tmp[x] >> 8) | (tmp[x] << 8));
                uint16_t nv = (v & 0xF7DEu) >> 1;
                tmp[x] = (uint16_t)((nv >> 8) | (nv << 8));
            }
        } else if (alpha == 160) {
            /* keep = 96/256 = 3/8 = 1/4 + 1/8 with zero inter-channel carry */
            for (int x = 0; x < span; ++x) {
                uint16_t v = (uint16_t)((tmp[x] >> 8) | (tmp[x] << 8));
                uint16_t nv = ((v & 0xE79Cu) >> 2) + ((v & 0xC718u) >> 3);
                tmp[x] = (uint16_t)((nv >> 8) | (nv << 8));
            }
        } else {
            for (int x = 0; x < span; ++x) {
                uint16_t v = (uint16_t)((tmp[x] >> 8) | (tmp[x] << 8));
                uint16_t r = (uint16_t)((((v >> 11) & 0x1Fu) * keep) >> 8);
                uint16_t g = (uint16_t)((((v >>  5) & 0x3Fu) * keep) >> 8);
                uint16_t b = (uint16_t)((( v        & 0x1Fu) * keep) >> 8);
                uint16_t nv = (uint16_t)((r << 11) | (g << 5) | b);
                tmp[x] = (uint16_t)((nv >> 8) | (nv << 8));
            }
        }
        memcpy(row, tmp, (size_t)span * sizeof(uint16_t));
    }
}

/* Filled triangle via bounding-box scan + sign-of-cross-product test. */
void pk_pfd_draw_triangle(uint16_t *fb,
                          int ax, int ay, int bx, int by, int cx, int cy,
                          uint16_t c)
{
    int xmin = ax < bx ? (ax < cx ? ax : cx) : (bx < cx ? bx : cx);
    int xmax = ax > bx ? (ax > cx ? ax : cx) : (bx > cx ? bx : cx);
    int ymin = ay < by ? (ay < cy ? ay : cy) : (by < cy ? by : cy);
    int ymax = ay > by ? (ay > cy ? ay : cy) : (by > cy ? by : cy);
    if (xmin < 0) xmin = 0;
    if (xmax >= PK_DISPLAY_W) xmax = PK_DISPLAY_W - 1;
    if (ymin < 0) ymin = 0;
    if (ymax >= PK_DISPLAY_H) ymax = PK_DISPLAY_H - 1;
    for (int py = ymin; py <= ymax; ++py) {
        for (int px = xmin; px <= xmax; ++px) {
            int s1 = (bx - ax) * (py - ay) - (by - ay) * (px - ax);
            int s2 = (cx - bx) * (py - by) - (cy - by) * (px - bx);
            int s3 = (ax - cx) * (py - cy) - (ay - cy) * (px - cx);
            bool neg = (s1 < 0) || (s2 < 0) || (s3 < 0);
            bool pos = (s1 > 0) || (s2 > 0) || (s3 > 0);
            if (!(neg && pos)) pk_pfd_put_pixel(fb, px, py, c);
        }
    }
}

/* 机体坐标 → 旋转后的屏幕坐标，供实心/空心两个变体共享。
 * 机体坐标：y 轴向上为负（与屏幕一致），机头在 (0, -size)。
 * 后掠翼 + 收窄的尾部，四个点就够表达朝向，再多在 10 px 尺度上也糊。
 * 翼展 : 机长 ≈ 1.24 : 1.37，贴近真机俯视的比例（客机大致 1:1）。
 * 初版取 1.7 : 1.15，又扁又胖，像个回旋镖而不是飞机。 */
static void aircraft_silhouette_pts(int cx, int cy, float rot_deg, int size,
                                    int px[4], int py[4])
{
    const float pts[4][2] = {
        {  0.00f, -0.95f },   /* 机头   */
        {  0.62f,  0.42f },   /* 右翼尖 */
        {  0.00f,  0.12f },   /* 尾部凹口 */
        { -0.62f,  0.42f },   /* 左翼尖 */
    };

    const float rad = rot_deg * (float)M_PI / 180.0f;
    const float cs = cosf(rad), sn = sinf(rad);

    for (int i = 0; i < 4; ++i) {
        float x = pts[i][0] * (float)size;
        float y = pts[i][1] * (float)size;
        /* 屏幕 y 向下，故顺时针旋转就是标准旋转矩阵。 */
        px[i] = cx + (int)lroundf(x * cs - y * sn);
        py[i] = cy + (int)lroundf(x * sn + y * cs);
    }
}

void pk_pfd_draw_aircraft(uint16_t *fb, int cx, int cy,
                          float rot_deg, int size, uint16_t c)
{
    int px[4], py[4];
    aircraft_silhouette_pts(cx, cy, rot_deg, size, px, py);

    /* 拆成两个三角形填充——箭头是凹多边形，一次三角形填不出那个尾部凹口。 */
    pk_pfd_draw_triangle(fb, px[0], py[0], px[1], py[1], px[2], py[2], c);
    pk_pfd_draw_triangle(fb, px[0], py[0], px[2], py[2], px[3], py[3], c);
}

uint16_t pk_pfd_scale_rgb565(uint16_t c, uint8_t pct)
{
    if (pct >= 100) return c;
    uint16_t v = rgb565_to_native(c);
    int r = (v >> 11) & 0x1F;
    int g = (v >>  5) & 0x3F;
    int b =  v         & 0x1F;
    r = (r * pct + 50) / 100;
    g = (g * pct + 50) / 100;
    b = (b * pct + 50) / 100;
    return native_to_rgb565((uint16_t)((r << 11) | (g << 5) | b));
}

void pk_pfd_draw_aircraft_outline(uint16_t *fb, int cx, int cy,
                                  float rot_deg, int size, uint16_t c)
{
    /* 地面目标：同一副剪影，只描边不填充——航电惯例的「空心」符号。
     * 用 pk_pfd_draw_line（非 AA）而非 draw_line_aa：本项目实测
     * draw_line_aa 每条约 0.14ms，交通目标可能同屏十几个，AA 描边
     * 4 条边就是 50+ 次调用，非 AA 版本在这个尺寸(<=15px)下肉眼分不出
     * 差别，换来的是可忽略的每帧开销（见 pk_aero_layer.c 头部教训）。 */
    int px[4], py[4];
    aircraft_silhouette_pts(cx, cy, rot_deg, size, px, py);

    for (int i = 0; i < 4; ++i) {
        int j = (i + 1) % 4;
        pk_pfd_draw_line(fb, px[i], py[i], px[j], py[j], c);
    }
}
