/*
 * cal_wizard.c — UI v2 Attitude & Magnetometer Calibration Page.
 *
 * Prototype card layout (800 x 480):
 *   y=0..48     Global UI v2 Header
 *   y=58..130   Top dual status cards: Mag Accuracy (n/3 + bar) | Mount Offset (Pitch/Roll)
 *   y=140..394  Center rounded card: Bernoulli Figure-8 animation + guidance text
 *   y=406..466  Bottom dual action buttons: [Level Zero Now] | [Later]
 */

#include "cal_wizard.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "esp_timer.h"

#include "display.h"
#include "i18n.h"
#include "imu_task.h"
#include "pfd_aa_font.h"
#include "pfd_aa_text.h"
#include "pfd_draw.h"
#include "pfd_layout.h"
#include "pk_level_hold.h"
#ifdef ESP_PLATFORM
#include "pk_shell.h"
#endif
#include "pk_ui_theme.h"
#include "ui_state.h"

#define WZ_HEADER_H          PFD_BAR_BOT
#define WZ_FIG8_CX           (PK_DISPLAY_W / 2)
#define WZ_FIG8_CY           238
#define WZ_FIG8_R            148
#define WZ_FIG8_VSCALE       1.25f
#define WZ_FIG8_OUTLINE_PTS  540
#define WZ_FIG8_PERIOD_US    3000000
#define WZ_DOT_R             9

/* Dual bottom buttons */
#define WZ_BTN_Y0            406
#define WZ_BTN_Y1            466
#define WZ_BTN_L_X0          12
#define WZ_BTN_L_X1          394
#define WZ_BTN_R_X0          406
#define WZ_BTN_R_X1          788

static int             s_btn_down;   /* 0=none, 1=level zero, 2=later */
static pk_level_hold_t s_level_hold; /* 1 s press-and-hold guard for Level Zero */

static void cal_commit_level(void)
{
#ifdef ESP_PLATFORM
    esp_err_t e = pk_imu_tare_persist();
    pk_ui_toast_show(e == ESP_OK ? PK_TR_TOAST_TARE_SAVED : PK_TR_TOAST_TARE_SAVE_FAIL,
                     e != ESP_OK);
#endif
}

static bool in_level_btn(int x, int y, int pad)
{
    return x >= (WZ_BTN_L_X0 - pad) && x < (WZ_BTN_L_X1 + pad) &&
           y >= (WZ_BTN_Y0 - pad)   && y < (WZ_BTN_Y1 + pad);
}

static void fill_rect(uint16_t *fb, int x0, int y0, int x1, int y1, uint16_t c)
{
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > PK_DISPLAY_W) x1 = PK_DISPLAY_W;
    if (y1 > PK_DISPLAY_H) y1 = PK_DISPLAY_H;
    for (int y = y0; y < y1; ++y) {
        uint16_t *row = fb + y * PK_DISPLAY_W;
        for (int x = x0; x < x1; ++x) row[x] = c;
    }
}

static void fill_circle(uint16_t *fb, int cx, int cy, int r, uint16_t c)
{
    for (int dy = -r; dy <= r; ++dy) {
        const int y = cy + dy;
        if (y < 0 || y >= PK_DISPLAY_H) continue;
        const int half = (int)(sqrtf((float)(r * r - dy * dy)) + 0.5f);
        fill_rect(fb, cx - half, y, cx + half + 1, y + 1, c);
    }
}

static void puts_center(uint16_t *fb, int cx, int y, const char *s,
                        uint16_t color, pk_aa_size_t size)
{
    const int w = pk_aa_text_width(s, size);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, cx - w / 2, y, s, color, size);
}

static void fig8_point(float t, int *x, int *y)
{
    const float sin_t = sinf(t);
    const float cos_t = cosf(t);
    const float denom = 1.0f + sin_t * sin_t;
    *x = (int)(WZ_FIG8_CX + WZ_FIG8_R * cos_t / denom + 0.5f);
    *y = (int)(WZ_FIG8_CY + WZ_FIG8_R * sin_t * cos_t / denom * WZ_FIG8_VSCALE + 0.5f);
}

