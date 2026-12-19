/*
 * pfd_hsi.c — Garmin G1000-style HSI half-rose at the bottom of the
 * PFD. The rose rotates with yaw so the current heading is always at
 * the top of the visible arc. A boxed scale-3 numeric heading sits
 * above the rose center; a small white aircraft triangle marks the
 * rose center.
 */

#include "pfd_hsi.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "display.h"
#include "pfd_layout.h"
#include <stddef.h>

#include "pfd_aa_text.h"
#include "pfd_icon_font.h"
#include "pfd_draw.h"

/* --- Layout ---------------------------------------------------------- *
 *
 * The HSI is fully transparent over the attitude background: the rose
 * ticks, cardinal labels, aircraft icon, and HDG box border draw
 * directly onto the sky/ground. Garmin G1000 keeps this region
 * unobstructed so the pilot still has a horizon reference around the
 * compass rose.
 */
#define HSI_BOT        PFD_HSI_BOT

/* Virtual center is *below* the panel so we only see the top half of
 * the rose — same G1000 trick we use for the bank arc. */
#define HSI_CX         PFD_HSI_CX
#define HSI_CY         PFD_HSI_CY
#define HSI_R          PFD_HSI_R

/* HDG numeric box — scale-2 digits (4 chars × 12 = 48 px wide × 14 tall).
 * Box interior 48×14 + 1 px border + small padding → 54×18.
 *
 * Y position: bottom stays at y=162 (same as the old scale-3 box's
 * bottom), top moves down to y=144. Keeps the gap from box-bottom to
 * the visible top of the rose (~y=175) consistent across the resize. */
#define HDGBOX_X0      PFD_HDGBOX_X0
#define HDGBOX_Y0      PFD_HDGBOX_Y0
#define HDGBOX_X1      PFD_HDGBOX_X1
#define HDGBOX_Y1      PFD_HDGBOX_Y1
/* 背景压暗程度。数值越大越不透明；取 100 让底下的天地色透上来，
 * 框不至于像贴了块黑胶布。 */
#define HDGBOX_BG_ALPHA 100

/* ── 字号分档 ──────────────────────────────────────────────────
 *
 * 罗盘刻度数字与航向框数字原本都是 5×7 位图 scale-1（6 px 宽），换算到
 * 4.3″ 屏只有 0.7 mm，远低于 spec §2 的 18 px 硬下限，实际是读不出来的。
 *
 * 航向框取 M 而不是 XL：顶栏已有一份 HDG 读数，这里是重复信息，让它压过
 * 高度/空速会打乱主次。原框 120×40 是照 M 档尺寸开的，但里面填的还是
 * 48 px 宽的 cockpit 字，于是空出 72 px —— 框看着大得没道理，正是这个原因。 */
/* 2026-07-30：320 档的 #else 版本随小屏兼容预览一并删除，理由同 pfd_tape.c。 */
#define ROSE_PUTS(fb, x, y, s, col) \
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, (x), (y), (s), (col), PK_AA_M)
#define ROSE_LBL_W      PK_AA_M_W
#define ROSE_LBL_H      PK_AA_M_H
#define ROSE_LBL_INSET  ROSE_SC(15)
#define HDG_PUTS(fb, x, y, s, col) \
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, (x), (y), (s), (col), PK_AA_L)
#define HDGBOX_PAD_X    5
#define HDGBOX_PAD_Y    3

/* Aircraft symbol sits near the bottom of the visible rose, slightly
 * above the panel's bottom edge — the Garmin convention is to put it
 * at the lower-middle of the half-rose, not the rose's mathematical
 * center (which is off-screen below). */
#define AIRCRAFT_Y     (HSI_BOT - ROSE_SC(22))

