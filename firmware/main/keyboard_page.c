/*
 * keyboard_page.c — 见 keyboard_page.h。
 *
 * 版面（800×480）
 * ---------------
 *   y=0    ┌───────────────────────────────────────────────────────┐
 *          │ 设备名                        [ 清除 ]   [ 取消 ]      │ 76
 *   y=76   ├───────────────────────────────────────────────────────┤
 *          │ ┌───────────────────────────────────────────┐         │
 *          │ │ N123AB▌                            6/10   │         │ 输入框
 *          │ └───────────────────────────────────────────┘         │
 *          │ 仅限 A-Z 0-9 - _                                       │ 提示
 *   y=152  ├───┬───┬───┬───┬───┬───┬───┬───┬───┬───────────────────┤
 *          │ 1 │ 2 │ 3 │ 4 │ 5 │ 6 │ 7 │ 8 │ 9 │ 0 │               │
 *          │ Q │ W │ E │ R │ T │ Y │ U │ I │ O │ P │               │ 4 × 82
 *          │ A │ S │ D │ F │ G │ H │ J │ K │ L │删除│               │
 *          │ Z │ X │ C │ V │ B │ N │ M │ - │ _ │确定│               │
 *   y=480  └───┴───┴───┴───┴───┴───┴───┴───┴───┴───┘
 *
 * 触摸尺寸是这一页的第一约束，不是版面好看。屏 800 px ≈ 95 mm → 8.4 px/mm，
 * 通行下限 9 mm ≈ 76 px（口径同 settings_draw.c 的 SEG_MIN_TOUCH_W 那段注释）。
 * 于是先按 76 定尺寸再排版面：
 *
 *   键宽 800/10 = 80 px ≈ 9.5 mm      键高 (480-152)/4 = 82 px ≈ 9.8 mm
 *   页首两个按钮 144×76                 都不低于 76
 *
 * 键帽**视觉**比命中区各边窄 4 px（72×74）。缝隙是画出来的，命中区之间没有
 * 死带——两个 80 px 的按钮之间若真留 8 px 间距，那条缝上的点击会掉在地上。
 */
#include "keyboard_page.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "apt_detail_page.h"   /* pk_ui_fab_sync —— FAB 显隐的唯一入口 */
#include "airband_frequency_input.h"
#include "display.h"
#include "i18n.h"
#include "keyboard_numeric.h"
#include "pfd_aa_font.h"
#include "pfd_aa_text.h"
#include "pfd_draw.h"
#include "pfd_layout.h"
#include "pk_ui_nav.h"
#include "pk_ui_theme.h"

/* ── 版面常量 ──────────────────────────────────────────────────── */

#define KBD_HDR_H       76                       /* 页首带高 = 触摸下限 */
#define KBD_EDIT_TOP    KBD_HDR_H
#define KBD_GRID_TOP    152
#define KBD_COLS        10
#define KBD_ROW_CNT     4
#define KBD_KEY_W       (PK_DISPLAY_W / KBD_COLS)                    /* 80 */
#define KBD_KEY_H       ((PK_DISPLAY_H - KBD_GRID_TOP) / KBD_ROW_CNT)/* 82 */
#define KBD_KEY_PAD     4                        /* 视觉内缩，命中区不缩 */

/* Wi-Fi 专用版面：增加一行直达模式工具栏（符号 / 数字 / A / a / SPACE），
 * 4 行键盘仍保持 80×78 px >= 76 px (9 mm) 触摸下限。 */
#define KBD_WIFI_HDR_H    56
#define KBD_WIFI_BOX_Y0   60
#define KBD_WIFI_BOX_H    48
#define KBD_WIFI_BOX_Y1   (KBD_WIFI_BOX_Y0 + KBD_WIFI_BOX_H)         /* 108 */
#define KBD_WIFI_BAR_Y0   114
#define KBD_WIFI_BAR_H    46
#define KBD_WIFI_BAR_Y1   (KBD_WIFI_BAR_Y0 + KBD_WIFI_BAR_H)         /* 160 */
#define KBD_WIFI_GRID_TOP 166
#define KBD_WIFI_KEY_H    78                                         /* 166 + 4*78 = 478 */

