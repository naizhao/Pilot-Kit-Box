/*
 * pk_aviation_icons.c — Procedural Country Flags & Airline Livery Badges.
 */
#include "pk_aviation_icons.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "display.h"
#include "pfd_aa_text.h"
#include "pfd_draw.h"

/* ── Palette Helpers ─────────────────────────────────────────────────── */
#define C_RED     pk_rgb565(0xDC, 0x26, 0x26)
#define C_CRIMSON pk_rgb565(0xB9, 0x1C, 0x1C)
#define C_MAROON  pk_rgb565(0x8A, 0x15, 0x38)
#define C_WHITE   pk_rgb565(0xFA, 0xFA, 0xFA)
#define C_BLACK   pk_rgb565(0x14, 0x17, 0x1F)
#define C_NAVY    pk_rgb565(0x0B, 0x2A, 0x6F)
#define C_BLUE    pk_rgb565(0x1D, 0x5B, 0xB8)
#define C_SKY     pk_rgb565(0x38, 0xA1, 0xDB)
#define C_YELLOW  pk_rgb565(0xFA, 0xCC, 0x15)
#define C_GOLD    pk_rgb565(0xE8, 0xA8, 0x12)
#define C_ORANGE  pk_rgb565(0xF9, 0x73, 0x16)
#define C_GREEN   pk_rgb565(0x15, 0x80, 0x3D)
#define C_TEAL    pk_rgb565(0x0D, 0x7A, 0x5F)
#define C_SLATE   pk_rgb565(0x33, 0x41, 0x55)

static inline void px(uint16_t *fb, int x, int y, uint16_t c)
{
    pk_pfd_put_pixel(fb, x, y, c);
}

static inline void rect(uint16_t *fb, int x, int y, int w, int h, uint16_t c)
{
    pk_pfd_fill_rect(fb, x, y, x + w, y + h, c);
}

static void disc(uint16_t *fb, int cx, int cy, int r2, int x0, int y0, int w, int h, uint16_t c)
{
    for (int dy = 0; dy < h; ++dy) {
        const int py = y0 + dy;
        const int ry = py - cy;
        for (int dx = 0; dx < w; ++dx) {
            const int pxx = x0 + dx;
            const int rx = pxx - cx;
            if (rx * rx + ry * ry <= r2) px(fb, pxx, py, c);
        }
    }
}

static inline bool eq2(const char *s, char a, char b)
{
    return s[0] == a && s[1] == b;
}

/* Draw mini Union Jack inside (x, y, w, h) — used by GB, AU, NZ. */
static void draw_union_jack(uint16_t *fb, int x, int y, int w, int h)
{
    rect(fb, x, y, w, h, C_NAVY);
    /* White diagonals */
    for (int i = 0; i < w; ++i) {
        int dy1 = (i * (h - 1)) / (w > 1 ? w - 1 : 1);
        int dy2 = (h - 1) - dy1;
        px(fb, x + i, y + dy1, C_WHITE);
        px(fb, x + i, y + dy2, C_WHITE);
        if (dy1 + 1 < h) px(fb, x + i, y + dy1 + 1, C_WHITE);
        if (dy2 > 0)     px(fb, x + i, y + dy2 - 1, C_WHITE);
    }
    /* Red diagonal core (only if large enough) */
    if (w >= 16) {
        for (int i = 0; i < w; ++i) {
            int dy1 = (i * (h - 1)) / (w - 1);
            int dy2 = (h - 1) - dy1;
            px(fb, x + i, y + dy1, C_RED);
            px(fb, x + i, y + dy2, C_RED);
        }
    }
    /* White cross */
    int cx = w / 2, cy = h / 2;
    rect(fb, x, y + cy - 1, w, 3, C_WHITE);
    rect(fb, x + cx - 1, y, 3, h, C_WHITE);
    /* Red St. George cross */
    rect(fb, x, y + cy, w, (h >= 12) ? 2 : 1, C_RED);
    rect(fb, x + cx, y, (w >= 16) ? 2 : 1, h, C_RED);
}

static void draw_h3(uint16_t *fb, int x, int y, int w, int h,
                    uint16_t c0, uint16_t c1, uint16_t c2)
{
    const int h1 = h / 3;
    const int h2 = (h * 2) / 3;
    rect(fb, x, y,      w, h1,      c0);
    rect(fb, x, y + h1, w, h2 - h1, c1);
    rect(fb, x, y + h2, w, h - h2,  c2);
}

static void draw_v3(uint16_t *fb, int x, int y, int w, int h,
                    uint16_t c0, uint16_t c1, uint16_t c2)
{
    const int w1 = w / 3;
    const int w2 = (w * 2) / 3;
    rect(fb, x,      y, w1,      h, c0);
    rect(fb, x + w1, y, w2 - w1, h, c1);
    rect(fb, x + w2, y, w - w2,  h, c2);
}

static void draw_nordic(uint16_t *fb, int x, int y, int w, int h,
                        uint16_t bg, uint16_t outer, uint16_t inner, bool has_inner)
{
    rect(fb, x, y, w, h, bg);
    const int cx = x + 6;
    const int cy = y + h / 2;
    if (has_inner) {
        rect(fb, x, cy - 2, w, 4, outer);
        rect(fb, cx - 2, y, 4, h, outer);
        rect(fb, x, cy - 1, w, 2, inner);
        rect(fb, cx - 1, y, 2, h, inner);
    } else {
        rect(fb, x, cy - 1, w, 3, outer);
        rect(fb, cx - 1, y, 3, h, outer);
    }
}

