/*
 * pfd.c — Primary Flight Display task + frame dispatcher.
 *
 * Renders the current UI mode into the logical 800×480 RGB565 framebuffer
 * at about 30 FPS. display.c rotates it into the native 480×800 ST7701
 * MIPI-DSI scan buffers.
 *
 * Top-level modes are PFD, traffic, ADS-B list, settings, about and
 * diagnostics; the calibration wizard is a full-screen overlay.
 *
 * Each PFD widget owns its screen region and reads from a small
 * per-frame POD assembled here (pk_pfd_imu_t, pk_pfd_status_t,
 * pk_pfd_hsi_t, plus the optional own-ship ADS-B snapshot).
 */

#include "pfd.h"

#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "ant_adv_page.h"
#include "firmware_maintenance_page.h"
#include "adsb_list.h"
#include "diag_page.h"
#if defined(CONFIG_PK_BOARD_PROFILE_V5)
#include "pk_diag_v5.h"
#endif
#include "airband_page.h"
#include "airband_recordings_page.h"
#include "aircraft_state.h"
#include "ble_gatt.h"
#include "gps.h"
#include "own_ship.h"
#include "cal_wizard.h"
#include "config_demo.h"
#include "config_qnh.h"
#include "display.h"
#include "imu_task.h"
#include "pfd_attitude.h"
#include "pfd_draw.h"
#include "pfd_hsi.h"
#include "pfd_hsi_traffic.h"
#include "pfd_infobox.h"
#include "pfd_layout.h"
#include "pk_fpl_nav.h"
#include "pk_fpl_store.h"
#include "pk_fpl_ui.h"
#include "pk_input.h"
#include "pk_level_hold.h"
#include "pk_router.h"
#include "pk_shell.h"
#include "config_traffic.h"
#include "pk_ui_nav.h"
#include "pk_ui_nav_host.h"
#include "touch_gt911.h"
#include "soc_temp.h"
#include "pk_sdcard.h"
#include "pfd_speed_tape.h"
#include "pfd_tape.h"
#include "baro.h"
#include "sdkconfig.h"
#include "apt_detail_page.h"
#include "keyboard_page.h"
#include "search_page.h"
#include "settings_page.h"
#include "traffic_page.h"
#include "map_page.h"
#include "pk_tile_loader.h"
#include "pk_own_sampler.h"   /* pk_own_sampler_get_phase() —— 校准提示的相位门控 */
#include "ui_state.h"
#include "i18n.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static const char *TAG = "pfd";
static volatile bool s_pfd_ready;

/* --- Transient toast overlay ---------------------------------------- *
 * 每帧把 ui_state 里的 toast 状态同步给控件层。
 *
 * 此前是自己在 framebuffer 上画一个框（pk_pfd_fill_rect + 旧 CJK 位图字体），
 * 那样它与 PFD 同层，会被 dock、FAB 盖住——而 toast 恰恰是最该盖住别人的。
 * 现在交给 pk_ui_nav_toast()，画在控件层最前面。
 *
 * 过期判定仍在 pk_ui_toast_get() 里：它带时间戳且线程安全，按键中断里也能
 * 安全地 show。这里只做「有就显示、没有就收起」。 */
/*
 * 阶段 5b：闪烁告警（SD 写失败 / 降级）复用这条同步路径——闪烁的"灭"相位
 * 就是照旧调 pk_ui_nav_toast(NULL, ...) 把控件藏起来，"亮"相位再显示同一句
 * 文案。不新增控件、不碰 pk_ui_nav.c，闪烁纯粹靠这里每帧的显/隐切换实现。
 *
 * 不得让 toast 变回可点击：它不吃点击靠的是 pk_ui_nav.c 里
 * lv_obj_remove_flag(s_toast, LV_OBJ_FLAG_CLICKABLE)，与 touch_gt911.c 的
 * eaten 链无关——这里改闪烁逻辑时若误触发那处加回 CLICKABLE，会把底下
 * 页面的点击吞掉（SD 故障告警绝不能挡住飞行中的操作）。
 */
static uint32_t s_align_toast_seq;
static bool     s_align_toast_seeded;
static int64_t  s_align_toast_until_us;
static char     s_align_toast_msg[48];

static void sync_toast(void)
{
    pk_tr_id_t id;
    bool is_error;
    if (pk_ui_toast_get(&id, &is_error) && pk_ui_toast_blink_visible()) {
        pk_ui_nav_toast(pk_i18n_text(id), is_error);
        return;
    }
    /* Non-intrusive notice when straight-acceleration forward auto-alignment locks. */
    pk_imu_mount_status_t ms = {0};
    pk_imu_mount_status_get(&ms);
    const int64_t now_us = esp_timer_get_time();
    if (!s_align_toast_seeded) {
        s_align_toast_seeded = true;
        s_align_toast_seq = ms.align_seq;
    } else if (ms.align_seq != s_align_toast_seq) {
        s_align_toast_seq = ms.align_seq;
        snprintf(s_align_toast_msg, sizeof(s_align_toast_msg),
                 "FWD ALIGNED %+.0f°", (double)ms.mount_yaw_deg);
        s_align_toast_until_us = now_us + 2500000LL;
    }
    if (s_align_toast_until_us > now_us && s_align_toast_msg[0]) {
        pk_ui_nav_toast(s_align_toast_msg, false);
    } else {
        pk_ui_nav_toast(NULL, false);
    }
}

/* Strict per-gesture touch owner locked on PK_INPUT_DOWN.
 * Prevents modal/page dismissal from EVER leaking UP/TAP/MOVE events into
 * newly exposed widgets behind the dismissed layer. */