#define KBD_WIFI_CLR_X0   540
#define KBD_WIFI_CLR_W    116
#define KBD_WIFI_CAN_X0   664
#define KBD_WIFI_CAN_W    120

/* Wi-Fi 直达工具栏 5 枚按钮 (x = 16..784，总宽 768，间距 8)：
 *   [符号 #+=]  [数字 123]  [  A  ]  [  a  ]  [   SPACE   ]  */
#define KBD_WBAR_SYM_X0   16
#define KBD_WBAR_SYM_W    146
#define KBD_WBAR_NUM_X0   170
#define KBD_WBAR_NUM_W    146
#define KBD_WBAR_UPR_X0   324
#define KBD_WBAR_UPR_W    110
#define KBD_WBAR_LWR_X0   442
#define KBD_WBAR_LWR_W    110
#define KBD_WBAR_SPC_X0   560
#define KBD_WBAR_SPC_W    224

/* 触摸目标下限，与 settings_draw.c 的 SEG_MIN_TOUCH_W 同一个数、同一个理由。
 * 这里把它写成编译期断言而不是注释：键盘是全屏铺满的，改任何一个版面常量都
 * 会直接压到键的尺寸上，而屏上「小了一点」肉眼看不出来。 */
#define KBD_MIN_TOUCH   76
_Static_assert(KBD_KEY_W >= KBD_MIN_TOUCH, "键宽低于 9 mm 触摸下限");
_Static_assert(KBD_KEY_H >= KBD_MIN_TOUCH, "键高低于 9 mm 触摸下限");
_Static_assert(KBD_WIFI_KEY_H >= KBD_MIN_TOUCH, "Wi-Fi 键高低于 9 mm 触摸下限");
_Static_assert(KBD_GRID_TOP + KBD_ROW_CNT * KBD_KEY_H == PK_DISPLAY_H,
               "键盘没有正好铺到屏底");
_Static_assert(KBD_WIFI_GRID_TOP + KBD_ROW_CNT * KBD_WIFI_KEY_H <= PK_DISPLAY_H,
               "Wi-Fi 键盘超出屏底");

/* 页首两个按钮。右对齐排布，取消在最右——它是「退出」，与各页 FAB 的位置感
 * 一致（右下角是离开的方向）。 */
#define KBD_BTN_W       144
#define KBD_BTN_H       48
#define KBD_BTN_GAP     16
#define KBD_BTN_R       (PK_DISPLAY_W - PK_UI_PAD_L)     /* 784 */
#define KBD_CANCEL_X0   (KBD_BTN_R - KBD_BTN_W)          /* 640 */
#define KBD_CLEAR_X0    (KBD_CANCEL_X0 - KBD_BTN_GAP - KBD_BTN_W)  /* 480 */
#define KBD_BTN_Y0      ((KBD_HDR_H - KBD_BTN_H) / 2)

/* 输入框。高 52，M 档 26 px 上下各留 13。 */
#define KBD_BOX_X0      PK_UI_PAD_L
#define KBD_BOX_X1      (PK_DISPLAY_W - PK_UI_PAD_L)
#define KBD_BOX_Y0      (KBD_EDIT_TOP + 6)               /* 82  */
#define KBD_BOX_H       52
#define KBD_BOX_Y1      (KBD_BOX_Y0 + KBD_BOX_H)         /* 134 */
#define KBD_TEXT_X      (KBD_BOX_X0 + 16)
#define KBD_HINT_Y      (KBD_BOX_Y1 + 1)                 /* 135，XS 17 px */
_Static_assert(KBD_HINT_Y + PK_AA_XS_H <= KBD_GRID_TOP, "提示行压到键盘上了");

/* 键面上的两个特殊键，用控制字符当哨兵：它们不在允许的字符集里，永远不会
 * 与真正的按键混淆。 */
#define KBD_K_DEL   '\b'
#define KBD_K_OK    '\n'

