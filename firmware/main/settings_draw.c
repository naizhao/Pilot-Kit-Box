/*
 * settings_draw.c — 设置页 800×480 的**纯绘制**层（spec §5.4）。
 *
 * 为什么单独一个文件：settings_page.c 里那套格式化两步确认状态机要开
 * FreeRTOS 任务，于是整个文件在模拟器里编不过——而版面恰恰是最需要反复
 * 看效果的部分。把绘制拆出来之后它只依赖各配置模块的 getter，模拟器用桩
 * 喂数据就能一键出图，不必为了挪一个控件去烧一次固件。
 *
 * 分工：本文件只读状态、只画像素；所有写操作（改 QNH、切量程、触发格式化）
 * 仍在 settings_page.c。
 */
#include "settings_page.h"
#if defined(CONFIG_PK_BOARD_PROFILE_V5)
#include "pk_tile_loader.h"
#include "adsb_link.h"
#include "gps.h"
#endif

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "ble_gatt.h"          /* pk_ble_device_name —— 设备名那行显示完整广播名 */
#include "config_ble.h"
#include "config_demo.h"
#include "config_devname.h"    /* PK_DEVNAME_MAX_LEN —— 值框宽度按它定 */
#include "config_qnh.h"
#include "config_storage.h"
#include "config_traffic.h"
#include "config_ac_category.h"
#include "config_antenna.h"
#include "adsb_link_task.h"
#include "display.h"
#include "i18n.h"
#ifndef PK_SIM_BUILD
#include "esp_attr.h"
#include "esp_timer.h"
#include "gdl90_wifi.h"
#include "wifi_sta.h"
#include "keyboard_page.h"
#include "lwip/sockets.h"
#else
#ifndef EXT_RAM_BSS_ATTR
#define EXT_RAM_BSS_ATTR
#endif
#endif
#include "pfd_aa_font.h"
#include "pfd_aa_text.h"
#include "pfd_draw.h"
#include "pfd_layout.h"
#include "pk_sdcard.h"
#include "pk_scroll.h"
#include "pk_ui_theme.h"
#include "airband_record.h"
#include "record_sink.h"
#include "ui_state.h"          /* pk_ui_cal_wizard_last_accuracy —— 罗盘校准那行的值 */

/* ═══════════════════════════════════════════════════════════════════════
 * 设置页 800×480（spec §5.4）
 *
 * 8 行 × 64 px，控件高 38 px。左半是项名，右半是控件——控件右对齐到同一条
 * 竖线上，扫一眼就知道每项当前选的是哪个，不必逐行找控件在哪。
 *
 * 分段控件（segmented）而不是下拉或滑块：选项都是 2~4 个的离散值，分段把
 * 全部选项和当前选择同时摆出来，一次触摸直达目标；下拉要两次交互，滑块在
 * 离散值上又不好停准。
 * ═════════════════════════════════════════════════════════════════════ */


#define SET_ROW_H      64
#define SET_CTL_H      38
/* 行标签、分隔线、页面标题共用整页左边距（pfd_layout.h）。本页原来自留一份
 * 20，夹在 diag/list 的 16 与 about 的 24 之间——三个页面三个数，切页时左边界
 * 每次都挪一点。 */
#define SET_PAD        PK_UI_PAD_L
#define SET_CTL_R      (PK_DISPLAY_W - 16 - 56 - 12)   /* 避开 FAB，同列表页 */

#define SET_ROWS      PK_SETTINGS_ROW_COUNT
#if defined(CONFIG_PK_BOARD_PROFILE_V5)
enum { SET_RF_BACK = PK_SETTINGS_ROW_FPS + 1, SET_RF_TAB, SET_HIT_COUNT };
static bool s_rf_view;
static int s_rf_channel;
#else
#define SET_HIT_COUNT (PK_SETTINGS_ROW_FPS + 1)
#endif
#define SET_VIEW_H    (PK_DISPLAY_H - PFD_BAR_BOT)
#define SET_MAX_SCROLL  (SET_ROWS * SET_ROW_H > SET_VIEW_H \
                         ? SET_ROWS * SET_ROW_H - SET_VIEW_H : 0)

/* UI v2 Split-2 geometry for Settings */
#define SET_TAB_X0     12
#define SET_TAB_X1     212
#define SET_CARD_X0    224
#define SET_CARD_X1    788
#define SET_CARD_Y0    58
#define SET_CARD_Y1    468
#define SET_INSET_X0   236
#define SET_INSET_X1   776
#define SET_V2_CTL_R   766
#define SET_V2_ROW_H   58
#define SET_V2_STEP    66
#define SET_V2_VIEW_H  (SET_CARD_Y1 - SET_CARD_Y0 - 16)

static int s_set_tab;         /* 0=Disp/Lang, 1=Flight/Map, 2=Wireless/RF, 3=System/SD */
static int s_tab_rows_last;   /* row count in current tab (for scroll max) */
static int s_set_scroll;
static pk_scroll_t s_scroll_phy;

static int set_tab_max_scroll(void)
{
    const int tot = s_tab_rows_last * SET_V2_STEP;
    return (tot > SET_V2_VIEW_H) ? (tot - SET_V2_VIEW_H) : 0;
}

static inline int64_t set_now_us(void)
{
#ifndef PK_SIM_BUILD
    return esp_timer_get_time();
#else
    return 0;
#endif
}

/* 触摸手势：与列表页/诊断页同一套——按下只记起点，位移超阈值才算拖动，
 * 松手时没拖过才当点击。三页共用同一套判定，手感才一致。 */
static int  s_press_x, s_press_y, s_press_scroll;
static bool s_press_valid, s_moved;
#define SET_DRAG_SLOP  12

/* 触摸目标下限。屏 800 px ≈ 95 mm → 8.4 px/mm；通行下限 9 mm ≈ 76 px
 * （iOS 44 pt / Material 48 dp 同量级）。座舱里戴手套、有颠簸，取 80。 */
#define SEG_MIN_TOUCH_W  80

/* 设备名那行的值框宽度。与 PK_DEVNAME_MAX_LEN 绑死并加断言：名字上限是在
 * config_devname.h 里定的，改那个数的人不会想到来这里量框宽，而屏上「多出来
 * 的两个字符被裁掉了」肉眼很难发现——键盘页那两条触摸下限断言同一个道理。
 * 20 = 左右内边距各 10。 */
#define SET_DEVNAME_PAD  10
#define SET_DEVNAME_W    (PK_DEVNAME_MAX_LEN * PK_AA_S_W + 2 * SET_DEVNAME_PAD)
/* 左边那半是行标签的地盘。最宽的标签是英文 "DEVICE NAME"：M 档 15 px × 11
 * = 165 px，从 SET_PAD 起到 181 结束；预算按 240 留，够将来换更长的译名。 */
#define SET_LABEL_BUDGET 240
_Static_assert(SET_CTL_R - SET_DEVNAME_W >= SET_PAD + SET_LABEL_BUDGET,
               "设备名值框宽到压住行标签了");

/*
 * 每行控件的几何，渲染时写、触摸时读。
 *
 * 与列表页的 s_screen_icao[] 同一个套路：几何只有绘制那一刻才知道（段宽依
 * 赖文字宽度、位置依赖滚动偏移），触摸回调拿不到，所以渲染每帧留一份。
 * 好处是命中区与画出来的形状**天然一致**——分开各算一次迟早会飘，列表页
 * 的分隔线就是这么飘过一次的。
 *
 * kind: 0=无控件 1=分段 2=步进器 3=按钮
 */
typedef struct {
    uint8_t kind;
    int     x0, w, n;      /* 分段：起点/段宽/段数；步进器与按钮：起点/总宽 */
    int     y0, y1;        /* 命中区的上下沿 —— 用整行高，不是控件高 */
} row_hit_t;

static EXT_RAM_BSS_ATTR row_hit_t s_hit[SET_HIT_COUNT];

/* draw_seg 算出的段宽，紧接着由 hit_set 取走。 */
static int s_last_seg_w;

/* 一个分段控件：n 个选项，sel 为当前项。返回控件左缘，供命中判定复用。 */
static int draw_seg_at(uint16_t *fb, int ctl_r, int y_mid, const char *const *opts, int n,
                       int sel, bool dim, int min_w, int clip_y0, int clip_y1)
{
    const pk_theme_t th = pk_ui_theme_current();
    const uint16_t SEG_OFF = th.surface;
    const uint16_t SEG_ON  = th.accent_bg;
    const uint16_t SEG_TXT_ON = th.accent;
    const uint16_t SEG_TXT_OFF= th.muted;
    const uint16_t SEG_DIM    = th.border;

    /* 每段宽度按最长选项算，所有段等宽 */
    int maxw = 1;
    for (int i = 0; i < n; ++i) {
        const int lw = pk_aa_text_width(opts[i], PK_AA_S);
        if (lw > maxw) maxw = lw;
    }
    int seg_w = maxw + 22;
    if (seg_w < min_w) seg_w = min_w;
    if (n * seg_w > 392) seg_w = 392 / n;
    const int total = seg_w * n;
    const int x0    = ctl_r - total;
    const int y0    = y_mid - SET_CTL_H / 2;
    s_last_seg_w = seg_w;
    if (y0 + SET_CTL_H <= clip_y0 || y0 >= clip_y1) return x0;

    const int radius = SET_CTL_H / 2;
    pk_pfd_fill_round_rect(fb, x0, y0, ctl_r, y0 + SET_CTL_H, radius, SEG_OFF);
    pk_gfx_draw_round_rect_border(fb, x0, y0, ctl_r, y0 + SET_CTL_H, radius, 1, th.border);

    for (int i = 0; i < n; ++i) {
        const int sx = x0 + i * seg_w;
        const bool on = (i == sel);
        if (on && !dim) {
            pk_pfd_fill_round_rect(fb, sx + 2, y0 + 2, sx + seg_w - 2,
                                   y0 + SET_CTL_H - 2, radius - 2, SEG_ON);
            pk_gfx_draw_round_rect_border(fb, sx + 2, y0 + 2, sx + seg_w - 2,
                                          y0 + SET_CTL_H - 2, radius - 2, 1, th.accent);
        }
        const int tw = pk_aa_text_width(opts[i], PK_AA_S);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                   sx + (seg_w - 2 - tw) / 2, y0 + (SET_CTL_H - PK_AA_S_H) / 2,
                   opts[i], dim ? SEG_DIM : (on ? SEG_TXT_ON : SEG_TXT_OFF),
                   PK_AA_S);
    }
    s_last_seg_w = seg_w;
    return x0;
}