static void draw_crescent_star(uint16_t *fb, int cx, int cy, uint16_t bg, uint16_t fg)
{
    disc(fb, cx, cy, 9, cx - 4, cy - 4, 9, 9, fg);
    disc(fb, cx + 2, cy, 7, cx - 3, cy - 4, 9, 9, bg);
    px(fb, cx + 4, cy, fg);
    px(fb, cx + 3, cy - 1, fg);
    px(fb, cx + 3, cy + 1, fg);
}

/* ── Country Flag Renderer (21 x 14 px) ──────────────────────────────── */
int pk_draw_country_flag(uint16_t *fb, int x, int y,
                         const char *iso2, uint16_t border_col)
{
    if (!fb || !iso2 || !iso2[0] || !iso2[1]) return 0;

    /* Inner field is 19x12 inside a 1px hairline border (total 21x14). */
    const int ix = x + 1;
    const int iy = y + 1;
    const int iw = PK_FLAG_W - 2; /* 19 */
    const int ih = PK_FLAG_H - 2; /* 12 */

    bool matched = true;

    if (eq2(iso2, 'C', 'N')) {
        /* China: red field + yellow big star + 4-star arc */
        rect(fb, ix, iy, iw, ih, C_RED);
        rect(fb, ix + 2, iy + 2, 3, 3, C_YELLOW);
        px(fb, ix + 3, iy + 1, C_YELLOW);
        px(fb, ix + 3, iy + 5, C_YELLOW);
        px(fb, ix + 1, iy + 3, C_YELLOW);
        px(fb, ix + 5, iy + 3, C_YELLOW);
        px(fb, ix + 7, iy + 1, C_YELLOW);
        px(fb, ix + 8, iy + 3, C_YELLOW);
        px(fb, ix + 8, iy + 5, C_YELLOW);
        px(fb, ix + 7, iy + 6, C_YELLOW);
    } else if (eq2(iso2, 'H', 'K')) {
        /* Hong Kong: crimson + white 5-petal bauhinia */
        rect(fb, ix, iy, iw, ih, C_CRIMSON);
        const int cx = ix + 9, cy = iy + 6;
        px(fb, cx, cy, C_WHITE);
        px(fb, cx, cy - 3, C_WHITE); px(fb, cx + 1, cy - 2, C_WHITE);
        px(fb, cx + 3, cy - 1, C_WHITE); px(fb, cx + 2, cy, C_WHITE);
        px(fb, cx + 2, cy + 2, C_WHITE); px(fb, cx + 1, cy + 2, C_WHITE);
        px(fb, cx - 2, cy + 2, C_WHITE); px(fb, cx - 1, cy + 2, C_WHITE);
        px(fb, cx - 3, cy - 1, C_WHITE); px(fb, cx - 2, cy, C_WHITE);
    } else if (eq2(iso2, 'M', 'O')) {
        /* Macau: teal green + white lotus + yellow star arc */
        rect(fb, ix, iy, iw, ih, C_TEAL);
        rect(fb, ix + 7, iy + 7, 5, 2, C_WHITE);
        rect(fb, ix + 8, iy + 5, 3, 2, C_WHITE);
        px(fb, ix + 9, iy + 4, C_WHITE);
        px(fb, ix + 6, iy + 3, C_YELLOW);
        px(fb, ix + 9, iy + 2, C_YELLOW);
        px(fb, ix + 12, iy + 3, C_YELLOW);
    } else if (eq2(iso2, 'T', 'W')) {
        rect(fb, ix, iy, iw, ih, C_RED);
        rect(fb, ix, iy, 9, 6, C_NAVY);
        rect(fb, ix + 3, iy + 2, 3, 2, C_WHITE);
        px(fb, ix + 4, iy + 1, C_WHITE);
        px(fb, ix + 4, iy + 4, C_WHITE);
    } else if (eq2(iso2, 'U', 'S')) {
        /* USA: red/white stripes + navy canton with white star dots */
        for (int r = 0; r < ih; ++r)
            rect(fb, ix, iy + r, iw, 1, (r % 2 == 0) ? C_RED : C_WHITE);
        rect(fb, ix, iy, 9, 7, C_NAVY);
        for (int sy = 1; sy <= 5; sy += 2)
            for (int sx = 1; sx <= 7; sx += 2)
                px(fb, ix + sx, iy + sy, C_WHITE);
    } else if (eq2(iso2, 'G', 'B')) {
        draw_union_jack(fb, ix, iy, iw, ih);
    } else if (eq2(iso2, 'J', 'P')) {
        rect(fb, ix, iy, iw, ih, C_WHITE);
        disc(fb, ix + 9, iy + 5, 11, ix, iy, iw, ih, C_CRIMSON);
    } else if (eq2(iso2, 'K', 'R')) {
        rect(fb, ix, iy, iw, ih, C_WHITE);
        disc(fb, ix + 9, iy + 5, 9, ix, iy, iw, ih, C_RED);
        for (int dy = 0; dy <= 3; ++dy)
            for (int dx = -3; dx <= 3; ++dx)
                if (dx * dx + dy * dy <= 9)
                    px(fb, ix + 9 + dx, iy + 6 + dy, C_BLUE);
        px(fb, ix + 3, iy + 2, C_BLACK); px(fb, ix + 4, iy + 1, C_BLACK);
        px(fb, ix + 14, iy + 1, C_BLACK); px(fb, ix + 15, iy + 2, C_BLACK);
        px(fb, ix + 3, iy + 9, C_BLACK); px(fb, ix + 4, iy + 10, C_BLACK);
        px(fb, ix + 14, iy + 10, C_BLACK); px(fb, ix + 15, iy + 9, C_BLACK);
    } else if (eq2(iso2, 'S', 'G')) {
        rect(fb, ix, iy, iw, ih / 2, C_RED);
        rect(fb, ix, iy + ih / 2, iw, ih - ih / 2, C_WHITE);
        px(fb, ix + 3, iy + 1, C_WHITE);
        px(fb, ix + 2, iy + 2, C_WHITE);
        px(fb, ix + 2, iy + 3, C_WHITE);
        px(fb, ix + 3, iy + 4, C_WHITE);
        px(fb, ix + 5, iy + 2, C_WHITE);
        px(fb, ix + 6, iy + 3, C_WHITE);
    } else if (eq2(iso2, 'M', 'Y')) {
        for (int r = 0; r < ih; ++r)
            rect(fb, ix, iy + r, iw, 1, (r % 2 == 0) ? C_RED : C_WHITE);
        rect(fb, ix, iy, 9, 7, C_NAVY);
        px(fb, ix + 3, iy + 2, C_YELLOW); px(fb, ix + 2, iy + 3, C_YELLOW);
        px(fb, ix + 3, iy + 4, C_YELLOW); px(fb, ix + 6, iy + 3, C_YELLOW);
    } else if (eq2(iso2, 'T', 'H')) {
        rect(fb, ix, iy,      iw, 2, C_RED);
        rect(fb, ix, iy + 2,  iw, 2, C_WHITE);
        rect(fb, ix, iy + 4,  iw, 4, C_NAVY);
        rect(fb, ix, iy + 8,  iw, 2, C_WHITE);
        rect(fb, ix, iy + 10, iw, 2, C_RED);
    } else if (eq2(iso2, 'V', 'N')) {
        rect(fb, ix, iy, iw, ih, C_RED);
        rect(fb, ix + 8, iy + 4, 3, 4, C_YELLOW);
        rect(fb, ix + 7, iy + 5, 5, 2, C_YELLOW);
        px(fb, ix + 9, iy + 3, C_YELLOW);
        px(fb, ix + 7, iy + 8, C_YELLOW);
        px(fb, ix + 11, iy + 8, C_YELLOW);
    } else if (eq2(iso2, 'I', 'D') || eq2(iso2, 'M', 'C')) {
        rect(fb, ix, iy, iw, ih / 2, C_RED);
        rect(fb, ix, iy + ih / 2, iw, ih - ih / 2, C_WHITE);
    } else if (eq2(iso2, 'P', 'L')) {
        rect(fb, ix, iy, iw, ih / 2, C_WHITE);
        rect(fb, ix, iy + ih / 2, iw, ih - ih / 2, C_RED);
    } else if (eq2(iso2, 'P', 'H')) {
        rect(fb, ix, iy, iw, ih / 2, C_BLUE);
        rect(fb, ix, iy + ih / 2, iw, ih - ih / 2, C_RED);
        pk_pfd_draw_triangle(fb, ix, iy, ix, iy + ih - 1, ix + 7, iy + ih / 2, C_WHITE);
        rect(fb, ix + 2, iy + 5, 2, 2, C_YELLOW);
    } else if (eq2(iso2, 'I', 'N')) {
        draw_h3(fb, ix, iy, iw, ih, C_ORANGE, C_WHITE, C_GREEN);
        rect(fb, ix + 8, iy + 5, 3, 2, C_NAVY);
    } else if (eq2(iso2, 'A', 'U') || eq2(iso2, 'N', 'Z')) {
        rect(fb, ix, iy, iw, ih, C_NAVY);
        draw_union_jack(fb, ix, iy, 9, 6);
        const uint16_t sc = eq2(iso2, 'N', 'Z') ? C_RED : C_WHITE;
        px(fb, ix + 14, iy + 2, sc);
        px(fb, ix + 16, iy + 5, sc);
        px(fb, ix + 12, iy + 6, sc);
        px(fb, ix + 14, iy + 9, sc);
        if (eq2(iso2, 'A', 'U')) rect(fb, ix + 4, iy + 8, 2, 2, C_WHITE);
    } else if (eq2(iso2, 'C', 'A')) {
        rect(fb, ix,      iy, 5, ih, C_RED);
        rect(fb, ix + 5,  iy, 9, ih, C_WHITE);
        rect(fb, ix + 14, iy, 5, ih, C_RED);
        rect(fb, ix + 8, iy + 4, 3, 4, C_RED);
        rect(fb, ix + 7, iy + 5, 5, 2, C_RED);
        px(fb, ix + 9, iy + 2, C_RED);
        px(fb, ix + 9, iy + 3, C_RED);
        px(fb, ix + 9, iy + 8, C_RED);
        px(fb, ix + 9, iy + 9, C_RED);
    } else if (eq2(iso2, 'C', 'H')) {
        rect(fb, ix, iy, iw, ih, C_RED);
        rect(fb, ix + 8, iy + 2, 3, 8, C_WHITE);
        rect(fb, ix + 5, iy + 5, 9, 2, C_WHITE);
    } else if (eq2(iso2, 'F', 'R')) {
        draw_v3(fb, ix, iy, iw, ih, C_NAVY, C_WHITE, C_RED);
    } else if (eq2(iso2, 'I', 'T')) {
        draw_v3(fb, ix, iy, iw, ih, C_GREEN, C_WHITE, C_RED);
    } else if (eq2(iso2, 'I', 'E')) {
        draw_v3(fb, ix, iy, iw, ih, C_GREEN, C_WHITE, C_ORANGE);
    } else if (eq2(iso2, 'B', 'E')) {
        draw_v3(fb, ix, iy, iw, ih, C_BLACK, C_YELLOW, C_RED);
    } else if (eq2(iso2, 'R', 'O') || eq2(iso2, 'T', 'D')) {
        draw_v3(fb, ix, iy, iw, ih, C_NAVY, C_YELLOW, C_RED);
    } else if (eq2(iso2, 'M', 'X')) {
        draw_v3(fb, ix, iy, iw, ih, C_GREEN, C_WHITE, C_RED);
        rect(fb, ix + 8, iy + 5, 3, 2, C_GOLD);
    } else if (eq2(iso2, 'P', 'E')) {
        draw_v3(fb, ix, iy, iw, ih, C_RED, C_WHITE, C_RED);
    } else if (eq2(iso2, 'N', 'G')) {
        draw_v3(fb, ix, iy, iw, ih, C_GREEN, C_WHITE, C_GREEN);
    } else if (eq2(iso2, 'C', 'I')) {
        draw_v3(fb, ix, iy, iw, ih, C_ORANGE, C_WHITE, C_GREEN);
    } else if (eq2(iso2, 'D', 'E')) {
        draw_h3(fb, ix, iy, iw, ih, C_BLACK, C_RED, C_YELLOW);
    } else if (eq2(iso2, 'R', 'U')) {
        draw_h3(fb, ix, iy, iw, ih, C_WHITE, C_BLUE, C_RED);
    } else if (eq2(iso2, 'N', 'L')) {
        draw_h3(fb, ix, iy, iw, ih, C_CRIMSON, C_WHITE, C_NAVY);
    } else if (eq2(iso2, 'L', 'U')) {
        draw_h3(fb, ix, iy, iw, ih, C_RED, C_WHITE, C_SKY);
    } else if (eq2(iso2, 'A', 'T')) {
        draw_h3(fb, ix, iy, iw, ih, C_RED, C_WHITE, C_RED);
    } else if (eq2(iso2, 'L', 'V')) {
        rect(fb, ix, iy,     iw, 5, C_MAROON);
        rect(fb, ix, iy + 5, iw, 2, C_WHITE);
        rect(fb, ix, iy + 7, iw, 5, C_MAROON);
    } else if (eq2(iso2, 'H', 'U')) {
        draw_h3(fb, ix, iy, iw, ih, C_RED, C_WHITE, C_GREEN);
    } else if (eq2(iso2, 'B', 'G')) {
        draw_h3(fb, ix, iy, iw, ih, C_WHITE, C_GREEN, C_RED);
    } else if (eq2(iso2, 'E', 'E')) {
        draw_h3(fb, ix, iy, iw, ih, C_BLUE, C_BLACK, C_WHITE);
    } else if (eq2(iso2, 'L', 'T')) {
        draw_h3(fb, ix, iy, iw, ih, C_YELLOW, C_GREEN, C_RED);
    } else if (eq2(iso2, 'U', 'A')) {
        rect(fb, ix, iy, iw, ih / 2, C_BLUE);
        rect(fb, ix, iy + ih / 2, iw, ih - ih / 2, C_YELLOW);
    } else if (eq2(iso2, 'E', 'S')) {
        rect(fb, ix, iy,     iw, 3, C_RED);
        rect(fb, ix, iy + 3, iw, 6, C_YELLOW);
        rect(fb, ix, iy + 9, iw, 3, C_RED);
        rect(fb, ix + 4, iy + 5, 2, 2, C_CRIMSON);
    } else if (eq2(iso2, 'S', 'E')) {
        draw_nordic(fb, ix, iy, iw, ih, C_BLUE, C_YELLOW, C_YELLOW, false);
    } else if (eq2(iso2, 'D', 'K')) {
        draw_nordic(fb, ix, iy, iw, ih, C_CRIMSON, C_WHITE, C_WHITE, false);
    } else if (eq2(iso2, 'F', 'I')) {
        draw_nordic(fb, ix, iy, iw, ih, C_WHITE, C_NAVY, C_NAVY, false);
    } else if (eq2(iso2, 'N', 'O')) {
        draw_nordic(fb, ix, iy, iw, ih, C_CRIMSON, C_WHITE, C_NAVY, true);
    } else if (eq2(iso2, 'I', 'S')) {
        draw_nordic(fb, ix, iy, iw, ih, C_BLUE, C_WHITE, C_RED, true);
    } else if (eq2(iso2, 'G', 'R')) {
        for (int r = 0; r < ih; ++r)
            rect(fb, ix, iy + r, iw, 1, (r % 2 == 0) ? C_BLUE : C_WHITE);
        rect(fb, ix, iy, 7, 7, C_BLUE);
        rect(fb, ix + 3, iy, 1, 7, C_WHITE);
        rect(fb, ix, iy + 3, 7, 1, C_WHITE);
    } else if (eq2(iso2, 'T', 'R')) {
        rect(fb, ix, iy, iw, ih, C_RED);
        draw_crescent_star(fb, ix + 8, iy + 6, C_RED, C_WHITE);
    } else if (eq2(iso2, 'T', 'N')) {
        rect(fb, ix, iy, iw, ih, C_RED);
        disc(fb, ix + 9, iy + 6, 12, ix, iy, iw, ih, C_WHITE);
        draw_crescent_star(fb, ix + 9, iy + 6, C_WHITE, C_RED);
    } else if (eq2(iso2, 'P', 'K')) {
        rect(fb, ix, iy, 5, ih, C_WHITE);
        rect(fb, ix + 5, iy, iw - 5, ih, C_GREEN);
        draw_crescent_star(fb, ix + 11, iy + 6, C_GREEN, C_WHITE);
    } else if (eq2(iso2, 'A', 'E')) {
        draw_h3(fb, ix, iy, iw, ih, C_GREEN, C_WHITE, C_BLACK);
        rect(fb, ix, iy, 5, ih, C_RED);
    } else if (eq2(iso2, 'K', 'W')) {
        draw_h3(fb, ix, iy, iw, ih, C_GREEN, C_WHITE, C_RED);
        rect(fb, ix, iy, 5, ih, C_BLACK);
    } else if (eq2(iso2, 'Q', 'A')) {
        rect(fb, ix, iy, 6, ih, C_WHITE);
        rect(fb, ix + 6, iy, iw - 6, ih, C_MAROON);
        for (int r = 0; r < ih; r += 2) px(fb, ix + 6, iy + r, C_WHITE);
    } else if (eq2(iso2, 'B', 'H')) {
        rect(fb, ix, iy, 6, ih, C_WHITE);
        rect(fb, ix + 6, iy, iw - 6, ih, C_RED);
        for (int r = 0; r < ih; r += 2) px(fb, ix + 6, iy + r, C_WHITE);
    } else if (eq2(iso2, 'S', 'A')) {
        rect(fb, ix, iy, iw, ih, C_GREEN);
        rect(fb, ix + 4, iy + 4, 11, 2, C_WHITE);
        rect(fb, ix + 5, iy + 8, 9, 1, C_WHITE);
    } else if (eq2(iso2, 'I', 'L')) {
        rect(fb, ix, iy, iw, ih, C_WHITE);
        rect(fb, ix, iy + 1, iw, 2, C_BLUE);
        rect(fb, ix, iy + ih - 3, iw, 2, C_BLUE);
        rect(fb, ix + 8, iy + 5, 3, 2, C_BLUE);
        px(fb, ix + 9, iy + 4, C_BLUE);
        px(fb, ix + 9, iy + 7, C_BLUE);
    } else if (eq2(iso2, 'C', 'Z')) {
        rect(fb, ix, iy, iw, ih / 2, C_WHITE);
        rect(fb, ix, iy + ih / 2, iw, ih - ih / 2, C_RED);
        pk_pfd_draw_triangle(fb, ix, iy, ix, iy + ih - 1, ix + 8, iy + ih / 2, C_NAVY);
    } else if (eq2(iso2, 'P', 'T')) {
        rect(fb, ix, iy, 7, ih, C_GREEN);
        rect(fb, ix + 7, iy, iw - 7, ih, C_RED);
        rect(fb, ix + 6, iy + 4, 3, 4, C_YELLOW);
    } else if (eq2(iso2, 'B', 'R')) {
        rect(fb, ix, iy, iw, ih, C_GREEN);
        pk_pfd_draw_triangle(fb, ix + 9, iy + 1, ix + 2, iy + 6, ix + 16, iy + 6, C_YELLOW);
        pk_pfd_draw_triangle(fb, ix + 9, iy + 10, ix + 2, iy + 6, ix + 16, iy + 6, C_YELLOW);
        disc(fb, ix + 9, iy + 6, 5, ix, iy, iw, ih, C_NAVY);
    } else if (eq2(iso2, 'A', 'R')) {
        draw_h3(fb, ix, iy, iw, ih, C_SKY, C_WHITE, C_SKY);
        rect(fb, ix + 8, iy + 5, 3, 2, C_GOLD);
    } else if (eq2(iso2, 'C', 'L')) {
        rect(fb, ix, iy, iw, ih / 2, C_WHITE);
        rect(fb, ix, iy + ih / 2, iw, ih - ih / 2, C_RED);
        rect(fb, ix, iy, 7, ih / 2, C_NAVY);
        px(fb, ix + 3, iy + 2, C_WHITE);
    } else if (eq2(iso2, 'C', 'O')) {
        rect(fb, ix, iy,     iw, 6, C_YELLOW);
        rect(fb, ix, iy + 6, iw, 3, C_NAVY);
        rect(fb, ix, iy + 9, iw, 3, C_RED);
    } else if (eq2(iso2, 'Z', 'A')) {
        rect(fb, ix, iy, iw, ih / 2, C_RED);
        rect(fb, ix, iy + ih / 2, iw, ih - ih / 2, C_NAVY);
        rect(fb, ix, iy + 5, iw, 2, C_GREEN);
        pk_pfd_draw_triangle(fb, ix, iy, ix, iy + ih - 1, ix + 8, iy + ih / 2, C_GREEN);
        pk_pfd_draw_triangle(fb, ix, iy + 2, ix, iy + ih - 3, ix + 5, iy + ih / 2, C_BLACK);
    } else if (eq2(iso2, 'E', 'G') || eq2(iso2, 'I', 'Q') || eq2(iso2, 'Y', 'E')) {
        draw_h3(fb, ix, iy, iw, ih, C_RED, C_WHITE, C_BLACK);
        if (eq2(iso2, 'E', 'G')) rect(fb, ix + 8, iy + 5, 3, 2, C_GOLD);
    } else if (eq2(iso2, 'K', 'Z')) {
        rect(fb, ix, iy, iw, ih, C_SKY);
        disc(fb, ix + 10, iy + 5, 5, ix, iy, iw, ih, C_YELLOW);
        rect(fb, ix + 2, iy + 1, 1, ih - 2, C_YELLOW);
    } else if (eq2(iso2, 'B', 'D')) {
        rect(fb, ix, iy, iw, ih, C_TEAL);
        disc(fb, ix + 8, iy + 6, 9, ix, iy, iw, ih, C_RED);
    } else if (eq2(iso2, 'L', 'A')) {
        rect(fb, ix, iy,     iw, 3, C_CRIMSON);
        rect(fb, ix, iy + 3, iw, 6, C_NAVY);
        rect(fb, ix, iy + 9, iw, 3, C_CRIMSON);
        disc(fb, ix + 9, iy + 6, 5, ix, iy, iw, ih, C_WHITE);
    } else if (eq2(iso2, 'K', 'H')) {
        rect(fb, ix, iy,     iw, 3, C_NAVY);
        rect(fb, ix, iy + 3, iw, 6, C_RED);
        rect(fb, ix, iy + 9, iw, 3, C_NAVY);
        rect(fb, ix + 7, iy + 5, 5, 3, C_WHITE);
        px(fb, ix + 9, iy + 4, C_WHITE);
    } else if (eq2(iso2, 'M', 'M')) {
        draw_h3(fb, ix, iy, iw, ih, C_YELLOW, C_GREEN, C_RED);
        rect(fb, ix + 8, iy + 4, 3, 4, C_WHITE);
    } else if (eq2(iso2, 'M', 'N')) {
        draw_v3(fb, ix, iy, iw, ih, C_CRIMSON, C_BLUE, C_CRIMSON);
        rect(fb, ix + 2, iy + 3, 2, 6, C_YELLOW);
    } else if (eq2(iso2, 'B', 'N')) {
        rect(fb, ix, iy, iw, ih, C_YELLOW);
        pk_pfd_draw_line(fb, ix, iy + 2, ix + iw - 1, iy + ih - 3, C_WHITE);
        pk_pfd_draw_line(fb, ix, iy + 3, ix + iw - 1, iy + ih - 2, C_BLACK);
        rect(fb, ix + 8, iy + 5, 3, 2, C_RED);
    } else if (eq2(iso2, 'L', 'K')) {
        rect(fb, ix, iy, iw, ih, C_GOLD);
        rect(fb, ix + 1, iy + 1, 3, ih - 2, C_TEAL);
        rect(fb, ix + 4, iy + 1, 3, ih - 2, C_ORANGE);
        rect(fb, ix + 8, iy + 1, iw - 9, ih - 2, C_MAROON);
    } else if (eq2(iso2, 'O', 'M')) {
        draw_h3(fb, ix, iy, iw, ih, C_WHITE, C_RED, C_GREEN);
        rect(fb, ix, iy, 5, ih, C_RED);
    } else if (eq2(iso2, 'J', 'O')) {
        draw_h3(fb, ix, iy, iw, ih, C_BLACK, C_WHITE, C_GREEN);
        pk_pfd_draw_triangle(fb, ix, iy, ix, iy + ih - 1, ix + 7, iy + ih / 2, C_RED);
    } else if (eq2(iso2, 'I', 'R')) {
        draw_h3(fb, ix, iy, iw, ih, C_GREEN, C_WHITE, C_RED);
        px(fb, ix + 9, iy + 5, C_RED);
    } else if (eq2(iso2, 'S', 'K') || eq2(iso2, 'S', 'I')) {
        draw_h3(fb, ix, iy, iw, ih, C_WHITE, C_BLUE, C_RED);
        rect(fb, ix + 4, iy + 4, 3, 4, C_CRIMSON);
    } else if (eq2(iso2, 'H', 'R') || eq2(iso2, 'R', 'S')) {
        draw_h3(fb, ix, iy, iw, ih, C_RED, C_WHITE, C_BLUE);
        rect(fb, ix + 8, iy + 4, 3, 3, C_GOLD);
    } else if (eq2(iso2, 'M', 'A')) {
        rect(fb, ix, iy, iw, ih, C_CRIMSON);
        rect(fb, ix + 8, iy + 5, 3, 2, C_GREEN);
    } else if (eq2(iso2, 'D', 'Z')) {
        rect(fb, ix, iy, iw / 2, ih, C_GREEN);
        rect(fb, ix + iw / 2, iy, iw - iw / 2, ih, C_WHITE);
        draw_crescent_star(fb, ix + 9, iy + 6, C_WHITE, C_RED);
    } else {
        matched = false;
    }

    if (!matched) {
        /* Clean ISO-2 code pill fallback for small territories */
        rect(fb, ix, iy, iw, ih, C_SLATE);
        char code[3] = { iso2[0], iso2[1], '\0' };
        const int cw = pk_aa_text_width(code, PK_AA_XS);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                   x + (PK_FLAG_W - cw) / 2,
                   y + (PK_FLAG_H - PK_AA_XS_H) / 2,
                   code, C_WHITE, PK_AA_XS);
    }

    /* 1 px hairline frame so light flags stand out cleanly on Day & Night themes */
    pk_pfd_fill_rect(fb, x, y, x + PK_FLAG_W, y + 1, border_col);
    pk_pfd_fill_rect(fb, x, y + PK_FLAG_H - 1, x + PK_FLAG_W, y + PK_FLAG_H, border_col);
    pk_pfd_fill_rect(fb, x, y, x + 1, y + PK_FLAG_H, border_col);
    pk_pfd_fill_rect(fb, x + PK_FLAG_W - 1, y, x + PK_FLAG_W, y + PK_FLAG_H, border_col);
    return PK_FLAG_W;
}

