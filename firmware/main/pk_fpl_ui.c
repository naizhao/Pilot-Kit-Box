/*
 * pk_fpl_ui.c — Box 4.3" 地图航线叠加、顶部导航条与航腿抽屉实现（Spec §5.5）。
 */
#include "pk_fpl_ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#if defined(ESP_PLATFORM)
#include "esp_attr.h"
#define PK_FPL_UI_EXT_RAM EXT_RAM_BSS_ATTR
#else
#define PK_FPL_UI_EXT_RAM
#endif

#include "display.h"
#include "pfd_aa_text.h"
#include "pfd_draw.h"
#include "pfd_layout.h"
#include "pk_fpl_nav.h"
#include "pk_fpl_store.h"

/* ── 配色（严格对齐 Spec §4.1 / §5.5）────────────────────────────────── */
#define COL_FPL_SID      pk_rgb565(0x22, 0xD3, 0xEE)  /* 青 */
#define COL_FPL_AIRSPACE pk_rgb565(0x0E, 0xA5, 0xE9)  /* 训练空域天蓝 */
#define COL_FPL_MISSED   pk_rgb565(0x38, 0xBD, 0xF8)  /* 复飞天蓝 */
#define COL_FPL_HOLD     pk_rgb565(0xFB, 0xBF, 0x24)  /* 等待琥珀金 */
#define COL_FPL_ENR     pk_rgb565(0xEC, 0x48, 0x99)  /* 航电洋红 */
#define COL_FPL_STAR    pk_rgb565(0xF5, 0x9E, 0x0B)  /* 琥珀 */
#define COL_FPL_IAP     pk_rgb565(0x22, 0xC5, 0x5E)  /* 绿 */
#define COL_FPL_ACTIVE  pk_rgb565(0xFF, 0x40, 0xC8)  /* 高亮洋红 */
#define COL_FPL_WHITE   pk_rgb565(0xF8, 0xFA, 0xFC)
#define COL_FPL_MUTED   pk_rgb565(0x94, 0xA3, 0xB8)
#define COL_FPL_BG      pk_rgb565(0x0E, 0x15, 0x20)
#define COL_FPL_CARD    pk_rgb565(0x16, 0x20, 0x30)
#define COL_FPL_CARD_HI pk_rgb565(0x2B, 0x16, 0x2D)
#define COL_FPL_BORDER  pk_rgb565(0x33, 0x41, 0x55)
#define COL_FPL_RED     pk_rgb565(0xEF, 0x44, 0x44)

#define MAP_TOP_Y  PFD_BAR_BOT
#define MAP_CX     (PK_DISPLAY_W / 2)
#define MAP_CY     (MAP_TOP_Y + (PK_DISPLAY_H - MAP_TOP_Y) / 2)
#define TILE_PX    256

/* 地图顶部导航条位置（避开左上指北针 x<165 和右上搜索钮 x>640） */
#define BANNER_X0  172
#define BANNER_X1  628
#define BANNER_Y0  (MAP_TOP_Y + 6)
#define BANNER_Y1  (MAP_TOP_Y + 40)

/* 航腿抽屉几何 */
#define DRW_X0     104
#define DRW_X1     696
#define DRW_Y0     92
#define DRW_Y1     452
#define DRW_HDR_H  44
#define DRW_ROW_H  50
#define DRW_ROWS   6

static PK_FPL_UI_EXT_RAM pk_fpl_leg_t     s_draw_legs[PK_FPL_MAX_LEGS];
static PK_FPL_UI_EXT_RAM pk_fpl_leg_t     s_draw_missed[PK_FPL_MAX_MISSED_LEGS];
static PK_FPL_UI_EXT_RAM pk_fpl_holding_t s_draw_holds[PK_FPL_MAX_HOLDINGS];
static PK_FPL_UI_EXT_RAM int              s_draw_sx[PK_FPL_MAX_LEGS];
static PK_FPL_UI_EXT_RAM int              s_draw_sy[PK_FPL_MAX_LEGS];
typedef struct {
    bool  valid;
    float t1x, t1y; /* 入弯切点 */
    float cx,  cy;  /* 航点控制点 */
    float t2x, t2y; /* 出弯切点 */
    float mx,  my;  /* 弧中点（用于无接缝分色） */
} fpl_corner_arc_t;
static PK_FPL_UI_EXT_RAM fpl_corner_arc_t s_draw_arcs[PK_FPL_MAX_LEGS];
static bool s_drawer_open;
static int  s_scroll_top;
static bool s_drw_pressing;
static int  s_drw_press_y;
static bool s_drw_dragged;

static uint16_t phase_color(uint8_t phase)
{
    switch (phase) {
    case PK_FPL_PHASE_SID:  return COL_FPL_SID;
    case PK_FPL_PHASE_STAR: return COL_FPL_STAR;
    case PK_FPL_PHASE_IAP:  return COL_FPL_IAP;
    case PK_FPL_PHASE_ALT:  return COL_FPL_MISSED;
    default:                return COL_FPL_ENR;
    }
}

static const char *phase_tag(uint8_t phase)
{
    switch (phase) {
    case PK_FPL_PHASE_DEP:  return "DEP";
    case PK_FPL_PHASE_SID:  return "SID";
    case PK_FPL_PHASE_ENR:  return "ENR";
    case PK_FPL_PHASE_STAR: return "STR";
    case PK_FPL_PHASE_IAP:  return "IAP";
    case PK_FPL_PHASE_DEST: return "DST";
    case PK_FPL_PHASE_USER: return "USR";
    case PK_FPL_PHASE_ALT:  return "ALT";
    default:                return "ENR";
    }
}

static void fpl_lonlat_to_world(double lon, double lat, uint8_t z, double *wx, double *wy)
{
    if (lat >  85.0511) lat =  85.0511;
    if (lat < -85.0511) lat = -85.0511;
    double n = (double)(1u << z) * (double)TILE_PX;
    double latrad = lat * M_PI / 180.0;
    *wx = (lon + 180.0) / 360.0 * n;
    *wy = (0.5 - log(tan(M_PI / 4.0 + latrad / 2.0)) / (2.0 * M_PI)) * n;
}

static void fpl_world_to_screen(double wx, double wy, double cwx, double cwy,
                                double cos_r, double sin_r, int *sx, int *sy)
{
    double dx = wx - cwx;
    double dy = wy - cwy;
    *sx = MAP_CX + (int)lround(dx * cos_r + dy * sin_r);
    *sy = MAP_CY + (int)lround(-dx * sin_r + dy * cos_r);
}

static bool rect_overlaps(const pk_aero_rect_t *a, const pk_aero_rect_t *b)
{
    return a->x0 < b->x1 && a->x1 > b->x0 && a->y0 < b->y1 && a->y1 > b->y0;
}

static void draw_thick_segment(uint16_t *fb, int x0, int y0, int x1, int y1,
                               int half_w, uint16_t col)
{
    const int clip_x0 = -8, clip_x1 = PK_DISPLAY_W + 8;
    const int clip_y0 = MAP_TOP_Y - 8, clip_y1 = PK_DISPLAY_H + 8;
    if ((x0 < clip_x0 && x1 < clip_x0) || (x0 > clip_x1 && x1 > clip_x1)) return;
    if ((y0 < clip_y0 && y1 < clip_y0) || (y0 > clip_y1 && y1 > clip_y1)) return;

    for (int k = -half_w; k <= half_w; ++k) {
        pk_pfd_draw_line(fb, x0 + k, y0, x1 + k, y1, col);
        if (k != 0) {
            pk_pfd_draw_line(fb, x0, y0 + k, x1, y1 + k, col);
        }
    }
}

static void draw_waypoint_marker(uint16_t *fb, int sx, int sy, uint16_t col, bool is_active)
{
    const int r = is_active ? 6 : 4;
    if (sx < -r || sx >= PK_DISPLAY_W + r || sy < MAP_TOP_Y - r || sy >= PK_DISPLAY_H + r) return;
    if (is_active) {
        pk_pfd_draw_triangle(fb, sx, sy - r - 2, sx - r - 2, sy, sx + r + 2, sy, COL_FPL_WHITE);
        pk_pfd_draw_triangle(fb, sx, sy + r + 2, sx - r - 2, sy, sx + r + 2, sy, COL_FPL_WHITE);
    }
    pk_pfd_draw_triangle(fb, sx, sy - r, sx - r, sy, sx + r, sy, col);
    pk_pfd_draw_triangle(fb, sx, sy + r, sx - r, sy, sx + r, sy, col);
}

static void draw_dashed_thick_segment(uint16_t *fb, int x0, int y0, int x1, int y1,
                                      uint16_t col)
{
    const int clip_x0 = -8, clip_x1 = PK_DISPLAY_W + 8;
    const int clip_y0 = MAP_TOP_Y - 8, clip_y1 = PK_DISPLAY_H + 8;
    if ((x0 < clip_x0 && x1 < clip_x0) || (x0 > clip_x1 && x1 > clip_x1)) return;
    if ((y0 < clip_y0 && y1 < clip_y0) || (y0 > clip_y1 && y1 > clip_y1)) return;

    const float dx = (float)(x1 - x0);
    const float dy = (float)(y1 - y0);
    const float dist = hypotf(dx, dy);
    if (dist < 1.0f) return;

    const float dash = 9.0f;
    const float gap = 5.0f;
    const float step = dash + gap;
    const float ux = dx / dist;
    const float uy = dy / dist;
    for (float s = 0.0f; s < dist; s += step) {
        const float e = (s + dash < dist) ? (s + dash) : dist;
        const int sx0 = x0 + (int)lroundf(ux * s);
        const int sy0 = y0 + (int)lroundf(uy * s);
        const int sx1 = x0 + (int)lroundf(ux * e);
        const int sy1 = y0 + (int)lroundf(uy * e);
        /* 1px 深底描边 + 2px 亮天蓝虚线，亮/暗底图均清晰可读 */
        draw_thick_segment(fb, sx0, sy0, sx1, sy1, 2, COL_FPL_BG);
        draw_thick_segment(fb, sx0, sy0, sx1, sy1, 1, col);
    }
}