#if defined(CONFIG_PK_BOARD_PROFILE_V5)
static int draw_seg(uint16_t *fb, int y_mid, const char *const *opts, int n,
                    int sel, bool dim)
{
    return draw_seg_at(fb, SET_CTL_R, y_mid, opts, n, sel, dim, SEG_MIN_TOUCH_W, PFD_BAR_BOT, PK_DISPLAY_H);
}
#endif

static int seg_last_w(void) { return s_last_seg_w; }

/* 记一行的命中区。y 用**整行**而不是控件高：视觉 38 px 是 spec 定的，
 * 但 38 px ≈ 4.5 mm 手指够不着，命中放宽到 64 px 是控件类 UI 的通行做法。 */
static void hit_set(int row, uint8_t kind, int x0, int w, int n, int y_mid)
{
    if (row < 0 || row >= SET_HIT_COUNT) return;
    s_hit[row] = (row_hit_t){ kind, x0, w, n,
                              y_mid - SET_V2_ROW_H / 2, y_mid + SET_V2_ROW_H / 2 };
}

/* 步进器：− 值 +。值居中，两枚按钮等宽，与分段控件右缘对齐。 */
static void draw_stepper_at(uint16_t *fb, int ctl_r, int y_mid, const char *val,
                            int clip_y0, int clip_y1)
{
    const pk_theme_t th = pk_ui_theme_current();
    const uint16_t STP_BTN = th.surface;
    const uint16_t STP_TXT = th.text;
    const int btn_w = 68;
    const int val_w = 136;
    const int y0    = y_mid - SET_CTL_H / 2;
    if (y0 + SET_CTL_H <= clip_y0 || y0 >= clip_y1) return;
    const int x0    = ctl_r - (btn_w * 2 + val_w);

    const int r = SET_CTL_H / 2;
    pk_pfd_fill_round_rect(fb, x0, y0, x0 + btn_w, y0 + SET_CTL_H, r, STP_BTN);
    pk_gfx_draw_round_rect_border(fb, x0, y0, x0 + btn_w, y0 + SET_CTL_H, r, 1, th.border);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + btn_w / 2 - 5,
               y0 + (SET_CTL_H - PK_AA_M_H) / 2, "-", STP_TXT, PK_AA_M);

    const int vw = pk_aa_text_width(val, PK_AA_S);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
               x0 + btn_w + (val_w - vw) / 2,
               y0 + (SET_CTL_H - PK_AA_S_H) / 2, val, STP_TXT, PK_AA_S);

    const int bx = x0 + btn_w + val_w;
    pk_pfd_fill_round_rect(fb, bx, y0, bx + btn_w, y0 + SET_CTL_H, r, STP_BTN);
    pk_gfx_draw_round_rect_border(fb, bx, y0, bx + btn_w, y0 + SET_CTL_H, r, 1, th.border);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, bx + btn_w / 2 - 5,
               y0 + (SET_CTL_H - PK_AA_M_H) / 2, "+", STP_TXT, PK_AA_M);
}

#if !defined(PK_SIM_BUILD) || defined(CONFIG_PK_BOARD_PROFILE_V5)
static void settings_button(uint16_t *fb, int x, int y, int w, const char *title)
{
    const pk_theme_t th = pk_ui_theme_current();
    pk_pfd_fill_round_rect(fb, x, y, x + w, y + SET_CTL_H, 10, th.surface);
    pk_gfx_draw_round_rect_border(fb, x, y, x + w, y + SET_CTL_H, 10, 1, th.border);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
               x + (w - pk_aa_text_width(title, PK_AA_S)) / 2,
               y + (SET_CTL_H - PK_AA_S_H) / 2, title, th.text, PK_AA_S);
}
#endif

#ifndef PK_SIM_BUILD
#define WIFI_ROWS 4
#define WIFI_ROW_TOP 152
static bool s_wifi_view;
static bool s_wifi_add_failed;
static bool s_wifi_show_rules;
static uint32_t s_wifi_rules[WIFI_ROWS];
static size_t s_wifi_offset;
static size_t s_wifi_visible;
static bool s_wifi_more;
static EXT_RAM_BSS_ATTR pk_gdl90_wifi_endpoint_t s_wifi_endpoints[WIFI_ROWS];
static char s_wifi_ip[INET_ADDRSTRLEN];

static void wifi_port_commit(const char *text)
{
    s_wifi_add_failed = pk_gdl90_wifi_add_target(s_wifi_ip, text) != ESP_OK;
}

static void wifi_ip_commit(const char *text)
{
    snprintf(s_wifi_ip, sizeof(s_wifi_ip), "%s", text);
    pk_keyboard_page_open_numeric_text(pk_i18n_text(PK_TR_WIFI_PORT), 5, wifi_port_commit);
}

static void wifi_rule_commit(const char *text)
{
    s_wifi_add_failed = pk_gdl90_wifi_add_rule(pk_gdl90_wifi_whitelist_mode(), text) != ESP_OK;
}


#define WIFI_SCAN_TOP 134
#define WIFI_SCAN_ROWS 4
static bool s_wifi_join_view, s_wifi_manual, s_wifi_hotspot;
static char s_wifi_ssid[PK_WIFI_STA_SSID_MAX + 1];
static esp_err_t s_wifi_join_error;
static size_t s_scan_offset, s_scan_visible;
static bool s_scan_more;
static EXT_RAM_BSS_ATTR pk_wifi_scan_network_t s_scan_rows[WIFI_SCAN_ROWS];
static pk_wifi_scan_network_t s_scan_selected;

static void wifi_join_commit(const char *password)
{
    s_wifi_join_error = s_wifi_hotspot ? pk_wifi_hotspot_start(s_wifi_ssid, password) :
                        s_wifi_manual ? pk_wifi_sta_join(s_wifi_ssid, password) :
                        pk_wifi_sta_join_network(&s_scan_selected, password);
    if (s_wifi_join_error == ESP_OK) s_wifi_manual = s_wifi_hotspot = false;
}

static void wifi_ssid_commit(const char *ssid)
{
    snprintf(s_wifi_ssid, sizeof(s_wifi_ssid), "%s", ssid);
}

static bool wifi_join_active(pk_wifi_sta_state_t state)
{
    return state == PK_WIFI_STA_CONNECTING || state == PK_WIFI_STA_CONNECTED;
}

static void wifi_scan_restart(void)
{
    s_scan_offset = s_scan_visible = 0;
    s_scan_more = false;
    s_wifi_join_error = pk_wifi_sta_scan_start();
}

static void wifi_protected_commit(const char *password)
{
    if (password[0]) wifi_join_commit(password);
    else s_wifi_join_error = ESP_ERR_INVALID_ARG;
}

static void wifi_password_open(void)
{
    pk_keyboard_page_open_wifi(pk_i18n_text(PK_TR_WIFI_STA_PASSWORD),
                               NULL, s_wifi_hotspot ? 63 : PK_WIFI_STA_PASSWORD_MAX,
                               true, wifi_protected_commit, NULL);
}