/* ── Airline Tail-Livery Badge (34 x 16 px) ──────────────────────────── */
typedef struct {
    char     icao3[4];
    uint32_t bg_rgb;
    uint32_t stripe_rgb;
    bool     dark_fg;
} airline_livery_t;

static inline uint16_t rgb24(uint32_t hex)
{
    return pk_rgb565((uint8_t)((hex >> 16) & 0xFFu),
                     (uint8_t)((hex >> 8)  & 0xFFu),
                     (uint8_t)(hex         & 0xFFu));
}

static bool lookup_livery(const char *icao3, uint16_t *bg, uint16_t *stripe, uint16_t *fg)
{
    /* Curated authentic livery colors for major global & Asian carriers */
    static const airline_livery_t k_liveries[] = {
        /* Mainland China */
        { "CSN", 0x0067B8, 0xE1251B, false }, /* CZ China Southern */
        { "CCA", 0xC8102E, 0xF5B800, false }, /* CA Air China */
        { "CES", 0x0B2D71, 0xE1251B, false }, /* MU China Eastern */
        { "CHH", 0xB81D24, 0xF2A900, false }, /* HU Hainan */
        { "CSZ", 0xB91C2E, 0xF59E0B, false }, /* ZH Shenzhen */
        { "CXA", 0x005BAC, 0x38BDF8, false }, /* MF XiamenAir */
        { "CSC", 0xC8102E, 0xF0F4F8, false }, /* 3U Sichuan */
        { "CSH", 0xC01828, 0xF5B800, false }, /* FM Shanghai */
        { "CDG", 0x0A3D91, 0xF59E0B, false }, /* SC Shandong */
        { "CQH", 0x008751, 0x86EFAC, false }, /* 9C Spring */
        { "DKH", 0x7C1736, 0xF2B632, false }, /* HO Juneyao */
        { "GCR", 0xC41E3A, 0xFACC15, false }, /* GS Tianjin */
        { "CBJ", 0xB91C24, 0xF97316, false }, /* JD Capital */
        { "CUA", 0x1D4ED8, 0xEF4444, false }, /* KN China United */
        { "CDC", 0x00529B, 0xF97316, false }, /* GJ Loong */
        { "UEA", 0x9F1239, 0xFACC15, false }, /* EU Chengdu */
        { "TBA", 0x991B1B, 0xF59E0B, false }, /* TV Tibet */
        { "QDA", 0xB91C1C, 0xF5B800, false }, /* QW Qingdao */
        { "JYH", 0xE11D48, 0xF97316, false }, /* AQ 9 Air */
        { "EPA", 0x1E3A8A, 0xEF4444, false }, /* DZ Donghai */
        { "CHB", 0x15803D, 0xFACC15, false }, /* PN West Air */
        { "LKE", 0xB91C1C, 0x38BDF8, false }, /* 8L Lucky */
        { "KNA", 0x0F766E, 0xFACC15, false }, /* KY Kunming */
        { "HXA", 0xC8102E, 0x38BDF8, false }, /* G5 China Express */
        { "OKA", 0xC2410C, 0xFACC15, false }, /* BK Okay */
        { "CSS", 0x1E242B, 0xDC2626, false }, /* O3 SF Airlines */
        { "CKK", 0x0F3A7D, 0xDC2626, false }, /* CK China Cargo */
        { "CYZ", 0x15803D, 0xFACC15, false }, /* CF China Postal */
        { "YZR", 0xB45309, 0xFACC15, false }, /* Y8 Suparna */
        { "HYT", 0x312E81, 0xF97316, false }, /* YG YTO Cargo */
        /* HK / MO / TW */
        { "CPA", 0x006564, 0xE2E8F0, false }, /* CX Cathay Pacific */
        { "CRK", 0xC8102E, 0xF97316, false }, /* HX Hong Kong Air */
        { "HKE", 0x6D28D9, 0xE11D48, false }, /* UO HK Express */
        { "AMU", 0xC8102E, 0x0F766E, false }, /* NX Air Macau */
        { "CAL", 0x1E3A8A, 0xEC4899, false }, /* CI China Airlines */
        { "EVA", 0x007A3D, 0xF97316, false }, /* BR EVA Air */
        { "SJX", 0x443322, 0xD4AF37, false }, /* JX Starlux */
        /* East & SE Asia */
        { "JAL", 0xCC0000, 0xFAFAFA, false }, /* JL JAL */
        { "ANA", 0x003A8F, 0x38BDF8, false }, /* NH ANA */
        { "APJ", 0xBE185D, 0xF472B6, false }, /* MM Peach */
        { "KAL", 0x0072BC, 0xEF4444, false }, /* KE Korean Air */
        { "AAR", 0x475569, 0xEF4444, false }, /* OZ Asiana */
        { "SIA", 0x1B2A5B, 0xF5A623, false }, /* SQ Singapore */
        { "TGW", 0xEAB308, 0x14171F, true  }, /* TR Scoot */
        { "MAS", 0x0E2F6D, 0xDC2626, false }, /* MH Malaysia */
        { "AXM", 0xDC2626, 0xFAFAFA, false }, /* AK AirAsia */
        { "THA", 0x581C87, 0xF59E0B, false }, /* TG Thai */
        { "HVN", 0x005F73, 0xE9B949, false }, /* VN Vietnam */
        { "VJC", 0xDC2626, 0xFACC15, false }, /* VJ VietJet */
        { "GIA", 0x0369A1, 0x14B8A6, false }, /* GA Garuda */
        { "PAL", 0x1E3A8A, 0xEF4444, false }, /* PR Philippine */
        { "CEB", 0xEAB308, 0x0284C7, true  }, /* 5J Cebu Pacific */
        { "AIC", 0xB91C1C, 0xF59E0B, false }, /* AI Air India */
        { "IGO", 0x1E3A8A, 0x38BDF8, false }, /* 6E IndiGo */
        /* Middle East */
        { "UAE", 0xC8102E, 0xD4AF37, false }, /* EK Emirates */
        { "QTR", 0x5C0632, 0xE2E8F0, false }, /* QR Qatar */
        { "ETD", 0x8C6239, 0xF5B800, false }, /* EY Etihad */
        { "THY", 0xC8102E, 0xFAFAFA, false }, /* TK Turkish */
        { "SVA", 0x006B3F, 0xD4AF37, false }, /* SV Saudia */
        /* Europe */
        { "DLH", 0x05164D, 0xFFAD00, false }, /* LH Lufthansa */
        { "AFR", 0x002157, 0xEF4444, false }, /* AF Air France */
        { "BAW", 0x072B61, 0xDC2626, false }, /* BA British Airways */
        { "KLM", 0x00A1DE, 0xFAFAFA, false }, /* KL KLM */
        { "SWR", 0xC8102E, 0xFAFAFA, false }, /* LX Swiss */
        { "FIN", 0x0B1560, 0xE2E8F0, false }, /* AY Finnair */
        { "AFL", 0x003882, 0xF97316, false }, /* SU Aeroflot */
        /* Americas & Oceania */
        { "AAL", 0x0078D2, 0xDC2626, false }, /* AA American */
        { "UAL", 0x005DAA, 0x94A3B8, false }, /* UA United */
        { "DAL", 0x003366, 0xE01933, false }, /* DL Delta */
        { "SWA", 0x1D4ED8, 0xF59E0B, false }, /* WN Southwest */
        { "ACA", 0x18181B, 0xDC2626, false }, /* AC Air Canada */
        { "QFA", 0xE40000, 0xFAFAFA, false }, /* QF Qantas */
        { "ANZ", 0x111827, 0x0D9488, false }, /* NZ Air NZ */
        /* Global Cargo */
        { "FDX", 0x4D148C, 0xFF6600, false }, /* FX FedEx */
        { "UPS", 0x351C15, 0xFFB500, false }, /* 5X UPS */
        { "GTI", 0x003B71, 0xFACC15, false }, /* 5Y Atlas Air */
        { "CLX", 0xC8102E, 0x38BDF8, false }, /* CV Cargolux */
        { "BOX", 0xCA8A04, 0xDC2626, true  }, /* 3S AeroLogic */
    };
    for (size_t i = 0; i < sizeof(k_liveries) / sizeof(k_liveries[0]); ++i) {
        if (strcmp(k_liveries[i].icao3, icao3) == 0) {
            *bg     = rgb24(k_liveries[i].bg_rgb);
            *stripe = rgb24(k_liveries[i].stripe_rgb);
            *fg     = k_liveries[i].dark_fg ? C_BLACK : C_WHITE;
            return true;
        }
    }
    return false;
}