/* ── 标准转弯率（3°/s）Fly-by 拐点圆弧与等待航线 Racetrack 几何辅助 ───────── */
static double fpl_standard_turn_radius_nm(double spd_kt)
{
    /* 1) 标准 3°/s 转弯率：V(NM/s) / ω(rad/s) = (spd/3600) / (3*pi/180) = spd / (60*pi) */
    const double r_rate1 = spd_kt / (60.0 * M_PI);
    /* 2) ICAO 25° 最大坡度限制：R = V^2 / (g * tan(25°)) ≈ spd^2 / 32000 */
    const double r_bank  = (spd_kt * spd_kt) / 32000.0;
    return r_rate1 > r_bank ? r_rate1 : r_bank;
}

static void draw_dashed_step(uint16_t *fb, int x0, int y0, int x1, int y1,
                             uint16_t col, float *phase)
{
    const int clip_x0 = -8, clip_x1 = PK_DISPLAY_W + 8;
    const int clip_y0 = MAP_TOP_Y - 8, clip_y1 = PK_DISPLAY_H + 8;
    const float dx = (float)(x1 - x0);
    const float dy = (float)(y1 - y0);
    const float dist = hypotf(dx, dy);
    if (dist < 0.5f) return;

    const float dash = 9.0f;
    const float gap  = 6.0f;
    const float period = dash + gap;
    float p = phase ? fmodf(*phase, period) : 0.0f;
    if (p < 0.0f) p += period;

    if (!((x0 < clip_x0 && x1 < clip_x0) || (x0 > clip_x1 && x1 > clip_x1) ||
          (y0 < clip_y0 && y1 < clip_y0) || (y0 > clip_y1 && y1 > clip_y1))) {
        const float ux = dx / dist;
        const float uy = dy / dist;
        float pos = 0.0f;
        float cur_p = p;
        while (pos < dist) {
            if (cur_p < dash) {
                const float rem_dash = dash - cur_p;
                const float seg = (dist - pos < rem_dash) ? (dist - pos) : rem_dash;
                const int sx0 = x0 + (int)lroundf(ux * pos);
                const int sy0 = y0 + (int)lroundf(uy * pos);
                const int sx1 = x0 + (int)lroundf(ux * (pos + seg));
                const int sy1 = y0 + (int)lroundf(uy * (pos + seg));
                draw_thick_segment(fb, sx0, sy0, sx1, sy1, 2, COL_FPL_BG);
                draw_thick_segment(fb, sx0, sy0, sx1, sy1, 1, col);
                pos += seg;
                cur_p += seg;
            } else {
                const float rem_gap = period - cur_p;
                const float skip = (dist - pos < rem_gap) ? (dist - pos) : rem_gap;
                pos += skip;
                cur_p += skip;
                if (cur_p >= period - 1e-4f) cur_p = 0.0f;
            }
        }
    }
    if (phase) *phase = fmodf(p + dist, period);
}

static void fpl_geodesic_dest(double lat_deg, double lon_deg, double bearing_deg,
                              double dist_nm, double *out_lat, double *out_lon)
{
    const double ang  = dist_nm / 3440.065;
    const double lat1 = lat_deg * M_PI / 180.0;
    const double lon1 = lon_deg * M_PI / 180.0;
    const double brg  = bearing_deg * M_PI / 180.0;
    const double lat2 = asin(sin(lat1) * cos(ang) + cos(lat1) * sin(ang) * cos(brg));
    const double lon2 = lon1 + atan2(sin(brg) * sin(ang) * cos(lat1),
                                     cos(ang) - sin(lat1) * sin(lat2));
    *out_lat = lat2 * 180.0 / M_PI;
    *out_lon = lon2 * 180.0 / M_PI;
}

static void draw_quad_bezier(uint16_t *fb,
                             float p0x, float p0y,
                             float cpx, float cpy,
                             float p1x, float p1y,
                             float t_start, float t_end,
                             int half_w, uint16_t col, bool dashed,
                             float *dash_phase)
{
    const int steps = 8;
    int prev_x = 0, prev_y = 0;
    for (int s = 0; s <= steps; ++s) {
        const float t = t_start + (t_end - t_start) * ((float)s / (float)steps);
        const float u = 1.0f - t;
        const int x = (int)lroundf(u * u * p0x + 2.0f * u * t * cpx + t * t * p1x);
        const int y = (int)lroundf(u * u * p0y + 2.0f * u * t * cpy + t * t * p1y);
        if (s > 0) {
            if (dashed) {
                draw_dashed_step(fb, prev_x, prev_y, x, y, col, dash_phase);
            } else {
                draw_thick_segment(fb, prev_x, prev_y, x, y, half_w, col);
            }
        }
        prev_x = x;
        prev_y = y;
    }
}

static void draw_flow_arrow(uint16_t *fb, int x, int y, float vx, float vy, uint16_t col)
{
    const float len = hypotf(vx, vy);
    if (len < 1e-3f) return;
    if (x < 8 || x >= PK_DISPLAY_W - 8 || y < MAP_TOP_Y + 8 || y >= PK_DISPLAY_H - 8) return;
    const float ux = vx / len, uy = vy / len;
    const float px = -uy, py = ux;
    const int tip_x = x + (int)lroundf(ux * 6.0f);
    const int tip_y = y + (int)lroundf(uy * 6.0f);
    const int l_x   = x + (int)lroundf(-ux * 4.5f + px * 4.5f);
    const int l_y   = y + (int)lroundf(-uy * 4.5f + py * 4.5f);
    const int r_x   = x + (int)lroundf(-ux * 4.5f - px * 4.5f);
    const int r_y   = y + (int)lroundf(-uy * 4.5f - py * 4.5f);
    pk_pfd_draw_triangle(fb, tip_x, tip_y, l_x, l_y, r_x, r_y, col);
}

static void compute_flyby_corners(const pk_fpl_leg_t *legs, const int *sx, const int *sy,
                                  uint16_t n_legs, uint8_t zoom, uint16_t cruise_tas_kt,
                                  fpl_corner_arc_t *arcs)
{
    memset(arcs, 0, (size_t)n_legs * sizeof(fpl_corner_arc_t));
    if (n_legs < 3u) return;

    const double world_px = (double)(1u << zoom) * (double)TILE_PX;
    for (uint16_t i = 1u; i + 1u < n_legs; ++i) {
        if ((legs[i].flags & PK_FPL_LEG_FLAG_FLY_OVER) != 0u &&
            legs[i].leg_phase != PK_FPL_PHASE_ALT) {
            continue;
        }

        const float dx1 = (float)(sx[i] - sx[i - 1u]);
        const float dy1 = (float)(sy[i] - sy[i - 1u]);
        const float dx2 = (float)(sx[i + 1u] - sx[i]);
        const float dy2 = (float)(sy[i + 1u] - sy[i]);
        const float len1 = hypotf(dx1, dy1);
        const float len2 = hypotf(dx2, dy2);
        if (len1 < 10.0f || len2 < 10.0f) continue;

        const float u1x = dx1 / len1, u1y = dy1 / len1;
        const float u2x = dx2 / len2, u2y = dy2 / len2;
        float dot = u1x * u2x + u1y * u2y;
        if (dot >  1.0f) dot =  1.0f;
        if (dot < -1.0f) dot = -1.0f;
        const float delta = acosf(dot); /* 0 = 直线, pi = 180° 折返 */
        if (delta < (8.0f * (float)M_PI / 180.0f) ||
            delta > (165.0f * (float)M_PI / 180.0f)) {
            continue;
        }

        /* 按当前航腿限速或巡航真空速计算标准 3°/s 转弯半径并换算为屏幕像素 */
        double spd_kt = legs[i].spd_limit_kt_div2 > 0u
                            ? (double)legs[i].spd_limit_kt_div2 * 2.0
                            : (cruise_tas_kt > 0u ? (double)cruise_tas_kt : 115.0);
        if (legs[i].leg_phase == PK_FPL_PHASE_SID ||
            legs[i].leg_phase == PK_FPL_PHASE_STAR ||
            legs[i].leg_phase == PK_FPL_PHASE_IAP ||
            legs[i].leg_phase == PK_FPL_PHASE_ALT) {
            if (spd_kt > 160.0) spd_kt = 160.0;
        }
        if (spd_kt < 75.0) spd_kt = 75.0;
        const double radius_nm = fpl_standard_turn_radius_nm(spd_kt);
        double cos_lat = cos(((double)legs[i].lat_e7 / 1e7) * M_PI / 180.0);
        if (cos_lat < 0.2) cos_lat = 0.2;
        const double px_per_nm = world_px / (21600.0 * cos_lat);
        float d = (float)(radius_nm * px_per_nm) * tanf(delta * 0.5f);

        const float min_seg = len1 < len2 ? len1 : len2;
        float max_d = min_seg * 0.42f;
        if (max_d > 44.0f) max_d = 44.0f;
        /* 若物理半径算出的切距过小（低缩放时）仍保留至少 10% 或 10px 视觉平滑弧，避免大转角出现硬直角 */
        if (d < 10.0f && delta >= (25.0f * (float)M_PI / 180.0f)) {
            float visual_d = min_seg * 0.22f;
            if (visual_d > 22.0f) visual_d = 22.0f;
            if (visual_d > d) d = visual_d;
        }
        if (d > max_d) d = max_d;
        if (d < 3.0f) continue;

        arcs[i].valid = true;
        arcs[i].cx    = (float)sx[i];
        arcs[i].cy    = (float)sy[i];
        arcs[i].t1x   = (float)sx[i] - u1x * d;
        arcs[i].t1y   = (float)sy[i] - u1y * d;
        arcs[i].t2x   = (float)sx[i] + u2x * d;
        arcs[i].t2y   = (float)sy[i] + u2y * d;
        arcs[i].mx    = 0.25f * arcs[i].t1x + 0.50f * arcs[i].cx + 0.25f * arcs[i].t2x;
        arcs[i].my    = 0.25f * arcs[i].t1y + 0.50f * arcs[i].cy + 0.25f * arcs[i].t2y;
    }
}