static const char *const KBD_KEYS[KBD_ROW_CNT] = {
    "1234567890",
    "QWERTYUIOP",
    "ASDFGHJKL\b",
    "ZXCVBNM-_\n",
};

/* ── 状态 ──────────────────────────────────────────────────────── */

static bool       s_active;
static const char *s_title = "";
static int        s_max_len = PK_KBD_TEXT_MAX;
#define KBD_WIFI_MAX 64
static char       s_text[KBD_WIFI_MAX + 1];
static bool s_wifi_text, s_secret;
static unsigned s_layer;

enum {
    WIFI_LAYER_LOWER = 0, /* a   */
    WIFI_LAYER_UPPER = 1, /* A   */
    WIFI_LAYER_NUM   = 2, /* 123 */
    WIFI_LAYER_SYM   = 3, /* #+= */
};

static const char *const WIFI_KEYS[4][KBD_ROW_CNT] = {
    { "1234567890", "qwertyuiop",  "asdfghjkl\b", "zxcvbnm-_\n" }, /* a */
    { "1234567890", "QWERTYUIOP",  "ASDFGHJKL\b", "ZXCVBNM-_\n" }, /* A */
    { "1234567890", "-/:;()$&@\"", ".,?!'_*+#\b", "+-=_/.@!?\n" }, /* 123 */
    { "!@#$%^&*()", "`~+=[]{}|\\", ";:'\"<>,.?\b", "/-_      \n" }, /* #+= */
};

static char text_key_at(int row, int col)
{
    return s_wifi_text ? WIFI_KEYS[s_layer][row][col] : KBD_KEYS[row][col];
}

static int s_len;

static void clear_text(void)
{
    volatile char *buffer = s_text;
    for (size_t i = 0; i < sizeof(s_text); ++i) buffer[i] = 0;
    s_len = 0;
}
static bool       s_numeric;
static bool       s_numeric_text;
static pk_airband_frequency_input_t s_frequency_input;

/* 本次编辑归谁（见 keyboard_page.h 的「结果回调」）。close_page() 不清它们：
 * 「先关页再回调」是有意的顺序（回调里会写 NVS / 起后台任务，那时渲染任务
 * 已经切回底下那一页），所以回调指针必须活过 close_page()。下一次 open()
 * 会整组覆盖。 */
static pk_keyboard_commit_fn s_on_commit;
static pk_keyboard_cancel_fn s_on_cancel;

/* 按下时的坐标，松手时才判定——与 settings/list/diag 三页同一套。
 * 键盘不滚动，所以没有 drag 与位移阈值：手指落在哪个键上，抬起就是哪个键。 */
static int  s_press_x, s_press_y;
static bool s_press_valid;

/* ── 绘制（UI v2 Day / Night 统一设计系统）────────────────────────── */

/* 一枚按钮：圆角底 + 1 px 描边 + 居中文字。 */
static void draw_button_ex(uint16_t *fb, int x0, int y0, int w, int h,
                           const char *label, uint16_t bg, uint16_t border,
                           uint16_t fg, pk_aa_size_t size)
{
    pk_pfd_fill_round_rect(fb, x0, y0, x0 + w, y0 + h, 10, bg);
    pk_gfx_draw_round_rect_border(fb, x0, y0, x0 + w, y0 + h, 10, 1, border);
    const int tw = pk_aa_text_width(label, size);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
               x0 + (w - tw) / 2, y0 + (h - pk_aa_cell_h(size)) / 2,
               label, fg, size);
}

static void draw_button(uint16_t *fb, int x0, int y0, int w, int h,
                        const char *label, uint16_t bg, uint16_t fg,
                        pk_aa_size_t size)
{
    draw_button_ex(fb, x0, y0, w, h, label, bg, pk_ui_theme_current().border, fg, size);
}