static void wifi_join_render(uint16_t *fb)
{
    const pk_theme_t th = pk_ui_theme_current();
    const pk_wifi_sta_status_t status = pk_wifi_sta_status();
    const bool active = wifi_join_active(status.state);
    const char *state = pk_i18n_text(PK_TR_WIFI_STA_DISCONNECTED);
    char detail[80];
    if (status.state == PK_WIFI_STA_CONNECTED) {
        char address[INET_ADDRSTRLEN] = "";
        const struct in_addr addr = {.s_addr = status.ipv4_be};
        inet_ntop(AF_INET, &addr, address, sizeof(address));
        snprintf(detail, sizeof(detail), "%sIPv4 %s", status.hotspot ? "Hotspot " : "", address);
        state = detail;
    } else if (status.state == PK_WIFI_STA_CONNECTING) {
        state = pk_i18n_text(PK_TR_WIFI_STA_CONNECTING);
    } else if (status.state == PK_WIFI_STA_FAILED) {
        snprintf(detail, sizeof(detail), "%s (%s / %u)", pk_i18n_text(PK_TR_WIFI_STA_FAILED),
                 esp_err_to_name(status.error), (unsigned)status.disconnect_reason);
        state = detail;
    }
    /* Global 48 px Header owns y=0..48. */
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, SET_PAD, 57, state, th.text, PK_AA_S);
    if (s_wifi_join_error != ESP_OK)
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, SET_PAD, 82,
                   esp_err_to_name(s_wifi_join_error), th.red, PK_AA_S);

    if (!active && pk_wifi_remembered()) {
        settings_button(fb, 400, 56, 136, pk_i18n_text(PK_TR_WIFI_RESUME_NETWORK));
        settings_button(fb, 544, 56, 176, pk_i18n_text(PK_TR_WIFI_FORGET_NETWORK));
    }
    if (active) {
        settings_button(fb, SET_PAD, 306, 136, pk_i18n_text(PK_TR_WIFI_STA_LEAVE));
    } else if (s_wifi_manual) {
        if (s_wifi_hotspot) pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, SET_PAD, 120,
                                       "Hotspot (WPA2)", th.text, PK_AA_S);
        settings_button(fb, SET_PAD, 165, 112, "SSID");
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, 155, 170, s_wifi_ssid,
                   th.text, PK_AA_S);
        if (s_wifi_ssid[0]) {
            if (!s_wifi_hotspot)
                settings_button(fb, SET_PAD, 241, 180, pk_i18n_text(PK_TR_WIFI_STA_OPEN));
            settings_button(fb, 220, 241, 180, pk_i18n_text(PK_TR_WIFI_STA_PROTECTED));
        }
    } else {
        const pk_wifi_scan_status_t scan = pk_wifi_sta_scan_results(s_scan_offset,
                                            s_scan_rows, WIFI_SCAN_ROWS);
        s_scan_visible = 0;
        s_scan_more = false;
        if (scan.state == PK_WIFI_SCAN_READY && scan.count > s_scan_offset) {
            const size_t remaining = scan.count - s_scan_offset;
            s_scan_visible = remaining > WIFI_SCAN_ROWS ? WIFI_SCAN_ROWS : remaining;
            s_scan_more = remaining > WIFI_SCAN_ROWS;
            for (size_t i = 0; i < s_scan_visible; i++) {
                const pk_wifi_scan_network_t *item = &s_scan_rows[i];
                const int y = WIFI_SCAN_TOP + (int)i * SET_ROW_H;
                pk_pfd_fill_round_rect(fb, SET_PAD, y, SET_CTL_R, y + SET_CTL_H,
                                       10, th.surface);
                pk_gfx_draw_round_rect_border(fb, SET_PAD, y, SET_CTL_R, y + SET_CTL_H,
                                              10, 1, th.border);
                pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, SET_PAD + 12, y + 1,
                           item->ssid, th.text, PK_AA_XS);
                char signal[42];
                snprintf(signal, sizeof(signal), "%s  %d dBm",
                         pk_i18n_text(item->open ? PK_TR_WIFI_STA_OPEN : PK_TR_WIFI_STA_PROTECTED),
                         (int)item->rssi);
                pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                           SET_CTL_R - 12 - pk_aa_text_width(signal, PK_AA_XS), y + 20,
                           signal, th.muted, PK_AA_XS);
            }
            if (scan.truncated)
                pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, SET_PAD, 390,
                           pk_i18n_text(PK_TR_WIFI_STA_SCAN_LIMIT), th.muted, PK_AA_S);
        } else if (scan.state != PK_WIFI_SCAN_IDLE) {
            char diagnostic[72];
            snprintf(diagnostic, sizeof diagnostic, "%s: %s",
                     scan.error_stage ? scan.error_stage : "scan", esp_err_to_name(scan.error));
            const char *scan_text = scan.state == PK_WIFI_SCAN_RUNNING ?
                pk_i18n_text(PK_TR_WIFI_STA_SCANNING) :
                scan.state == PK_WIFI_SCAN_FAILED ? diagnostic :
                pk_i18n_text(PK_TR_WIFI_STA_SCAN_EMPTY);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, SET_PAD, WIFI_SCAN_TOP,
                       scan_text, th.muted, PK_AA_S);
        }
        if (scan.stop_error != ESP_OK) {
            char warning[64];
            snprintf(warning, sizeof warning, "Wi-Fi stop: %s", esp_err_to_name(scan.stop_error));
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, SET_PAD, 365, warning, th.amber, PK_AA_XS);
        }
        settings_button(fb, 344, 415, 136, pk_i18n_text(PK_TR_WIFI_STA_SCAN));
        settings_button(fb, 496, 415, 196, pk_i18n_text(PK_TR_WIFI_STA_MANUAL));
        if (s_scan_offset) settings_button(fb, 146, 415, 80, "<");
        if (s_scan_more) settings_button(fb, 244, 415, 80, ">");
    }
    if (!active && !s_wifi_manual) settings_button(fb, 496, 364, 196, "Hotspot");
    settings_button(fb, SET_PAD, 415, 112, pk_i18n_text(PK_TR_ANT_ADV_BACK));
}

static void wifi_join_touch(int x, int y)
{
    if (y >= 415 && y < 415 + SET_CTL_H && x >= SET_PAD && x < SET_PAD + 112) {
        if (s_wifi_manual) s_wifi_manual = s_wifi_hotspot = false;
        else s_wifi_join_view = false;
        return;
    }
    if (!wifi_join_active(pk_wifi_sta_status().state) && pk_wifi_remembered() &&
        y >= 56 && y < 56 + SET_CTL_H && x >= 400 && x < 720) {
        if (x < 536) s_wifi_join_error = pk_wifi_resume();
        else if (x >= 544) s_wifi_join_error = pk_wifi_forget();
        return;
    }
    if (wifi_join_active(pk_wifi_sta_status().state)) {
        if (x >= SET_PAD && x < SET_PAD + 136 && y >= 306 && y < 306 + SET_CTL_H)
            s_wifi_join_error = pk_wifi_sta_leave();
        return;
    }
    if (s_wifi_manual) {
        if (x >= SET_PAD && x < SET_PAD + 112 && y >= 165 && y < 165 + SET_CTL_H)
            pk_keyboard_page_open_wifi("SSID", s_wifi_ssid, PK_WIFI_STA_SSID_MAX,
                                       false, wifi_ssid_commit, NULL);
        else if (s_wifi_ssid[0] && y >= 241 && y < 241 + SET_CTL_H) {
            if (!s_wifi_hotspot && x >= SET_PAD && x < SET_PAD + 180) wifi_join_commit("");
            else if (x >= 220 && x < 400) wifi_password_open();
        }
        return;
    }
    if (x >= 496 && x < 692 && y >= 364 && y < 364 + SET_CTL_H) {
        s_wifi_ssid[0] = '\0';
        s_wifi_manual = s_wifi_hotspot = true;
        pk_keyboard_page_open_wifi("SSID", NULL, PK_WIFI_STA_SSID_MAX,
                                   false, wifi_ssid_commit, NULL);
        return;
    }
    if (y >= 415 && y < 415 + SET_CTL_H) {
        if (x >= 344 && x < 480) wifi_scan_restart();
        else if (x >= 496 && x < 692) {
            s_wifi_ssid[0] = '\0';
            s_wifi_manual = true;
            pk_keyboard_page_open_wifi("SSID", NULL, PK_WIFI_STA_SSID_MAX,
                                       false, wifi_ssid_commit, NULL);
        } else if (x >= 146 && x < 226 && s_scan_offset) {
            s_scan_offset -= WIFI_SCAN_ROWS;
            s_scan_visible = 0;
            s_scan_more = false;
        } else if (x >= 244 && x < 324 && s_scan_more) {
            s_scan_offset += WIFI_SCAN_ROWS;
            s_scan_visible = 0;
            s_scan_more = false;
        }
        return;
    }
    if (x < SET_PAD || x >= SET_CTL_R || y < WIFI_SCAN_TOP) return;
    const size_t row = (size_t)(y - WIFI_SCAN_TOP) / SET_ROW_H;
    if (row >= s_scan_visible || (y - WIFI_SCAN_TOP) % SET_ROW_H >= SET_CTL_H) return;
    s_scan_selected = s_scan_rows[row];
    if (s_scan_selected.open) wifi_join_commit("");
    else wifi_password_open();
}