static void draw_route_segment_curved(uint16_t *fb,
                                      int x0, int y0, int x1, int y1,
                                      const fpl_corner_arc_t *prev_arc,
                                      const fpl_corner_arc_t *cur_arc,
                                      int half_w, uint16_t col, bool dashed,
                                      float *dash_phase)
{
    int sx0 = x0, sy0 = y0;
    int sx1 = x1, sy1 = y1;
    if (prev_arc && prev_arc->valid) {
        draw_quad_bezier(fb, prev_arc->t1x, prev_arc->t1y, prev_arc->cx, prev_arc->cy,
                         prev_arc->t2x, prev_arc->t2y, 0.5f, 1.0f, half_w, col, dashed, dash_phase);
        sx0 = (int)lroundf(prev_arc->t2x);
        sy0 = (int)lroundf(prev_arc->t2y);
    }
    if (cur_arc && cur_arc->valid) {
        sx1 = (int)lroundf(cur_arc->t1x);
        sy1 = (int)lroundf(cur_arc->t1y);
    }
    if (dashed) {
        draw_dashed_step(fb, sx0, sy0, sx1, sy1, col, dash_phase);
    } else {
        draw_thick_segment(fb, sx0, sy0, sx1, sy1, half_w, col);
    }
    if (cur_arc && cur_arc->valid) {
        draw_quad_bezier(fb, cur_arc->t1x, cur_arc->t1y, cur_arc->cx, cur_arc->cy,
                         cur_arc->t2x, cur_arc->t2y, 0.0f, 0.5f, half_w, col, dashed, dash_phase);
    }
}

/* ── 终端区附属图层：复飞程序虚线 + 等待航线 Racetrack & 流向箭头 ─────────── */
static void render_terminal_aux(uint16_t *fb,
                                const pk_fpl_summary_t *sum,
                                const pk_fpl_leg_t *main_legs, uint16_t n_main,
                                double cwx, double cwy, uint8_t zoom,
                                double cos_r, double sin_r,
                                pk_aero_rect_t *occ, int *nocc, int occ_max)
{
    if (zoom < 9u) return;

    const uint8_t n_missed = pk_fpl_store_copy_missed_legs(s_draw_missed, PK_FPL_MAX_MISSED_LEGS);
    const uint8_t n_holds  = pk_fpl_store_copy_holdings(s_draw_holds, PK_FPL_MAX_HOLDINGS);
    if (n_missed == 0u && n_holds == 0u) return;

    /* 1. 复飞虚线与 MAP 航点（按标准转弯率拐点平滑连接复飞点→等待点，绝不画硬直角） */
    if (n_missed > 0u && !sum->missed_active) {
        pk_fpl_leg_t m_chain[PK_FPL_MAX_MISSED_LEGS + 1u];
        int mx[PK_FPL_MAX_MISSED_LEGS + 1u];
        int my[PK_FPL_MAX_MISSED_LEGS + 1u];
        fpl_corner_arc_t m_arcs[PK_FPL_MAX_MISSED_LEGS + 1u];
        uint8_t cnt = 0u;
        if (n_main > 0u) {
            m_chain[cnt] = main_legs[n_main - 1u];
            m_chain[cnt].flags &= (uint8_t)~PK_FPL_LEG_FLAG_FLY_OVER;
            double wx, wy;
            fpl_lonlat_to_world((double)m_chain[cnt].lon_e7 / 1e7,
                                (double)m_chain[cnt].lat_e7 / 1e7,
                                zoom, &wx, &wy);
            fpl_world_to_screen(wx, wy, cwx, cwy, cos_r, sin_r, &mx[cnt], &my[cnt]);
            ++cnt;
        }
        for (uint8_t i = 0u; i < n_missed; ++i) {
            m_chain[cnt] = s_draw_missed[i];
            /* 复飞点转入等待点同样采用平滑标准转弯弧，避免出现硬直角 */
            m_chain[cnt].flags &= (uint8_t)~PK_FPL_LEG_FLAG_FLY_OVER;
            double wx, wy;
            fpl_lonlat_to_world((double)m_chain[cnt].lon_e7 / 1e7,
                                (double)m_chain[cnt].lat_e7 / 1e7,
                                zoom, &wx, &wy);
            fpl_world_to_screen(wx, wy, cwx, cwy, cos_r, sin_r, &mx[cnt], &my[cnt]);
            ++cnt;
        }
        compute_flyby_corners(m_chain, mx, my, cnt, zoom, sum->cruise_tas_kt, m_arcs);
        float dash_phase = 0.0f;
        for (uint8_t i = 1u; i < cnt; ++i) {
            draw_route_segment_curved(fb,
                                      mx[i - 1u], my[i - 1u],
                                      mx[i], my[i],
                                      &m_arcs[i - 1u], &m_arcs[i],
                                      1, COL_FPL_MISSED, true, &dash_phase);
        }
        const uint8_t offset = (n_main > 0u) ? 1u : 0u;
        for (uint8_t i = 0u; i < n_missed; ++i) {
            /* 若该点同时有等待航线，交由下方 H 徽标统一标注 */
            bool is_hold = false;
            for (uint8_t h = 0u; h < n_holds; ++h) {
                if (strcmp(s_draw_holds[h].ident, s_draw_missed[i].ident) == 0) {
                    is_hold = true;
                    break;
                }
            }
            if (is_hold) continue;
            const int sx = mx[i + offset], sy = my[i + offset];
            if (sx < 4 || sx >= PK_DISPLAY_W - 4 || sy < MAP_TOP_Y + 4 || sy >= PK_DISPLAY_H - 4) continue;
            draw_waypoint_marker(fb, sx, sy, COL_FPL_MISSED, false);
            if (s_draw_missed[i].ident[0]) {
                char tag[16];
                snprintf(tag, sizeof(tag), "MAP %s", s_draw_missed[i].ident);
                const int lw = pk_aa_text_width(tag, PK_AA_XS);
                pk_aero_rect_t r = { sx + 8, sy - PK_AA_XS_H / 2 - 2,
                                     sx + 14 + lw, sy + PK_AA_XS_H / 2 + 2 };
                bool clash = false;
                if (occ && nocc) {
                    for (int j = 0; j < *nocc; ++j) {
                        if (rect_overlaps(&r, &occ[j])) { clash = true; break; }
                    }
                }
                if (!clash && r.x1 < PK_DISPLAY_W - 4 && r.y0 >= MAP_TOP_Y + 2 && r.y1 < PK_DISPLAY_H - 20) {
                    if (occ && nocc && *nocc < occ_max) occ[(*nocc)++] = r;
                    pk_pfd_darken_rect(fb, r.x0, r.y0, r.x1, r.y1, 150);
                    pk_gfx_draw_round_rect_border(fb, r.x0, r.y0, r.x1, r.y1, 3, 1, COL_FPL_MISSED);
                    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, r.x0 + 3, sy - PK_AA_XS_H / 2,
                               tag, COL_FPL_MISSED, PK_AA_XS);
                }
            }
        }
    }

    /* 2. 等待航线 Racetrack + 入/出航流向箭头 + H 徽标 */
    for (uint8_t h = 0u; h < n_holds; ++h) {
        const pk_fpl_holding_t *hp = &s_draw_holds[h];
        const double fix_lat = (double)hp->lat_e7 / 1e7;
        const double fix_lon = (double)hp->lon_e7 / 1e7;
        const bool is_right  = (hp->flags & PK_FPL_HOLD_FLAG_LEFT_TURN) == 0u;
        const double mag_var = (hp->mag_var_x10 == PK_FPL_ALT_NONE) ? 0.0 : ((double)hp->mag_var_x10 / 10.0);
        const double inb_true = fmod((double)hp->inbound_course_d10 / 10.0 + mag_var + 360.0, 360.0);
        const double out_true = fmod(inb_true + 180.0, 360.0);
        const double perp_deg = fmod(inb_true + (is_right ? 90.0 : 270.0), 360.0);

        double spd_kt = hp->spd_limit_kt_div2 > 0u
                            ? (double)hp->spd_limit_kt_div2 * 2.0
                            : (sum->cruise_tas_kt > 0u ? (double)sum->cruise_tas_kt : 130.0);
        if (spd_kt < 85.0)  spd_kt = 85.0;
        if (spd_kt > 180.0) spd_kt = 180.0;
        /* 与手机端 HoldingPatternGeometry 100% 对齐：ICAO 25° 坡度转弯半径 R = TAS² / 32000 NM */
        const double r_nm = (spd_kt * spd_kt) / 32000.0;
        const double leg_nm = hp->leg_dist_nm_x10 > 0u
                                  ? (double)hp->leg_dist_nm_x10 / 10.0
                                  : (spd_kt / 60.0);

        /* 两个半圆圆心与 4 个切点 */
        double c1_lat, c1_lon, c2_lat, c2_lon, inb_start_lat, inb_start_lon;
        fpl_geodesic_dest(fix_lat, fix_lon, perp_deg, r_nm, &c1_lat, &c1_lon);
        fpl_geodesic_dest(fix_lat, fix_lon, out_true, leg_nm, &inb_start_lat, &inb_start_lon);
        fpl_geodesic_dest(inb_start_lat, inb_start_lon, perp_deg, r_nm, &c2_lat, &c2_lon);

        const int arc_n = 12;
        int rx[32], ry[32];
        int np = 0;
        const double start1 = fmod(perp_deg + 180.0, 360.0);
        const double dir_sign = is_right ? 1.0 : -1.0;
        for (int k = 0; k <= arc_n; ++k) {
            double brg = fmod(start1 + dir_sign * (180.0 * (double)k / (double)arc_n) + 720.0, 360.0);
            double plat, plon, wx, wy;
            fpl_geodesic_dest(c1_lat, c1_lon, brg, r_nm, &plat, &plon);
            fpl_lonlat_to_world(plon, plat, zoom, &wx, &wy);
            fpl_world_to_screen(wx, wy, cwx, cwy, cos_r, sin_r, &rx[np], &ry[np]);
            ++np;
        }
        const double start2 = perp_deg;
        for (int k = 0; k <= arc_n; ++k) {
            double brg = fmod(start2 + dir_sign * (180.0 * (double)k / (double)arc_n) + 720.0, 360.0);
            double plat, plon, wx, wy;
            fpl_geodesic_dest(c2_lat, c2_lon, brg, r_nm, &plat, &plon);
            fpl_lonlat_to_world(plon, plat, zoom, &wx, &wy);
            fpl_world_to_screen(wx, wy, cwx, cwy, cos_r, sin_r, &rx[np], &ry[np]);
            ++np;
        }
        float hold_phase = 0.0f;
        for (int k = 0; k < np; ++k) {
            const int nxt = (k + 1) % np;
            draw_dashed_step(fb, rx[k], ry[k], rx[nxt], ry[nxt], COL_FPL_HOLD, &hold_phase);
        }

        /* 出航边中点与入航边中点绘制流向箭头 */
        const int out_x0 = rx[arc_n],     out_y0 = ry[arc_n];
        const int out_x1 = rx[arc_n + 1], out_y1 = ry[arc_n + 1];
        draw_flow_arrow(fb, (out_x0 + out_x1) / 2, (out_y0 + out_y1) / 2,
                        (float)(out_x1 - out_x0), (float)(out_y1 - out_y0), COL_FPL_HOLD);
        const int inb_x0 = rx[np - 1], inb_y0 = ry[np - 1];
        const int inb_x1 = rx[0],      inb_y1 = ry[0];
        draw_flow_arrow(fb, (inb_x0 + inb_x1) / 2, (inb_y0 + inb_y1) / 2,
                        (float)(inb_x1 - inb_x0), (float)(inb_y1 - inb_y0), COL_FPL_HOLD);

        /* 等待点 H 徽标与入航向标签 */
        const int fx = rx[0], fy = ry[0];
        if (fx >= 8 && fx < PK_DISPLAY_W - 8 && fy >= MAP_TOP_Y + 8 && fy < PK_DISPLAY_H - 8) {
            pk_pfd_fill_round_rect(fb, fx - 7, fy - 7, fx + 7, fy + 7, 7, COL_FPL_HOLD);
            pk_gfx_draw_round_rect_border(fb, fx - 7, fy - 7, fx + 7, fy + 7, 7, 1, COL_FPL_BG);
            const int hw = pk_aa_text_width("H", PK_AA_XS);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, fx - hw / 2, fy - PK_AA_XS_H / 2,
                       "H", COL_FPL_BG, PK_AA_XS);

            char hlbl[28];
            const int inb_i = ((int)lround((double)hp->inbound_course_d10 / 10.0) % 360 + 360) % 360;
            snprintf(hlbl, sizeof(hlbl), "%s %03d~%c",
                     hp->ident[0] ? hp->ident : "HOLD", inb_i, is_right ? 'R' : 'L');
            const int lw = pk_aa_text_width(hlbl, PK_AA_XS);
            pk_aero_rect_t r = { fx + 10, fy - PK_AA_XS_H / 2 - 2,
                                 fx + 16 + lw, fy + PK_AA_XS_H / 2 + 2 };
            if (r.x1 < PK_DISPLAY_W - 4 && r.y0 >= MAP_TOP_Y + 2 && r.y1 < PK_DISPLAY_H - 20) {
                if (occ && nocc && *nocc < occ_max) occ[(*nocc)++] = r;
                pk_pfd_darken_rect(fb, r.x0, r.y0, r.x1, r.y1, 175);
                pk_gfx_draw_round_rect_border(fb, r.x0, r.y0, r.x1, r.y1, 3, 1, COL_FPL_HOLD);
                pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, r.x0 + 3, fy - PK_AA_XS_H / 2,
                           hlbl, COL_FPL_HOLD, PK_AA_XS);
            }
        }
    }
}