typedef enum {
    TOUCH_OWNER_NONE = 0,
    TOUCH_OWNER_SHELL,
    TOUCH_OWNER_MODAL_KEYBOARD,
    TOUCH_OWNER_MODAL_DETAIL,
    TOUCH_OWNER_MODAL_SEARCH,
    TOUCH_OWNER_LEGACY,
} touch_owner_t;

static pk_level_hold_t s_pfd_level_hold;

static bool pfd_in_level_btn(int x, int y, int pad)
{
    return x >= (PFD_LVL_X0 - pad) && x < (PFD_LVL_X1 + pad) &&
           y >= (PFD_LVL_Y0 - pad) && y < (PFD_LVL_Y1 + pad);
}

static void pfd_commit_level(void)
{
    esp_err_t e = pk_imu_tare_persist();
    pk_ui_toast_show(e == ESP_OK ? PK_TR_TOAST_TARE_SAVED : PK_TR_TOAST_TARE_SAVE_FAIL,
                     e != ESP_OK);
}

static void pfd_render_level_button(uint16_t *fb, int64_t now_ms)
{
    if (s_pfd_level_hold.holding) {
        if (pk_level_hold_tick(&s_pfd_level_hold, now_ms, true) == PK_LEVEL_HOLD_COMMIT) {
            pfd_commit_level();
        }
    }
    const bool  flashing = pk_level_hold_flashing(&s_pfd_level_hold, now_ms);
    const float prog     = pk_level_hold_progress(&s_pfd_level_hold, now_ms);

    const uint16_t col_bg    = pk_rgb565(0x14, 0x1C, 0x26);
    const uint16_t col_amber = pk_rgb565(0xF5, 0x9E, 0x0B);
    const uint16_t col_green = pk_rgb565(0x22, 0xC5, 0x5E);
    const uint16_t col_dark  = pk_rgb565(0x0C, 0x11, 0x18);

    pk_pfd_fill_round_rect(fb, PFD_LVL_X0, PFD_LVL_Y0, PFD_LVL_X1, PFD_LVL_Y1,
                           8, flashing ? col_green : col_bg);
    if (!flashing && prog >= 0.0f) {
        const int inner_w = (PFD_LVL_X1 - PFD_LVL_X0) - 4;
        int fw = (int)((float)inner_w * prog + 0.5f);
        if (fw < 6) fw = 6;
        if (fw > inner_w) fw = inner_w;
        pk_pfd_fill_round_rect(fb, PFD_LVL_X0 + 2, PFD_LVL_Y0 + 2,
                               PFD_LVL_X0 + 2 + fw, PFD_LVL_Y1 - 2,
                               6, col_amber);
    }
    pk_gfx_draw_round_rect_border(fb, PFD_LVL_X0, PFD_LVL_Y0, PFD_LVL_X1, PFD_LVL_Y1,
                                  8, 1, flashing ? col_green : col_amber);
    const char *lbl = pk_i18n_text(PK_TR_ACT_LEVEL);
    const int tw = pk_aa_text_width(lbl, PK_AA_S);
    const int th = pk_aa_cell_h(PK_AA_S);
    const uint16_t fg = (flashing || prog >= 0.5f) ? col_dark : col_amber;
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
               (PFD_LVL_X0 + PFD_LVL_X1 - tw) / 2,
               (PFD_LVL_Y0 + PFD_LVL_Y1 - th) / 2,
               lbl, fg, PK_AA_S);
}

static void dispatch_owner_down(touch_owner_t owner, pk_ui_mode_t legacy_mode,
                                const pk_input_event_t *ev, int64_t now_ms)
{
    const int lx = ev->x, ly = ev->y;
    switch (owner) {
    case TOUCH_OWNER_SHELL:
        (void)pk_shell_handle_input(ev, now_ms);
        return;
    case TOUCH_OWNER_MODAL_KEYBOARD:
        (void)pk_keyboard_page_touch(lx, ly);
        return;
    case TOUCH_OWNER_MODAL_DETAIL:
        (void)pk_apt_detail_page_touch(lx, ly);
        return;
    case TOUCH_OWNER_MODAL_SEARCH:
        (void)pk_search_page_touch(lx, ly);
        return;
    case TOUCH_OWNER_LEGACY:
        switch (legacy_mode) {
        case PK_UI_MODE_TRAFFIC:    (void)pk_traffic_page_touch(lx, ly); break;
        case PK_UI_MODE_MAP:        (void)pk_map_page_touch(lx, ly); break;
        case PK_UI_MODE_ADSB_LIST:  (void)pk_adsb_list_touch(lx, ly); break;
        case PK_UI_MODE_AIRBAND:    (void)pk_airband_page_touch(lx, ly); break;
        case PK_UI_MODE_AIRBAND_RECORDINGS: (void)pk_airband_recordings_page_touch(lx, ly); break;
        case PK_UI_MODE_DIAG:       (void)pk_diag_page_touch(lx, ly); break;
        case PK_UI_MODE_SETTINGS:   (void)pk_settings_page_touch(lx, ly); break;
        case PK_UI_MODE_ANT_ADV:    (void)pk_ant_adv_page_touch(lx, ly); break;
        case PK_UI_MODE_FIRMWARE_MAINTENANCE: (void)pk_firmware_maintenance_page_touch(lx, ly); break;
        case PK_UI_MODE_CAL_WIZARD: (void)pk_cal_wizard_touch(lx, ly); break;
        case PK_UI_MODE_PFD:
            if (pk_fpl_drawer_is_open()) {
                pk_gps_state_t gps = {0};
                const bool gok = pk_gps_get(&gps) && gps.have_fix;
                (void)pk_fpl_drawer_touch_down(lx, ly, gok, gps.lat, gps.lon);
            } else if (lx >= PFD_FPL_BOX_X0 && lx <= PFD_FPL_BOX_X1 &&
                       ly >= PFD_FPL_BOX_Y0 && ly <= PFD_FPL_BOX_Y1) {
                pk_fpl_summary_t sum;
                pk_fpl_store_get_summary(&sum);
                if (sum.has_plan || sum.direct_to.active) {
                    pk_fpl_drawer_open();
                }
            } else if (pfd_in_level_btn(lx, ly, 4)) {
                pk_level_hold_down(&s_pfd_level_hold, now_ms);
            }
            break;
        default: break;
        }
        return;
    default:
        return;
    }
}