static void wifi_render(uint16_t *fb)
{
    const pk_theme_t th = pk_ui_theme_current();
    bool sta_ready;
    const bool whitelist = pk_gdl90_wifi_whitelist_mode();
    size_t count = pk_gdl90_wifi_endpoints(s_wifi_offset, s_wifi_endpoints,
                                         WIFI_ROWS, &sta_ready);
    if (s_wifi_show_rules)
        count = pk_gdl90_wifi_rules(whitelist, s_wifi_offset, s_wifi_rules, WIFI_ROWS);
    if (s_wifi_offset && s_wifi_offset >= count) {
        s_wifi_offset = 0;
        count = s_wifi_show_rules ?
            pk_gdl90_wifi_rules(whitelist, 0, s_wifi_rules, WIFI_ROWS) :
            pk_gdl90_wifi_endpoints(0, s_wifi_endpoints, WIFI_ROWS, &sta_ready);
    }
    const size_t remaining = count > s_wifi_offset ? count - s_wifi_offset : 0;
    s_wifi_visible = remaining > WIFI_ROWS ? WIFI_ROWS : remaining;
    s_wifi_more = remaining > WIFI_ROWS;
    /* UI v2: Global 48 px Header owns y=0..48. Keep Wi-Fi rule controls cleanly below y=48. */
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, SET_PAD, 66,
               pk_i18n_text(s_wifi_show_rules ?
                            (whitelist ? PK_TR_WIFI_PAIRED_IPS : PK_TR_WIFI_BLOCKED_IPS) :
                            (sta_ready ? PK_TR_WIFI_NO_PEER : PK_TR_WIFI_NO_STA)),
               th.text, PK_AA_S);
    settings_button(fb, 330, 56, 124, pk_i18n_text(s_wifi_show_rules ?
                PK_TR_WIFI_DESTINATIONS : PK_TR_WIFI_RULES));
    settings_button(fb, 462, 56, 194, pk_i18n_text(whitelist ?
                PK_TR_WIFI_WHITELIST : PK_TR_WIFI_BLACKLIST));
    settings_button(fb, SET_CTL_R - 112, 56, 112, pk_i18n_text(PK_TR_WIFI_ADD));
    if (!s_wifi_visible || s_wifi_add_failed)
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, SET_PAD, 100,
                   pk_i18n_text(s_wifi_add_failed ?
                                (s_wifi_show_rules ? PK_TR_WIFI_RULE_ERROR : PK_TR_WIFI_ADD_FAILED) :
                                (s_wifi_show_rules ? PK_TR_WIFI_RULE_EMPTY : PK_TR_WIFI_NO_TARGETS)),
                   s_wifi_add_failed ? th.red : th.muted, PK_AA_S);
    const int64_t now = esp_timer_get_time();
    for (size_t i = 0; i < s_wifi_visible; ++i) {
        const pk_gdl90_wifi_endpoint_t item = s_wifi_endpoints[i];
        const int y = WIFI_ROW_TOP + (int)i * SET_ROW_H;
        char ip[INET_ADDRSTRLEN];
        const struct in_addr addr = {
            .s_addr = s_wifi_show_rules ? s_wifi_rules[i] : item.target.ipv4_be,
        };
        if (!inet_ntop(AF_INET, &addr, ip, sizeof(ip))) continue;
        if (s_wifi_show_rules) {
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, SET_PAD, y, ip,
                       th.text, PK_AA_S);
            settings_button(fb, SET_CTL_R - 112, y, 112, pk_i18n_text(PK_TR_WIFI_REMOVE));
            continue;
        }
        char endpoint[INET_ADDRSTRLEN + 6], age[96];
        snprintf(endpoint, sizeof(endpoint), "%s:%u", ip, (unsigned)item.target.port);
        const char *state;
        if (!item.allowed) state = pk_i18n_text(whitelist ?
            PK_TR_WIFI_NOT_PAIRED : PK_TR_WIFI_DENIED);
        else if (!item.last_sent_us) state = pk_i18n_text(PK_TR_WIFI_UNSENT);
        else {
            snprintf(age, sizeof(age), pk_i18n_text(PK_TR_WIFI_SENT_AGE),
                     (unsigned long long)((now - item.last_sent_us) / 1000000));
            state = age;
        }
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, SET_PAD, y, endpoint,
                   th.text, PK_AA_S);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, SET_PAD, y + 24, state,
                   th.muted, PK_AA_XS);
        settings_button(fb, SET_CTL_R - 112, y, 112,
                    pk_i18n_text(item.allowed ? PK_TR_WIFI_STOP : PK_TR_WIFI_RESUME));
    }
    settings_button(fb, SET_PAD, 415, 112, pk_i18n_text(PK_TR_ANT_ADV_BACK));
    if (s_wifi_offset) settings_button(fb, 205, 415, 112, "<");
    if (s_wifi_more) settings_button(fb, 337, 415, 112, ">");
}

static void wifi_touch_up(int x, int y)
{
    if (y >= 56 && y < 56 + SET_CTL_H && x >= 330 && x < 656) {
        if (x < 454) s_wifi_show_rules = !s_wifi_show_rules;
        else if (x >= 462)
            s_wifi_add_failed = pk_gdl90_wifi_set_whitelist_mode(!pk_gdl90_wifi_whitelist_mode()) != ESP_OK;
        s_wifi_offset = 0;
        return;
    }
    if (y >= 415 && y < 415 + SET_CTL_H) {
        if (x >= SET_PAD && x < SET_PAD + 112) s_wifi_view = false;
        else if (x >= 205 && x < 317 && s_wifi_offset) s_wifi_offset -= WIFI_ROWS;
        else if (x >= 337 && x < 449 && s_wifi_more) s_wifi_offset += WIFI_ROWS;
        return;
    }
    if (x < SET_CTL_R - 112 || x >= SET_CTL_R) return;
    if (y >= 56 && y < 56 + SET_CTL_H) {
        s_wifi_add_failed = false;
        pk_keyboard_page_open_numeric_text(pk_i18n_text(PK_TR_WIFI_ADDR),
                                           INET_ADDRSTRLEN - 1,
                                           s_wifi_show_rules ? wifi_rule_commit : wifi_ip_commit);
    } else if (y >= WIFI_ROW_TOP) {
        const size_t i = (size_t)(y - WIFI_ROW_TOP) / SET_ROW_H;
        if (i >= s_wifi_visible || (y - WIFI_ROW_TOP) % SET_ROW_H >= SET_CTL_H) return;
        if (s_wifi_show_rules)
            s_wifi_add_failed = pk_gdl90_wifi_remove_rule(pk_gdl90_wifi_whitelist_mode(), s_wifi_rules[i]) != ESP_OK;
        else
            s_wifi_add_failed = pk_gdl90_wifi_set_stopped(
                s_wifi_endpoints[i].target.ipv4_be, s_wifi_endpoints[i].allowed) != ESP_OK;
    }
}
#endif

#if defined(CONFIG_PK_BOARD_PROFILE_V5)
static const char *const s_rf_channels[] = {"GNSS", "1090", "978"};

#ifndef PK_SIM_BUILD
static void rf_receive_status(char *text, size_t size, int channel)
{
    if (channel == 0) {
        pk_gps_state_t gps = {0};
        if (pk_demo_enabled()) {
            snprintf(text, size, "%s", pk_i18n_text(PK_TR_SETTINGS_DEMO));
            return;
        }
        pk_gps_get(&gps);
        pk_tr_id_t status = !gps.last_nmea_us ? PK_TR_DIAG_V_NO_MODULE
            : esp_timer_get_time() - gps.last_nmea_us > PK_GPS_FIX_MAX_AGE_US
                ? PK_TR_DIAG_V_MODULE_SILENT
            : !gps.ant_source_confirmed ? PK_TR_GNSS_WAITING
            : gps.have_fix ? PK_TR_DIAG_V_FIX : PK_TR_DIAG_V_NO_FIX;
        if (status == PK_TR_DIAG_V_FIX || status == PK_TR_DIAG_V_NO_FIX)
            snprintf(text, size, "%s   %s %d", pk_i18n_text(status),
                     pk_i18n_text(PK_TR_DIAG_U_IN_VIEW), gps.sats_in_view);
        else snprintf(text, size, "%s", pk_i18n_text(status));
        return;
    }

    pk_adsb_link_stats_t stats;
    const pk_adsb_link_state_t link = pk_adsb_link_state_get(&stats);
    if (link != PK_ADSB_LINK_LINKED) {
        const pk_tr_id_t status = link == PK_ADSB_LINK_PROTO_MISMATCH ? PK_TR_DIAG_V_LINK_PROTO
            : link == PK_ADSB_LINK_STALLED ? PK_TR_DIAG_V_LINK_STALLED : PK_TR_DIAG_V_LINK_NONE;
        snprintf(text, size, "RP2040  %s", pk_i18n_text(status));
        return;
    }
    if (channel == 2) {
        uint32_t health[ADSB_LINK_HEALTH_FIELDS] = {0};
        const int count = pk_adsb_rp_health(health);
        const uint32_t flags = health[ADSB_LINK_HEALTH_IDX_UAT_RF_FLAGS];
        const bool health_reported = count > ADSB_LINK_HEALTH_IDX_UAT_RF_REINITS &&
            (flags || health[ADSB_LINK_HEALTH_IDX_UAT_PROBE_OK] ||
             health[ADSB_LINK_HEALTH_IDX_UAT_PROBE_ERRORS] ||
             health[ADSB_LINK_HEALTH_IDX_UAT_RF_REINITS] ||
             health[ADSB_LINK_HEALTH_IDX_UAT_LAST_ERROR]);
        const uint32_t active = ADSB_LINK_UAT_RF_ACTIVE | ADSB_LINK_UAT_RF_PROBE_OK;
        if (!health_reported || (flags & ADSB_LINK_UAT_RF_RECOVERING) ||
            (flags & active) != active) {
            const pk_tr_id_t status = !health_reported ? PK_TR_GNSS_WAITING
                : (flags & ADSB_LINK_UAT_RF_RECOVERING) ? PK_TR_RF_STARTUP : PK_TR_RF_HW_FAULT;
            snprintf(text, size, "CC1312R  %s", pk_i18n_text(status));
            return;
        }
    }
    snprintf(text, size, "%s  %s %lu", pk_i18n_text(PK_TR_DIAG_K_SINCE_BOOT),
             pk_i18n_text(PK_TR_DIAG_U_MSGS),
             (unsigned long)(channel == 1 ? stats.modes_fed : stats.uat_dl_frames));
}
#endif