void pk_cal_wizard_render(uint16_t *fb)
{
    const pk_theme_t th = pk_ui_theme_current();
    fill_rect(fb, 0, WZ_HEADER_H, PK_DISPLAY_W, PK_DISPLAY_H, th.bg);

    /* ── Top Row: 2 Rounded Telemetry Cards (y = 58..130) ── */
    const uint8_t acc = pk_ui_cal_wizard_last_accuracy();
    const uint16_t acc_col = (acc >= 2) ? th.green : (acc >= 1 ? th.amber : th.red);

    /* Left card: Magnetometer accuracy + progress bar */
    pk_pfd_fill_round_rect(fb, 12, 58, 394, 130, 12, th.surface);
    pk_gfx_draw_round_rect_border(fb, 12, 58, 394, 130, 12, 1, th.border);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, 26, 68,
               pk_i18n_text(PK_TR_UIV2_CAL_MAG_ACC), th.muted, PK_AA_S);
    char abuf[24];
    snprintf(abuf, sizeof(abuf), "%u / 3", acc);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
               380 - pk_aa_text_width(abuf, PK_AA_M), 65, abuf, acc_col, PK_AA_M);
    pk_pfd_fill_round_rect(fb, 26, 102, 380, 118, 6, th.surface2);
    if (acc > 0) {
        const int fw = (354 * (int)acc) / 3;
        pk_pfd_fill_round_rect(fb, 26, 102, 26 + fw, 118, 6, acc_col);
    }

    /* Right card: Live Attitude / Mount Offset + Forward Auto-Align Status */
    pk_pfd_fill_round_rect(fb, 406, 58, 788, 130, 12, th.surface);
    pk_gfx_draw_round_rect_border(fb, 406, 58, 788, 130, 12, 1, th.border);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, 420, 68,
               pk_i18n_text(PK_TR_UIV2_CAL_OFFSET), th.muted, PK_AA_S);
#ifdef ESP_PLATFORM
    {
        pk_imu_mount_status_t ms = {0};
        pk_imu_mount_status_get(&ms);
        char fbuf[24];
        uint16_t fcol;
        if (ms.yaw_locked) {
            snprintf(fbuf, sizeof(fbuf), "FWD %+.0f°", (double)ms.mount_yaw_deg);
            fcol = th.green;
        } else {
            snprintf(fbuf, sizeof(fbuf), "FWD AUTO");
            fcol = th.amber;
        }
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                   774 - pk_aa_text_width(fbuf, PK_AA_S), 68, fbuf, fcol, PK_AA_S);
    }