static void draw_input_box(uint16_t *fb)
{
    const pk_theme_t th = pk_ui_theme_current();
    const int box_y0 = s_wifi_text ? KBD_WIFI_BOX_Y0 : KBD_BOX_Y0;
    const int box_h  = s_wifi_text ? KBD_WIFI_BOX_H  : KBD_BOX_H;
    const int box_y1 = box_y0 + box_h;

    pk_pfd_fill_round_rect(fb, KBD_BOX_X0, box_y0, KBD_BOX_X1, box_y1,
                           10, th.surface);
    pk_gfx_draw_round_rect_border(fb, KBD_BOX_X0, box_y0, KBD_BOX_X1, box_y1,
                                  10, 2, th.accent);

    const int ty = box_y0 + (box_h - PK_AA_M_H) / 2;
    int caret_x = KBD_TEXT_X;
    if (s_len > 0) {
        char masked[KBD_WIFI_MAX + 1];
        const int shown = s_len > 36 ? 36 : s_len;
        const char *display = s_text + s_len - shown;
        if (s_secret) {
            memset(masked, '*', shown);
            masked[shown] = '\0';
            display = masked;
        }
        caret_x += pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                              KBD_TEXT_X, ty, display, th.text, PK_AA_M);
    }

    pk_pfd_fill_rect(fb, caret_x + 2, ty, caret_x + 5, ty + PK_AA_M_H,
                     th.accent);

    char cnt[16];
    snprintf(cnt, sizeof(cnt), "%d/%d", s_len, s_max_len);
    const int cw = pk_aa_text_width(cnt, PK_AA_S);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
               KBD_BOX_X1 - 16 - cw, box_y0 + (box_h - PK_AA_S_H) / 2,
               cnt, s_len >= s_max_len ? th.amber : th.muted,
               PK_AA_S);
}

static void draw_frequency_value(uint16_t *fb)
{
    const pk_theme_t th = pk_ui_theme_current();
    const char *value = s_frequency_input.text[0] != '\0'
                            ? s_frequency_input.text : "---";
    const int field_x0 = 220;
    const int field_w = 7 * PK_AA_XL_W;
    const int value_w = pk_aa_text_width(value, PK_AA_XL);
    const int x = field_x0 + field_w - value_w;
    const int y = KBD_EDIT_TOP + (KBD_GRID_TOP - KBD_EDIT_TOP - PK_AA_XL_H) / 2;

    /* 当前字库只有 regular；水平错开 1 px 重绘一次，得到仪表读数需要的粗字重。 */
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x, y, value,
               th.text, PK_AA_XL);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x + 1, y, value,
               th.text, PK_AA_XL);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
               field_x0 + field_w + 18,
               y + PK_AA_XL_H - PK_AA_M_H - 3,
               "MHz", th.muted, PK_AA_M);
}

/* 一枚键的几何。row/col 给命中区（整格），视觉再各内缩 KBD_KEY_PAD。 */
static void key_rect(int row, int col, int *x0, int *y0, int *kh)
{
    const int top = s_wifi_text ? KBD_WIFI_GRID_TOP : KBD_GRID_TOP;
    const int h   = s_wifi_text ? KBD_WIFI_KEY_H    : KBD_KEY_H;
    *x0 = col * KBD_KEY_W;
    *y0 = top + row * h;
    *kh = h;
}

static void draw_grid(uint16_t *fb)
{
    const pk_theme_t th = pk_ui_theme_current();
    for (int r = 0; r < KBD_ROW_CNT; ++r) {
        for (int c = 0; c < KBD_COLS; ++c) {
            int x0, y0, kh;
            key_rect(r, c, &x0, &y0, &kh);
            const char k = text_key_at(r, c);

            const char *label;
            if (s_wifi_text && k == ' ') continue;
            char one[2] = { k, '\0' };
            pk_aa_size_t size = PK_AA_M;
            uint16_t bg = th.surface;
            uint16_t fg = th.text;

            if (k == KBD_K_DEL) {
                label = pk_i18n_text(PK_TR_KBD_DELETE);
                size  = PK_AA_S;
                bg    = th.red_bg;
                fg    = th.red;
            } else if (k == KBD_K_OK) {
                label = pk_i18n_text(PK_TR_KBD_OK);
                size  = PK_AA_S;
                bg    = th.accent_bg;
                fg    = th.accent;
            } else {
                label = one;
            }

            draw_button(fb, x0 + KBD_KEY_PAD, y0 + KBD_KEY_PAD,
                        KBD_KEY_W - 2 * KBD_KEY_PAD,
                        kh - 2 * KBD_KEY_PAD,
                        label, bg, fg, size);
        }
    }
}