/* --- Palette ------------------------------------------------------- */
#define COL_TICK       pk_rgb565(220, 220, 220)
#define COL_LABEL      pk_rgb565(240, 240, 240)
#define COL_BORDER     pk_rgb565(255, 255, 255)
#define COL_AIRCRAFT   pk_rgb565(255, 255, 255)
#define COL_HDG_BUG    pk_rgb565(255,   0, 255)   /* magenta — Garmin course / heading bug */
#define COL_CDI_APR    pk_rgb565( 34, 197,  94)   /* green — IAP approach CDI */
#define COL_NAV_BG     pk_rgb565( 14,  21,  32)
#define COL_NAV_CYAN   pk_rgb565( 56, 189, 248)
#define COL_STALE      pk_rgb565(100, 100, 100)

/* 罗盘内所有装饰件（刻度、本机符号、标签内缩、航向指针）原本都是照
 * R=65 手算的绝对像素。与其逐个分档，不如让它们跟着半径等比走：320 档
 * R 恰为 65，比例为 1，历史值原样保留；换屏时自动同步，不会漏掉某一个。 */
#define ROSE_SC(v)     ((v) * HSI_R / 65)

void pk_pfd_hsi_render(uint16_t *fb, const pk_pfd_hsi_t *h)
{
    /* Fully transparent — the rose ticks, cardinal labels, aircraft
     * icon, and HDG box draw directly over the attitude indicator.
     * Garmin keeps the bottom compass area unobstructed so the pilot
     * still sees the sky/ground reference around the rose. */

    float yaw = h->imu_valid ? h->yaw_deg : 0.0f;

    /* Enumerate integer headings in 5° steps, project each onto the
     * rose by its offset from the current yaw. The visible top of the
     * arc corresponds to yaw itself.
     *
     * 无航向时整圈刻度与 N/E/S/W 全部不画。原来 yaw 退化成 0，罗盘照旧铺开、
     * N 端端正正落在机头上方——那是在说「你正朝北」，而此刻一个航向源都没有。
     * 下面的 HDG 框早就显示 "---" 了，两者各说各话；空态排查才看出来这一处。
     * 本机符号与洋红占位杆保留：它们是机体固定参考，与航向无关。 */
    if (h->imu_valid) {
        /* Precompute 5° step trig once instead of calling cosf/sinf 100+ times/frame. */
        const float step_rad = -5.0f * (float)M_PI / 180.0f;
        const float dcos = cosf(step_rad);
        const float dsin = sinf(step_rad);
        float init_rad = (90.0f + yaw) * (float)M_PI / 180.0f;
        float cs = cosf(init_rad);
        float sn = sinf(init_rad);

        for (int hdg = 0; hdg < 360; hdg += 5) {
            float delta = (float)hdg - yaw;
            while (delta >  180.0f) delta -= 360.0f;
            while (delta < -180.0f) delta += 360.0f;
            if (delta >= -95.0f && delta <= 95.0f) {
                float cx = (float)HSI_CX + (float)HSI_R * cs;
                float cy = (float)HSI_CY - (float)HSI_R * sn;

                bool major30 = (hdg % 30) == 0;
                int tick_len = major30 ? ROSE_SC(10) : ROSE_SC(5);
                float tx = (float)HSI_CX + (float)(HSI_R - tick_len) * cs;
                float ty = (float)HSI_CY - (float)(HSI_R - tick_len) * sn;

                pk_pfd_draw_line_aa(fb, cx, cy, tx, ty, 1.3f, COL_TICK);

                if (major30) {
                    const char *lbl;
                    char numbuf[4];
                    switch (hdg) {
                        case   0: lbl = "N"; break;
                        case  90: lbl = "E"; break;
                        case 180: lbl = "S"; break;
                        case 270: lbl = "W"; break;
                        default:
                            snprintf(numbuf, sizeof(numbuf), "%d", hdg / 10);
                            lbl = numbuf;
                            break;
                    }
                    int len = (int)strlen(lbl);
                    int lx = (int)((float)HSI_CX +
                                   (float)(HSI_R - ROSE_LBL_INSET) * cs)
                             - len * ROSE_LBL_W / 2;
                    int ly = (int)((float)HSI_CY -
                                   (float)(HSI_R - ROSE_LBL_INSET) * sn)
                             - ROSE_LBL_H / 2;
                    ROSE_PUTS(fb, lx, ly, lbl, COL_LABEL);
                }
            }
            float ncs = cs * dcos - sn * dsin;
            float nsn = sn * dcos + cs * dsin;
            cs = ncs;
            sn = nsn;
        }
    }

    /* 洋红 DTK 航向游标（Course Bug，沿罗盘外沿旋转，Spec §5.5）。 */
    if (h->fpl_active && h->fpl_nav_valid && h->imu_valid) {
        float delta = h->fpl_dtk_mag_deg - yaw;
        while (delta >  180.0f) delta -= 360.0f;
        while (delta < -180.0f) delta += 360.0f;
        const uint16_t bug_col = h->fpl_is_approach ? COL_CDI_APR : COL_HDG_BUG;
        const bool clamped = (delta < -90.0f || delta > 90.0f);
        float draw_delta = delta;
        if (draw_delta < -90.0f) draw_delta = -90.0f;
        if (draw_delta >  90.0f) draw_delta =  90.0f;
        /* 罗盘角：delta=0 在正上方 (90°)，顺时针 delta>0 角度减小 */
        const float ang = (90.0f - draw_delta) * (float)M_PI / 180.0f;
        const float cs = cosf(ang), sn = sinf(ang);
        const float r_in  = (float)(HSI_R - 2);
        const float r_out = (float)(HSI_R + 12);
        const float tip_x = (float)HSI_CX + r_in * cs;
        const float tip_y = (float)HSI_CY - r_in * sn;
        const float base_cx = (float)HSI_CX + r_out * cs;
        const float base_cy = (float)HSI_CY - r_out * sn;
        /* 切向方向向量 (-sn, -cs) */
        const float tx = -sn, ty = -cs;
        const float hw = clamped ? 5.0f : 7.0f;
        pk_pfd_draw_triangle(fb,
                             (int)lroundf(tip_x), (int)lroundf(tip_y),
                             (int)lroundf(base_cx - hw * tx), (int)lroundf(base_cy - hw * ty),
                             (int)lroundf(base_cx + hw * tx), (int)lroundf(base_cy + hw * ty),
                             bug_col);
    }

    /* 横向 CDI 偏航条（航路 ±2.0 NM / 进近 IAP ±0.3 NM，Spec §5.5）。
     * 航空标准“追指针 (fly-to needle)”：飞机在航线右侧 (xtk > 0) → 指针偏左。 */
    if (h->fpl_active && h->fpl_nav_valid) {
        const uint16_t cdi_col = h->fpl_is_approach ? COL_CDI_APR : COL_HDG_BUG;
        const int cdi_y = AIRCRAFT_Y - ROSE_SC(26);
        const int cdi_half_w = 60;
        const float full_scale = h->fpl_is_approach ? 0.3f : 2.0f;

        pk_pfd_darken_rect(fb, HSI_CX - cdi_half_w - 10, cdi_y - 10,
                           HSI_CX + cdi_half_w + 10, cdi_y + 10, 110);
        /* 中心刻度与 ±1/±2 dot 刻度点 */
        pk_pfd_fill_rect(fb, HSI_CX - 1, cdi_y - 6, HSI_CX + 2, cdi_y + 7, COL_BORDER);
        for (int dot = -2; dot <= 2; ++dot) {
            if (dot == 0) continue;
            int dx = HSI_CX + dot * (cdi_half_w / 2);
            pk_pfd_fill_rect(fb, dx - 2, cdi_y - 2, dx + 3, cdi_y + 3, COL_TICK);
        }

        /* 计算偏转比例 [-1.0, +1.0]（右偏 xtk>0 → 航线在左 → 偏转负） */
        float norm = -h->fpl_xtk_nm / full_scale;
        bool pegged = false;
        if (norm > 1.0f)  { norm = 1.0f;  pegged = true; }
        if (norm < -1.0f) { norm = -1.0f; pegged = true; }
        int nx = HSI_CX + (int)lroundf(norm * (float)cdi_half_w);

        pk_pfd_fill_rect(fb, nx - 2, cdi_y - 9, nx + 3, cdi_y + 10, cdi_col);
        if (pegged) {
            int dir = (norm > 0.0f) ? 1 : -1;
            pk_pfd_draw_triangle(fb,
                                 nx + dir * 8, cdi_y,
                                 nx + dir * 3, cdi_y - 4,
                                 nx + dir * 3, cdi_y + 4,
                                 cdi_col);
        }
    }

    /* 洋红航道指针（有激活航线时显示于本机符号处，无航线时保留原有占位）。 */
    const int arrow_tip_y  = AIRCRAFT_Y - ROSE_SC(20);
    const int arrow_base_y = arrow_tip_y + ROSE_SC(8);
    const uint16_t crs_col = (h->fpl_active && h->fpl_is_approach) ? COL_CDI_APR : COL_HDG_BUG;
    pk_pfd_fill_rect(fb,
                     HSI_CX - ROSE_SC(1), arrow_base_y - 2,
                     HSI_CX + ROSE_SC(1) + 1, AIRCRAFT_Y + ROSE_SC(12),
                     crs_col);
    pk_pfd_draw_triangle(fb,
                         HSI_CX,     arrow_tip_y,
                         HSI_CX - ROSE_SC(5), arrow_base_y,
                         HSI_CX + ROSE_SC(5), arrow_base_y,
                         crs_col);

    /* Aircraft silhouette — small fuselage + wings + tail, centered
     * on (HSI_CX, AIRCRAFT_Y). Drawn AFTER the magenta line so the
     * white icon overlays the line at the aircraft body. */
    {
        int cx = HSI_CX;
        int cy = AIRCRAFT_Y;
        /* 用 Material Symbols 的 flight 字形，不再手拼矩形加三角。
         *
         * 手绘版是「机身条 + 机翼条 + 尾翼条」三个矩形拼的，在 30 px 尺度上
         * 各段的粗细比例全靠试，怎么调都像个十字架。字体图形是专业设计过的
         * 轮廓，同样尺寸下形态干净得多。
         *
         * 这里能直接用图标、而交通目标不能，差别在于**旋转**：罗盘恒
         * heading-up，本机符号永远机头朝上；交通目标却要按各自航迹转任意角度，
         * 而字形表是预渲染的，转不了。 */
        const uint8_t *ac = pk_icon_bitmap
                          + (size_t)PK_ICON_OWNSHIP * ((PK_ICON_W * PK_ICON_H) / 2);
        pk_aa_blit_4bpp(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                        cx - PK_ICON_W / 2, cy - PK_ICON_H / 2,
                        ac, PK_ICON_W, PK_ICON_H, COL_AIRCRAFT);
        /* 2026-07-30：此处原有一份 320 档的手绘剪影（机身/机翼/尾翼三个矩形
         * 拼的），因为那时罗盘只有 R=65、30 px 的图标 cell 塞不进去。随小屏
         * 兼容预览一并删除。 */
    }

    /* HDG box: dimmed translucent interior + 1 px white border +
     * scale-2 digits. The darkened pad keeps the heading readable
     * without fully blocking the attitude background. */
    pk_pfd_darken_rect(fb, HDGBOX_X0 + 1, HDGBOX_Y0 + 1,
                       HDGBOX_X1 - 1, HDGBOX_Y1 - 1,
                       HDGBOX_BG_ALPHA);
    pk_pfd_fill_rect(fb, HDGBOX_X0,     HDGBOX_Y0,     HDGBOX_X1,     HDGBOX_Y0 + 1, COL_BORDER);
    pk_pfd_fill_rect(fb, HDGBOX_X0,     HDGBOX_Y1 - 1, HDGBOX_X1,     HDGBOX_Y1,     COL_BORDER);
    pk_pfd_fill_rect(fb, HDGBOX_X0,     HDGBOX_Y0,     HDGBOX_X0 + 1, HDGBOX_Y1,     COL_BORDER);
    pk_pfd_fill_rect(fb, HDGBOX_X1 - 1, HDGBOX_Y0,     HDGBOX_X1,     HDGBOX_Y1,     COL_BORDER);

    if (h->imu_valid) {
        char buf[8];
        int hdg = ((int)yaw + 360) % 360;
        snprintf(buf, sizeof(buf), "%03d~", hdg);
        /* 4 glyphs scale 2 = 48 × 14; box interior 52 × 16; center
         * with 3 px left padding + 2 px top padding. */
        HDG_PUTS(fb, HDGBOX_X0 + HDGBOX_PAD_X, HDGBOX_Y0 + HDGBOX_PAD_Y,
                 buf, COL_LABEL);
    } else {
        HDG_PUTS(fb, HDGBOX_X0 + HDGBOX_PAD_X, HDGBOX_Y0 + HDGBOX_PAD_Y,
                 "---~", COL_STALE);
    }

    /* PFD 左侧紧凑导航信息框：NEXT WPT / DTK / DIS / ETE（Spec §5.5）。
     * 坐落在速度带下沿 (298) 与左下信息框上沿 (382) 之间的独立空档，0 重叠。 */
    if (h->fpl_active) {
        const uint16_t accent = h->fpl_is_approach ? COL_CDI_APR : COL_HDG_BUG;
        pk_gfx_blend_rect(fb, PFD_FPL_BOX_X0, PFD_FPL_BOX_Y0,
                          PFD_FPL_BOX_X1, PFD_FPL_BOX_Y1, COL_NAV_BG, 210);
        pk_gfx_draw_round_rect_border(fb, PFD_FPL_BOX_X0, PFD_FPL_BOX_Y0,
                                      PFD_FPL_BOX_X1, PFD_FPL_BOX_Y1, 6, 1, accent);

        char row1[32], row2[36];
        if (h->fpl_nav_valid) {
            int dtk_i = ((int)lroundf(h->fpl_dtk_mag_deg) % 360 + 360) % 360;
            snprintf(row1, sizeof(row1), "%s%-6s %03d~",
                     h->fpl_direct_to ? "DCT " : "> ",
                     h->fpl_ident[0] ? h->fpl_ident : "---", dtk_i);
            char ete_s[10];
            if (h->fpl_ete_sec == 0xFFFFu) {
                snprintf(ete_s, sizeof(ete_s), "--m");
            } else {
                unsigned mins = (h->fpl_ete_sec + 30u) / 60u;
                if (mins >= 60u) snprintf(ete_s, sizeof(ete_s), "%uh%02u", mins / 60u, mins % 60u);
                else             snprintf(ete_s, sizeof(ete_s), "%02um", mins);
            }
            snprintf(row2, sizeof(row2), "%.1fNM  %s %s",
                     (double)h->fpl_dis_nm, ete_s,
                     h->fpl_is_approach ? "APR" : "ENR");
        } else {
            snprintf(row1, sizeof(row1), "%s%s",
                     h->fpl_direct_to ? "DCT " : "FPL ",
                     h->fpl_ident[0] ? h->fpl_ident : "---");
            snprintf(row2, sizeof(row2), "WAIT GNSS");
        }
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                   PFD_FPL_BOX_X0 + 8, PFD_FPL_BOX_Y0 + 6,
                   row1, accent, PK_AA_S);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                   PFD_FPL_BOX_X0 + 8, PFD_FPL_BOX_Y0 + 38,
                   row2, h->fpl_nav_valid ? COL_NAV_CYAN : COL_STALE, PK_AA_S);
    }
}