static void render_training_airspace(uint16_t *fb,
                                     double cwx, double cwy, uint8_t zoom,
                                     double cos_r, double sin_r,
                                     pk_aero_rect_t *occ, int *nocc, int occ_max)
{
    pk_fpl_airspace_t as;
    if (!pk_fpl_store_get_airspace(&as)) return;

    int pts_x[36];
    int pts_y[36];
    int n_pts = 0;

    if (as.shape_type == 1u && as.vertex_count >= 3u) {
        const uint8_t lim = as.vertex_count <= PK_FPL_MAX_AIRSPACE_VERTS
                                ? as.vertex_count
                                : PK_FPL_MAX_AIRSPACE_VERTS;
        for (uint8_t i = 0; i < lim; ++i) {
            double wx, wy;
            fpl_lonlat_to_world((double)as.verts[i].lon_e7 / 1e7,
                                (double)as.verts[i].lat_e7 / 1e7,
                                zoom, &wx, &wy);
            fpl_world_to_screen(wx, wy, cwx, cwy, cos_r, sin_r, &pts_x[n_pts], &pts_y[n_pts]);
            ++n_pts;
        }
    } else {
        const double r_nm = (double)as.radius_nm_x100 / 100.0;
        const double ang_dist = r_nm / 3440.065;
        const double lat1 = ((double)as.center_lat_e7 / 1e7) * M_PI / 180.0;
        const double lon1 = ((double)as.center_lon_e7 / 1e7) * M_PI / 180.0;
        const int segs = 36;
        for (int i = 0; i < segs; ++i) {
            const double brng = (double)i * (2.0 * M_PI) / (double)segs;
            const double lat2 = asin(sin(lat1) * cos(ang_dist) +
                                     cos(lat1) * sin(ang_dist) * cos(brng));
            const double lon2 = lon1 + atan2(sin(brng) * sin(ang_dist) * cos(lat1),
                                             cos(ang_dist) - sin(lat1) * sin(lat2));
            double wx, wy;
            fpl_lonlat_to_world(lon2 * 180.0 / M_PI, lat2 * 180.0 / M_PI, zoom, &wx, &wy);
            fpl_world_to_screen(wx, wy, cwx, cwy, cos_r, sin_r, &pts_x[n_pts], &pts_y[n_pts]);
            ++n_pts;
        }
    }

    if (n_pts < 3) return;
    for (int i = 0; i < n_pts; ++i) {
        const int j = (i + 1) % n_pts;
        draw_dashed_thick_segment(fb, pts_x[i], pts_y[i], pts_x[j], pts_y[j], COL_FPL_AIRSPACE);
    }

    /* 在空域中心绘制简洁高度带标签（如 "AREA SFC-3000 AGL"） */
    double c_wx, c_wy;
    fpl_lonlat_to_world((double)as.center_lon_e7 / 1e7,
                        (double)as.center_lat_e7 / 1e7,
                        zoom, &c_wx, &c_wy);
    int cx, cy;
    fpl_world_to_screen(c_wx, c_wy, cwx, cwy, cos_r, sin_r, &cx, &cy);
    if (cx < 20 || cx >= PK_DISPLAY_W - 20 || cy < MAP_TOP_Y + 14 || cy >= PK_DISPLAY_H - 20) {
        return;
    }

    char alt_buf[48];
    const int floor_ft = (int)as.floor_100ft * 100;
    const int ceil_ft = (int)as.ceiling_100ft * 100;
    const char *ref_str = as.alt_ref == 1u ? "MSL" : "AGL";
    if (floor_ft <= 0) {
        snprintf(alt_buf, sizeof(alt_buf), "SFC-%d %s", ceil_ft, ref_str);
    } else {
        snprintf(alt_buf, sizeof(alt_buf), "%d-%d %s", floor_ft, ceil_ft, ref_str);
    }

    /* 提取 ASCII 可见名称前缀（Box 点阵字库为 ASCII，非 ASCII 名称自动回退 "AREA"） */
    char label[96];
    bool ascii_ok = as.name[0] != '\0';
    for (size_t i = 0; as.name[i] != '\0'; ++i) {
        const unsigned char ch = (unsigned char)as.name[i];
        if (ch < 0x20u || ch > 0x7Eu) {
            ascii_ok = false;
            break;
        }
    }
    if (ascii_ok) {
        snprintf(label, sizeof(label), "%s %s", as.name, alt_buf);
    } else {
        snprintf(label, sizeof(label), "AREA %s", alt_buf);
    }

    const int lw = pk_aa_text_width(label, PK_AA_XS);
    const int rx0 = cx - (lw + 8) / 2;
    const int rx1 = rx0 + lw + 8;
    const int ry0 = cy - PK_AA_XS_H / 2 - 2;
    const int ry1 = cy + PK_AA_XS_H / 2 + 2;
    if (rx0 >= 4 && rx1 < PK_DISPLAY_W - 4 && ry0 >= MAP_TOP_Y + 2 && ry1 < PK_DISPLAY_H - 16) {
        pk_aero_rect_t r = { rx0, ry0, rx1, ry1 };
        if (occ && nocc && *nocc < occ_max) occ[(*nocc)++] = r;
        pk_pfd_darken_rect(fb, rx0, ry0, rx1, ry1, 175);
        pk_gfx_draw_round_rect_border(fb, rx0, ry0, rx1, ry1, 4, 1, COL_FPL_AIRSPACE);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, rx0 + 4, cy - PK_AA_XS_H / 2,
                   label, COL_FPL_SID, PK_AA_XS);
    }
}