static void draw_numeric_grid(uint16_t *fb)
{
    const pk_theme_t th = pk_ui_theme_current();
    const int cols = 4;
    const int rows = 4;
    const int key_w = PK_DISPLAY_W / cols;
    const int key_h = (PK_DISPLAY_H - KBD_GRID_TOP) / rows;
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            const int x0 = c * key_w;
            const int y0 = KBD_GRID_TOP + r * key_h;
            const char k = pk_keyboard_numeric_key_at(
                x0 + key_w / 2, y0 + key_h / 2);
            if (k == PK_KBD_NUM_NONE) continue;

            const bool enabled = s_numeric_text ||
                pk_airband_frequency_input_key_enabled(&s_frequency_input, k);

            const char *label;
            char one[2] = {k, '\0'};
            pk_aa_size_t size = PK_AA_M;
            uint16_t bg = enabled ? th.surface : th.bg;
            uint16_t fg = enabled ? th.text : th.muted;
            if (k == PK_KBD_NUM_DELETE) {
                label = pk_i18n_text(PK_TR_KBD_DELETE);
                size = PK_AA_S;
                if (enabled) { bg = th.red_bg; fg = th.red; }
            } else if (k == PK_KBD_NUM_OK) {
                label = pk_i18n_text(PK_TR_KBD_OK);
                size = PK_AA_S;
                if (enabled) { bg = th.accent_bg; fg = th.accent; }
            } else {
                label = one;
            }
            draw_button(fb, x0 + KBD_KEY_PAD, y0 + KBD_KEY_PAD,
                        key_w - 2 * KBD_KEY_PAD, key_h - 2 * KBD_KEY_PAD,
                        label, bg, fg, size);
        }
    }
}