#endif
    pk_imu_sample_t imu = {0};
    char obuf[48];
    if (pk_imu_sample_get(&imu) && imu.valid) {
        snprintf(obuf, sizeof(obuf), "Pitch %+.1f°   Roll %+.1f°",
                 (double)imu.pitch_deg, (double)imu.roll_deg);
    } else {
        snprintf(obuf, sizeof(obuf), "Pitch --   Roll --");
    }
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, 420, 96, obuf, th.accent, PK_AA_S);

    /* ── Center Card: Animated Figure-8 + Guidance (y = 140..394) ── */
    pk_pfd_fill_round_rect(fb, 12, 140, 788, 394, 14, th.surface);
    pk_gfx_draw_round_rect_border(fb, 12, 140, 788, 394, 14, 1, th.border);

    for (int i = 0; i < WZ_FIG8_OUTLINE_PTS; ++i) {
        const float t = (float)i * 2.0f * (float)M_PI / WZ_FIG8_OUTLINE_PTS;
        int x, y;
        fig8_point(t, &x, &y);
        fill_rect(fb, x - 1, y - 1, x + 2, y + 2, th.border);
    }
    {
        const int64_t t_us = esp_timer_get_time();
        const float phase = (float)(t_us % WZ_FIG8_PERIOD_US) / (float)WZ_FIG8_PERIOD_US;
        int x, y;
        fig8_point(phase * 2.0f * (float)M_PI, &x, &y);
        fill_circle(fb, x, y, WZ_DOT_R, th.amber);
    }

    puts_center(fb, WZ_FIG8_CX, 326, pk_i18n_text(PK_TR_CAL_LINE1), th.text, PK_AA_M);
    puts_center(fb, WZ_FIG8_CX, 360, pk_i18n_text(PK_TR_CAL_FOOTER), th.muted, PK_AA_S);

    /* ── Bottom Dual Action Buttons (y = 406..466) ── */
    const int64_t now_ms = esp_timer_get_time() / 1000LL;
    if (s_btn_down == 1 && s_level_hold.holding) {
        if (pk_level_hold_tick(&s_level_hold, now_ms, true) == PK_LEVEL_HOLD_COMMIT) {
            cal_commit_level();
        }
    }
    const bool  lvl_flash = pk_level_hold_flashing(&s_level_hold, now_ms);
    const float lvl_prog  = pk_level_hold_progress(&s_level_hold, now_ms);

    pk_pfd_fill_round_rect(fb, WZ_BTN_L_X0, WZ_BTN_Y0, WZ_BTN_L_X1, WZ_BTN_Y1, 12,
                           lvl_flash ? th.green : th.accent_bg);
    if (!lvl_flash && lvl_prog >= 0.0f) {
        const int inner_w = (WZ_BTN_L_X1 - WZ_BTN_L_X0) - 4;
        int fw = (int)((float)inner_w * lvl_prog + 0.5f);
        if (fw < 8) fw = 8;
        if (fw > inner_w) fw = inner_w;
        pk_pfd_fill_round_rect(fb, WZ_BTN_L_X0 + 2, WZ_BTN_Y0 + 2,
                               WZ_BTN_L_X0 + 2 + fw, WZ_BTN_Y1 - 2,
                               10, th.amber);
    }
    pk_gfx_draw_round_rect_border(fb, WZ_BTN_L_X0, WZ_BTN_Y0, WZ_BTN_L_X1, WZ_BTN_Y1, 12, 1,
                                  lvl_flash ? th.green : (lvl_prog >= 0.0f ? th.amber : th.accent));
    puts_center(fb, (WZ_BTN_L_X0 + WZ_BTN_L_X1) / 2,
                WZ_BTN_Y0 + (60 - PK_AA_M_H) / 2,
                pk_i18n_text(PK_TR_UIV2_CAL_LEVEL_NOW),
                (lvl_flash || lvl_prog >= 0.5f) ? pk_rgb565(0xFF, 0xFF, 0xFF) : th.accent,
                PK_AA_M);

    pk_pfd_fill_round_rect(fb, WZ_BTN_R_X0, WZ_BTN_Y0, WZ_BTN_R_X1, WZ_BTN_Y1, 12,
                           s_btn_down == 2 ? th.surface2 : th.surface);
    pk_gfx_draw_round_rect_border(fb, WZ_BTN_R_X0, WZ_BTN_Y0, WZ_BTN_R_X1, WZ_BTN_Y1, 12, 1,
                                  s_btn_down == 2 ? th.accent : th.border);
    puts_center(fb, (WZ_BTN_R_X0 + WZ_BTN_R_X1) / 2,
                WZ_BTN_Y0 + (60 - PK_AA_M_H) / 2,
                pk_i18n_text(PK_TR_CAL_LATER),
                s_btn_down == 2 ? th.accent : th.text, PK_AA_M);
}

bool pk_cal_wizard_touch(int x, int y)
{
    if (y >= WZ_BTN_Y0 - 8 && y < WZ_BTN_Y1 + 8) {
        if (x >= WZ_BTN_L_X0 && x < WZ_BTN_L_X1) {
            s_btn_down = 1;
            pk_level_hold_down(&s_level_hold, esp_timer_get_time() / 1000LL);
            return true;
        }
        if (x >= WZ_BTN_R_X0 && x < WZ_BTN_R_X1) {
            s_btn_down = 2;
            return true;
        }
    }
    return false;
}

bool pk_cal_wizard_drag(int x, int y)
{
    if (s_btn_down != 1) return false;
    const int64_t now_ms = esp_timer_get_time() / 1000LL;
    const pk_level_hold_event_t ev = pk_level_hold_tick(&s_level_hold, now_ms,
                                                        in_level_btn(x, y, 12));
    if (ev == PK_LEVEL_HOLD_COMMIT) {
        cal_commit_level();
    } else if (ev == PK_LEVEL_HOLD_CANCELLED) {
        s_btn_down = 0;
    }
    return true;
}

void pk_cal_wizard_touch_up(void)
{
    const int down = s_btn_down;
    s_btn_down = 0;
    if (down == 0) {
        pk_level_hold_reset(&s_level_hold);
        return;
    }
    if (pk_ui_get_mode() != PK_UI_MODE_CAL_WIZARD) {
        pk_level_hold_reset(&s_level_hold);
        return;
    }

    if (down == 1) {
        if (pk_level_hold_up(&s_level_hold) == PK_LEVEL_HOLD_SHORT_TAP) {
#ifdef ESP_PLATFORM
            pk_ui_toast_show(PK_TR_ACT_LEVEL_HINT, false);
#endif
        }
        return;
    }
    if (down == 2) {
#ifdef ESP_PLATFORM
        pk_shell_go_back();
#else
        pk_ui_cal_wizard_dismiss();
#endif
    }
}