static void rf_setting_row(uint16_t *fb, int y, pk_tr_id_t label, int action,
                           const char *const *choices, int count, int selected,
                           bool enabled, const char *note)
{
    const pk_theme_t th = pk_ui_theme_current();
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, SET_PAD, y - PK_UI_ITEM_H / 2,
               pk_i18n_text(label), th.text, PK_UI_ITEM_SIZE);
    const int x = draw_seg(fb, note ? y - 8 : y, choices, count, selected, !enabled);
    if (enabled) hit_set(action, count == 1 ? 3 : 1, x, seg_last_w(), count, y);
    if (note) {
        const int note_x = SET_CTL_R - pk_aa_text_width(note, PK_AA_XS);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, note_x, y + 13, note, th.muted, PK_AA_XS);
    }
}

static void rf_settings_render(uint16_t *fb)
{
    const pk_theme_t th = pk_ui_theme_current();
    const int channel = s_rf_channel;
    const uint8_t bit = (uint8_t)(1u << channel);
    const uint16_t color = th.muted;
    const int nav_y = PFD_BAR_BOT + SET_ROW_H / 2;
    const int first_y = nav_y + 100;
    pk_rf_v5_status_t rf;
    pk_adsb_rf_v5_status_get(&rf);
    const bool editable = rf.supported && rf.requested_known;

    /* Global 48 px Header owns y=0..48. */
    settings_button(fb, SET_PAD, nav_y - SET_CTL_H / 2, 112, pk_i18n_text(PK_TR_ANT_ADV_BACK));
    hit_set(SET_RF_BACK, 3, SET_PAD, 112, 0, nav_y);
    const int tab_x = draw_seg(fb, nav_y, s_rf_channels, PK_SETTINGS_RF_CHANNEL_COUNT, channel, false);
    hit_set(SET_RF_TAB, 1, tab_x, seg_last_w(), PK_SETTINGS_RF_CHANNEL_COUNT, nav_y);

#ifndef PK_SIM_BUILD
    char receive[96];
    rf_receive_status(receive, sizeof receive, channel);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, SET_PAD, nav_y + 40, receive, color, PK_AA_S);
#endif

    const char *source_choices[] = {
        pk_i18n_text(PK_TR_SETTINGS_ANT_ONBOARD), pk_i18n_text(PK_TR_SETTINGS_ANT_EXTERNAL)
    };
    const pk_tr_id_t source_labels[] = {PK_TR_SETTINGS_ANT_GNSS, PK_TR_SETTINGS_ANT_1090, PK_TR_SETTINGS_ANT_978};
    const char *confirmation = pk_i18n_text(!rf.supported ? PK_TR_UAT_SWITCH_UNAVAILABLE
        : !rf.applied ? PK_TR_GNSS_WAITING : PK_TR_RF_APPLIED);
    char source[96];
    if (rf.state_known && rf.state.ready)
        snprintf(source, sizeof source, "%s  /  %s", source_choices[(rf.state.source_bits & bit) != 0], confirmation);
    else if (rf.requested_known)
        snprintf(source, sizeof source, "%s  /  %s",
                 source_choices[(rf.requested.source_bits & bit) != 0], confirmation);
    else snprintf(source, sizeof source, "%s", confirmation);
    rf_setting_row(fb, first_y, source_labels[channel], PK_SETTINGS_RF_SOURCE + channel,
                   source_choices, 2, rf.requested_known ? ((rf.requested.source_bits & bit) != 0) : -1,
                   editable, source);

    const char *gain_choices[] = {pk_i18n_text(PK_TR_RF_BYPASS), pk_i18n_text(PK_TR_RF_AMPLIFY)};
    const pk_tr_id_t gain_labels[] = {PK_TR_RF_GNSS_GAIN, PK_TR_RF_1090_GAIN, PK_TR_RF_978_GAIN};
    rf_setting_row(fb, first_y + SET_ROW_H, gain_labels[channel], PK_SETTINGS_RF_GAIN + channel,
                   gain_choices, 2, rf.requested_known ? ((rf.requested.gain_bits & bit) != 0) : -1,
                   editable, NULL);

    const int extra_y = first_y + 2 * SET_ROW_H;
    if (channel == 2) {
        const char *choices[] = {pk_i18n_text(PK_TR_SWITCH_OFF), pk_i18n_text(PK_TR_SWITCH_ON)};
        rf_setting_row(fb, extra_y, PK_TR_SETTINGS_RAW_UAT, PK_SETTINGS_ROW_RAW_UAT,
                       choices, 2, ble_gatt_raw_uat_enabled() ? 1 : 0, true, NULL);
        return;
    }

    const char *bias_choices[] = {pk_i18n_text(PK_TR_RF_OFF), pk_i18n_text(PK_TR_RF_AUTO),
        pk_i18n_text(PK_TR_RF_BOARD), pk_i18n_text(PK_TR_RF_EXTERNAL)};
    const pk_tr_id_t statuses[] = {PK_TR_RF_OFF, PK_TR_GNSS_PROBING, PK_TR_RF_POWERED,
        PK_TR_RF_OPEN, PK_TR_RF_HW_FAULT, PK_TR_RF_OVERCURRENT, PK_TR_RF_NO_SAMPLE,
        PK_TR_GNSS_LINK_LOST, PK_TR_RF_EXTERNAL_MODE, PK_TR_RF_STARTUP};
    const unsigned status = channel == 0 ? rf.state.status_gnss : rf.state.status1090;
    const pk_tr_id_t bias_label = channel == 0 ? PK_TR_RF_GNSS_BIAS : PK_TR_RF_1090_BIAS;
    const int bias = channel == 0 ? rf.requested.bias_gnss : rf.requested.bias1090;
    rf_setting_row(fb, extra_y, bias_label, PK_SETTINGS_RF_BIAS + channel,
                   bias_choices, 4, rf.requested_known ? bias : -1, editable,
                   pk_i18n_text(rf.state_known ? statuses[status] : PK_TR_GNSS_WAITING));

    const bool locked = rf.state_known && ((rf.state.latched_fault_bits | rf.bias_guard_bits) & bit);
    const pk_tr_id_t monitor_label = channel == 0 ? PK_TR_RF_GNSS_MONITOR : PK_TR_RF_1090_MONITOR;
    const char *recovery[] = {pk_i18n_text(PK_TR_RF_RECOVER)};
    char monitor[96];
    if (!rf.state_known || !(rf.state.sample_valid_bits & bit))
        snprintf(monitor, sizeof monitor, "%s", pk_i18n_text(PK_TR_RF_NO_SAMPLE));
    else if (rf.state.full_scale_bits & bit)
        snprintf(monitor, sizeof monitor, "%s", pk_i18n_text(PK_TR_RF_FULL_SCALE));
    else snprintf(monitor, sizeof monitor, "%+.2f mA  %+.3f V  %ums",
                  (double)(channel == 0 ? rf.state.current_gnss_ua : rf.state.current1090_ua) / 1000.,
                  (double)(channel == 0 ? rf.state.bus_gnss_mv : rf.state.bus1090_mv) / 1000.,
                  (unsigned)(channel == 0 ? rf.state.sample_age_gnss_ms : rf.state.sample_age1090_ms));
    const char *fault = pk_i18n_text((rf.bias_guard_bits & bit) ? PK_TR_RF_SESSION_GUARD
        : locked ? PK_TR_RF_LOCKED : PK_TR_RF_UNLOCKED);
    char protection[128];
    if (rf.state_known)
        snprintf(protection, sizeof protection, "%s  /  %s", fault,
                 pk_i18n_text((rf.state.raw_fault_bits & bit) ? PK_TR_RF_FAULT_ACTIVE : PK_TR_RF_FAULT_CLEAR));
    else snprintf(protection, sizeof protection, "%s", pk_i18n_text(PK_TR_GNSS_WAITING));
    const int monitor_y = extra_y + SET_ROW_H;
    rf_setting_row(fb, monitor_y, monitor_label, PK_SETTINGS_RF_RECOVER + channel,
                   recovery, 1, -1, editable && locked, protection);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, SET_PAD, monitor_y + 13, monitor, color, PK_AA_XS);

    if (channel == 1) {
        char threshold[48];
        const int th = pk_thresh_1090_get();
        if (th > 0) snprintf(threshold, sizeof threshold, "%d‰  >", th);
        else snprintf(threshold, sizeof threshold, "%s  >", pk_i18n_text(PK_TR_ANT_ADV_AUTO));
        const char *choices[] = {threshold};
        rf_setting_row(fb, monitor_y + SET_ROW_H, PK_TR_SETTINGS_ANT_ADV,
                       PK_SETTINGS_ROW_ANT_ADV, choices, 1, -1, true, NULL);
    }
}
#endif