void pk_keyboard_page_render(uint16_t *fb)
{
    const pk_theme_t th = pk_ui_theme_current();
    const int hdr_h = s_wifi_text ? KBD_WIFI_HDR_H : KBD_HDR_H;

    pk_pfd_fill_rect(fb, 0, 0, PK_DISPLAY_W, PK_DISPLAY_H, th.bg);
    pk_pfd_fill_rect(fb, 0, 0, PK_DISPLAY_W, hdr_h, th.topbar);
    pk_pfd_fill_rect(fb, 0, hdr_h - 1, PK_DISPLAY_W, hdr_h, th.border);

    /* 页首：标题与按钮（全屏模态，自绘顶栏） */
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, PK_UI_PAD_L,
               (hdr_h - PK_UI_TITLE_H) / 2, s_title,
               th.text, PK_UI_TITLE_SIZE);

    if (s_wifi_text) {
        const int bh = 42;
        const int by = (hdr_h - bh) / 2;
        draw_button(fb, KBD_WIFI_CLR_X0, by, KBD_WIFI_CLR_W, bh,
                    pk_i18n_text(PK_TR_KBD_CLEAR), th.surface, th.text, PK_AA_S);
        draw_button(fb, KBD_WIFI_CAN_X0, by, KBD_WIFI_CAN_W, bh,
                    pk_i18n_text(PK_TR_KBD_CANCEL), th.red_bg, th.red, PK_AA_S);
    } else {
        draw_button(fb, KBD_CLEAR_X0, KBD_BTN_Y0, KBD_BTN_W, KBD_BTN_H,
                    pk_i18n_text(PK_TR_KBD_CLEAR), th.surface, th.text,
                    PK_AA_S);
        draw_button(fb, KBD_CANCEL_X0, KBD_BTN_Y0, KBD_BTN_W, KBD_BTN_H,
                    pk_i18n_text(PK_TR_KBD_CANCEL), th.red_bg,
                    th.red, PK_AA_S);
    }

    if (s_numeric) {
        draw_frequency_value(fb);
    } else {
        draw_input_box(fb);
        if (!s_numeric_text && !s_wifi_text) {
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, KBD_TEXT_X, KBD_HINT_Y,
                       pk_i18n_text(PK_TR_KBD_CHARSET_HINT), th.muted, PK_AA_XS);
        }
    }

    /* Wi-Fi 直达模式栏：符号 (#+=) / 数字 (123) / A / a / SPACE */
    if (s_wifi_text) {
        const bool is_sym = (s_layer == WIFI_LAYER_SYM);
        const bool is_num = (s_layer == WIFI_LAYER_NUM);
        const bool is_upr = (s_layer == WIFI_LAYER_UPPER);
        const bool is_lwr = (s_layer == WIFI_LAYER_LOWER);

        draw_button_ex(fb, KBD_WBAR_SYM_X0, KBD_WIFI_BAR_Y0, KBD_WBAR_SYM_W, KBD_WIFI_BAR_H,
                       pk_i18n_text(PK_TR_KBD_SYM),
                       is_sym ? th.accent_bg : th.surface,
                       is_sym ? th.accent    : th.border,
                       is_sym ? th.accent    : th.text, PK_AA_S);
        draw_button_ex(fb, KBD_WBAR_NUM_X0, KBD_WIFI_BAR_Y0, KBD_WBAR_NUM_W, KBD_WIFI_BAR_H,
                       pk_i18n_text(PK_TR_KBD_NUM),
                       is_num ? th.accent_bg : th.surface,
                       is_num ? th.accent    : th.border,
                       is_num ? th.accent    : th.text, PK_AA_S);
        draw_button_ex(fb, KBD_WBAR_UPR_X0, KBD_WIFI_BAR_Y0, KBD_WBAR_UPR_W, KBD_WIFI_BAR_H,
                       "A",
                       is_upr ? th.accent_bg : th.surface,
                       is_upr ? th.accent    : th.border,
                       is_upr ? th.accent    : th.text, PK_AA_M);
        draw_button_ex(fb, KBD_WBAR_LWR_X0, KBD_WIFI_BAR_Y0, KBD_WBAR_LWR_W, KBD_WIFI_BAR_H,
                       "a",
                       is_lwr ? th.accent_bg : th.surface,
                       is_lwr ? th.accent    : th.border,
                       is_lwr ? th.accent    : th.text, PK_AA_M);
        draw_button_ex(fb, KBD_WBAR_SPC_X0, KBD_WIFI_BAR_Y0, KBD_WBAR_SPC_W, KBD_WIFI_BAR_H,
                       "SPACE", th.surface, th.border, th.text, PK_AA_S);
    }

    if (s_numeric || s_numeric_text) draw_numeric_grid(fb);
    else draw_grid(fb);
}

/* ── 打开 / 关闭 ───────────────────────────────────────────────── */

static void close_page(void)
{
    s_active      = false;
    s_press_valid = false;
    clear_text();
    /*
     * FAB 收回来：它在编辑期间是藏着的（见 open）。
     *
     * 2026-08-04：这里原来是无条件 set_fab_hidden(false)，在"设置页 → 键盘"
     * 那条唯一的老链路上是对的，键盘底下就是设置页。但键盘也能从**搜索页**
     * 的查询行打开，那时按「确定」/「取消」露出来的是搜索页——一枚点不动的
     * 悬浮球就浮在结果列表上。判据改由 pk_ui_fab_hidden_for 统一给
     * （apt_detail_page.h）。
     */
    pk_ui_fab_sync();
}