void pk_fpl_map_render_route(uint16_t *fb,
                             double center_lat, double center_lon,
                             uint8_t zoom, float map_rot_deg,
                             bool own_valid, double own_lat, double own_lon,
                             pk_aero_rect_t *occ, int *nocc, int occ_max)
{
    pk_fpl_summary_t sum;
    uint16_t n_legs = pk_fpl_store_copy_legs(s_draw_legs, PK_FPL_MAX_LEGS, &sum);
    if (!sum.has_plan && !sum.direct_to.active) return;

    double cwx, cwy;
    fpl_lonlat_to_world(center_lon, center_lat, zoom, &cwx, &cwy);
    const double rad = (double)map_rot_deg * M_PI / 180.0;
    const double cos_r = cos(rad), sin_r = sin(rad);

    /* 0. 先绘制激活计划附带的训练空域虚线边界与高度标签（位于航线折线下方） */
    if (sum.has_plan) {
        render_training_airspace(fb, cwx, cwy, zoom, cos_r, sin_r, occ, nocc, occ_max);
        render_terminal_aux(fb, &sum, s_draw_legs, n_legs, cwx, cwy, zoom, cos_r, sin_r, occ, nocc, occ_max);
    }

    /* 1. 绘制计划折线（带标准转弯率 Fly-by 拐点圆弧；非激活腿先画，激活腿最后加粗高亮） */
    if (sum.has_plan && n_legs >= 2) {
        for (uint16_t i = 0; i < n_legs; ++i) {
            double wx, wy;
            fpl_lonlat_to_world((double)s_draw_legs[i].lon_e7 / 1e7,
                                (double)s_draw_legs[i].lat_e7 / 1e7,
                                zoom, &wx, &wy);
            fpl_world_to_screen(wx, wy, cwx, cwy, cos_r, sin_r, &s_draw_sx[i], &s_draw_sy[i]);
        }
        compute_flyby_corners(s_draw_legs, s_draw_sx, s_draw_sy, n_legs, zoom,
                              sum.cruise_tas_kt, s_draw_arcs);

        uint16_t act_i = 0;
        bool have_act_seg = false;
        uint16_t act_col = COL_FPL_ACTIVE;

        for (uint16_t i = 1; i < n_legs; ++i) {
            uint16_t col = phase_color(s_draw_legs[i].leg_phase);
            if (!sum.direct_to.active && i == sum.active_leg_idx) {
                act_i = i;
                act_col = col;
                have_act_seg = true;
            } else {
                draw_route_segment_curved(fb,
                                          s_draw_sx[i - 1u], s_draw_sy[i - 1u],
                                          s_draw_sx[i], s_draw_sy[i],
                                          &s_draw_arcs[i - 1u], &s_draw_arcs[i],
                                          1, col, false, NULL);
            }
        }
        if (have_act_seg && act_i >= 1u) {
            /* 发光白描边 + 高亮加粗内芯（严格沿标准转弯弧绘制） */
            draw_route_segment_curved(fb,
                                      s_draw_sx[act_i - 1u], s_draw_sy[act_i - 1u],
                                      s_draw_sx[act_i], s_draw_sy[act_i],
                                      &s_draw_arcs[act_i - 1u], &s_draw_arcs[act_i],
                                      3, COL_FPL_WHITE, false, NULL);
            draw_route_segment_curved(fb,
                                      s_draw_sx[act_i - 1u], s_draw_sy[act_i - 1u],
                                      s_draw_sx[act_i], s_draw_sy[act_i],
                                      &s_draw_arcs[act_i - 1u], &s_draw_arcs[act_i],
                                      2, act_col, false, NULL);
        }

        /* 2. 绘制航点符号与名称标签 */
        for (uint16_t i = 0; i < n_legs; ++i) {
            const int sx = s_draw_sx[i], sy = s_draw_sy[i];
            if (sx < 0 || sx >= PK_DISPLAY_W || sy < MAP_TOP_Y || sy >= PK_DISPLAY_H) continue;

            const bool is_act = (!sum.direct_to.active && i == sum.active_leg_idx);
            const uint16_t col = is_act ? COL_FPL_ACTIVE : phase_color(s_draw_legs[i].leg_phase);
            draw_waypoint_marker(fb, sx, sy, col, is_act);

            if (s_draw_legs[i].ident[0]) {
                const int lw = pk_aa_text_width(s_draw_legs[i].ident, PK_AA_XS);
                pk_aero_rect_t r = {
                    sx + 9, sy - PK_AA_XS_H / 2 - 2,
                    sx + 9 + lw + 6, sy + PK_AA_XS_H / 2 + 2
                };
                bool clash = false;
                if (!is_act && occ && nocc) {
                    for (int j = 0; j < *nocc; ++j) {
                        if (rect_overlaps(&r, &occ[j])) { clash = true; break; }
                    }
                }
                if (!clash && r.x1 < PK_DISPLAY_W - 4 && r.y0 >= MAP_TOP_Y + 2 && r.y1 < PK_DISPLAY_H - 20) {
                    if (occ && nocc && *nocc < occ_max) occ[(*nocc)++] = r;
                    pk_pfd_darken_rect(fb, r.x0, r.y0, r.x1, r.y1, is_act ? 190 : 140);
                    if (is_act) {
                        pk_gfx_draw_round_rect_border(fb, r.x0, r.y0, r.x1, r.y1, 3, 1, COL_FPL_ACTIVE);
                    }
                    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, r.x0 + 3, sy - PK_AA_XS_H / 2,
                               s_draw_legs[i].ident, is_act ? COL_FPL_WHITE : col, PK_AA_XS);
                }
            }
        }
    }

    /* 3. 绘制 Direct-To 高亮航线与目标标 */
    if (sum.direct_to.active) {
        double twx, twy;
        fpl_lonlat_to_world(sum.direct_to.to_lon, sum.direct_to.to_lat, zoom, &twx, &twy);
        int tx, ty;
        fpl_world_to_screen(twx, twy, cwx, cwy, cos_r, sin_r, &tx, &ty);

        bool have_orig = own_valid || sum.direct_to.from_valid;
        double olat = own_valid ? own_lat : sum.direct_to.from_lat;
        double olon = own_valid ? own_lon : sum.direct_to.from_lon;
        if (have_orig) {
            double owx, owy;
            fpl_lonlat_to_world(olon, olat, zoom, &owx, &owy);
            int ox, oy;
            fpl_world_to_screen(owx, owy, cwx, cwy, cos_r, sin_r, &ox, &oy);
            draw_thick_segment(fb, ox, oy, tx, ty, 3, COL_FPL_WHITE);
            draw_thick_segment(fb, ox, oy, tx, ty, 2, COL_FPL_ACTIVE);
        }
        draw_waypoint_marker(fb, tx, ty, COL_FPL_ACTIVE, true);
        if (tx >= 0 && tx < PK_DISPLAY_W - 40 && ty >= MAP_TOP_Y + 4 && ty < PK_DISPLAY_H - 24) {
            char tag[16];
            snprintf(tag, sizeof(tag), "DCT %s", sum.direct_to.ident);
            int lw = pk_aa_text_width(tag, PK_AA_XS);
            pk_pfd_fill_round_rect(fb, tx + 9, ty - PK_AA_XS_H / 2 - 2,
                                   tx + 15 + lw, ty + PK_AA_XS_H / 2 + 2, 4, COL_FPL_CARD_HI);
            pk_gfx_draw_round_rect_border(fb, tx + 9, ty - PK_AA_XS_H / 2 - 2,
                                          tx + 15 + lw, ty + PK_AA_XS_H / 2 + 2, 4, 1, COL_FPL_ACTIVE);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, tx + 12, ty - PK_AA_XS_H / 2,
                       tag, COL_FPL_WHITE, PK_AA_XS);
        }
    }
}