void pk_settings_page_render(uint16_t *fb)
{
    const pk_theme_t th = pk_ui_theme_current();
    const uint16_t V2_BG   = th.bg;
    const uint16_t V2_KEY  = th.text;

    memset(s_hit, 0, sizeof s_hit);
    pk_pfd_fill_rect(fb, 0, PFD_BAR_BOT, PK_DISPLAY_W, PK_DISPLAY_H, V2_BG);
#if defined(CONFIG_PK_BOARD_PROFILE_V5)
    if (s_rf_view) {
        rf_settings_render(fb);
        return;
    }
#endif

#ifndef PK_SIM_BUILD
    if (s_wifi_join_view) {
        wifi_join_render(fb);
        return;
    }
    if (s_wifi_view) {
        wifi_render(fb);
        return;
    }
#endif

    /* Left sidebar: 4 UI v2 category tabs */
    static const pk_tr_id_t kTabs[4] = {
        PK_TR_UIV2_SET_TAB_DISP,
        PK_TR_UIV2_SET_TAB_FLT,
        PK_TR_UIV2_SET_TAB_RF,
        PK_TR_UIV2_SET_TAB_SYS,
    };
    for (int i = 0; i < 4; ++i) {
        const int ty0 = SET_CARD_Y0 + i * 64;
        const int ty1 = ty0 + 54;
        const bool on = (s_set_tab == i);
        pk_pfd_fill_round_rect(fb, SET_TAB_X0, ty0, SET_TAB_X1, ty1, 11,
                               on ? th.accent_bg : th.surface);
        pk_gfx_draw_round_rect_border(fb, SET_TAB_X0, ty0, SET_TAB_X1, ty1, 11, 1,
                                      on ? th.accent : th.border);
        const char *tl = pk_i18n_text(kTabs[i]);
        const int tw = pk_aa_text_width(tl, PK_AA_S);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                   SET_TAB_X0 + (SET_TAB_X1 - SET_TAB_X0 - tw) / 2,
                   ty0 + (54 - PK_AA_S_H) / 2, tl,
                   on ? th.accent : th.text, PK_AA_S);
    }

    /* Right rounded surface card */
    pk_pfd_fill_round_rect(fb, SET_CARD_X0, SET_CARD_Y0, SET_CARD_X1, SET_CARD_Y1, 12, th.surface);
    pk_gfx_draw_round_rect_border(fb, SET_CARD_X0, SET_CARD_Y0, SET_CARD_X1, SET_CARD_Y1, 12, 1, th.border);

    const int max_s = set_tab_max_scroll();
#ifdef PK_SIM_BUILD
    { void pk_settings_sim_scroll(void); pk_settings_sim_scroll(); }
    (void)max_s;
#else
    pk_scroll_step(&s_scroll_phy, max_s, set_now_us());
    s_set_scroll = pk_scroll_pos_int(&s_scroll_phy);
#endif

    const int clip_y0 = SET_CARD_Y0 + 8;
    const int clip_y1 = SET_CARD_Y1 - 8;
    int slot = 0;

    #define SLOT_Y(s)    (clip_y0 + (s) * SET_V2_STEP - s_set_scroll + SET_V2_ROW_H / 2)
    #define SLOT_VIS(ym) ((ym) - SET_V2_ROW_H / 2 >= clip_y0 - 4 && (ym) + SET_V2_ROW_H / 2 <= clip_y1 + 4)
    #define DRAW_CARD_ROW(ym, lbl) do {                                           \
        if (SLOT_VIS(ym)) {                                                       \
            const int _ry0 = (ym) - SET_V2_ROW_H / 2;                             \
            pk_pfd_fill_round_rect(fb, SET_INSET_X0, _ry0,                        \
                                   SET_INSET_X1, _ry0 + SET_V2_ROW_H,             \
                                   10, th.surface2);                              \
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, SET_INSET_X0 + 12,         \
                       (ym) - PK_AA_S_H / 2, (lbl), V2_KEY, PK_AA_S);             \
        }                                                                         \
    } while (0)
    #define V2_SEG(canon_row, opts, n, sel, dim) do {                             \
        const int _ym = SLOT_Y(slot);                                             \
        const int _minw = (n) >= 6 ? 54 : ((n) >= 5 ? 62 : 70);                   \
        const int _x = draw_seg_at(fb, SET_V2_CTL_R, _ym, (opts), (n), (sel),     \
                                   (dim), _minw, clip_y0, clip_y1);               \
        if (SLOT_VIS(_ym)) hit_set((canon_row), 1, _x, seg_last_w(), (n), _ym);   \
        slot++;                                                                   \
    } while (0)

    if (s_set_tab == 0) {
        /* Tab 0: Display & Language (rows 0, 5, 6) */
        { static const char *const o[6] = { "\u4e2d\u6587", "EN", "DE", "ES", "FR", "RU" };
          static const pk_lang_t kLangOrder[6] = {
              PK_LANG_ZH, PK_LANG_EN, PK_LANG_DE, PK_LANG_ES, PK_LANG_FR, PK_LANG_RU
          };
          int lsel = 1;
          pk_lang_t cur_l = pk_i18n_get_lang();
          for (int li = 0; li < 6; ++li) { if (kLangOrder[li] == cur_l) { lsel = li; break; } }
          DRAW_CARD_ROW(SLOT_Y(slot), pk_i18n_text(PK_TR_SETTINGS_LANGUAGE));
          V2_SEG(0, o, 6, lsel, false); }

        { const char *o[] = { pk_i18n_text(PK_TR_BRIGHT_LOW),
                              pk_i18n_text(PK_TR_BRIGHT_MID),
                              pk_i18n_text(PK_TR_BRIGHT_HIGH) };
          DRAW_CARD_ROW(SLOT_Y(slot), pk_i18n_text(PK_TR_SETTINGS_BRIGHTNESS));
          V2_SEG(5, o, PK_BL_STEP_COUNT, pk_backlight_step_get(), false); }

        { const char *o[] = { pk_i18n_text(PK_TR_THEME_DAY),
                              pk_i18n_text(PK_TR_THEME_NIGHT) };
          DRAW_CARD_ROW(SLOT_Y(slot), pk_i18n_text(PK_TR_SETTINGS_THEME));
          V2_SEG(6, o, 2, pk_ui_theme_is_day() ? 0 : 1, false); }

        { const char *o[] = { pk_i18n_text(PK_TR_SWITCH_OFF),
                              pk_i18n_text(PK_TR_SWITCH_ON) };
          const char *lbl = (pk_i18n_get_lang() == PK_LANG_ZH) ? "FPS 帧率显示" : "FPS OVERLAY";
          DRAW_CARD_ROW(SLOT_Y(slot), lbl);
          V2_SEG(PK_SETTINGS_ROW_FPS, o, 2, pk_fps_overlay_get() ? 1 : 0, false); }
    } else if (s_set_tab == 1) {
        /* Tab 1: Flight & Map (rows 1, 2, 3, 4, 11, 12) */
        { char v[16]; snprintf(v, sizeof(v), "%.2f hPa", (double)pk_qnh_get());
          const int ym = SLOT_Y(slot);
          DRAW_CARD_ROW(ym, pk_i18n_text(PK_TR_SETTINGS_QNH));
          draw_stepper_at(fb, SET_V2_CTL_R, ym, v, clip_y0, clip_y1);
          if (SLOT_VIS(ym)) hit_set(1, 2, SET_V2_CTL_R - (68 * 2 + 136), 68 * 2 + 136, 0, ym);
          slot++; }

        { const char *o[] = { pk_i18n_text(PK_TR_QNH_MODE_AUTO),
                              pk_i18n_text(PK_TR_QNH_MODE_MANUAL) };
          DRAW_CARD_ROW(SLOT_Y(slot), pk_i18n_text(PK_TR_SETTINGS_QNH_SOURCE));
          V2_SEG(2, o, 2, pk_qnh_mode_get() == PK_QNH_MODE_AUTO ? 0 : 1, false); }

        { const char *o[] = { pk_i18n_text(PK_TR_MAP_ORIENT_HDG_UP),
                              pk_i18n_text(PK_TR_MAP_ORIENT_NORTH_UP) };
          DRAW_CARD_ROW(SLOT_Y(slot), pk_i18n_text(PK_TR_SETTINGS_MAP_ORIENT));
          V2_SEG(3, o, 2, pk_map_orient_get() == PK_MAP_HEADING_UP ? 0 : 1, false); }

        { static const char *o[] = { "2", "5", "10", "20" };
          DRAW_CARD_ROW(SLOT_Y(slot), pk_i18n_text(PK_TR_SETTINGS_RADAR_RANGE));
          V2_SEG(4, o, 4, pk_traffic_range_idx_get(), false); }

        { const char *o[] = { pk_i18n_text(PK_TR_AC_CAT_GLIDER),
                              pk_i18n_text(PK_TR_AC_CAT_HELI),
                              pk_i18n_text(PK_TR_AC_CAT_PISTON),
                              pk_i18n_text(PK_TR_AC_CAT_TURBOPROP),
                              pk_i18n_text(PK_TR_AC_CAT_JET) };
          DRAW_CARD_ROW(SLOT_Y(slot), pk_i18n_text(PK_TR_SETTINGS_AC_CATEGORY));
          int ac_sel = (int)pk_ac_category_get() - 1;
          if (ac_sel < 0 || ac_sel > 4) ac_sel = (int)PK_AC_CAT_PISTON_LIGHT - 1;
          V2_SEG(11, o, 5, ac_sel, false); }

        { const int ym = SLOT_Y(slot);
          DRAW_CARD_ROW(ym, pk_i18n_text(PK_TR_CAL_TITLE));
          const int y0 = ym - SET_CTL_H / 2, w = 188, x0 = SET_V2_CTL_R - w;
          if (SLOT_VIS(ym)) {
              pk_pfd_fill_round_rect(fb, x0, y0, x0 + w, y0 + SET_CTL_H, SET_CTL_H / 2, th.surface);
              pk_gfx_draw_round_rect_border(fb, x0, y0, x0 + w, y0 + SET_CTL_H, SET_CTL_H / 2, 1, th.border);
              char v[32];
              snprintf(v, sizeof(v), "%s %u/3", pk_i18n_text(PK_TR_CAL_QUALITY),
                       pk_ui_cal_wizard_last_accuracy());
              const int tw = pk_aa_text_width(v, PK_AA_S);
              pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + (w - tw) / 2,
                         y0 + (SET_CTL_H - PK_AA_S_H) / 2, v, th.accent, PK_AA_S);
              hit_set(12, 3, x0, w, 0, ym);
          }
          slot++; }
    } else if (s_set_tab == 2) {
        /* Tab 2: Wireless & RF (rows 8, 9, V5: 13..15 / V4: 13..19) */
        { const char *o[] = { pk_i18n_text(PK_TR_SWITCH_OFF), pk_i18n_text(PK_TR_SWITCH_ON) };
          const int ym = SLOT_Y(slot);
          DRAW_CARD_ROW(ym, pk_i18n_text(PK_TR_SETTINGS_BLUETOOTH));
          V2_SEG(8, o, 2, pk_ble_enabled_get() ? 1 : 0, false); }

        { const int ym = SLOT_Y(slot);
          DRAW_CARD_ROW(ym, pk_i18n_text(PK_TR_SETTINGS_DEVNAME));
          const int y0 = ym - SET_CTL_H / 2, w = 220, x0 = SET_V2_CTL_R - w;
          if (SLOT_VIS(ym)) {
              pk_pfd_fill_round_rect(fb, x0, y0, x0 + w, y0 + SET_CTL_H, SET_CTL_H / 2, th.surface);
              pk_gfx_draw_round_rect_border(fb, x0, y0, x0 + w, y0 + SET_CTL_H, SET_CTL_H / 2, 1, th.border);
              const char *nm = pk_ble_device_name();
              pk_aa_size_t sz = (pk_aa_text_width(nm, PK_AA_S) <= w - 16) ? PK_AA_S : PK_AA_XS;
              pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + (w - pk_aa_text_width(nm, sz)) / 2,
                         y0 + (SET_CTL_H - pk_aa_cell_h(sz)) / 2, nm, th.accent, sz);
              hit_set(9, 3, x0, w, 0, ym);
          }
          slot++; }