static void open_page(const char *title, const char *initial, int max_len,
                      pk_keyboard_commit_fn on_commit,
                      pk_keyboard_cancel_fn on_cancel, bool numeric, bool wifi_text, bool secret)
{
    s_title     = (title != NULL) ? title : "";
    s_on_commit = on_commit;
    s_on_cancel = on_cancel;
    s_numeric = numeric;
    s_numeric_text = false;
    s_wifi_text = wifi_text;
    s_secret = secret;
    s_layer = 0;
    const int limit = wifi_text ? KBD_WIFI_MAX : PK_KBD_TEXT_MAX;
    s_max_len = (max_len < 1) ? 1
              : (max_len > limit ? limit : max_len);

    clear_text();
    if (numeric) {
        pk_airband_frequency_input_init(&s_frequency_input, initial);
    } else if (initial != NULL) {
        for (const char *p = initial; *p && s_len < s_max_len; ++p)
            s_text[s_len++] = *p;
        s_text[s_len] = '\0';
    }

    s_press_valid = false;
    s_active      = true;

    /*
     * 编辑期间藏掉 FAB。
     *
     * 它默认落在 x≥728、垂直位置还能被用户拖到任意高度，正压在键盘最右一列
     * （「删除」「确定」两枚键）上。而 touch_gt911 里页面的自绘命中排在 LVGL
     * 之前——不藏的话，FAB 会被键盘挡得点不动，同时它半透明的圆盘还盖在
     * 「确定」上，是两头都不讨好。
     *
     * 藏掉之后出口仍有两个：页首「取消」与键盘右下角「确定」，都是屏上写着
     * 字的实心按钮，比一个含义随页面变化的圆钮更不会让人困住。
     */
    pk_ui_fab_sync();   /* s_active 已置真 → 必然算成"藏" */
}

void pk_keyboard_page_open(const char *title, const char *initial, int max_len,
                           pk_keyboard_commit_fn on_commit,
                           pk_keyboard_cancel_fn on_cancel)
{
    open_page(title, initial, max_len, on_commit, on_cancel, false, false, false);
}

void pk_keyboard_page_open_numeric(const char *title, const char *initial,
                                   int max_len,
                                   pk_keyboard_commit_fn on_commit,
                                   pk_keyboard_cancel_fn on_cancel)
{
    open_page(title, initial, max_len, on_commit, on_cancel, true, false, false);
}

void pk_keyboard_page_open_numeric_text(const char *title, int max_len,
                                        pk_keyboard_commit_fn on_commit)
{
    open_page(title, NULL, max_len, on_commit, NULL, false, false, false);
    s_numeric_text = true;
}

void pk_keyboard_page_open_wifi(const char *title, const char *initial, int max_len,
                                bool secret, pk_keyboard_commit_fn on_commit,
                                pk_keyboard_cancel_fn on_cancel)
{
    open_page(title, initial, max_len, on_commit, on_cancel, false, true, secret);
}

bool pk_keyboard_page_active(void) { return s_active; }

void pk_keyboard_page_close(void)
{
    if (!s_active) return;
    const pk_keyboard_cancel_fn cb = s_on_cancel;
    close_page();
    if (cb != NULL) cb();
}

/* ── 触摸 ──────────────────────────────────────────────────────── */

bool pk_keyboard_page_touch(int x, int y)
{
    if (!s_active) return false;
    s_press_x     = x;
    s_press_y     = y;
    s_press_valid = true;
    /* 整屏都吃：模态编辑器底下没有任何该被点到的东西。 */
    return true;
}

/* 往缓冲里追加一个字符。到顶就什么都不做——计数器已经转成警示色，
 * 这里再弹一次提示反而打断连续输入。 */
static void text_append(char c)
{
    if (s_len >= s_max_len) return;
    s_text[s_len++] = c;
    s_text[s_len]   = '\0';
}