static void dispatch_owner_move(touch_owner_t owner, pk_ui_mode_t legacy_mode,
                                const pk_input_event_t *ev, int64_t now_ms)
{
    const int lx = ev->x, ly = ev->y;
    switch (owner) {
    case TOUCH_OWNER_SHELL:
        (void)pk_shell_handle_input(ev, now_ms);
        return;
    case TOUCH_OWNER_MODAL_KEYBOARD:
        return;
    case TOUCH_OWNER_MODAL_DETAIL:
        (void)pk_apt_detail_page_drag(lx, ly);
        return;
    case TOUCH_OWNER_MODAL_SEARCH:
        (void)pk_search_page_drag(lx, ly);
        return;
    case TOUCH_OWNER_LEGACY:
        switch (legacy_mode) {
        case PK_UI_MODE_MAP:        (void)pk_map_page_touch(lx, ly); break;
        case PK_UI_MODE_DIAG:       (void)pk_diag_page_drag(lx, ly); break;
        case PK_UI_MODE_SETTINGS:   (void)pk_settings_page_drag(lx, ly); break;
        case PK_UI_MODE_ADSB_LIST:  (void)pk_adsb_list_drag(lx, ly); break;
        case PK_UI_MODE_AIRBAND:    (void)pk_airband_page_drag(lx, ly); break;
        case PK_UI_MODE_AIRBAND_RECORDINGS: (void)pk_airband_recordings_page_drag(lx, ly); break;
        case PK_UI_MODE_CAL_WIZARD: (void)pk_cal_wizard_drag(lx, ly); break;
        case PK_UI_MODE_PFD:
            if (pk_fpl_drawer_is_open()) {
                (void)pk_fpl_drawer_touch_move(lx, ly);
            } else if (s_pfd_level_hold.holding) {
                if (pk_level_hold_tick(&s_pfd_level_hold, now_ms,
                                       pfd_in_level_btn(lx, ly, 12)) ==
                    PK_LEVEL_HOLD_COMMIT) {
                    pfd_commit_level();
                }
            }
            break;
        default: break;
        }
        return;
    default:
        return;
    }
}

static void dispatch_owner_up(touch_owner_t owner, pk_ui_mode_t legacy_mode,
                              const pk_input_event_t *ev, int64_t now_ms)
{
    switch (owner) {
    case TOUCH_OWNER_SHELL:
        (void)pk_shell_handle_input(ev, now_ms);
        return;
    case TOUCH_OWNER_MODAL_KEYBOARD:
        pk_keyboard_page_touch_up();
        return;
    case TOUCH_OWNER_MODAL_DETAIL:
        pk_apt_detail_page_touch_up();
        return;
    case TOUCH_OWNER_MODAL_SEARCH:
        pk_search_page_touch_up();
        return;
    case TOUCH_OWNER_LEGACY:
        switch (legacy_mode) {
        case PK_UI_MODE_TRAFFIC:    pk_traffic_page_touch_up(); break;
        case PK_UI_MODE_MAP:        pk_map_page_touch_up(); break;
        case PK_UI_MODE_ADSB_LIST:  pk_adsb_list_touch_up(); break;
        case PK_UI_MODE_AIRBAND:    pk_airband_page_touch_up(); break;
        case PK_UI_MODE_AIRBAND_RECORDINGS: pk_airband_recordings_page_touch_up(); break;
        case PK_UI_MODE_DIAG:       pk_diag_page_touch_up(); break;
        case PK_UI_MODE_SETTINGS:   pk_settings_page_touch_up(); break;
        case PK_UI_MODE_CAL_WIZARD: pk_cal_wizard_touch_up(); break;
        case PK_UI_MODE_PFD:
            if (pk_fpl_drawer_is_open()) {
                pk_fpl_drawer_touch_up();
            } else if (pk_level_hold_up(&s_pfd_level_hold) == PK_LEVEL_HOLD_SHORT_TAP) {
                pk_ui_toast_show(PK_TR_ACT_LEVEL_HINT, false);
            }
            break;
        default: break;
        }
        return;
    default:
        return;
    }
}

static touch_owner_t resolve_touch_owner(int down_y, pk_ui_modal_t modal)
{
    if (pk_shell_modal_active())          return TOUCH_OWNER_SHELL;
    if (modal == PK_UI_MODAL_KEYBOARD)    return TOUCH_OWNER_MODAL_KEYBOARD;
    if (modal == PK_UI_MODAL_DETAIL)      return TOUCH_OWNER_MODAL_DETAIL;
    if (modal == PK_UI_MODAL_SEARCH)      return (down_y < 48) ? TOUCH_OWNER_SHELL : TOUCH_OWNER_MODAL_SEARCH;
    if (down_y < 48)                      return TOUCH_OWNER_SHELL;
    if (pk_shell_owns_current_page())     return TOUCH_OWNER_SHELL;
    return TOUCH_OWNER_LEGACY;
}