#if defined(CONFIG_PK_BOARD_PROFILE_V5)
        { const int ym = SLOT_Y(slot);
          DRAW_CARD_ROW(ym, "GNSS / ADS-B RF");
          if (SLOT_VIS(ym)) {
              settings_button(fb, SET_V2_CTL_R - 112, ym - SET_CTL_H / 2, 112, ">");
              hit_set(PK_SETTINGS_ROW_RECEIVERS, 3, SET_V2_CTL_R - 112, 112, 0, ym);
          }
          slot++; }
#else
        { const char *o[] = { pk_i18n_text(PK_TR_SETTINGS_ANT_ONBOARD),
                              pk_i18n_text(PK_TR_SETTINGS_ANT_EXTERNAL) };
          DRAW_CARD_ROW(SLOT_Y(slot), pk_i18n_text(PK_TR_SETTINGS_ANT_1090));
          V2_SEG(13, o, 2, pk_ant_seg_of(pk_ant_1090_get() == PK_ANT_1090_ONBOARD), false); }

        { const char *o[] = { pk_i18n_text(PK_TR_SETTINGS_ANT_ONBOARD),
                              pk_i18n_text(PK_TR_SETTINGS_ANT_EXTERNAL) };
          pk_gnss_front_status_t front;
          pk_adsb_gnss_front_status_get(&front);
          if (front.supported) {
              const char *choices[] = { o[0], pk_i18n_text(PK_TR_GNSS_EXT_AUTO),
                                        pk_i18n_text(PK_TR_GNSS_EXT_ACTIVE),
                                        pk_i18n_text(PK_TR_GNSS_EXT_PASSIVE) };
              DRAW_CARD_ROW(SLOT_Y(slot), pk_i18n_text(PK_TR_SETTINGS_ANT_GNSS));
              V2_SEG(14, choices, 4,
                     pk_settings_gnss_front_segment(pk_ant_gnss_get() == PK_ANT_GNSS_ONBOARD,
                                                    (unsigned)pk_ant_gnss_mode_get()), false);
          } else {
              const pk_settings_antenna_row_layout_t layout = pk_settings_gnss_row_layout();
              DRAW_CARD_ROW(SLOT_Y(slot), pk_i18n_text(PK_TR_SETTINGS_ANT_GNSS));
              V2_SEG(14, o, layout.segment_count,
                     pk_ant_seg_of(pk_ant_gnss_get() == PK_ANT_GNSS_ONBOARD), false);
          } }

        { pk_uat_front_status_t front;
          pk_adsb_uat_front_status_get(&front);
          const int ym = SLOT_Y(slot);
          DRAW_CARD_ROW(ym, pk_i18n_text(PK_TR_SETTINGS_ANT_978));
          if (front.supported) {
              const char *choices[] = { pk_i18n_text(PK_TR_SETTINGS_ANT_ONBOARD),
                                        pk_i18n_text(PK_TR_SETTINGS_ANT_EXTERNAL) };
              V2_SEG(15, choices, 2, (int)front.requested, false);
          } else {
              if (SLOT_VIS(ym)) {
                  const char *st = pk_i18n_text(PK_TR_UAT_SWITCH_UNAVAILABLE);
                  pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                             SET_V2_CTL_R - pk_aa_text_width(st, PK_AA_XS),
                             ym - PK_AA_XS_H / 2, st, th.muted, PK_AA_XS);
              }
              slot++;
          } }

        { const char *o[] = { pk_i18n_text(PK_TR_SWITCH_OFF), pk_i18n_text(PK_TR_SWITCH_ON) };
          DRAW_CARD_ROW(SLOT_Y(slot), pk_i18n_text(PK_TR_SETTINGS_RAW_UAT));
          V2_SEG(PK_SETTINGS_ROW_RAW_UAT, o, 2, ble_gatt_raw_uat_enabled() ? 1 : 0, false); }
#endif

#ifndef PK_SIM_BUILD
        { const int ym = SLOT_Y(slot);
          DRAW_CARD_ROW(ym, "Wi-Fi");
          if (SLOT_VIS(ym)) {
              settings_button(fb, SET_V2_CTL_R - 112, ym - SET_CTL_H / 2, 112, ">");
              hit_set(PK_SETTINGS_ROW_WIFI, 3, SET_V2_CTL_R - 112, 112, 0, ym);
          }
          slot++; }

        { const int ym = SLOT_Y(slot);
          DRAW_CARD_ROW(ym, pk_i18n_text(PK_TR_WIFI_TARGETS));
          if (SLOT_VIS(ym)) {
              settings_button(fb, SET_V2_CTL_R - 112, ym - SET_CTL_H / 2, 112, ">");
              hit_set(PK_SETTINGS_ROW_WIFI_TARGETS, 3, SET_V2_CTL_R - 112, 112, 0, ym);
          }
          slot++; }
#endif

#if !defined(CONFIG_PK_BOARD_PROFILE_V5)
        { const int ym = SLOT_Y(slot);
          DRAW_CARD_ROW(ym, pk_i18n_text(PK_TR_SETTINGS_ANT_ADV));
          const int y0 = ym - SET_CTL_H / 2, w = 188, x0 = SET_V2_CTL_R - w;
          if (SLOT_VIS(ym)) {
              pk_pfd_fill_round_rect(fb, x0, y0, x0 + w, y0 + SET_CTL_H, SET_CTL_H / 2, th.surface);
              pk_gfx_draw_round_rect_border(fb, x0, y0, x0 + w, y0 + SET_CTL_H, SET_CTL_H / 2, 1, th.border);
              char v[40];
              const int th_val = pk_thresh_1090_get();
              if (th_val > 0) snprintf(v, sizeof(v), "%d‰  >", th_val);
              else snprintf(v, sizeof(v), "%s  >", pk_i18n_text(PK_TR_ANT_ADV_AUTO));
              pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + (w - pk_aa_text_width(v, PK_AA_S)) / 2,
                         y0 + (SET_CTL_H - PK_AA_S_H) / 2, v, th.text, PK_AA_S);
              hit_set(PK_SETTINGS_ROW_ANT_ADV, 3, x0, w, 0, ym);
          }
          slot++; }