void pk_keyboard_page_touch_up(void)
{
    if (!s_active || !s_press_valid) { s_press_valid = false; return; }
    s_press_valid = false;

    const int x = s_press_x, y = s_press_y;
    const int hdr_h    = s_wifi_text ? KBD_WIFI_HDR_H    : KBD_HDR_H;
    const int grid_top = s_wifi_text ? KBD_WIFI_GRID_TOP : KBD_GRID_TOP;
    const int key_h    = s_wifi_text ? KBD_WIFI_KEY_H    : KBD_KEY_H;

    /* 页首两个按钮（清除 / 取消） */
    if (y < hdr_h) {
        const int can_x0 = s_wifi_text ? KBD_WIFI_CAN_X0 : KBD_CANCEL_X0;
        const int can_w  = s_wifi_text ? KBD_WIFI_CAN_W  : KBD_BTN_W;
        const int clr_x0 = s_wifi_text ? KBD_WIFI_CLR_X0 : KBD_CLEAR_X0;
        const int clr_w  = s_wifi_text ? KBD_WIFI_CLR_W  : KBD_BTN_W;
        if (x >= can_x0 && x < can_x0 + can_w) {
            const pk_keyboard_cancel_fn cb = s_on_cancel;
            close_page();
            if (cb != NULL) cb();
        } else if (x >= clr_x0 && x < clr_x0 + clr_w) {
            if (s_numeric) {
                pk_airband_frequency_input_init(&s_frequency_input, NULL);
            } else {
                clear_text();
            }
        }
        return;
    }

    /* Wi-Fi 直达模式工具栏：符号 / 数字 / A / a / SPACE */
    if (s_wifi_text && y >= KBD_WIFI_BAR_Y0 - 2 && y < KBD_WIFI_GRID_TOP) {
        if (x >= KBD_WBAR_SYM_X0 - 4 && x < KBD_WBAR_SYM_X0 + KBD_WBAR_SYM_W + 4) {
            s_layer = WIFI_LAYER_SYM;
        } else if (x >= KBD_WBAR_NUM_X0 - 4 && x < KBD_WBAR_NUM_X0 + KBD_WBAR_NUM_W + 4) {
            s_layer = WIFI_LAYER_NUM;
        } else if (x >= KBD_WBAR_UPR_X0 - 4 && x < KBD_WBAR_UPR_X0 + KBD_WBAR_UPR_W + 4) {
            s_layer = WIFI_LAYER_UPPER;
        } else if (x >= KBD_WBAR_LWR_X0 - 4 && x < KBD_WBAR_LWR_X0 + KBD_WBAR_LWR_W + 4) {
            s_layer = WIFI_LAYER_LOWER;
        } else if (x >= KBD_WBAR_SPC_X0 - 4 && x < KBD_WBAR_SPC_X0 + KBD_WBAR_SPC_W + 4) {
            text_append(' ');
        }
        return;
    }

    if (y < grid_top) return;          /* 输入框那条带不响应点击 */

    char k;
    if (s_numeric || s_numeric_text) {
        k = pk_keyboard_numeric_key_at(x, y);
        if (k == PK_KBD_NUM_NONE || (s_numeric &&
            !pk_airband_frequency_input_key_enabled(&s_frequency_input, k)))
            return;
    } else {
        const int row = (y - grid_top) / key_h;
        const int col = x / KBD_KEY_W;
        if (row < 0 || row >= KBD_ROW_CNT || col < 0 || col >= KBD_COLS)
            return;
        k = text_key_at(row, col);
    }
    if (s_numeric && k == KBD_K_OK) {
        char out[PK_AIRBAND_FREQ_INPUT_TEXT_MAX + 1];
        uint32_t hz = 0;
        if (!pk_airband_frequency_input_commit(&s_frequency_input, out, &hz))
            return;
        (void)hz;
        const pk_keyboard_commit_fn cb = s_on_commit;
        close_page();
        if (cb != NULL) cb(out);
    } else if (s_numeric) {
        (void)pk_airband_frequency_input_apply(&s_frequency_input, k);
    } else if (k == KBD_K_DEL) {
        if (s_len > 0) s_text[--s_len] = '\0';
    } else if (k == KBD_K_OK) {
        /* 先关页再回调：回调里可能会重开 BLE 广播、写 NVS，那期间渲染任务
         * 已经切回设置页，不会再去读这边正在被改的缓冲。 */
        char out[KBD_WIFI_MAX + 1];
        memcpy(out, s_text, (size_t)s_len + 1);
        const pk_keyboard_commit_fn cb = s_on_commit;
        close_page();
        if (cb != NULL) cb(out);
        volatile char *buffer = out;
        for (size_t i = 0; i < sizeof(out); ++i) buffer[i] = 0;
    } else if (!s_wifi_text || k != ' ') {
        text_append(k);
    }
}