void pk_fpl_map_render_banner(uint16_t *fb)
{
    pk_fpl_summary_t sum;
    pk_fpl_store_get_summary(&sum);
    if (!sum.has_plan && !sum.direct_to.active) return;

    pk_fpl_nav_t nav;
    pk_fpl_nav_get(&nav);

    const bool nav_armed = pk_fpl_store_is_nav_armed();

    /* ── 地图预览待启动导航态：显示计划摘要 + 醒目 [START NAV] 与 [X] 按钮 ── */
    if (sum.has_plan && !nav_armed) {
        pk_gfx_blend_rect(fb, BANNER_X0, BANNER_Y0, BANNER_X1, BANNER_Y1, COL_FPL_BG, 232);
        pk_gfx_draw_round_rect_border(fb, BANNER_X0, BANNER_Y0, BANNER_X1, BANNER_Y1,
                                      8, 2, COL_FPL_IAP);
        /* [START NAV] 绿色主确认按钮 */
        const int sx0 = BANNER_X1 - 156, sx1 = BANNER_X1 - 44;
        const int by0 = BANNER_Y0 + 3,   by1 = BANNER_Y1 - 3;

        char prev_line[64];
        snprintf(prev_line, sizeof(prev_line), "NEW %s>%s (%u pts)",
                 sum.dep_icao, sum.dest_icao, (unsigned)sum.leg_count);
        const int max_pw = sx0 - (BANNER_X0 + 16);
        char fit_line[64];
        snprintf(fit_line, sizeof(fit_line), "%s", prev_line);
        while (pk_aa_text_width(fit_line, PK_AA_XS) > max_pw && strlen(fit_line) > 4) {
            size_t n = strlen(fit_line);
            fit_line[n - 4] = '.';
            fit_line[n - 3] = '.';
            fit_line[n - 2] = '.';
            fit_line[n - 1] = '\0';
        }
        const int ty = BANNER_Y0 + (BANNER_Y1 - BANNER_Y0 - PK_AA_XS_H) / 2;
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, BANNER_X0 + 10, ty,
                   fit_line, COL_FPL_WHITE, PK_AA_XS);

        pk_pfd_fill_round_rect(fb, sx0, by0, sx1, by1, 6, COL_FPL_IAP);
        const char *slbl = "START NAV";
        int sw = pk_aa_text_width(slbl, PK_AA_XS);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, (sx0 + sx1 - sw) / 2,
                   (by0 + by1 - PK_AA_XS_H) / 2, slbl, COL_FPL_BG, PK_AA_XS);

        /* [X] 取消按钮 */
        const int cx0 = BANNER_X1 - 38, cx1 = BANNER_X1 - 6;
        pk_pfd_fill_round_rect(fb, cx0, by0, cx1, by1, 6, COL_FPL_CARD);
        pk_gfx_draw_round_rect_border(fb, cx0, by0, cx1, by1, 6, 1, COL_FPL_RED);
        int xw = pk_aa_text_width("X", PK_AA_XS);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, (cx0 + cx1 - xw) / 2,
                   (by0 + by1 - PK_AA_XS_H) / 2, "X", COL_FPL_RED, PK_AA_XS);
        return;
    }

    pk_fpl_leg_t cur_leg = {0};
    const bool have_cur_leg = pk_fpl_store_get_leg(sum.active_leg_idx, &cur_leg);
    const bool show_ga_btn = !sum.missed_active && sum.missed_count > 0u && have_cur_leg &&
                             (cur_leg.leg_phase == PK_FPL_PHASE_STAR ||
                              cur_leg.leg_phase == PK_FPL_PHASE_IAP ||
                              cur_leg.leg_phase == PK_FPL_PHASE_DEST);
    const bool show_res_btn = sum.can_restore_approach;

    pk_gfx_blend_rect(fb, BANNER_X0, BANNER_Y0, BANNER_X1, BANNER_Y1, COL_FPL_BG, 220);
    pk_gfx_draw_round_rect_border(fb, BANNER_X0, BANNER_Y0, BANNER_X1, BANNER_Y1,
                                  8, sum.missed_active ? 2 : 1,
                                  sum.missed_active ? COL_FPL_MISSED
                                                    : (nav.is_approach ? COL_FPL_IAP : COL_FPL_ACTIVE));

    char line[72];
    if (nav.nav_valid) {
        char ete_buf[12];
        if (nav.ete_sec == PK_FPL_ETE_NONE) {
            snprintf(ete_buf, sizeof(ete_buf), "--m");
        } else {
            unsigned mins = (nav.ete_sec + 30u) / 60u;
            if (mins >= 60u) snprintf(ete_buf, sizeof(ete_buf), "%uh%02u", mins / 60u, mins % 60u);
            else             snprintf(ete_buf, sizeof(ete_buf), "%02um", mins);
        }
        int dtk_i = ((int)lroundf(nav.dtk_mag_deg) % 360 + 360) % 360;
        snprintf(line, sizeof(line), "%s%s  %.1fNM  %s  DTK %03d~",
                 sum.missed_active ? "GA > " : (nav.direct_to ? "DCT " : "> "),
                 nav.active_ident[0] ? nav.active_ident : "---",
                 (double)nav.dis_nm, ete_buf, dtk_i);
    } else if (sum.direct_to.active) {
        snprintf(line, sizeof(line), "DCT %s  NO GNSS", sum.direct_to.ident);
    } else if (sum.missed_active) {
        const char *wpt = have_cur_leg ? cur_leg.ident : "---";
        snprintf(line, sizeof(line), "GA %s -> %s (%u/%u)",
                 sum.dest_icao, wpt,
                 (unsigned)(sum.active_leg_idx + 1u), (unsigned)sum.leg_count);
    } else {
        const char *wpt = have_cur_leg ? cur_leg.ident : "---";
        snprintf(line, sizeof(line), "FPL %s>%s  %s (%u/%u)",
                 sum.dep_icao, sum.dest_icao, wpt,
                 (unsigned)(sum.active_leg_idx + 1u), (unsigned)sum.leg_count);
    }

    const int ty = BANNER_Y0 + (BANNER_Y1 - BANNER_Y0 - PK_AA_S_H) / 2;
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, BANNER_X0 + 10, ty, line,
               sum.missed_active ? COL_FPL_MISSED : COL_FPL_WHITE, PK_AA_S);

    const int by0 = BANNER_Y0 + 4, by1 = BANNER_Y1 - 4;
    if (show_ga_btn || show_res_btn) {
        const int gx0 = BANNER_X1 - 122, gx1 = BANNER_X1 - 74;
        const uint16_t gbg = show_res_btn ? COL_FPL_CARD : COL_FPL_MISSED;
        const uint16_t gfg = show_res_btn ? COL_FPL_MISSED : COL_FPL_BG;
        const char *glbl = show_res_btn ? "RES" : "GA";
        pk_pfd_fill_round_rect(fb, gx0, by0, gx1, by1, 6, gbg);
        pk_gfx_draw_round_rect_border(fb, gx0, by0, gx1, by1, 6, 1, COL_FPL_MISSED);
        int gw = pk_aa_text_width(glbl, PK_AA_XS);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, (gx0 + gx1 - gw) / 2,
                   (by0 + by1 - PK_AA_XS_H) / 2, glbl, gfg, PK_AA_XS);
    }

    /* 右侧紧凑 [LEGS] 胶囊提示可点击打开抽屉 */
    const int bx0 = BANNER_X1 - 68, bx1 = BANNER_X1 - 6;
    pk_pfd_fill_round_rect(fb, bx0, by0, bx1, by1, 6, s_drawer_open ? COL_FPL_ACTIVE : COL_FPL_CARD);
    pk_gfx_draw_round_rect_border(fb, bx0, by0, bx1, by1, 6, 1, COL_FPL_ACTIVE);
    const char *blbl = "LEGS";
    int bw = pk_aa_text_width(blbl, PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, (bx0 + bx1 - bw) / 2,
               (by0 + by1 - PK_AA_XS_H) / 2, blbl,
               s_drawer_open ? COL_FPL_BG : COL_FPL_WHITE, PK_AA_XS);
}

bool pk_fpl_map_banner_hit(int x, int y)
{
    pk_fpl_summary_t sum;
    pk_fpl_store_get_summary(&sum);
    if (!sum.has_plan && !sum.direct_to.active) return false;
    return x >= BANNER_X0 - 4 && x <= BANNER_X1 + 4 &&
           y >= BANNER_Y0 - 4 && y <= BANNER_Y1 + 4;
}