#endif
    } else {
        /* Tab 3: System & Storage (rows 7, 10, [V5: FW Maint], Format SD) */
        { const char *o[] = { pk_i18n_text(PK_TR_LOG_STORE_FLASH),
                              pk_i18n_text(PK_TR_LOG_STORE_SD) };
          DRAW_CARD_ROW(SLOT_Y(slot), pk_i18n_text(PK_TR_SETTINGS_LOG_STORE));
          V2_SEG(7, o, 2, pk_log_store_get() == PK_LOG_STORE_SD ? 1 : 0, !pk_sdcard_is_mounted()); }

        { const char *o[] = { pk_i18n_text(PK_TR_SWITCH_OFF), pk_i18n_text(PK_TR_SWITCH_ON) };
          DRAW_CARD_ROW(SLOT_Y(slot), pk_i18n_text(PK_TR_SETTINGS_DEMO));
          V2_SEG(10, o, 2, pk_demo_enabled() ? 1 : 0, false); }

#if defined(CONFIG_PK_BOARD_PROFILE_V5)
        { const int ym = SLOT_Y(slot);
          DRAW_CARD_ROW(ym, pk_i18n_text(PK_TR_FWM_TITLE));
          if (SLOT_VIS(ym)) {
              settings_button(fb, SET_V2_CTL_R - 112, ym - SET_CTL_H / 2, 112, ">");
              hit_set(PK_SETTINGS_ROW_FW_MAINTENANCE, 3, SET_V2_CTL_R - 112, 112, 0, ym);
          }
          slot++; }
#endif

        { const int ym = SLOT_Y(slot);
          DRAW_CARD_ROW(ym, pk_i18n_text(PK_TR_SETTINGS_FORMAT_SD));
          const int y0 = ym - SET_CTL_H / 2, w = 200, x0 = SET_V2_CTL_R - w;
          const bool armed = (pk_settings_format_state() == 1);
          pk_airband_record_status_t rec;
          pk_airband_record_get(&rec);
          const bool in_use = record_sink_file_uses_sd() || rec.enabled || rec.active || rec.stopping;
          const bool avail = pk_sdcard_is_mounted() && !in_use;
          if (SLOT_VIS(ym)) {
              pk_pfd_fill_round_rect(fb, x0, y0, x0 + w, y0 + SET_CTL_H, SET_CTL_H / 2,
                                     !avail ? th.surface : (armed ? th.red : th.red_bg));
              pk_gfx_draw_round_rect_border(fb, x0, y0, x0 + w, y0 + SET_CTL_H, SET_CTL_H / 2, 1,
                                            avail ? th.red : th.border);
              const char *txt = !pk_sdcard_is_mounted() ? pk_i18n_text(PK_TR_FORMAT_BTN_NO_CARD)
                              : in_use                  ? pk_i18n_text(PK_TR_FORMAT_BTN_IN_USE)
                              : armed                   ? pk_i18n_text(PK_TR_FORMAT_BTN_ARMED)
                                                        : pk_i18n_text(PK_TR_FORMAT_BTN_FORMAT);
              pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + (w - pk_aa_text_width(txt, PK_AA_S)) / 2,
                         y0 + (SET_CTL_H - PK_AA_S_H) / 2, txt,
                         !avail ? th.muted : (armed ? pk_rgb565(255, 255, 255) : th.red), PK_AA_S);
              hit_set(PK_SETTINGS_ROW_FORMAT, 3, x0, w, 0, ym);
          }
          slot++; }
    }

    s_tab_rows_last = slot;

    /* Right-edge scrollbar inside the rounded card when active tab scrolls */
    const int tab_max = set_tab_max_scroll();
    if (tab_max > 0) {
        const int total_h = s_tab_rows_last * SET_V2_STEP;
        const int bar_h = SET_V2_VIEW_H * SET_V2_VIEW_H / total_h;
        const int clamped = s_set_scroll < 0 ? 0 : (s_set_scroll > tab_max ? tab_max : s_set_scroll);
        const int bar_y = clip_y0 + clamped * (SET_V2_VIEW_H - bar_h) / tab_max;
        const int tx = SET_CARD_X1 - 7;
        pk_pfd_fill_rect(fb, tx, clip_y0, tx + 3, clip_y1, th.surface2);
        pk_pfd_fill_rect(fb, tx, bar_y, tx + 3, bar_y + bar_h, th.muted);
    }

    #undef SLOT_Y
    #undef SLOT_VIS
    #undef DRAW_CARD_ROW
    #undef V2_SEG
}

bool pk_settings_page_touch(int x, int y)
{
    s_press_valid = (y >= PFD_BAR_BOT && x < PK_DISPLAY_W - 4);
    if (!s_press_valid) return false;
    const int max_s = set_tab_max_scroll();
    const bool was_moving = s_scroll_phy.animating;
    pk_scroll_begin(&s_scroll_phy, y, max_s, set_now_us());
    s_set_scroll   = pk_scroll_pos_int(&s_scroll_phy);
    s_press_x      = x;
    s_press_y      = y;
    s_press_scroll = s_set_scroll;
    s_moved        = was_moving;
    return true;
}

bool pk_settings_page_drag(int x, int y)
{
    if (!s_press_valid) return false;
    if (x < SET_CARD_X0) return true;
    const int dy = y - s_press_y;
    if (!s_moved && (dy > SET_DRAG_SLOP || dy < -SET_DRAG_SLOP)) s_moved = true;
    if (!s_moved) return true;

#ifndef PK_SIM_BUILD
    if (s_wifi_view || s_wifi_join_view) return true;
#endif
#if defined(CONFIG_PK_BOARD_PROFILE_V5)
    if (s_rf_view) return true;
#endif
    const int max_s = set_tab_max_scroll();
    pk_scroll_drag(&s_scroll_phy, s_press_y, y, max_s, set_now_us());
    s_set_scroll = pk_scroll_pos_int(&s_scroll_phy);
    return true;
}

void pk_settings_page_touch_up(void)
{
    const bool was_valid = s_press_valid;
    const bool was_moved = s_moved;
    const bool click = was_valid && !was_moved;
    const int  y = s_press_y, x = s_press_x;
    s_press_valid = false;
    s_moved       = false;
    if (was_valid && (was_moved || s_scroll_phy.dragging)) {
        pk_scroll_release(&s_scroll_phy, set_tab_max_scroll(), set_now_us());
    }
    if (!click) return;
#ifndef PK_SIM_BUILD
    if (s_wifi_join_view) {
        wifi_join_touch(x, y);
        return;
    }
    if (s_wifi_view) {
        wifi_touch_up(x, y);
        return;
    }
#endif

    /* Left sidebar category tabs (only when not inside V5 RF subview) */
    bool in_sub = false;
#if defined(CONFIG_PK_BOARD_PROFILE_V5)
    if (s_rf_view) in_sub = true;
#endif
    if (!in_sub && x >= SET_TAB_X0 && x < SET_TAB_X1) {
        for (int i = 0; i < 4; ++i) {
            const int ty0 = SET_CARD_Y0 + i * 64;
            if (y >= ty0 && y < ty0 + 54) {
                s_set_tab = i;
                s_set_scroll = 0;
                pk_scroll_reset(&s_scroll_phy, 0.0f);
                return;
            }
        }
        return;
    }

    for (int r = 0; r < SET_HIT_COUNT; ++r) {
        const row_hit_t *h = &s_hit[r];
        if (h->kind == 0 || y < h->y0 || y >= h->y1) continue;
        if (x < h->x0 || x >= h->x0 + h->w * (h->kind == 1 ? h->n : 1)) continue;

        switch (h->kind) {
        case 1:   /* 分段：算落在第几段 */
#if defined(CONFIG_PK_BOARD_PROFILE_V5)
            if (r == SET_RF_TAB) {
                s_rf_channel = (x - h->x0) / h->w;
                memset(s_hit, 0, sizeof s_hit);
                return;
            }
#endif
            pk_settings_apply(r, (x - h->x0) / h->w);
            return;
        case 2: { /* 步进器：左 1/3 是 −，右 1/3 是 + ，中间的值区不响应 */
            const int third = h->w / 3;
            if (x < h->x0 + third)            pk_settings_apply(r, -1);
            else if (x >= h->x0 + h->w - third) pk_settings_apply(r, +1);
            return;
        }
        case 3:   /* 按钮 */
#if defined(CONFIG_PK_BOARD_PROFILE_V5)
            if (r == SET_RF_BACK || r == PK_SETTINGS_ROW_RECEIVERS) {
                s_rf_view = r == PK_SETTINGS_ROW_RECEIVERS;
                if (s_rf_view) s_rf_channel = 0;
                memset(s_hit, 0, sizeof s_hit);
                return;
            }
#endif
#ifndef PK_SIM_BUILD
            if (r == PK_SETTINGS_ROW_WIFI) {
                s_wifi_join_view = true;
                s_wifi_join_error = ESP_OK;
                if (!wifi_join_active(pk_wifi_sta_status().state) &&
                    pk_wifi_sta_scan_results(0, NULL, 0).state != PK_WIFI_SCAN_RUNNING)
                    wifi_scan_restart();
                return;
            }
            if (r == PK_SETTINGS_ROW_WIFI_TARGETS) {
                s_wifi_view = true;
                s_wifi_show_rules = false;
                s_wifi_offset = 0;
                s_wifi_add_failed = false;
                return;
            }
#endif
            pk_settings_apply(r, 0);
            return;
        default:
            return;
        }
    }
}

#ifdef PK_SIM_BUILD
/* 截图用：PK_SIM_SET_SCROLL=<px> 直接把版面滚到指定位置。 */
#include <stdlib.h>
void pk_settings_sim_scroll(void)
{
    const char *e = getenv("PK_SIM_SET_SCROLL");
    if (e) {
        int v = atoi(e);
        s_set_scroll = v < 0 ? 0 : (v > SET_MAX_SCROLL ? SET_MAX_SCROLL : v);
    }
}
#endif