static void pfd_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "pfd_task running (UI v2 zero-LVGL, direct 800x480 framebuffer)");

    if (pk_display_framebuffer() == NULL) {
        ESP_LOGE(TAG, "no display framebuffer — exiting");
        vTaskDeleteWithCaps(NULL);
        return;
    }
    (void)pk_touch_init();
    (void)pk_soc_temp_init();
    pk_shell_init();
    pk_ui_nav_host_init();
    s_pfd_ready = true;
    ESP_LOGI(TAG, "UI v2 render path ready (zero-LVGL, free HP-DRAM=%u KB)",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) / 1024));

    pk_input_state_t input_st;
    pk_input_init(&input_st);

    int64_t  fps_window_start_us = esp_timer_get_time();
    uint32_t frames_in_window = 0;
    uint32_t last_fps = 0;
    int64_t  acc_touch_us = 0, acc_draw_us = 0, acc_flush_us = 0;
    int64_t  acc_att_us = 0, acc_bar_us = 0, acc_tape_us = 0, acc_hsi_us = 0;
    pk_page_id_t prev_rendered_page = PK_PAGE_COUNT;
    bool     prev_was_modal = true;
    bool     prev_shell_modal = false;
    int64_t  last_static_draw_ms = 0;

    /* Strict per-gesture ownership + post-transition finger-release barrier. */
    touch_owner_t touch_owner = TOUCH_OWNER_NONE;
    pk_ui_mode_t  legacy_owner_mode = PK_UI_MODE_PFD;
    bool          wait_finger_up = false;
    int64_t       guard_until_ms = 0;

    while (1) {
        TickType_t frame_start = xTaskGetTickCount();
        int64_t t_frame0 = esp_timer_get_time();
        int64_t now_ms   = t_frame0 / 1000;

        /* Frame-leading touch poll (eliminates 60-70ms end-of-frame latency) */
        pk_touch_retry_tick();
        int tx = 0, ty = 0;
        bool pressed = pk_touch_poll(&tx, &ty);
        int64_t t_touch_end = esp_timer_get_time();
        pk_input_event_t ev;
        pk_input_update(&input_st, pressed, tx, ty, now_ms, &ev);
        if (!pressed && ev.kind == PK_INPUT_NONE) {
            wait_finger_up = false;
            touch_owner = TOUCH_OWNER_NONE;
        }
        bool input_dirty = (ev.kind != PK_INPUT_NONE);
        if (input_dirty) {
            const pk_page_id_t  before_pg    = pk_shell_current_page();
            const pk_ui_mode_t  before_mode  = pk_ui_get_mode();
            const pk_ui_modal_t before_modal = pk_ui_modal_top(false,
                                                               pk_keyboard_page_active(),
                                                               pk_apt_detail_page_active(),
                                                               pk_search_page_active());
            const bool          before_smod  = pk_shell_modal_active();
            bool dispatched = false;

            if (wait_finger_up) {
                /* Drop every event from a gesture that caused a page/modal switch
                 * until the finger lifts completely. */
                if (!pressed || ev.kind == PK_INPUT_UP || ev.kind == PK_INPUT_TAP) {
                    wait_finger_up = false;
                    touch_owner = TOUCH_OWNER_NONE;
                }
            } else if (ev.kind == PK_INPUT_DOWN) {
                if (now_ms < guard_until_ms) {
                    /* Absorb post-transition capacitive bounce */
                    wait_finger_up = true;
                    touch_owner = TOUCH_OWNER_NONE;
                    pk_input_cancel(&input_st);
                } else {
                    touch_owner = resolve_touch_owner(ev.down_y, before_modal);
                    legacy_owner_mode = before_mode;
                    dispatch_owner_down(touch_owner, legacy_owner_mode, &ev, now_ms);
                    dispatched = true;
                }
            } else if (ev.kind == PK_INPUT_MOVE) {
                if (touch_owner != TOUCH_OWNER_NONE) {
                    dispatch_owner_move(touch_owner, legacy_owner_mode, &ev, now_ms);
                    dispatched = true;
                }
            } else if (ev.kind == PK_INPUT_TAP || ev.kind == PK_INPUT_UP) {
                if (touch_owner != TOUCH_OWNER_NONE) {
                    dispatch_owner_up(touch_owner, legacy_owner_mode, &ev, now_ms);
                    dispatched = true;
                }
                touch_owner = TOUCH_OWNER_NONE;
            }

            if (dispatched) {
                const pk_page_id_t  after_pg    = pk_shell_current_page();
                const pk_ui_mode_t  after_mode  = pk_ui_get_mode();
                const pk_ui_modal_t after_modal = pk_ui_modal_top(false,
                                                                  pk_keyboard_page_active(),
                                                                  pk_apt_detail_page_active(),
                                                                  pk_search_page_active());
                const bool          after_smod  = pk_shell_modal_active();
                if (after_pg != before_pg ||
                    after_mode != before_mode ||
                    after_modal != before_modal ||
                    after_smod != before_smod) {
                    pk_input_cancel(&input_st);
                    touch_owner = TOUCH_OWNER_NONE;
                    if (pressed) wait_finger_up = true;
                    guard_until_ms = now_ms + 80;
                }
            }
        }

        pk_imu_sample_t s;
        bool have = pk_imu_sample_get(&s);
        /* Feed real GPS / bound own-ship velocity to the forward-acceleration
         * auto-aligner at 4 Hz (skipped in demo mode so synthetic motion never
         * touches the hardware mount calibration). */
        {
            static int64_t s_gs_feed_us = 0;
            if (!pk_demo_enabled() && (t_frame0 - s_gs_feed_us) >= 250000LL) {
                s_gs_feed_us = t_frame0;
                aircraft_t own_gm = {0};
                pk_own_src_t gm_src = PK_OWN_SRC_NONE;
                bool gm_ok = pk_own_ship_resolve_ex(
                    t_frame0, (int64_t)CONFIG_PK_OWN_STALE_AGE_MS * 1000LL,
                    &own_gm, &gm_src, NULL);
                pk_imu_feed_ground_motion(
                    t_frame0,
                    gm_ok && own_gm.have_ground_speed,
                    (float)own_gm.ground_speed_kt,
                    gm_ok && own_gm.have_velocity,
                    (float)own_gm.heading_deg);
            }
        }
        pk_ui_cal_wizard_tick(have, have ? s.accuracy : 0,
                              pk_own_sampler_get_phase(),
                              have ? s.vib_level : 0);
        pk_shell_sync_from_legacy_mode();

        pk_ui_mode_t mode = pk_ui_get_mode();
        if (mode != PK_UI_MODE_PFD || pk_shell_owns_current_page()) {
            pk_level_hold_reset(&s_pfd_level_hold);
        }
        const pk_ui_modal_t modal = pk_ui_modal_top(false,
                                                    pk_keyboard_page_active(),
                                                    pk_apt_detail_page_active(),
                                                    pk_search_page_active());
        const bool cur_shell_modal = pk_shell_modal_active();

        /* Static pk_shell pages poll touch at 60 Hz and only redraw + PPA flush
         * when a tap/release commits, the page/modal changes, or on a 2 Hz heartbeat.
         * Avoiding a 40 ms full redraw on PK_INPUT_DOWN keeps quick taps snappy. */
        const bool is_static_shell = (modal == PK_UI_MODAL_NONE) &&
                                     !cur_shell_modal &&
                                     pk_shell_owns_current_page() &&
                                     !pk_shell_needs_animation();
        const bool static_input_redraw = (ev.kind == PK_INPUT_TAP || ev.kind == PK_INPUT_UP) ||
                                         (pk_shell_current_page() == PK_PAGE_TRACKS && ev.kind == PK_INPUT_MOVE) ||
                                         (pk_shell_current_page() == PK_PAGE_ABOUT_FW && ev.kind == PK_INPUT_MOVE);
        const pk_page_id_t cur_pg = pk_shell_current_page();
        if (is_static_shell &&
            !static_input_redraw &&
            cur_pg == prev_rendered_page &&
            !prev_was_modal &&
            !prev_shell_modal &&
            (now_ms - last_static_draw_ms) < 500) {
            vTaskDelay(pdMS_TO_TICKS(16));
            continue;
        }
        prev_rendered_page = cur_pg;
        prev_was_modal = (modal != PK_UI_MODAL_NONE);
        prev_shell_modal = cur_shell_modal;
        if (is_static_shell) last_static_draw_ms = now_ms;
        acc_touch_us += t_touch_end - t_frame0;
        uint16_t *fb = pk_display_framebuffer();
        if (modal == PK_UI_MODAL_KEYBOARD) {
            pk_keyboard_page_render(fb);
        } else if (modal == PK_UI_MODAL_DETAIL) {
            pk_apt_detail_page_render(fb);
        } else if (modal == PK_UI_MODAL_SEARCH) {
            pk_search_page_render(fb);
        } else if (pk_shell_owns_current_page()) {
            pk_shell_render_page(fb, now_ms, last_fps);
        } else switch (mode) {
        case PK_UI_MODE_CAL_WIZARD:
            pk_cal_wizard_render(fb);
            break;

        case PK_UI_MODE_FIRMWARE_MAINTENANCE:
            pk_firmware_maintenance_page_render(fb);
            break;

        case PK_UI_MODE_ANT_ADV:
            pk_ant_adv_page_render(fb);
            break;

        case PK_UI_MODE_DIAG:
            pk_diag_page_render(fb);
            break;

        case PK_UI_MODE_ADSB_LIST:
            pk_adsb_list_render(fb);
            break;

        case PK_UI_MODE_AIRBAND:
            pk_airband_page_render(fb);
            break;

        case PK_UI_MODE_AIRBAND_RECORDINGS:
            pk_airband_recordings_page_render(fb);
            break;

        case PK_UI_MODE_SETTINGS:
            pk_settings_page_render(fb);
            break;

        case PK_UI_MODE_TRAFFIC:
            pk_traffic_page_render(fb);
            break;

        case PK_UI_MODE_MAP:
            pk_map_page_render(fb);
            break;

        case PK_UI_MODE_PFD:
        default: {
            int64_t now_us = esp_timer_get_time();

            pk_pfd_imu_t imu = {
                .valid     = have,
                .roll_deg  = have ? s.roll_deg  : 0.0f,
                .pitch_deg = have ? s.pitch_deg : 0.0f,
            };

            /* Own-ship: ALT/VS/GS sourced from the bound transponder's
             * ADS-B reports. pk_ui_get_own_icao() returns the runtime
             * binding (set via TARE short-press in ADS-B list mode)
             * or falls back to the compile-time CONFIG_PK_OWN_ICAO.
             * Stale window is PK_OWN_STALE_AGE_MS. */
            aircraft_t own = {0};
            pk_own_src_t own_src;
            pk_own_alt_t own_alt = {0};
            /* _ex 版本把三种高度基准分开交出来（见 own_ship.h）：ALT 带需要
             * 知道自己在显示哪一种，而 own.altitude_ft 按定义只装气压高度。 */
            bool own_valid = pk_own_ship_resolve_ex(
                now_us, (int64_t)CONFIG_PK_OWN_STALE_AGE_MS * 1000LL,
                &own, &own_src, &own_alt);

            static int64_t own_log = 0;
            if(now_us - own_log > 1000000){
                own_log = now_us;
                ESP_LOGD("pfd", "own src=%d valid=%d lat=%.5f lon=%.5f",
                         own_src, own_valid, own.lat, own.lon);
            }

            /* HDG 来源统一走 pk_own_heading_resolve（ADS-B>IMU>GPS track>无）——
             * PFD / traffic / list 共用同一优先级，不再各处内联。pk_pfd_status_t /
             * pk_pfd_hsi_t 的 imu_valid 字段其实是 "yaw_valid"(yaw_deg 是否可用)。 */
            float yaw_deg = 0.0f;
            bool  yaw_valid = pk_own_heading_resolve(
                own_valid, own_src, &own, have, have ? s.yaw_deg : 0.0f,
                &yaw_deg, NULL);

            /* Bank source priority — mirrors the yaw logic above:
             *   1) Derive from the bound aircraft's smoothed turn rate
             *      + ground speed (coordinated-turn formula). This is
             *      the actual aircraft's bank, irrespective of kit
             *      orientation.
             *   2) Fall back to IMU roll (the kit's tilt).
             * Pitch stays IMU-only — ADS-B carries no AoA, so we can
             * at best compute flight-path angle (atan(VS/GS)) which
             * isn't the same as aircraft pitch attitude.
             *
             * When the bank override fires we LEAVE imu.valid alone:
             * the attitude indicator gates on imu.valid for whether to
             * draw at all, and we still want to draw (with IMU pitch +
             * ADS-B bank) even if IMU itself is briefly stale, as long
             * as one or the other is fresh. */
            if (own_valid) {
                float bank_deg;
                if (pk_aircraft_derive_bank(
                        pk_ui_get_own_icao(), now_us,
                        (int64_t)CONFIG_PK_OWN_STALE_AGE_MS * 1000LL,
                        &bank_deg)) {
                    imu.roll_deg = bank_deg;
                    imu.valid    = true;
                }
            }

            /* Global 48 px header status is collected & cached at 4 Hz inside pk_shell. */
            pk_pfd_hsi_t hsi = {
                .imu_valid = yaw_valid,
                .yaw_deg   = yaw_deg,
            };
            {
                pk_fpl_nav_t fnav;
                pk_fpl_nav_get(&fnav);
                if (fnav.has_plan || fnav.direct_to) {
                    hsi.fpl_active      = true;
                    hsi.fpl_nav_valid   = fnav.nav_valid;
                    hsi.fpl_direct_to   = fnav.direct_to;
                    hsi.fpl_is_approach = fnav.is_approach;
                    hsi.fpl_dtk_mag_deg = fnav.dtk_mag_deg;
                    hsi.fpl_xtk_nm      = fnav.xtk_nm;
                    hsi.fpl_dis_nm      = fnav.dis_nm;
                    hsi.fpl_ete_sec     = fnav.ete_sec;
                    memcpy(hsi.fpl_ident, fnav.active_ident, sizeof(hsi.fpl_ident));
                }
            }
            /* ALT 带的取数：绑定机的**气压高度**优先（与 ADS-B 目标同基准），
             * 没有就退到 GPS 的 **GNSS 正高 (MSL)**。
             *
             * 两者都在回答"本机多高"，但基准不同，所以只在这条**显示**链路上
             * 互为兜底；GDL90 线上高度与交通相对高度那两条链路只认气压高度
             * （见 own_ship.h 的 pk_own_alt_t 与 traffic_geom.h 的
             * pk_traffic_own_press_alt）——那里退到 MSL 会让 EFB 拿两个基准
             * 的数相减。
             * 已知限制：带子本身没有标注当前是哪一路基准，右下 infobox 的
             * BARO 字段是另一路（舱内 QNH 高度），三者并列时读者只能靠位置
             * 区分。登记在案，等 PFD 版面下一轮改动时一并处理。 */
            const bool alt_press = own_valid && own_alt.have_press_alt;
            const bool alt_msl   = own_valid && own_alt.have_gnss_msl;
            pk_pfd_alt_tape_t alt = {
                .valid       = alt_press || alt_msl,
                .altitude_ft = alt_press ? own_alt.press_alt_ft
                             : alt_msl   ? own_alt.gnss_msl_ft : 0,
            };

            /* Attitude fills the full panel as the screen background.
             * Statusbar / ALT tape / speed tape / HSI / VS draw on top
             * as opaque overlays — no need to pre-clear the frame. */
            int64_t tm0 = esp_timer_get_time();
            pk_pfd_attitude_render(fb, &imu);
            int64_t tm1 = esp_timer_get_time();
            /* Global 48 px header is drawn uniformly by pk_shell_render_overlays(). */
            int64_t tm2 = esp_timer_get_time();
            pk_pfd_alt_tape_render(fb, &alt);
            /* 速度带只要地速。用复合的 have_velocity 会让"有地速没航迹"
             * 的时候整条带子空掉——地速本身那时是好的。 */
            pk_pfd_speed_tape_t spd = {
                .valid           = own_valid && own.have_ground_speed,
                .ground_speed_kt = (own_valid && own.have_ground_speed)
                                       ? own.ground_speed_kt : 0,
            };
            pk_pfd_speed_tape_render(fb, &spd);
            int64_t tm3 = esp_timer_get_time();
            pk_pfd_hsi_render(fb, &hsi);
            pk_pfd_hsi_traffic_render(fb);   /* HSI 半圆外圈叠加前方 traffic */
            int64_t tm4 = esp_timer_get_time();
            acc_att_us   += tm1 - tm0;
            acc_bar_us   += tm2 - tm1;
            acc_tape_us  += tm3 - tm2;
            acc_hsi_us   += tm4 - tm3;

            /* 右下三个数值框 + 左下本机来源徽标。绘制在 pfd_infobox.c，
             * 这里只负责把运行时状态整理成它要的数据。 */
            {
                pk_baro_state_t baro;
                pk_baro_get(&baro);

                /* 判据是垂速自己的有效位：绑定机不广播垂速时必须退到
                 * 气压微分，而不是拿一个"有效但恒为 0"的 ADS-B 垂速把
                 * 真的气压 VS 顶掉。 */
                bool adsb_vs = own_valid && own.have_vertical_rate &&
                               (own_src == PK_OWN_SRC_BOUND_ADSB);
                pk_pfd_infobox_t ib = {
                    .baro_valid   = baro.valid,
                    .baro_alt_ft  = baro.alt_ft,
                    .alt_valid    = alt.valid,
                    .alt_ft       = alt.altitude_ft,
                    /* VS 优先取 ADS-B 自报（权威），否则退到 baro 微分（参考）。 */
                    .vs_valid     = adsb_vs || baro.valid,
                    .vs_fpm       = adsb_vs ? own.vert_rate_fpm : baro.vs_fpm,
                    .vs_from_adsb = adsb_vs,
                };
                pk_pfd_infobox_render(fb, &ib);
            }

            {
                /* ADS-B 降级提示：检测"绑定丢失"(BOUND_ADSB → 非绑定)的跳变，
                 * 之后 5s 闪烁红字 ADS-B LOST。覆盖"飞机 ADS-B/PFD 死机"场景
                 * ——提醒飞行员主显数据没了、已切到盒子自主传感器。
                 * 重新绑定即清除提示。 */
                static pk_own_src_t s_prev_src     = PK_OWN_SRC_NONE;
                static int64_t      s_adsb_lost_us = 0;
                pk_own_src_t cur_src = own_valid ? own_src : PK_OWN_SRC_NONE;
                if (s_prev_src == PK_OWN_SRC_BOUND_ADSB &&
                    cur_src    != PK_OWN_SRC_BOUND_ADSB) {
                    s_adsb_lost_us = now_us;          /* 刚丢失绑定 */
                }
                if (cur_src == PK_OWN_SRC_BOUND_ADSB) {
                    s_adsb_lost_us = 0;               /* 重新绑定 → 清提示 */
                }
                s_prev_src = cur_src;

                pk_pfd_leftbox_t lb = {
                    .speed_valid = spd.valid,
                    .kmh = (int)(spd.ground_speed_kt * 1.852f + 0.5f),
                    .adsb_lost_alert = (s_adsb_lost_us != 0) &&
                                       (now_us - s_adsb_lost_us < 5000000LL),
                    .alert_blink_on  = ((now_us / 400000) & 1) != 0,
                    /* QNH 恒有值（config_qnh 有默认/auto），来源模式决定后缀 A/M。 */
                    .qnh_valid = true,
                    .qnh_hpa   = pk_qnh_get(),
                    .qnh_auto  = (pk_qnh_mode_get() == PK_QNH_MODE_AUTO),
                };

                /* 标签的降级链：呼号 → squawk → ICAO hex。依赖 aircraft_t，
                 * 故留在这里，pfd_infobox 只吃最终字符串。 */
                if (!own_valid || own_src == PK_OWN_SRC_NONE) {
                    lb.src = PK_PFD_SRC_NONE;
                    snprintf(lb.label, sizeof(lb.label), "--");
                } else if (own_src == PK_OWN_SRC_BOUND_ADSB) {
                    lb.src = PK_PFD_SRC_ADSB;
                    bool used = false;
                    if (own.have_callsign) {
                        int i;
                        for (i = 0; i < 7 && own.callsign[i]; i++)
                            lb.label[i] = own.callsign[i];
                        lb.label[i] = '\0';
                        while (i > 0 && lb.label[i - 1] == ' ')
                            lb.label[--i] = '\0';
                        if (lb.label[0] != '\0') used = true;
                    }
                    if (!used && own.have_squawk) {
                        /* squawk 比 ICAO hex 对飞行员更有意义 */
                        snprintf(lb.label, sizeof(lb.label), "%04d", own.squawk);
                        used = true;
                    }
                    if (!used) {
                        snprintf(lb.label, sizeof(lb.label), "%06lX",
                                 (unsigned long)own.icao24);
                    }
                } else {
                    lb.src = PK_PFD_SRC_GPS;
                    snprintf(lb.label, sizeof(lb.label), "GPS");
                }
                pk_pfd_leftbox_render(fb, &lb);
            }

            pfd_render_level_button(fb, now_ms);
            pk_fpl_drawer_render(fb);

            break;
        }
        }

        sync_toast();
        pk_shell_set_demo(pk_demo_enabled());
        pk_shell_render_overlays(fb, now_ms);

        /* Global bottom-right FPS floating overlay (toggled in Settings -> Display). */
        if (pk_fps_overlay_get()) {
            char fps_buf[16];
            snprintf(fps_buf, sizeof(fps_buf), "%2lu FPS", (unsigned long)last_fps);
            const uint16_t fps_col = (last_fps >= 20) ? pk_rgb565(0x22, 0xC5, 0x5E)
                                   : (last_fps >= 12) ? pk_rgb565(0xF5, 0x9E, 0x0B)
                                   :                    pk_rgb565(0xEF, 0x44, 0x44);
            const int tw = pk_aa_text_width(fps_buf, PK_AA_S);
            const int th = pk_aa_cell_h(PK_AA_S);
            const int pw = tw + 18;
            const int ph = 24;
            const int x1 = PK_DISPLAY_W - 8;
            const int x0 = x1 - pw;
            const int y1 = PK_DISPLAY_H - 6;
            const int y0 = y1 - ph;
            pk_pfd_fill_round_rect(fb, x0, y0, x1, y1, 6, pk_rgb565(0x0B, 0x11, 0x1A));
            pk_gfx_draw_round_rect_border(fb, x0, y0, x1, y1, 6, 1, pk_rgb565(0x38, 0x4B, 0x66));
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                       x0 + (pw - tw) / 2, y0 + (ph - th) / 2,
                       fps_buf, fps_col, PK_AA_S);
        }

        int64_t t_draw_end = esp_timer_get_time();
        (void)pk_display_flush_async();
        int64_t t_flush_end = esp_timer_get_time();
        acc_draw_us  += t_draw_end - t_touch_end;
        acc_flush_us += t_flush_end - t_draw_end;
        frames_in_window++;

        int64_t now = t_flush_end;
        if (now - fps_window_start_us >= 1000000) {
#if defined(CONFIG_PK_BOARD_PROFILE_V5)
            pk_diag_v5_tick(now);
#endif
            const pk_page_id_t pg = pk_shell_current_page();
            const char *mode_label = (pg == PK_PAGE_HOME)       ? "HOME"
                                   : (pg == PK_PAGE_CONNECT)    ? "CONN"
                                   : (pg == PK_PAGE_TOOLS)      ? "TOOL"
                                   : (pg == PK_PAGE_TRACKS)     ? "TRK"
                                   : (pg == PK_PAGE_STORAGE)    ? "STOR"
                                   : (pg == PK_PAGE_ABOUT_FW)   ? "ABT"
                                   : (mode == PK_UI_MODE_MAP)   ? "MAP"
                                   : (mode == PK_UI_MODE_TRAFFIC) ? "TFC"
                                   : (mode == PK_UI_MODE_ADSB_LIST) ? "LIST"
                                   : (mode == PK_UI_MODE_AIRBAND) ? "AIR"
                                   : (mode == PK_UI_MODE_AIRBAND_RECORDINGS) ? "REC"
                                   : (mode == PK_UI_MODE_SETTINGS) ? "SET"
                                   : (mode == PK_UI_MODE_DIAG)  ? "DIAG"
                                   : (mode == PK_UI_MODE_CAL_WIZARD) ? "CAL"
                                   :                              "PFD";
            uint32_t n = frames_in_window ? frames_in_window : 1;
            last_fps = frames_in_window;
            int64_t ppa_us = 0, wait_us = 0;
            uint32_t ppa_cnt = 0;
            pk_display_flush_split(&ppa_us, &wait_us, &ppa_cnt);
            uint32_t pn = ppa_cnt ? ppa_cnt : 1;
            if (pk_demo_enabled())
                ESP_LOGW(TAG, "DEMO MODE ACTIVE — attitude/GPS/baro/traffic below are SIMULATED");
            ESP_LOGI(TAG, "%s %lu FPS | touch=%lldms draw=%lldms (att=%lld bar=%lld tape=%lld hsi=%lld) ppa=%lldms wait=%lldms | roll=%+6.2f pitch=%+6.2f yaw=%6.2f imu=%d",
                     mode_label,
                     (unsigned long)frames_in_window,
                     (long long)((acc_touch_us / n) / 1000),
                     (long long)((acc_draw_us / n) / 1000),
                     (long long)((acc_att_us / n) / 1000),
                     (long long)((acc_bar_us / n) / 1000),
                     (long long)((acc_tape_us / n) / 1000),
                     (long long)((acc_hsi_us / n) / 1000),
                     (long long)((ppa_us / pn) / 1000),
                     (long long)((wait_us / pn) / 1000),
                     have ? s.roll_deg : 0.0f,
                     have ? s.pitch_deg : 0.0f,
                     have ? s.yaw_deg : 0.0f,
                     have);
            acc_touch_us = 0; acc_draw_us = 0; acc_flush_us = 0;
            acc_att_us = 0; acc_bar_us = 0; acc_tape_us = 0; acc_hsi_us = 0;
            frames_in_window = 0;
            fps_window_start_us = now;
        }
        /* Use 16 ms (~60 Hz) frame budget for scrollable/UI pages and steady V5
         * MAP frames (when tile loader is idle) so panning and cruise glide at
         * 40-55+ FPS; drop to 33 ms while tiles are actively decoding so PSRAM
         * bandwidth prioritizes tile loading. */
        const bool fast_ui = (modal != PK_UI_MODAL_NONE) ||
                             pk_shell_needs_animation() ||
                             (!pk_shell_owns_current_page() &&
                              mode != PK_UI_MODE_PFD &&
                              mode != PK_UI_MODE_MAP)