void pk_fpl_map_banner_tap(int x, int y)
{
    (void)y;
    pk_fpl_summary_t sum;
    pk_fpl_store_get_summary(&sum);
    if (sum.has_plan && !pk_fpl_store_is_nav_armed()) {
        /* 预览态：点 [START NAV] 激活导航；点 [X] 清除计划；其余打开航腿列表 */
        if (x >= BANNER_X1 - 160 && x <= BANNER_X1 - 42) {
            pk_fpl_store_set_nav_armed(true);
            return;
        }
        if (x >= BANNER_X1 - 40 && x <= BANNER_X1 + 4) {
            (void)pk_fpl_store_clear();
            pk_fpl_nav_reset();
            return;
        }
        pk_fpl_drawer_toggle();
        return;
    }
    if (x >= BANNER_X1 - 124 && x <= BANNER_X1 - 72) {
        if (sum.can_restore_approach) {
            (void)pk_fpl_store_restore_approach();
            return;
        }
        pk_fpl_leg_t cur = {0};
        if (!sum.missed_active && sum.missed_count > 0u &&
            pk_fpl_store_get_leg(sum.active_leg_idx, &cur) &&
            (cur.leg_phase == PK_FPL_PHASE_STAR ||
             cur.leg_phase == PK_FPL_PHASE_IAP ||
             cur.leg_phase == PK_FPL_PHASE_DEST)) {
            (void)pk_fpl_store_activate_missed_approach();
            return;
        }
    }
    pk_fpl_drawer_toggle();
}

/* ── 全局「收到移动设备飞行计划」置顶确认模态窗 ─────────────────────── */
#define INC_X0  128
#define INC_X1  672
#define INC_Y0  96
#define INC_Y1  384

#define INC_BTN_L_X0  156
#define INC_BTN_L_X1  386
#define INC_BTN_R_X0  406
#define INC_BTN_R_X1  644
#define INC_BTN_Y0    312
#define INC_BTN_Y1    364

/* 自动降档字号 + 末尾省略号截断，确保弹窗内任何文字绝不溢出容器 */
static void draw_fitted_centered_text(uint16_t *fb,
                                      int cx,
                                      int cy_top,
                                      int box_h,
                                      int max_w,
                                      const char *text,
                                      uint16_t color,
                                      pk_aa_size_t preferred)
{
    pk_aa_size_t sz = preferred;
    while (sz > PK_AA_XS && pk_aa_text_width(text, sz) > max_w) {
        sz = (pk_aa_size_t)((int)sz - 1);
    }

    char buf[80];
    snprintf(buf, sizeof(buf), "%s", text);
    while (pk_aa_text_width(buf, sz) > max_w && strlen(buf) > 4) {
        size_t n = strlen(buf);
        buf[n - 4] = '.';
        buf[n - 3] = '.';
        buf[n - 2] = '.';
        buf[n - 1] = '\0';
    }

    const int tw = pk_aa_text_width(buf, sz);
    const int th = pk_aa_cell_h(sz);
    const int y  = cy_top + (box_h - th) / 2;
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, cx - tw / 2, y, buf, color, sz);
}

bool pk_fpl_incoming_modal_visible(void)
{
    return pk_fpl_store_has_incoming_prompt();
}

void pk_fpl_incoming_modal_render(uint16_t *fb)
{
    if (!pk_fpl_store_has_incoming_prompt()) return;

    pk_fpl_summary_t sum;
    pk_fpl_store_get_summary(&sum);
    if (!sum.has_plan) {
        pk_fpl_store_clear_incoming_prompt();
        return;
    }

    const int cx = (INC_X0 + INC_X1) / 2;

    /* 半透暗色全屏遮罩 + 高对比圆角弹窗卡片 */
    pk_pfd_darken_rect(fb, 0, 0, PK_DISPLAY_W, PK_DISPLAY_H, 185);
    pk_pfd_fill_round_rect(fb, INC_X0, INC_Y0, INC_X1, INC_Y1, 18, COL_FPL_BG);
    pk_gfx_draw_round_rect_border(fb, INC_X0, INC_Y0, INC_X1, INC_Y1, 18, 2, COL_FPL_SID);

    /* 顶部标题条（M 号 26px，居中且严格限宽） */
    draw_fitted_centered_text(fb, cx, INC_Y0 + 18, 30, 496,
                              "FLIGHT PLAN RECEIVED", COL_FPL_SID, PK_AA_M);

    /* 副标题：来自移动设备提示（XS 号 17px，紧凑清晰） */
    draw_fitted_centered_text(fb, cx, INC_Y0 + 54, 22, 496,
                              "Pushed from mobile - view route on map?",
                              COL_FPL_MUTED, PK_AA_XS);

    /* 中央航路摘要卡片（宽 496px，高 100px，严格防溢出） */
    pk_pfd_fill_round_rect(fb, INC_X0 + 24, INC_Y0 + 90, INC_X1 - 24, INC_Y0 + 190, 12, COL_FPL_CARD);
    pk_gfx_draw_round_rect_border(fb, INC_X0 + 24, INC_Y0 + 90, INC_X1 - 24, INC_Y0 + 190, 12, 1, COL_FPL_BORDER);

    char route_hdr[48];
    if (sum.dep_rwy[0] && sum.arr_rwy[0]) {
        snprintf(route_hdr, sizeof(route_hdr), "%s/%s -> %s/%s",
                 sum.dep_icao, sum.dep_rwy, sum.dest_icao, sum.arr_rwy);
    } else {
        snprintf(route_hdr, sizeof(route_hdr), "%s -> %s",
                 sum.dep_icao, sum.dest_icao);
    }
    draw_fitted_centered_text(fb, cx, INC_Y0 + 104, 32, 464,
                              route_hdr, COL_FPL_WHITE, PK_AA_M);

    /* 黄色摘要行：紧凑格式 + XS 字号 + 宽度自适应，绝不撑破卡片 */
    char meta[64];
    snprintf(meta, sizeof(meta), "%u WPT  |  %u ft  |  %s",
             (unsigned)sum.leg_count,
             (unsigned)sum.cruise_alt_100ft * 100u,
             (sum.flags & PK_FPL_FLAG_IS_IFR) ? "IFR" : "VFR");
    draw_fitted_centered_text(fb, cx, INC_Y0 + 148, 26, 464,
                              meta, COL_FPL_STAR, PK_AA_XS);

    /* 左按钮：LATER */
    pk_pfd_fill_round_rect(fb, INC_BTN_L_X0, INC_BTN_Y0, INC_BTN_L_X1, INC_BTN_Y1, 12, COL_FPL_CARD);
    pk_gfx_draw_round_rect_border(fb, INC_BTN_L_X0, INC_BTN_Y0, INC_BTN_L_X1, INC_BTN_Y1, 12, 1, COL_FPL_BORDER);
    draw_fitted_centered_text(fb, (INC_BTN_L_X0 + INC_BTN_L_X1) / 2,
                              INC_BTN_Y0, INC_BTN_Y1 - INC_BTN_Y0,
                              INC_BTN_L_X1 - INC_BTN_L_X0 - 16,
                              "LATER", COL_FPL_MUTED, PK_AA_S);

    /* 右主按钮：VIEW ON MAP */
    pk_pfd_fill_round_rect(fb, INC_BTN_R_X0, INC_BTN_Y0, INC_BTN_R_X1, INC_BTN_Y1, 12, COL_FPL_IAP);
    draw_fitted_centered_text(fb, (INC_BTN_R_X0 + INC_BTN_R_X1) / 2,
                              INC_BTN_Y0, INC_BTN_Y1 - INC_BTN_Y0,
                              INC_BTN_R_X1 - INC_BTN_R_X0 - 16,
                              "VIEW ON MAP", COL_FPL_BG, PK_AA_S);
}

int pk_fpl_incoming_modal_tap(int x, int y)
{
    if (!pk_fpl_store_has_incoming_prompt()) return 0;

    if (x >= INC_BTN_R_X0 && x <= INC_BTN_R_X1 &&
        y >= INC_BTN_Y0 && y <= INC_BTN_Y1) {
        pk_fpl_store_clear_incoming_prompt();
        return 1;
    }
    if (x >= INC_BTN_L_X0 && x <= INC_BTN_L_X1 &&
        y >= INC_BTN_Y0 && y <= INC_BTN_Y1) {
        pk_fpl_store_clear_incoming_prompt();
        return -1;
    }
    return 0;
}

/* ── 航腿抽屉（查看航腿 / PREV / NEXT / 手动切腿 / Direct-To / 清空）──── */
bool pk_fpl_drawer_is_open(void) { return s_drawer_open; }

void pk_fpl_drawer_open(void)
{
    pk_fpl_summary_t sum;
    pk_fpl_store_get_summary(&sum);
    if (!sum.has_plan && !sum.direct_to.active) return;
    s_drawer_open = true;
    int top = (int)sum.active_leg_idx - 1;
    if (top < 0) top = 0;
    int max_top = (int)sum.leg_count - DRW_ROWS;
    if (max_top < 0) max_top = 0;
    if (top > max_top) top = max_top;
    s_scroll_top = top;
}

void pk_fpl_drawer_close(void)
{
    s_drawer_open = false;
    s_drw_pressing = false;
    s_drw_dragged = false;
}

void pk_fpl_drawer_toggle(void)
{
    if (s_drawer_open) pk_fpl_drawer_close();
    else               pk_fpl_drawer_open();
}

static void draw_small_btn(uint16_t *fb, int x0, int y0, int x1, int y1,
                           const char *lbl, uint16_t bg, uint16_t bdr, uint16_t fg)
{
    pk_pfd_fill_round_rect(fb, x0, y0, x1, y1, 6, bg);
    pk_gfx_draw_round_rect_border(fb, x0, y0, x1, y1, 6, 1, bdr);
    int tw = pk_aa_text_width(lbl, PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, (x0 + x1 - tw) / 2,
               (y0 + y1 - PK_AA_XS_H) / 2, lbl, fg, PK_AA_XS);
}