int pk_draw_airline_badge(uint16_t *fb, int x, int y,
                          const pk_airline_t *al, const pk_theme_t *th)
{
    if (!fb || !al || !al->icao3 || !al->icao3[0]) return 0;

    uint16_t bg, stripe, fg;
    if (!lookup_livery(al->icao3, &bg, &stripe, &fg)) {
        /* Deterministic curated aviation palette for all other airlines */
        static const uint32_t k_bgs[10] = {
            0x1E40AF, 0x0F766E, 0x9A3412, 0x6D28D9, 0x0369A1,
            0x9F1239, 0x166534, 0x3730A3, 0xB45309, 0x334155,
        };
        static const uint32_t k_stripes[10] = {
            0x38BDF8, 0x5EEAD4, 0xFB923C, 0xC4B5FD, 0xFACC15,
            0xFB7185, 0x86EFAC, 0x93C5FD, 0xFDE047, 0x94A3B8,
        };
        unsigned h = (unsigned char)al->icao3[0] * 31u
                   + (unsigned char)al->icao3[1] * 17u
                   + (unsigned char)al->icao3[2];
        const unsigned idx = h % 10u;
        bg     = rgb24(k_bgs[idx]);
        stripe = rgb24(k_stripes[idx]);
        fg     = C_WHITE;
    }

    const int w = PK_AIRLINE_BADGE_W;
    const int h = PK_AIRLINE_BADGE_H;
    pk_pfd_fill_round_rect(fb, x, y, x + w, y + h, 4, bg);

    /* Slanted tail-fin livery accent on left edge (5..8 px slant) */
    for (int row = 1; row < h - 1; ++row) {
        const int slant = (h - 2 - row) / 4;
        const int x0 = x + 1;
        const int x1 = x + 3 + slant;
        pk_pfd_fill_rect(fb, x0, y + row, x1, y + row + 1, stripe);
    }

    /* Hairline border for crisp contrast on both Day & Night themes */
    if (th) {
        pk_gfx_draw_round_rect_border(fb, x, y, x + w, y + h, 4, 1, th->border);
    }

    /* Prefer 2-letter IATA code (universally recognized: CZ, CA, MU, CX, SQ...),
     * fallback to 3-letter ICAO code when no IATA exists. */
    const char *code = (al->iata2 && al->iata2[0]) ? al->iata2 : al->icao3;
    const int cw = pk_aa_text_width(code, PK_AA_XS);
    const int text_area_x = x + 6;
    const int text_area_w = w - 7;
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
               text_area_x + (text_area_w - cw) / 2,
               y + (h - PK_AA_XS_H) / 2,
               code, fg, PK_AA_XS);
    return w;
}