#if defined(CONFIG_PK_BOARD_PROFILE_V5)
                             || (!pk_shell_owns_current_page() &&
                                 mode == PK_UI_MODE_MAP &&
                                 pk_tile_loader_pending() == 0)
#endif
                             ;
        const TickType_t period = pdMS_TO_TICKS(fast_ui ? 16 : 33);
        const TickType_t elapsed = xTaskGetTickCount() - frame_start;
        if (elapsed + pdMS_TO_TICKS(5) < period) {
            vTaskDelayUntil(&frame_start, period);
        } else {
            /* Non-blocking async PPA returns immediately (wait=0ms). Whenever CPU
             * rendering reaches or exceeds the frame budget, explicitly yield >= 5 ms
             * so IDLE0 feeds the Task WDT (CONFIG_ESP_TASK_WDT_PANIC=y on V5) and
             * lower-priority Core 0 workers (tile_ld0, rec, syslog) run. */
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }
}

esp_err_t pk_pfd_start(void)
{
    s_pfd_ready = false;
    /* 8 KiB stack pinned to HP DRAM (MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA):
     * avoids ESP32-P4 ESP-IDF #19020 where <=7 KiB stacks can land in 0x3010xxxx
     * SPM heap and assert inside spi_flash_disable_interrupts_caches_and_other_cpu
     * on the first NVS/flash access (e.g. pk_config_fab_load). */
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(
        pfd_task, "pfd", 8 * 1024, NULL, 4, NULL, 0,
        MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    return (ok == pdTRUE) ? ESP_OK : ESP_ERR_NO_MEM;
}

bool pk_pfd_ready(void)
{
    return s_pfd_ready;
}