void pk_fpl_drawer_render(uint16_t *fb)
{
    if (!s_drawer_open) return;

    pk_fpl_summary_t sum;
    uint16_t n_legs = pk_fpl_store_copy_legs(s_draw_legs, PK_FPL_MAX_LEGS, &sum);
    if (!sum.has_plan && !sum.direct_to.active) {
        s_drawer_open = false;
        return;
    }

    int max_top = (int)n_legs - DRW_ROWS;
    if (max_top < 0) max_top = 0;
    if (s_scroll_top > max_top) s_scroll_top = max_top;
    if (s_scroll_top < 0) s_scroll_top = 0;

    /* 半透遮罩底板 */
    pk_pfd_fill_round_rect(fb, DRW_X0, DRW_Y0, DRW_X1, DRW_Y1, 12, COL_FPL_BG);
    pk_gfx_draw_round_rect_border(fb, DRW_X0, DRW_Y0, DRW_X1, DRW_Y1, 12, 2, COL_FPL_ACTIVE);

    /* 标题栏 */
    char title[48];
    if (sum.has_plan) {
        snprintf(title, sizeof(title), "%s>%s (%u/%u)",
                 sum.dep_icao, sum.dest_icao,
                 (unsigned)(sum.active_leg_idx + 1u), (unsigned)n_legs);
    } else {
        snprintf(title, sizeof(title), "DIRECT-TO %s", sum.direct_to.ident);
    }
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, DRW_X0 + 14,
               DRW_Y0 + (DRW_HDR_H - PK_AA_S_H) / 2, title, COL_FPL_WHITE, PK_AA_S);

    /* 顶栏动作按钮：[GA/RES] | PREV | NEXT | CLR | X */
    const int by0 = DRW_Y0 + 7, by1 = DRW_Y0 + DRW_HDR_H - 7;
    if (sum.can_restore_approach) {
        draw_small_btn(fb, DRW_X1 - 306, by0, DRW_X1 - 250, by1, "RES", COL_FPL_CARD, COL_FPL_MISSED, COL_FPL_MISSED);
    } else if (!sum.missed_active && sum.missed_count > 0u) {
        draw_small_btn(fb, DRW_X1 - 306, by0, DRW_X1 - 250, by1, "GA",  COL_FPL_MISSED, COL_FPL_MISSED, COL_FPL_BG);
    }
    draw_small_btn(fb, DRW_X1 - 244, by0, DRW_X1 - 188, by1, "PREV", COL_FPL_CARD, COL_FPL_BORDER, COL_FPL_WHITE);
    draw_small_btn(fb, DRW_X1 - 182, by0, DRW_X1 - 126, by1, "NEXT", COL_FPL_CARD, COL_FPL_BORDER, COL_FPL_WHITE);
    draw_small_btn(fb, DRW_X1 - 120, by0, DRW_X1 - 64,  by1, "CLR",  COL_FPL_CARD, COL_FPL_RED,    COL_FPL_RED);
    draw_small_btn(fb, DRW_X1 - 58,  by0, DRW_X1 - 12,  by1, "X",    COL_FPL_CARD, COL_FPL_BORDER, COL_FPL_WHITE);

    pk_pfd_fill_rect(fb, DRW_X0 + 8, DRW_Y0 + DRW_HDR_H, DRW_X1 - 8, DRW_Y0 + DRW_HDR_H + 1, COL_FPL_BORDER);

    /* 航腿行 */
    const int list_y0 = DRW_Y0 + DRW_HDR_H + 6;
    for (int row = 0; row < DRW_ROWS; ++row) {
        int idx = s_scroll_top + row;
        if (idx >= (int)n_legs) break;

        const pk_fpl_leg_t *leg = &s_draw_legs[idx];
        const bool is_act = (!sum.direct_to.active && (uint16_t)idx == sum.active_leg_idx);
        const int ry0 = list_y0 + row * DRW_ROW_H;
        const int ry1 = ry0 + DRW_ROW_H - 6;
        const uint16_t pcol = phase_color(leg->leg_phase);

        pk_gfx_draw_accent_card(fb, DRW_X0 + 10, ry0, DRW_X1 - 10, ry1, 6, 5,
                                pcol, is_act ? COL_FPL_CARD_HI : COL_FPL_CARD,
                                is_act ? COL_FPL_ACTIVE : COL_FPL_BORDER);

        char info[48];
        snprintf(info, sizeof(info), "%02d %s  %-6s  %-6s %.1fNM",
                 idx + 1, phase_tag(leg->leg_phase),
                 leg->ident[0] ? leg->ident : "---",
                 leg->via[0] ? leg->via : "DCT",
                 (double)leg->dist_nm_x10 / 10.0);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, DRW_X0 + 22,
                   ry0 + (ry1 - ry0 - PK_AA_S_H) / 2,
                   info, is_act ? COL_FPL_WHITE : COL_FPL_MUTED, PK_AA_S);

        /* 每行右侧两个按钮：[ACT] 切至该腿、[DCT] Direct-To 该点 */
        const int rby0 = ry0 + 6, rby1 = ry1 - 6;
        draw_small_btn(fb, DRW_X1 - 144, rby0, DRW_X1 - 82, rby1,
                       is_act ? "ACTIVE" : "LEG",
                       is_act ? COL_FPL_ACTIVE : COL_FPL_BG,
                       COL_FPL_ACTIVE,
                       is_act ? COL_FPL_BG : COL_FPL_WHITE);
        draw_small_btn(fb, DRW_X1 - 76, rby0, DRW_X1 - 18, rby1,
                       "DCT", COL_FPL_BG, COL_FPL_SID, COL_FPL_SID);
    }
}

bool pk_fpl_drawer_touch_down(int x, int y, bool own_valid, double own_lat, double own_lon)
{
    if (!s_drawer_open) return false;

    /* 点在抽屉外部 -> 关闭抽屉 */
    if (x < DRW_X0 || x > DRW_X1 || y < DRW_Y0 || y > DRW_Y1) {
        pk_fpl_drawer_close();
        return true;
    }

    /* 顶栏按钮 */
    const int by0 = DRW_Y0 + 4, by1 = DRW_Y0 + DRW_HDR_H;
    if (y >= by0 && y <= by1) {
        if (x >= DRW_X1 - 58 && x <= DRW_X1 - 8) {
            pk_fpl_drawer_close();
            return true;
        }
        if (x >= DRW_X1 - 120 && x < DRW_X1 - 62) {
            (void)pk_fpl_store_clear();
            pk_fpl_nav_reset();
            pk_fpl_drawer_close();
            return true;
        }
        if (x >= DRW_X1 - 182 && x < DRW_X1 - 124) {
            (void)pk_fpl_store_step_leg(1);
            return true;
        }
        if (x >= DRW_X1 - 244 && x < DRW_X1 - 186) {
            (void)pk_fpl_store_step_leg(-1);
            return true;
        }
        if (x >= DRW_X1 - 306 && x < DRW_X1 - 248) {
            pk_fpl_summary_t sum_hdr;
            pk_fpl_store_get_summary(&sum_hdr);
            if (sum_hdr.can_restore_approach) {
                (void)pk_fpl_store_restore_approach();
                s_scroll_top = 0;
            } else if (!sum_hdr.missed_active && sum_hdr.missed_count > 0u) {
                (void)pk_fpl_store_activate_missed_approach();
                s_scroll_top = 0;
            }
            return true;
        }
        return true;
    }

    /* 列表区按压：支持直接点击按钮或拖动滚动 */
    s_drw_pressing = true;
    s_drw_press_y  = y;
    s_drw_dragged  = false;

    pk_fpl_summary_t sum;
    uint16_t n_legs = pk_fpl_store_copy_legs(s_draw_legs, PK_FPL_MAX_LEGS, &sum);
    const int list_y0 = DRW_Y0 + DRW_HDR_H + 6;
    if (y >= list_y0 && y < list_y0 + DRW_ROWS * DRW_ROW_H) {
        int row = (y - list_y0) / DRW_ROW_H;
        int idx = s_scroll_top + row;
        if (idx >= 0 && idx < (int)n_legs) {
            if (x >= DRW_X1 - 76 && x <= DRW_X1 - 16) {
                const pk_fpl_leg_t *leg = &s_draw_legs[idx];
                (void)pk_fpl_store_set_direct_to(
                    own_lat, own_lon, own_valid,
                    (double)leg->lat_e7 / 1e7, (double)leg->lon_e7 / 1e7,
                    leg->ident);
                s_drw_pressing = false;
                return true;
            }
            if (x >= DRW_X1 - 144 && x < DRW_X1 - 80) {
                (void)pk_fpl_store_set_active_leg((uint16_t)idx);
                s_drw_pressing = false;
                return true;
            }
        }
    }
    return true;
}

bool pk_fpl_drawer_touch_move(int x, int y)
{
    (void)x;
    if (!s_drawer_open) return false;
    if (!s_drw_pressing) return true;
    int dy = y - s_drw_press_y;
    if (dy <= -28) {
        s_scroll_top++;
        s_drw_press_y = y;
        s_drw_dragged = true;
    } else if (dy >= 28) {
        if (s_scroll_top > 0) s_scroll_top--;
        s_drw_press_y = y;
        s_drw_dragged = true;
    }
    return true;
}

void pk_fpl_drawer_touch_up(void)
{
    s_drw_pressing = false;
    s_drw_dragged  = false;
}
