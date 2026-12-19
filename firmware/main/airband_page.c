#include "airband_page.h"
#include "airband_frequency_input.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <limits.h>

int pk_airband_nearest_with_fallback(double lat, double lon, void *out, int max,
                                     pk_airband_nearest_query_fn window_query,
                                     pk_airband_nearest_query_fn full_query)
{
    if (out == NULL || max <= 0 || window_query == NULL || full_query == NULL)
        return 0;
    const int n = window_query(lat, lon, out, max);
    return n != 0 ? n : full_query(lat, lon, out, max);
}

bool pk_airband_page_should_retry_loader(bool loader_running,
                                         bool nearby_loaded,
                                         uint32_t now, uint32_t last,
                                         uint32_t interval)
{
    return !loader_running && !nearby_loaded && interval != 0u &&
           (uint32_t)(now - last) >= interval;
}

size_t pk_airband_station_usable_candidate_count(
    const pk_airband_station_candidate_t *in, size_t in_count)
{
    size_t usable = 0;
    for (size_t i = 0; in != NULL && i < in_count; ++i) {
        uint32_t carrier_hz = 0;
        if (!pk_airband_channel_to_carrier_hz(in[i].freq_khz, &carrier_hz))
            continue;
        bool duplicate = false;
        for (size_t j = 0; j < i; ++j) {
            uint32_t previous_hz = 0;
            if (pk_airband_channel_to_carrier_hz(in[j].freq_khz,
                                                  &previous_hz) &&
                previous_hz == carrier_hz) {
                duplicate = true;
                break;
            }
        }
        if (!duplicate) usable++;
    }
    return usable;
}

bool pk_airband_page_should_query_full_db(
    int window_airport_count,
    const pk_airband_station_candidate_t *candidates,
    size_t candidate_count)
{
    return window_airport_count <= 0 ||
           pk_airband_station_usable_candidate_count(candidates,
                                                      candidate_count) == 0u;
}

bool pk_airband_station_candidate_can_append(
    const pk_airband_station_candidate_t *existing, size_t count,
    size_t capacity, uint32_t channel_khz)
{
    if (count >= capacity) return false;
    uint32_t carrier_hz = 0;
    if (!pk_airband_channel_to_carrier_hz(channel_khz, &carrier_hz))
        return false;
    for (size_t i = 0; existing != NULL && i < count; ++i) {
        uint32_t previous_hz = 0;
        if (pk_airband_channel_to_carrier_hz(existing[i].freq_khz,
                                              &previous_hz) &&
            previous_hz == carrier_hz) {
            return false;
        }
    }
    return true;
}

static bool contains_frequency(const pk_airband_station_t *out, size_t count,
                               uint32_t frequency_hz)
{
    for (size_t i = 0; i < count; ++i) {
        if (out[i].frequency_hz == frequency_hz) return true;
    }
    return false;
}

static void append_station(pk_airband_station_t *out, size_t index,
                           uint32_t channel_khz, uint32_t carrier_hz,
                           uint32_t airport_idx,
                           uint8_t service, const char *label)
{
    out[index].channel_khz = channel_khz;
    out[index].frequency_hz = carrier_hz;
    out[index].airport_idx = airport_idx;
    out[index].service = service;
    if (label == NULL) label = "";
    (void)snprintf(out[index].label, sizeof(out[index].label), "%s", label);
}

bool pk_airband_station_list_append(pk_airband_station_list_t *list,
                                    const pk_airband_station_candidate_t *row)
{
    uint32_t hz;
    if (!list || !row) return false;
    if (!pk_airband_channel_to_carrier_hz(row->freq_khz, &hz) ||
        contains_frequency(list->rows, list->count, hz)) return true;
    if (list->count == list->capacity) {
        size_t cap = list->capacity ? list->capacity * 2 : 16;
        if (cap < list->capacity || cap > SIZE_MAX / sizeof(*list->rows)) return false;
        void *rows = realloc(list->rows, cap * sizeof(*list->rows));
        if (!rows) return false;
        list->rows = rows;
        list->capacity = cap;
    }
    append_station(list->rows, list->count++, row->freq_khz, hz,
                   row->airport_idx, row->service, row->label);
    pk_airband_station_t *added = &list->rows[list->count - 1];
    added->dist_nm = 0;
    added->ambiguous = false;
    added->icao[0] = '\0';
    return true;
}

void pk_airband_station_list_free(pk_airband_station_list_t *list)
{
    free(list->rows);
    *list = (pk_airband_station_list_t){0};
}

bool pk_airband_page_list_open(pk_airband_page_list_t *page)
{
    page->complete=false;
    return page->stations.count==0;
}

pk_airband_station_list_t pk_airband_page_list_publish(pk_airband_page_list_t *page,
    pk_airband_station_list_t *next, bool complete)
{
    pk_airband_station_list_t old=page->stations;
    page->stations=*next;
    *next=(pk_airband_station_list_t){0};
    page->complete=complete;
    page->failed=false;
    return old;
}

void pk_airband_page_list_failed(pk_airband_page_list_t *page)
{
    page->complete=false;
    page->failed=true;
}

void pk_airband_page_list_task_created(pk_airband_page_list_t *page, bool created)
{
    if (!created) pk_airband_page_list_failed(page);
}

size_t pk_airband_station_collect(const pk_airband_station_candidate_t *in,
                                  size_t in_count,
                                  pk_airband_station_t *out,
                                  size_t capacity)
{
    if (out == NULL || capacity == 0) return 0;

    size_t count = 0;
    for (size_t i = 0; in != NULL && i < in_count; ++i) {
        const uint32_t khz = in[i].freq_khz;
        uint32_t hz = 0;
        if (!pk_airband_channel_to_carrier_hz(khz, &hz) ||
            contains_frequency(out, count, hz)) continue;
        if (count == capacity) return SIZE_MAX;
        append_station(out, count++, khz, hz, in[i].airport_idx, in[i].service,
                       in[i].label);
    }

    static const struct {
        uint32_t khz;
        const char *label;
    } fallback[] = {
        {121500u, "GUARD"},
        {123450u, "AIR-AIR"},
    };
    for (size_t i = 0; i < sizeof(fallback) / sizeof(fallback[0]); ++i) {
        uint32_t hz = 0;
        if (!pk_airband_channel_to_carrier_hz(fallback[i].khz, &hz) ||
            contains_frequency(out, count, hz)) continue;
        if (count == capacity) return SIZE_MAX;
        append_station(out, count++, fallback[i].khz, hz, UINT32_MAX, 0,
                       fallback[i].label);
    }
    return count;
}

enum { HOME_NEARBY_PRIORITY_COUNT = 3 };
#define HOME_NEARBY_AUTO_AIRPORT (UINT32_MAX - 1u)

size_t pk_airband_nearby_rows(const pk_airband_station_list_t *list,
    bool services, uint32_t expanded, size_t first,
    pk_airband_nearby_row_t *rows, size_t capacity)
{
    bool seen[UINT8_MAX + 1] = {0};
    uint32_t previous = UINT32_MAX;
    size_t priority = 0;
    if (services) {
        /* The airport source is distance-ordered. Without a service preference,
         * the box design puts the first three published channels ahead of groups. */
        while (priority < list->count && priority < HOME_NEARBY_PRIORITY_COUNT &&
               list->rows[priority].airport_idx != UINT32_MAX) {
            if (priority >= first && priority - first < capacity)
                rows[priority - first] =
                    (pk_airband_nearby_row_t){.index = priority, .valid = true};
            ++priority;
        }
    }
    if (!services && expanded == HOME_NEARBY_AUTO_AIRPORT && list->count &&
        list->rows[0].airport_idx != UINT32_MAX)
        expanded = list->rows[0].airport_idx;

    size_t count = priority;
    for (size_t i = priority; i < list->count; ++i) {
        if (capacity && count >= first && count - first >= capacity) break;
        const pk_airband_station_t *station = &list->rows[i];
        if (station->airport_idx == UINT32_MAX) {
            if (count >= first && count - first < capacity)
                rows[count - first] = (pk_airband_nearby_row_t){.index = i, .valid = true};
            ++count;
            continue;
        }
        const uint32_t group = services ? station->service : station->airport_idx;
        if (services ? seen[group] : group == previous) continue;
        if (services) seen[group] = true;
        previous = group;
        if (count >= first && count - first < capacity)
            rows[count - first] = (pk_airband_nearby_row_t){i, group, true, true};
        ++count;
        if (group != expanded) continue;
        for (size_t j = i; j < list->count; ++j) {
            const pk_airband_station_t *member = &list->rows[j];
            if (!services && member->airport_idx != group) break;
            if (member->airport_idx == UINT32_MAX ||
                (services && member->service != group)) continue;
            if (count >= first && count - first < capacity)
                rows[count - first] = (pk_airband_nearby_row_t){.index = j, .valid = true};
            ++count;
        }
    }
    return count;
}

#define PAGE_LIST_TOP 112
#define PAGE_ROW_H 48
#define PAGE_CONTROL_TOP 408
#define PAGE_VISIBLE_ROWS ((PAGE_CONTROL_TOP - PAGE_LIST_TOP) / PAGE_ROW_H)
#define PAGE_MANUAL_X0 16
#define PAGE_MANUAL_X1 190
#define PAGE_MANUAL_Y0 54
#define PAGE_MANUAL_Y1 104
#define PAGE_PAIR_X0 16
#define PAGE_PAIR_X1 190
#define PAGE_RECORD_X0 206
#define PAGE_RECORD_X1 366
#define PAGE_CONTROL_Y0 (PAGE_CONTROL_TOP + 10)
#define PAGE_CONTROL_Y1 470
#define PAGE_CONTROL_ICON_W 30
#define PAGE_CONTROL_LABEL_GAP 8
#define PAGE_VOLUME_DOWN_X0 382
#define PAGE_VOLUME_DOWN_X1 510
#define PAGE_MUTE_X0 526
#define PAGE_MUTE_X1 654
#define PAGE_VOLUME_UP_X0 670
#define PAGE_VOLUME_UP_X1 798
#define PAGE_VOLUME_POPUP_MS 1200u
#define PAGE_VOLUME_FEEDBACK_MS 200u

_Static_assert(PAGE_VOLUME_DOWN_X1 - PAGE_VOLUME_DOWN_X0 ==
                   PAGE_MUTE_X1 - PAGE_MUTE_X0,
               "volume-down and mute controls must be equally wide");
_Static_assert(PAGE_MUTE_X1 - PAGE_MUTE_X0 ==
                   PAGE_VOLUME_UP_X1 - PAGE_VOLUME_UP_X0,
               "mute and volume-up controls must be equally wide");

int pk_airband_scroll_clamp(int offset, size_t count)
{
    size_t hidden = count > PAGE_VISIBLE_ROWS ? count - PAGE_VISIBLE_ROWS : 0;
    int max = hidden > INT_MAX / PAGE_ROW_H ? INT_MAX : (int)hidden * PAGE_ROW_H;
    return offset < 0 ? 0 : offset > max ? max : offset;
}

int pk_airband_scroll_drag(int initial_offset, int delta_y, size_t count)
{
    int64_t next = (int64_t)initial_offset - delta_y;
    return pk_airband_scroll_clamp(next < 0 ? 0 : next > INT_MAX ? INT_MAX : (int)next, count);
}

bool pk_airband_frequency_parse_mhz(const char *text, uint32_t *out_hz)
{
    if (text == NULL || out_hz == NULL || text[0] == '\0') return false;
    pk_airband_frequency_input_t state;
    char normalized[PK_AIRBAND_FREQ_INPUT_TEXT_MAX + 1];
    pk_airband_frequency_input_init(&state, text);
    return state.replace_armed &&
           pk_airband_frequency_input_commit(&state, normalized, out_hz);
}

enum {
    HOME_CONTENT_Y = 97, HOME_X = 17, HOME_COL_STEP = 161, HOME_CARD_W = 156,
    HOME_FREQ_X0 = 22, HOME_FREQ_X1 = 330, HOME_FREQ_Y0 = 157, HOME_FREQ_Y1 = 215,
    HOME_DIAL_BOTTOM = 282, HOME_RECENT_CARD_Y = 288,
    HOME_REC_Y = 316, HOME_REC_STEP = 46, HOME_CARD_H = 46,
    HOME_REC_COUNT = 6, HOME_RIGHT = 350,
    HOME_LIST_X = 364, HOME_LIST_Y = 223, HOME_LIST_ROWS = 5,
    HOME_CONTROL_Y = 227, HOME_CONTROL_END = 271
};

enum { SOUND_BUTTON = 44, SOUND_GAP = 2, SOUND_READ = 54, SOUND_ANCHOR_GAP = 8 };

pk_airband_page_action_kind_t pk_airband_volume_control_hit(int anchor, int y,
    int x, int touch_y, pk_airband_volume_control_t view)
{
    int offset = anchor - SOUND_ANCHOR_GAP - 1 - x;
    if (!view.available || touch_y < y || touch_y >= y + SOUND_BUTTON || offset < 0)
        return PK_AIRBAND_PAGE_ACT_NONE;
    if (offset < SOUND_BUTTON)
        return view.volume < 100 ? PK_AIRBAND_PAGE_ACT_VOLUME_UP : PK_AIRBAND_PAGE_ACT_NONE;
    offset -= SOUND_BUTTON + SOUND_GAP;
    if (offset >= 0 && offset < SOUND_BUTTON)
        return view.volume > 0 ? PK_AIRBAND_PAGE_ACT_VOLUME_DOWN : PK_AIRBAND_PAGE_ACT_NONE;
    const int read_width = view.read_width > SOUND_READ ? view.read_width : SOUND_READ;
    offset -= SOUND_BUTTON + read_width + 2 * SOUND_GAP;
    if (offset >= 0 && offset < SOUND_BUTTON) return PK_AIRBAND_PAGE_ACT_MUTE;
    return PK_AIRBAND_PAGE_ACT_NONE;
}

bool pk_airband_home_tune_can_resolve(bool matches, bool recording_press)
{
    return matches && !recording_press;
}

bool pk_airband_home_recording_media_matches(uint32_t pressed_generation,
                                             uint32_t mounted_generation,
                                             bool mounted)
{
    return mounted && pressed_generation == mounted_generation;
}

int pk_airband_home_recent_index(int x, int y, size_t count)
{
    if (x < HOME_X || x >= HOME_X + 2 * HOME_COL_STEP ||
        y < HOME_REC_Y || y >= HOME_REC_Y + 3 * HOME_REC_STEP) return -1;
    x -= HOME_X;
    y -= HOME_REC_Y;
    if (x % HOME_COL_STEP >= HOME_CARD_W || y % HOME_REC_STEP >= HOME_CARD_H)
        return -1;
    int index = (y / HOME_REC_STEP) * 2 + x / HOME_COL_STEP;
    return (size_t)index < count ? index : -1;
}

bool pk_airband_page_owns_press(int x, int y, bool fab_visible,
                               int fab_x, int fab_y, int fab_w, int fab_h)
{
    if (x < 0 || x >= 800 || y < 0 || y >= 480) return false;
    if (fab_visible && fab_w > 0 && fab_h > 0 &&
        x >= fab_x && x < fab_x + fab_w &&
        y >= fab_y && y < fab_y + fab_h) return false;
    return true;
}

int pk_airband_page_station_row_right(void)
{
    return 784;
}

bool pk_airband_volume_popup_visible(bool active, uint32_t now,
                                     uint32_t started, uint32_t duration)
{
    return active && (uint32_t)(now - started) < duration;
}

pk_airband_record_visual_t pk_airband_record_visual_resolve(
    bool stopping, bool error, bool sd_missing, bool interrupted,
    bool active, bool enabled)
{
    (void)interrupted; /* GAP remains in diagnostics, not user controls. */
    if (stopping)
        return (pk_airband_record_visual_t){PK_AIRBAND_REC_VIS_WRITING,
                                             false, false};
    if (error)
        return (pk_airband_record_visual_t){PK_AIRBAND_REC_VIS_ERROR,
                                             false, true};
    if (sd_missing)
        return (pk_airband_record_visual_t){PK_AIRBAND_REC_VIS_SD_MISSING,
                                             false, true};
    if (active)
        return (pk_airband_record_visual_t){PK_AIRBAND_REC_VIS_ACTIVE,
                                             true, false};
    if (enabled)
        return (pk_airband_record_visual_t){PK_AIRBAND_REC_VIS_ARMED,
                                             true, false};
    return (pk_airband_record_visual_t){PK_AIRBAND_REC_VIS_IDLE,
                                         false, false};
}

int pk_airband_record_content_start(int label_width)
{
    const int content_width = PAGE_CONTROL_ICON_W +
                              PAGE_CONTROL_LABEL_GAP + label_width;
    return PAGE_RECORD_X0 +
           (PAGE_RECORD_X1 - PAGE_RECORD_X0 - content_width) / 2;
}

pk_airband_button_color_role_t pk_airband_mute_button_color_role(bool muted)
{
    return muted ? PK_AIRBAND_BUTTON_COLOR_ORANGE
                 : PK_AIRBAND_BUTTON_COLOR_BLUE;
}

pk_airband_control_icon_role_t pk_airband_control_icon_role(
    pk_airband_page_action_kind_t action, bool muted)
{
    switch (action) {
    case PK_AIRBAND_PAGE_ACT_VOLUME_DOWN:
        return PK_AIRBAND_CONTROL_ICON_VOLUME_DOWN;
    case PK_AIRBAND_PAGE_ACT_MUTE:
        return muted ? PK_AIRBAND_CONTROL_ICON_VOLUME_OFF
                     : PK_AIRBAND_CONTROL_ICON_BRAND_AWARENESS;
    case PK_AIRBAND_PAGE_ACT_VOLUME_UP:
        return PK_AIRBAND_CONTROL_ICON_VOLUME_UP;
    default:
        return PK_AIRBAND_CONTROL_ICON_NONE;
    }
}

pk_icon_id_t pk_airband_control_icon_id(pk_airband_control_icon_role_t role)
{
    switch (role) {
    case PK_AIRBAND_CONTROL_ICON_VOLUME_DOWN:
        return PK_ICON_VOLUME_DOWN;
    case PK_AIRBAND_CONTROL_ICON_BRAND_AWARENESS:
        return PK_ICON_BRAND_AWARENESS;
    case PK_AIRBAND_CONTROL_ICON_VOLUME_OFF:
        return PK_ICON_VOLUME_OFF;
    case PK_AIRBAND_CONTROL_ICON_VOLUME_UP:
        return PK_ICON_VOLUME_UP;
    case PK_AIRBAND_CONTROL_ICON_NONE:
    default:
        return PK_ICON_VOLUME_OFF;
    }
}

pk_airband_page_action_t pk_airband_page_action_at(int x, int y,
                                                   size_t station_count)
{
    return pk_airband_page_action_scrolled(x, y, station_count, 0);
}

pk_airband_page_action_t pk_airband_page_action_scrolled(int x, int y,
                                                        size_t station_count, int offset)
{
    pk_airband_page_action_t action = {PK_AIRBAND_PAGE_ACT_NONE, -1};
    if (x < 0 || x >= 800 || y < 0 || y >= 480) return action;
    if (x >= PAGE_MANUAL_X0 && x < PAGE_MANUAL_X1 &&
        y >= PAGE_MANUAL_Y0 && y < PAGE_MANUAL_Y1) {
        action.kind = PK_AIRBAND_PAGE_ACT_MANUAL_FREQUENCY;
        return action;
    }
    if (y >= PAGE_LIST_TOP && y < PAGE_LIST_TOP + PAGE_VISIBLE_ROWS * PAGE_ROW_H) {
        const int row = (y - PAGE_LIST_TOP + pk_airband_scroll_clamp(offset, station_count)) / PAGE_ROW_H;
        if (row >= 0 && (size_t)row < station_count) {
            action.kind = PK_AIRBAND_PAGE_ACT_TUNE;
            action.station_index = row;
        }
        return action;
    }
    if (y < PAGE_CONTROL_Y0 || y >= PAGE_CONTROL_Y1) return action;
    if (x >= PAGE_PAIR_X0 && x < PAGE_PAIR_X1)
        action.kind = PK_AIRBAND_PAGE_ACT_AUTHORIZE_PHONE;
    else if (x >= PAGE_MUTE_X0 && x < PAGE_MUTE_X1)
        action.kind = PK_AIRBAND_PAGE_ACT_MUTE;
    else if (x >= PAGE_RECORD_X0 && x < PAGE_RECORD_X1)
        action.kind = PK_AIRBAND_PAGE_ACT_RECORD;
    else if (x >= PAGE_VOLUME_DOWN_X0 && x < PAGE_VOLUME_DOWN_X1)
        action.kind = PK_AIRBAND_PAGE_ACT_VOLUME_DOWN;
    else if (x >= PAGE_VOLUME_UP_X0 && x < PAGE_VOLUME_UP_X1)
        action.kind = PK_AIRBAND_PAGE_ACT_VOLUME_UP;
    return action;
}

void pk_airband_page_gesture_press(pk_airband_page_gesture_t *g, int x, int y, int offset)
{
    *g = (pk_airband_page_gesture_t){.x=x, .y=y, .initial_offset=offset, .active=true};
}

int pk_airband_page_gesture_drag(pk_airband_page_gesture_t *g, int x, int y,
                                 size_t count, int offset)
{
    if (!g->active) return offset;
    const int dx=x-g->x, dy=y-g->y;
    if (dx > 12 || dx < -12 || dy > 12 || dy < -12) g->moved=true;
    if (g->moved && g->y >= PAGE_LIST_TOP &&
        g->y < PAGE_LIST_TOP+PAGE_VISIBLE_ROWS*PAGE_ROW_H) {
        int next=pk_airband_scroll_drag(g->initial_offset,dy,count);
        return (next/PAGE_ROW_H)*PAGE_ROW_H;
    }
    return offset;
}

pk_airband_page_action_t pk_airband_page_gesture_release(pk_airband_page_gesture_t *g,
                                                       size_t count, int offset)
{
    pk_airband_page_action_t a = {PK_AIRBAND_PAGE_ACT_NONE,-1};
    if (g->active && !g->moved) a=pk_airband_page_action_scrolled(g->x,g->y,count,offset);
    g->active=false;
    return a;
}

void pk_airband_page_gesture_cancel_for_list_publish(
    pk_airband_page_gesture_t *gesture)
{
    if (gesture != NULL && gesture->active &&
        gesture->y >= PAGE_LIST_TOP &&
        gesture->y < PAGE_LIST_TOP + PAGE_VISIBLE_ROWS * PAGE_ROW_H) {
        gesture->active = false;
    }
}

pk_airband_page_action_kind_t pk_airband_volume_feedback_action(
    const pk_airband_page_gesture_t *gesture,
    pk_airband_page_action_kind_t latched_action, bool latched_active,
    uint32_t now, uint32_t latched_started, uint32_t duration)
{
    if (gesture != NULL && gesture->active) {
        if (gesture->moved) return PK_AIRBAND_PAGE_ACT_NONE;
        const pk_airband_page_action_kind_t pressed =
            pk_airband_page_action_scrolled(gesture->x, gesture->y, 0, 0).kind;
        return pressed == PK_AIRBAND_PAGE_ACT_VOLUME_DOWN ||
                       pressed == PK_AIRBAND_PAGE_ACT_VOLUME_UP
                   ? pressed
                   : PK_AIRBAND_PAGE_ACT_NONE;
    }
    if (!pk_airband_volume_popup_visible(latched_active, now,
                                         latched_started, duration))
        return PK_AIRBAND_PAGE_ACT_NONE;
    return latched_action == PK_AIRBAND_PAGE_ACT_VOLUME_DOWN ||
                   latched_action == PK_AIRBAND_PAGE_ACT_VOLUME_UP
               ? latched_action
               : PK_AIRBAND_PAGE_ACT_NONE;
}

void pk_airband_volume_feedback_cancel_latch(
    pk_airband_page_action_kind_t *latched_action, bool *latched_active)
{
    if (latched_action != NULL) *latched_action = PK_AIRBAND_PAGE_ACT_NONE;
    if (latched_active != NULL) *latched_active = false;
}

#ifndef PK_AIRBAND_PAGE_HOST_TEST
#include <stdatomic.h>
#define PK_AIRBAND_DOC22_UI 1

#ifndef PK_SIM_BUILD
#include "esp_attr.h"
#include "esp_log.h"
#else
#ifndef EXT_RAM_BSS_ATTR
#define EXT_RAM_BSS_ATTR
#endif
#define ESP_LOGI(tag, format, ...) fprintf(stderr, "%s: " format "\n", tag, ##__VA_ARGS__)
#define ESP_LOGW ESP_LOGI
#define ESP_LOGE ESP_LOGI
#define xTaskGetTickCount() ((uint32_t)(esp_timer_get_time()/1000))
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#include "airband.h"
#include "airband_scan.h"
#ifndef PK_SIM_BUILD
#include "esp_heap_caps.h"
#endif
#include "apt_detail_page.h"
#include "display.h"
#include "gps.h"
#include "i18n.h"
#include "keyboard_page.h"
#include "pfd_aa_font.h"
#include "pfd_aa_text.h"
#include "pfd_draw.h"
#include "pfd_layout.h"
#include "pk_aero_db.h"
#include "pk_win.h"
#include "pk_ui_nav.h"
#ifndef PK_SIM_BUILD
#include "pk_shell.h"
#endif
#include "ui_state.h"
#include "pfd_statusbar.h"
#include "airband_record.h"
#include "airband_recordings_page.h"
#include "airband_playback.h"
#include "airband_speaker.h"
#include "sdkconfig.h"
#include "ble_gatt.h"
#include "aircraft_state.h"
#include "esp_timer.h"

_Static_assert(PK_ICON_W == PAGE_CONTROL_ICON_W,
               "record layout icon width must match generated icon font");

static const char *TAG = "airband_page";
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static pk_airband_page_list_t s_page_list;
static int s_scroll;
static atomic_bool s_loader_running;
static atomic_uint_fast32_t s_last_loader_tick;
static pk_airband_page_gesture_t s_gesture;
#ifdef PK_AIRBAND_DOC22_UI
static pk_airband_recording_id_t s_home_press_id;
static bool s_home_press_recording;
static bool s_home_audio_press;
static uint32_t s_home_press_generation;
static uint32_t s_recent_generation;
static bool s_home_scrubbing;
static int s_home_scrub_x;
static EXT_RAM_BSS_ATTR pk_airband_recording_entry_t s_recent[HOME_REC_COUNT];
static size_t s_recent_count;
static pk_airband_recording_store_token_t s_recent_token;
static bool s_recent_token_valid;
static pk_tr_id_t s_recent_status = PK_TR_RECORDINGS_SCANNING;
static StaticSemaphore_t s_home_audio_lock_storage;
static SemaphoreHandle_t s_home_audio_lock;
static uint32_t s_home_request;
static uint32_t s_home_named_channel;
static bool s_home_may_listen;
static bool s_home_volume_playback;
static pk_airband_page_action_kind_t s_home_volume_pressed;
static bool s_home_tune_error;
static char s_home_pending_name[48];
static char s_home_confirmed_name[48];
static bool s_home_keypad_open;
static atomic_bool s_waterfall_open;
static pk_airband_frequency_input_t s_home_draft;
#endif
static bool s_volume_popup_active;
static uint32_t s_volume_popup_started;
static uint8_t s_volume_popup_value;
static bool s_volume_feedback_active;
static uint32_t s_volume_feedback_started;
static pk_airband_page_action_kind_t s_volume_feedback_action;

static uint16_t col_bg(void)    { return pk_rgb565(10, 15, 28); }
static uint16_t col_panel(void) { return pk_rgb565(28, 39, 64); }
static uint16_t col_text(void)  { return pk_rgb565(226, 236, 248); }
static uint16_t col_sub(void)   { return pk_rgb565(147, 168, 196); }
static uint16_t col_blue(void)  { return pk_rgb565(46, 109, 240); }
static uint16_t col_green(void) { return pk_rgb565(47, 178, 98); }
static uint16_t col_amber(void) { return pk_rgb565(255, 180, 64); }
static uint16_t col_red(void)   { return pk_rgb565(220, 40, 40); }

#ifdef PK_AIRBAND_DOC22_UI
static bool s_nearby_services = true;
static uint32_t s_nearby_expanded_airport = HOME_NEARBY_AUTO_AIRPORT;
static uint32_t s_nearby_expanded_service = UINT32_MAX;

static uint32_t *nearby_expansion(void)
{
    return s_nearby_services ? &s_nearby_expanded_service : &s_nearby_expanded_airport;
}
static size_t s_nearby_count;

static void nearby_recount(void)
{
    s_nearby_count = pk_airband_nearby_rows(&s_page_list.stations, s_nearby_services,
                                            *nearby_expansion(), 0, NULL, 0);
    const size_t remaining = s_nearby_count > HOME_LIST_ROWS ? s_nearby_count - HOME_LIST_ROWS : 0;
    const int max_scroll = remaining > INT_MAX / PAGE_ROW_H ? INT_MAX : (int)remaining * PAGE_ROW_H;
    if (s_scroll > max_scroll) s_scroll = max_scroll;
}
#endif

static void publish_stations(pk_airband_station_list_t *list, bool complete)
{
    portENTER_CRITICAL(&s_lock);
    pk_airband_station_list_t old = pk_airband_page_list_publish(&s_page_list,list,complete);
#ifdef PK_AIRBAND_DOC22_UI
    nearby_recount();
#else
    s_scroll = pk_airband_scroll_clamp(s_scroll, s_page_list.stations.count);
#endif
    /* Only a row tap depends on list identity. Fixed controls are unaffected. */
#ifdef PK_AIRBAND_DOC22_UI
    if (!atomic_load(&s_waterfall_open) && s_gesture.active && s_gesture.x >= HOME_LIST_X &&
        s_gesture.y >= HOME_LIST_Y && s_gesture.y < HOME_LIST_Y + HOME_LIST_ROWS * PAGE_ROW_H)
        s_gesture.moved = true;
#else
    pk_airband_page_gesture_cancel_for_list_publish(&s_gesture);
#endif
    portEXIT_CRITICAL(&s_lock);
    pk_airband_station_list_free(&old);
}

static void mark_list_failed(void)
{
    portENTER_CRITICAL(&s_lock);
    pk_airband_page_list_failed(&s_page_list);
    portEXIT_CRITICAL(&s_lock);
}

static bool append_fallbacks(pk_airband_station_list_t *list)
{
    const pk_airband_station_candidate_t guard = {121500u, UINT32_MAX, 0, "GUARD"};
    const pk_airband_station_candidate_t air = {123450u, UINT32_MAX, 0, "AIR-AIR"};
    return pk_airband_station_list_append(list, &guard) &&
           pk_airband_station_list_append(list, &air);
}

static void load_fallbacks(void)
{
    pk_airband_station_list_t list = {0};
    if (append_fallbacks(&list)) publish_stations(&list,false);
    else {
        mark_list_failed();
        ESP_LOGE(TAG, "cannot allocate preset stations; previous list retained");
    }
    pk_airband_station_list_free(&list);
}

static bool append_nearby_candidates(
    const pk_aero_near_t *nearby, size_t nearby_count,
    pk_airband_station_list_t *list)
{
    for (size_t i = 0; i < nearby_count; ++i) {
        pk_aero_airport_t airport;
        uint32_t first = 0, count = 0;
        if (!pk_aero_db_airport_get(nearby[i].idx, &airport) ||
            !pk_aero_db_airport_freqs(nearby[i].idx, &first, &count)) {
            return false;
        }
        char icao[sizeof(airport.icao)];
        memcpy(icao, airport.icao, sizeof(icao));
        for (uint32_t j = 0; j < count; ++j) {
            pk_aero_freq_t freq;
            char callsign[PK_AIRBAND_STATION_LABEL_MAX];
            if (!pk_aero_db_freq_get_copy(first + j, &freq, callsign, sizeof(callsign))) return false;
            const pk_airband_station_candidate_t row = {
                .freq_khz = freq.freq_khz,
                .airport_idx = nearby[i].idx,
                .service = freq.service,
                .label = freq.callsign && freq.callsign[0] ? freq.callsign : icao,
            };
            size_t before = list->count;
            if (!pk_airband_station_list_append(list, &row)) return false;
            if (list->count != before) {
                pk_airband_station_t *added = &list->rows[before];
                added->dist_nm = nearby[i].dist_nm;
                snprintf(added->icao, sizeof(added->icao), "%s", icao);
            } else {
                for (size_t k = 0; k < list->count; ++k) {
                    pk_airband_station_t *prior = &list->rows[k];
                    if (prior->channel_khz != row.freq_khz) continue;
                    if (prior->airport_idx != row.airport_idx || prior->service != row.service ||
                        strcmp(prior->label, row.label) != 0) prior->ambiguous = true;
                    break;
                }
            }
        }
    }
    return true;
}

static void load_nearby_task(void *arg)
{
    (void)arg;
    pk_airband_station_list_t list = {0};
    pk_gps_state_t gps = {0};
    pk_aero_near_t *nearby = NULL;
    size_t nearby_count = 0;
    const uint32_t generation = pk_aero_db_generation();
    const bool ready = pk_gps_get(&gps) && gps.have_fix &&
        pk_aero_db_airports_with_freqs_nearby_all(gps.lat, gps.lon, &nearby, &nearby_count);
    bool ok = ready && append_nearby_candidates(nearby, nearby_count, &list);
    ok = ok && append_fallbacks(&list) && generation == pk_aero_db_generation();
    if (ok) {
        const size_t station_count=list.count;
        publish_stations(&list,true);
        ESP_LOGI(TAG, "complete station list: airports=%u stations=%u",
                 (unsigned)nearby_count, (unsigned)station_count);
    } else if (gps.have_fix && pk_aero_db_state() == PK_AERO_DB_READY) {
        mark_list_failed();
        ESP_LOGE(TAG, "station load failed (allocation/read/database changed); previous list retained");
    }
    free(nearby);
    pk_airband_station_list_free(&list);
    atomic_store(&s_loader_running, false);
#ifndef PK_SIM_BUILD
    vTaskDelete(NULL);
#endif
}

static void start_nearby_loader(void)
{
    bool expected = false;
    if (!atomic_compare_exchange_strong(&s_loader_running, &expected, true))
        return;
    atomic_store(&s_last_loader_tick, (uint32_t)xTaskGetTickCount());
#ifdef PK_SIM_BUILD
    load_nearby_task(NULL);
#else
    if (xTaskCreate(load_nearby_task, "airband_stations", 4096, NULL, 2, NULL) !=
        pdPASS) {
        portENTER_CRITICAL(&s_lock);
        pk_airband_page_list_task_created(&s_page_list,false);
        portEXIT_CRITICAL(&s_lock);
        atomic_store(&s_loader_running, false);
        ESP_LOGE(TAG, "cannot start station loader");
    }
#endif
}

void pk_airband_page_init(void)
{
#ifdef PK_AIRBAND_DOC22_UI
    s_home_audio_lock = xSemaphoreCreateMutexStatic(&s_home_audio_lock_storage);
#endif
    load_fallbacks();
    atomic_store(&s_loader_running, false);
    atomic_store(&s_last_loader_tick, 0u);
    s_volume_popup_active = false;
    s_volume_popup_started = 0;
    s_volume_popup_value = 0;
    s_volume_feedback_active = false;
    s_volume_feedback_started = 0;
    s_volume_feedback_action = PK_AIRBAND_PAGE_ACT_NONE;
}

void pk_airband_page_open(void)
{
    s_volume_popup_active = false;
    s_volume_feedback_active = false;
    s_volume_feedback_action = PK_AIRBAND_PAGE_ACT_NONE;
    portENTER_CRITICAL(&s_lock);
    const bool need_presets=pk_airband_page_list_open(&s_page_list);
    portEXIT_CRITICAL(&s_lock);
    if (need_presets) load_fallbacks();
    start_nearby_loader();
}

static void draw_button_at(uint16_t *fb, int x0, int y0, int x1, int y1,
                           const char *label, bool active)
{
    pk_pfd_fill_round_rect(fb, x0, y0, x1, y1, 10,
                           active ? col_blue() : col_panel());
    const int w = pk_aa_text_width(label, PK_AA_S);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
               x0 + (x1 - x0 - w) / 2,
               y0 + (y1 - y0 - PK_AA_S_H) / 2,
               label, col_text(), PK_AA_S);
}

static const uint8_t *control_icon(pk_icon_id_t id)
{
    return pk_icon_bitmap + (size_t)id * ((PK_ICON_W * PK_ICON_H) / 2);
}

static void fill_circle(uint16_t *fb, int cx, int cy, int radius, uint16_t color)
{
    for (int dy = -radius; dy <= radius; ++dy) {
        int half = radius;
        while (half * half + dy * dy > radius * radius) --half;
        pk_pfd_fill_rect(fb, cx - half, cy + dy,
                        cx + half + 1, cy + dy + 1, color);
    }
}

static void draw_control_icon(uint16_t *fb, int x, int y,
                              pk_icon_id_t icon, uint16_t color)
{
    pk_aa_blit_4bpp(fb, PK_DISPLAY_W, PK_DISPLAY_H, x, y,
                    control_icon(icon), PK_ICON_W, PK_ICON_H, color);
}

static void draw_icon_label_button(uint16_t *fb, int x0, int x1,
                                   pk_icon_id_t icon, const char *label,
                                   bool active)
{
    const int y0 = PAGE_CONTROL_TOP + 10;
    pk_pfd_fill_round_rect(fb, x0, y0, x1, 470, 10,
                           active ? col_blue() : col_panel());
    const int gap = 8;
    const int label_w = pk_aa_text_width(label, PK_AA_S);
    const int content_w = PK_ICON_W + gap + label_w;
    const int icon_x = x0 + (x1 - x0 - content_w) / 2;
    draw_control_icon(fb, icon_x, y0 + (52 - PK_ICON_H) / 2,
                      icon, col_text());
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
               icon_x + PK_ICON_W + gap,
               y0 + (52 - PK_AA_S_H) / 2,
               label, col_text(), PK_AA_S);
}

static void draw_mute_button(uint16_t *fb, bool muted)
{
    const int x0 = PAGE_MUTE_X0, x1 = PAGE_MUTE_X1;
    const pk_airband_button_color_role_t color_role =
        pk_airband_mute_button_color_role(muted);
    pk_pfd_fill_round_rect(fb, x0, PAGE_CONTROL_TOP + 10, x1, 470, 10,
                           color_role == PK_AIRBAND_BUTTON_COLOR_BLUE
                               ? col_blue() : col_amber());
    draw_control_icon(fb, (x0 + x1 - PK_ICON_W) / 2,
                      PAGE_CONTROL_TOP + 10 + (52 - PK_ICON_H) / 2,
                      pk_airband_control_icon_id(pk_airband_control_icon_role(
                          PK_AIRBAND_PAGE_ACT_MUTE, muted)),
                      col_text());
}

static pk_tr_id_t record_status_id(pk_airband_record_visual_label_t label)
{
    switch (label) {
    case PK_AIRBAND_REC_VIS_WRITING: return PK_TR_AIRBAND_REC_WRITING;
    case PK_AIRBAND_REC_VIS_ERROR: return PK_TR_AIRBAND_REC_ERROR;
    case PK_AIRBAND_REC_VIS_SD_MISSING: return PK_TR_AIRBAND_REC_SD_MISSING;
    case PK_AIRBAND_REC_VIS_DROPPED: return PK_TR_AIRBAND_REC_DROPPED;
    case PK_AIRBAND_REC_VIS_ACTIVE: return PK_TR_AIRBAND_REC_ACTIVE;
    case PK_AIRBAND_REC_VIS_ARMED: return PK_TR_AIRBAND_REC_ARMED;
    case PK_AIRBAND_REC_VIS_IDLE:
    default: return PK_TR_AIRBAND_REC_IDLE;
    }
}

static void draw_record_button(uint16_t *fb,
                               const pk_airband_record_status_t *rec)
{
    const pk_airband_record_visual_t visual =
        pk_airband_record_visual_resolve(rec->stopping, rec->error,
                                         rec->sd_missing, rec->interrupted,
                                         rec->active, rec->enabled);
    const uint16_t bg = visual.red ? col_red()
                                   : visual.warning ? col_amber() : col_panel();
    pk_pfd_fill_round_rect(fb, PAGE_RECORD_X0, PAGE_CONTROL_TOP + 10,
                           PAGE_RECORD_X1, 470, 10, bg);
    const char *label = pk_i18n_text(record_status_id(visual.label));
    const int label_w = pk_aa_text_width(label, PK_AA_XS);
    const int icon_x = pk_airband_record_content_start(label_w);
    draw_control_icon(fb, icon_x,
                      PAGE_CONTROL_TOP + 10 + (52 - PK_ICON_H) / 2,
                      rec->enabled ? PK_ICON_PAUSE : PK_ICON_REC,
                      rec->enabled ? col_text() : col_red());
    if (visual.red && visual.warning)
        fill_circle(fb, PAGE_RECORD_X1 - 10, PAGE_CONTROL_TOP + 20,
                    4, col_amber());
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
               icon_x + PK_ICON_W + PAGE_CONTROL_LABEL_GAP,
               PAGE_CONTROL_TOP + 10 + (52 - PK_AA_XS_H) / 2,
               label, col_text(), PK_AA_XS);
}

static void draw_icon_button(uint16_t *fb, int x0, int x1,
                             pk_icon_id_t icon, bool active)
{
    pk_pfd_fill_round_rect(fb, x0, PAGE_CONTROL_TOP + 10, x1, 470, 10,
                           active ? col_blue() : col_panel());
    draw_control_icon(fb, (x0 + x1 - PK_ICON_W) / 2,
                      PAGE_CONTROL_TOP + 10 + (52 - PK_ICON_H) / 2,
                      icon, col_text());
}

static void draw_volume_popup(uint16_t *fb, uint8_t volume)
{
    char label[32];
    (void)snprintf(label, sizeof(label),
                   pk_i18n_text(PK_TR_AIRBAND_VOLUME_FORMAT),
                   (unsigned)volume);
    const int w = pk_aa_text_width(label, PK_AA_L) + 56;
    const int x0 = (PK_DISPLAY_W - w) / 2;
    pk_pfd_fill_round_rect(fb, x0, 190, x0 + w, 262, 14,
                           pk_rgb565(18, 26, 44));
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
               x0 + (w - pk_aa_text_width(label, PK_AA_L)) / 2,
               190 + (72 - PK_AA_L_H) / 2,
               label, col_text(), PK_AA_L);
}

#ifdef PK_AIRBAND_DOC22_UI
static void home_request_channel(uint32_t channel, const pk_airband_station_t *station)
{
    xSemaphoreTake(s_home_audio_lock, portMAX_DELAY);
    s_home_request = pk_airband_request_local_channel(channel);
    s_home_may_listen = s_home_request != 0;
    s_home_tune_error = !s_home_request;
    s_home_pending_name[0] = '\0';
    if (station) {
        if (station->airport_idx == UINT32_MAX) {
            const pk_tr_id_t id = channel == 121500u
                ? PK_TR_AIRBAND_PRESET_GUARD : PK_TR_AIRBAND_PRESET_AIR_AIR;
            snprintf(s_home_pending_name, sizeof(s_home_pending_name), "%s", pk_i18n_text(id));
        } else {
            snprintf(s_home_pending_name, sizeof(s_home_pending_name), "%s %s",
                     station->label, pk_apt_service_tag(station->service));
        }
    }
    xSemaphoreGive(s_home_audio_lock);
}

static void home_finish_audio_press(bool regular_audio_intent)
{
    xSemaphoreTake(s_home_audio_lock, portMAX_DELAY);
    if (regular_audio_intent) s_home_may_listen = false;
    s_home_audio_press = false;
    xSemaphoreGive(s_home_audio_lock);
}

static bool home_recording_press_has_media(void)
{
    const pk_airband_recording_store_token_t token = pk_airband_recording_store_token();
    return pk_airband_home_recording_media_matches(s_home_press_generation,
                                                    token.mount_generation,
                                                    token.mounted);
}
#endif

static void manual_frequency_commit(const char *text)
{
    uint32_t channel_khz = 0;
    uint32_t hz = 0;
    if (!pk_airband_channel_text_parse(text, &channel_khz, &hz)) {
        pk_ui_toast_show(PK_TR_AIRBAND_FREQ_INVALID, true);
        return;
    }
#ifdef PK_AIRBAND_DOC22_UI
    pk_airband_station_t match;
    bool unique = false;
    portENTER_CRITICAL(&s_lock);
    for (size_t i = 0; i < s_page_list.stations.count; ++i) {
        const pk_airband_station_t *row = &s_page_list.stations.rows[i];
        if (row->channel_khz != channel_khz) continue;
        if (unique) {
            unique = false;
            break;
        }
        if (row->ambiguous) break;
        match = *row;
        unique = true;
    }
    portEXIT_CRITICAL(&s_lock);
    home_request_channel(channel_khz, unique ? &match : NULL);
#else
    if (!pk_airband_set_channel(channel_khz)) {
        pk_ui_toast_show(PK_TR_AIRBAND_FREQ_INVALID, true);
        return;
    }
    ESP_LOGI(TAG, "manual frequency: %s MHz -> %lu Hz tuned", text,
             (unsigned long)hz);
#endif
}

static void open_manual_frequency(uint32_t current_channel_khz,
                                  uint32_t current_hz)
{
    static char initial[12];
    if (current_channel_khz != 0) {
        (void)snprintf(initial, sizeof(initial), "%lu.%03lu",
                       (unsigned long)(current_channel_khz / 1000u),
                       (unsigned long)(current_channel_khz % 1000u));
    } else {
        (void)snprintf(initial, sizeof(initial), "%lu.%03lu",
                       (unsigned long)(current_hz / 1000000u),
                       (unsigned long)((current_hz % 1000000u) / 1000u));
    }
#ifdef PK_AIRBAND_DOC22_UI
    portENTER_CRITICAL(&s_lock);
    pk_airband_frequency_input_init(&s_home_draft,
                                     current_channel_khz || current_hz ? initial : NULL);
    s_home_keypad_open = true;
    portEXIT_CRITICAL(&s_lock);
#else
    pk_keyboard_page_open_numeric(pk_i18n_text(PK_TR_AIRBAND_FREQ_INPUT),
                                  initial, 7, manual_frequency_commit, NULL);
#endif
}

#ifdef PK_AIRBAND_DOC22_UI
static void home_recent_refresh(void)
{
    pk_airband_recording_store_token_t token = pk_airband_recording_store_token();
    if (s_recent_token_valid && token.revision == s_recent_token.revision &&
        token.mount_generation == s_recent_token.mount_generation &&
        token.mounted == s_recent_token.mounted) return;
    s_recent_token_valid = true;
    s_recent_token = token;
    portENTER_CRITICAL(&s_lock);
    s_recent_count = 0;
    portEXIT_CRITICAL(&s_lock);
    s_recent_status = PK_TR_RECORDINGS_SD_MISSING;
    if (!token.mounted) return;
    pk_airband_recording_snapshot_t snapshot = {0};
    const pk_airband_recording_snapshot_result_t result =
        pk_airband_recording_store_snapshot_acquire_ex(&snapshot);
    if (result != PK_AIRBAND_RECORDING_SNAPSHOT_OK) {
        s_recent_status = result == PK_AIRBAND_RECORDING_SNAPSHOT_OOM
            ? PK_TR_RECORDINGS_MEMORY_ERROR : PK_TR_RECORDINGS_CATALOG_UNAVAILABLE;
        return;
    }
    const size_t count = snapshot.count < HOME_REC_COUNT ? snapshot.count : HOME_REC_COUNT;
    portENTER_CRITICAL(&s_lock);
    if (count) memcpy(s_recent, snapshot.entries, count * sizeof(*s_recent));
    s_recent_generation = token.mount_generation;
    s_recent_count = count;
    portEXIT_CRITICAL(&s_lock);
    switch (snapshot.catalog_state) {
    case PK_AIRBAND_RECORDING_CATALOG_READY:
        s_recent_status = PK_TR_RECORDINGS_EMPTY;
        break;
    case PK_AIRBAND_RECORDING_CATALOG_SD_UNAVAILABLE:
        s_recent_status = PK_TR_RECORDINGS_SD_MISSING;
        break;
    case PK_AIRBAND_RECORDING_CATALOG_SCAN_ERROR:
        s_recent_status = PK_TR_RECORDINGS_SCAN_ERROR;
        break;
    case PK_AIRBAND_RECORDING_CATALOG_OOM:
        s_recent_status = PK_TR_RECORDINGS_MEMORY_ERROR;
        break;
    case PK_AIRBAND_RECORDING_CATALOG_START_FAILED:
        s_recent_status = PK_TR_RECORDINGS_CATALOG_UNAVAILABLE;
        break;
    default:
        s_recent_status = PK_TR_RECORDINGS_SCANNING;
        break;
    }
    pk_airband_recording_snapshot_release(&snapshot);
}

static bool ui_v2_day(void)
{
#ifndef PK_SIM_BUILD
    return pk_shell_is_day_theme();
#else
    return false;
#endif
}

/* Unified UI v2 Garmin Avionics Night/Day palette (matches pk_shell.c) */
static uint16_t home_bg(void)       { return ui_v2_day() ? pk_rgb565(0xE7, 0xED, 0xF4) : pk_rgb565(0x0C, 0x11, 0x18); }
static uint16_t home_paper(void)    { return ui_v2_day() ? pk_rgb565(0xFF, 0xFF, 0xFF) : pk_rgb565(0x15, 0x1D, 0x28); }
static uint16_t home_dial(void)     { return ui_v2_day() ? pk_rgb565(0xFF, 0xFF, 0xFF) : pk_rgb565(0x15, 0x1D, 0x28); }
static uint16_t home_inset(void)    { return ui_v2_day() ? pk_rgb565(0xEE, 0xF3, 0xF8) : pk_rgb565(0x1C, 0x27, 0x36); }
static uint16_t home_deep(void)     { return ui_v2_day() ? pk_rgb565(0xE2, 0xEA, 0xF2) : pk_rgb565(0x0E, 0x15, 0x20); }
static uint16_t home_line(void)     { return ui_v2_day() ? pk_rgb565(0xB8, 0xC6, 0xD8) : pk_rgb565(0x2C, 0x3C, 0x52); }
static uint16_t home_ink(void)      { return ui_v2_day() ? pk_rgb565(0x0F, 0x17, 0x2A) : pk_rgb565(0xF0, 0xF4, 0xF8); }
static uint16_t home_sub(void)      { return ui_v2_day() ? pk_rgb565(0x47, 0x55, 0x69) : pk_rgb565(0x8F, 0xA3, 0xBC); }
static uint16_t home_teal(void)     { return ui_v2_day() ? pk_rgb565(0x02, 0x84, 0xC7) : pk_rgb565(0x38, 0xBD, 0xF8); }
static uint16_t home_mist(void)     { return ui_v2_day() ? pk_rgb565(0xDB, 0xEE, 0xFB) : pk_rgb565(0x13, 0x2F, 0x45); }
static uint16_t home_green(void)    { return ui_v2_day() ? pk_rgb565(0x16, 0xA3, 0x4A) : pk_rgb565(0x22, 0xC5, 0x5E); }
static uint16_t home_green_bg(void) { return ui_v2_day() ? pk_rgb565(0xDC, 0xFC, 0xE7) : pk_rgb565(0x11, 0x33, 0x24); }
static uint16_t home_red(void)      { return ui_v2_day() ? pk_rgb565(0xDC, 0x26, 0x26) : pk_rgb565(0xEF, 0x44, 0x44); }
static uint16_t home_red_bg(void)   { return ui_v2_day() ? pk_rgb565(0xFC, 0xE1, 0xE1) : pk_rgb565(0x3A, 0x18, 0x1D); }
static uint16_t home_amber(void)    { return ui_v2_day() ? pk_rgb565(0xD9, 0x77, 0x06) : pk_rgb565(0xF5, 0x9E, 0x0B); }

static void home_panel(uint16_t *fb, int x, int y, int right, int bottom, int radius,
                       uint16_t border, uint16_t inside)
{
    pk_pfd_fill_round_rect(fb, x, y, right, bottom, radius, inside);
    pk_gfx_draw_round_rect_border(fb, x, y, right, bottom, radius, 1, border);
}

static void home_button(uint16_t *fb, int x, int y, int right, int bottom,
                        const char *label, bool active)
{
    home_panel(fb, x, y, right, bottom, 8,
               active ? home_teal() : home_line(), active ? home_mist() : home_inset());
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
               x + (right - x - pk_aa_text_width(label, PK_AA_XS)) / 2,
               y + (bottom - y - PK_AA_XS_H) / 2, label,
               active ? home_teal() : home_ink(), PK_AA_XS);
}

static const char *volume_playback_label(void)
{
    const bool zh = pk_i18n_get_lang() == PK_LANG_ZH;
    return zh ? "回放" : "Playback";
}

pk_airband_volume_control_t pk_airband_volume_control_get(bool playback)
{
    pk_airband_speaker_status_t speaker = {0};
    const bool online = pk_airband_speaker_get(&speaker) && speaker.online;
    const int text_width = playback ? pk_aa_text_width(volume_playback_label(), PK_AA_XS) + 2 : SOUND_READ;
    const uint8_t read_width = text_width > SOUND_READ ? (uint8_t)text_width : SOUND_READ;
    if (playback)
        return (pk_airband_volume_control_t){online, speaker.playback_muted, speaker.playback_volume, read_width};
    pk_airband_control_status_t ctl = {0};
    const bool ready = pk_airband_control_get(&ctl);
    return (pk_airband_volume_control_t){online && ready, ctl.speaker_muted, ctl.speaker_volume, read_width};
}

bool pk_airband_volume_control_apply(bool playback, pk_airband_page_action_kind_t action)
{
    pk_airband_volume_control_t view = pk_airband_volume_control_get(playback);
    if (!view.available) return false;
    if (action == PK_AIRBAND_PAGE_ACT_MUTE) {
        if (playback) pk_airband_speaker_playback_set_muted(!view.muted);
        else pk_airband_set_speaker_muted(!view.muted);
        return true;
    }
    int value = view.volume;
    if (action == PK_AIRBAND_PAGE_ACT_VOLUME_UP && value < 100) value += 5;
    else if (action == PK_AIRBAND_PAGE_ACT_VOLUME_DOWN && value > 0) value -= 5;
    else return false;
    if (value < 0) value = 0;
    if (value > 100) value = 100;
    if (playback) pk_airband_speaker_playback_set_volume((uint8_t)value);
    else pk_airband_set_speaker_volume((uint8_t)value);
    return true;
}

void pk_airband_volume_control_draw(uint16_t *fb, int anchor, int y, bool playback,
    pk_airband_volume_control_t view, pk_airband_page_action_kind_t pressed)
{
    const int up = anchor - SOUND_ANCHOR_GAP - SOUND_BUTTON;
    const int down = up - SOUND_BUTTON - SOUND_GAP;
    const int read_width = view.read_width > SOUND_READ ? view.read_width : SOUND_READ;
    const int read = down - read_width - SOUND_GAP;
    const int mute = read - SOUND_BUTTON - SOUND_GAP;
    const int cy = y + SOUND_BUTTON / 2;
    const uint16_t fg = home_ink(), dim = home_sub();
    /* UI v2 dark/day card pill instead of old pale-green bar */
    home_panel(fb, mute - 2, y, up + SOUND_BUTTON, y + SOUND_BUTTON, 8,
               home_line(), home_paper());
    const pk_airband_page_action_kind_t actions[] = {PK_AIRBAND_PAGE_ACT_MUTE,
        PK_AIRBAND_PAGE_ACT_VOLUME_DOWN, PK_AIRBAND_PAGE_ACT_VOLUME_UP};
    const int starts[] = {mute, down, up};
    for (int i = 0; i < 3; ++i) {
        if (pressed == actions[i]) {
            pk_pfd_fill_round_rect(fb, starts[i] + 1, y + 1, starts[i] + SOUND_BUTTON - 1,
                                   y + SOUND_BUTTON - 1, 7, home_mist());
        } else if (i == 0 && view.muted) {
            pk_pfd_fill_round_rect(fb, starts[i] + 1, y + 1, starts[i] + SOUND_BUTTON - 1,
                                   y + SOUND_BUTTON - 1, 7, home_red_bg());
        }
    }
    /* Subtle dividers between controls */
    pk_pfd_fill_rect(fb, read - 1, y + 8, read, y + SOUND_BUTTON - 8, home_line());
    pk_pfd_fill_rect(fb, down - 1, y + 8, down, y + SOUND_BUTTON - 8, home_line());
    pk_pfd_fill_rect(fb, up - 1,   y + 8, up,   y + SOUND_BUTTON - 8, home_line());

    uint16_t ink = view.available ? fg : dim;
    for (int i = 1; i < 3; ++i) {
        int cx = starts[i] + SOUND_BUTTON / 2;
        uint16_t mark = (i == 1 ? view.volume > 0 : view.volume < 100) ? ink : dim;
        pk_pfd_fill_rect(fb, cx - 7, cy - 1, cx + 7, cy + 1, mark);
        if (i == 2) pk_pfd_fill_rect(fb, cx - 1, cy - 7, cx + 1, cy + 7, mark);
    }
    const int cx = mute + SOUND_BUTTON / 2;
    const uint16_t spk_col = (view.available && view.muted) ? home_red() : ink;
    pk_pfd_draw_line(fb, cx - 9, cy - 3, cx - 4, cy - 3, spk_col);
    pk_pfd_draw_line(fb, cx - 4, cy - 3, cx + 1, cy - 7, spk_col);
    pk_pfd_draw_line(fb, cx + 1, cy - 7, cx + 1, cy + 7, spk_col);
    pk_pfd_draw_line(fb, cx + 1, cy + 7, cx - 4, cy + 3, spk_col);
    pk_pfd_draw_line(fb, cx - 4, cy + 3, cx - 9, cy + 3, spk_col);
    pk_pfd_draw_line(fb, cx - 9, cy + 3, cx - 9, cy - 3, spk_col);
    if (view.muted) {
        pk_pfd_draw_line(fb, cx + 5, cy - 4, cx + 12, cy + 4, spk_col);
        pk_pfd_draw_line(fb, cx + 12, cy - 4, cx + 5, cy + 4, spk_col);
    } else if (!view.volume) {
        pk_pfd_draw_line(fb, cx + 5, cy, cx + 12, cy, spk_col);
    } else {
        pk_pfd_draw_arc_aa(fb, cx + 1, cy, 6, 45, 135, 1.5f, home_teal());
        pk_pfd_draw_arc_aa(fb, cx + 1, cy, 10, 45, 135, 1.5f, home_teal());
    }
    char level[8];
    snprintf(level, sizeof(level), "%u%%", view.volume);
    if (playback) {
        const char *label = volume_playback_label();
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                   read + (read_width - pk_aa_text_width(label, PK_AA_XS)) / 2,
                   y + 4, label, home_teal(), PK_AA_XS);
    }
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, read + (read_width - pk_aa_text_width(level, PK_AA_S)) / 2,
                 playback ? y + 20 : cy - PK_AA_S_H / 2, level, ink, PK_AA_S);
}

static void truncate_text_fit(const char *src, char *dst, size_t dst_sz,
                              pk_aa_size_t sz, int max_px);

static void draw_home_recent(uint16_t *fb, bool zh)
{
    home_recent_refresh();
    home_panel(fb, 10, HOME_RECENT_CARD_Y, 342, PK_DISPLAY_H - 1, 12, home_line(), home_paper());
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, HOME_X, HOME_RECENT_CARD_Y + 7,
               zh ? "最近录音" : "Recent recordings", home_ink(), PK_AA_XS);
    if (!s_recent_count || s_recent_status != PK_TR_RECORDINGS_EMPTY) {
        char st_fit[72];
        truncate_text_fit(pk_i18n_text(s_recent_status), st_fit, sizeof(st_fit),
                          PK_AA_XS, 308);
        const uint16_t st_col = (s_recent_status == PK_TR_RECORDINGS_SD_MISSING ||
                                 s_recent_status == PK_TR_RECORDINGS_SCAN_ERROR)
                                ? home_amber() : home_sub();
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, HOME_X,
                   s_recent_count ? 458 : HOME_REC_Y + 8,
                   st_fit, st_col, PK_AA_XS);
    }

    pk_airband_playback_status_t playback = {0};
    pk_airband_playback_get(&playback);
    for (size_t i = 0; i < s_recent_count; ++i) {
        int x = HOME_X + ((int)i % 2) * HOME_COL_STEP;
        int y = HOME_REC_Y + ((int)i / 2) * HOME_REC_STEP;
        pk_airband_recording_row_draw(fb, x, y, HOME_CARD_W, HOME_CARD_H,
                                      &s_recent[i], &playback, playback.started,
                                      i / 2 < (s_recent_count - 1) / 2);
    }
}

static void truncate_text_fit(const char *src, char *dst, size_t dst_sz,
                              pk_aa_size_t sz, int max_px)
{
    if (!dst || dst_sz == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    snprintf(dst, dst_sz, "%s", src);
    if (pk_aa_text_width(dst, sz) <= max_px) return;
    size_t len = strlen(dst);
    while (len > 1) {
        /* Back up across UTF-8 continuation bytes */
        do { len--; } while (len > 0 && (((unsigned char)dst[len] & 0xC0u) == 0x80u));
        if (len + 4 <= dst_sz) {
            memcpy(dst + len, "...", 4);
            if (pk_aa_text_width(dst, sz) <= max_px) return;
        }
        dst[len] = '\0';
    }
}

static void draw_home_nearby(uint16_t *fb, uint32_t confirmed, bool failed,
                             bool complete, bool zh)
{
    pk_gps_state_t gps = {0};
    const bool have_fix = pk_gps_get(&gps) && gps.have_fix;
    const pk_aero_db_state_t db = pk_aero_db_state();
    const char *status = !have_fix ? pk_i18n_text(PK_TR_GNSS_WAITING)
                         : failed || db == PK_AERO_DB_ERROR || db == PK_AERO_DB_ABSENT
                           ? pk_i18n_text(PK_TR_AIRBAND_LIST_ERROR)
                         : !complete ? pk_i18n_text(PK_TR_SEARCH_BUSY) : NULL;
    pk_airband_nearby_row_t view[HOME_LIST_ROWS] = {0};
    pk_airband_station_t rows[HOME_LIST_ROWS];
    portENTER_CRITICAL(&s_lock);
    pk_airband_nearby_rows(&s_page_list.stations, s_nearby_services, *nearby_expansion(),
                          (size_t)s_scroll / PAGE_ROW_H, view, HOME_LIST_ROWS);
    for (size_t i = 0; i < HOME_LIST_ROWS && view[i].valid; ++i)
        rows[i] = s_page_list.stations.rows[view[i].index];
    bool have_nearby = s_page_list.stations.count &&
        s_page_list.stations.rows[0].airport_idx != UINT32_MAX;
    bool services = s_nearby_services;
    uint32_t expanded = *nearby_expansion();
    if (!services && expanded == HOME_NEARBY_AUTO_AIRPORT && have_nearby)
        expanded = s_page_list.stations.rows[0].airport_idx;
    portEXIT_CRITICAL(&s_lock);
    home_panel(fb, HOME_RIGHT, HOME_CONTENT_Y, 790, PK_DISPLAY_H - 1, 12, home_line(), home_paper());
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, 364, 108, zh ? "附近电台" : "Nearby",
                 home_ink(), PK_AA_M);
    /* Wide symmetrical filter tabs so EN & ZH labels never overflow borders */
    home_button(fb, 364, 144, 568, 186, zh ? "按功能" : "By service", services);
    home_button(fb, 576, 144, 778, 186, zh ? "按机场" : "By airport", !services);
    pk_pfd_fill_rect(fb, 351, 219, 789, 220, home_line());
    if (!status)
        status = have_nearby ? (zh ? "按距离排列" : "Sorted by distance")
                             : pk_i18n_text(PK_TR_SEARCH_NO_NEARBY);
    if (status) {
        char st_fit[64];
        truncate_text_fit(status, st_fit, sizeof(st_fit), PK_AA_XS, 412);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, 364, 194,
                   st_fit, home_sub(), PK_AA_XS);
    }
    for (size_t i = 0; i < HOME_LIST_ROWS && view[i].valid; ++i) {
        const int y = HOME_LIST_Y + (int)i * PAGE_ROW_H;
        const pk_airband_station_t *station = &rows[i];
        const bool tuned = !view[i].header && confirmed == station->channel_khz;
        home_panel(fb, HOME_LIST_X, y + 2, 778, y + PAGE_ROW_H - 3, 9,
                   tuned ? home_teal() : home_line(),
                   tuned ? home_mist() : home_inset());
        if (view[i].header) {
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, HOME_LIST_X + 12, y + 13,
                       services ? pk_apt_service_tag(station->service) : station->icao,
                       home_ink(), PK_AA_S);
            draw_control_icon(fb, 744, y + 8,
                              view[i].group == expanded ? PK_ICON_REMOVE : PK_ICON_ADD, home_sub());
            continue;
        }
        const bool preset = station->airport_idx == UINT32_MAX;
        const char *name = station->label;
        if (preset) name = pk_i18n_text(station->channel_khz == 121500u
             ? PK_TR_AIRBAND_PRESET_GUARD : PK_TR_AIRBAND_PRESET_AIR_AIR);
        char frequency[18];
        snprintf(frequency, sizeof(frequency), "%lu.%03lu",
                 (unsigned long)(station->channel_khz / 1000u),
                 (unsigned long)(station->channel_khz % 1000u));
        const int freq_w = pk_aa_text_width(frequency, PK_AA_S);
        const int max_name_w = (768 - freq_w - 14) - (HOME_LIST_X + 10);
        char name_fit[64];
        truncate_text_fit(name, name_fit, sizeof(name_fit), PK_AA_S, max_name_w > 80 ? max_name_w : 80);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, HOME_LIST_X + 10, y + 5, name_fit,
                   tuned ? home_teal() : home_ink(), PK_AA_S);
        if (!preset) {
            char airport[36];
            if (have_fix)
                snprintf(airport, sizeof(airport), "%s · %s · %.1f NM",
                         station->icao, pk_apt_service_tag(station->service), station->dist_nm);
            else
                snprintf(airport, sizeof(airport), "%s · %s",
                         station->icao, pk_apt_service_tag(station->service));
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, HOME_LIST_X + 10, y + 26,
                       airport, home_sub(), PK_AA_XS);
        }
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, 768 - freq_w, y + 14,
                     frequency, tuned ? home_teal() : home_ink(), PK_AA_S);
    }
}

/* Large centered Avionics Modal Popup Keypad (replaces cramped inline keypad) */
enum {
    KP_MOD_X0 = 110, KP_MOD_Y0 = 58, KP_MOD_X1 = 690, KP_MOD_Y1 = 468,
    KP_DISP_X0 = 130, KP_DISP_Y0 = 72, KP_DISP_X1 = 500, KP_DISP_Y1 = 134,
    KP_CLR_X0 = 510, KP_CLR_X1 = 592,
    KP_CLS_X0 = 602, KP_CLS_X1 = 670,
    KP_GRID_X0 = 130, KP_GRID_Y0 = 148,
    KP_KEY_W = 128, KP_KEY_H = 70, KP_GAP_X = 10, KP_GAP_Y = 8,
    KP_STEP_X = KP_KEY_W + KP_GAP_X,
    KP_STEP_Y = KP_KEY_H + KP_GAP_Y,
};
#define KP_KEY_GUARD   'G'
#define KP_KEY_AIR2AIR 'A'
#define KP_KEY_CANCEL  'C'
static const char s_home_keys[4][4] = {
    {'7', '8', '9', PK_AIRBAND_FREQ_KEY_DELETE},
    {'4', '5', '6', KP_KEY_GUARD},
    {'1', '2', '3', KP_KEY_AIR2AIR},
    {'.', '0', KP_KEY_CANCEL, PK_AIRBAND_FREQ_KEY_OK},
};

static void draw_home_keypad(uint16_t *fb, const pk_airband_frequency_input_t *draft, bool zh)
{
    pk_pfd_darken_rect(fb, 0, 48, PK_DISPLAY_W, PK_DISPLAY_H, 175);
    /* Crisp UI v2 avionics modal card */
    pk_pfd_fill_round_rect(fb, KP_MOD_X0, KP_MOD_Y0, KP_MOD_X1, KP_MOD_Y1, 16, home_paper());
    pk_gfx_draw_round_rect_border(fb, KP_MOD_X0, KP_MOD_Y0, KP_MOD_X1, KP_MOD_Y1, 16, 2, home_teal());

    /* Top frequency readout box */
    home_panel(fb, KP_DISP_X0, KP_DISP_Y0, KP_DISP_X1, KP_DISP_Y1, 10,
               home_teal(), home_deep());
    if (draft->text[0]) {
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, KP_DISP_X0 + 18,
                   KP_DISP_Y0 + (KP_DISP_Y1 - KP_DISP_Y0 - PK_AA_XL_H) / 2,
                   draft->text, home_ink(), PK_AA_XL);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                   KP_DISP_X1 - 14 - pk_aa_text_width("MHz", PK_AA_M),
                   KP_DISP_Y0 + (KP_DISP_Y1 - KP_DISP_Y0 - PK_AA_M_H) / 2 + 4,
                   "MHz", home_sub(), PK_AA_M);
    } else {
        const char *hint = "118.000 - 137.000 MHz";
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                   KP_DISP_X0 + (KP_DISP_X1 - KP_DISP_X0 - pk_aa_text_width(hint, PK_AA_M)) / 2,
                   KP_DISP_Y0 + (KP_DISP_Y1 - KP_DISP_Y0 - PK_AA_M_H) / 2,
                   hint, home_sub(), PK_AA_M);
    }

    /* [CLR] button */
    const char *clr_lbl = zh ? "清除" : "CLR";
    home_panel(fb, KP_CLR_X0, KP_DISP_Y0, KP_CLR_X1, KP_DISP_Y1, 10, home_line(), home_inset());
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
               KP_CLR_X0 + (KP_CLR_X1 - KP_CLR_X0 - pk_aa_text_width(clr_lbl, PK_AA_M)) / 2,
               KP_DISP_Y0 + (KP_DISP_Y1 - KP_DISP_Y0 - PK_AA_M_H) / 2,
               clr_lbl, home_ink(), PK_AA_M);

    /* [X] Close button */
    home_panel(fb, KP_CLS_X0, KP_DISP_Y0, KP_CLS_X1, KP_DISP_Y1, 10, home_line(), home_inset());
    const int xcx = (KP_CLS_X0 + KP_CLS_X1) / 2;
    const int xcy = (KP_DISP_Y0 + KP_DISP_Y1) / 2;
    pk_pfd_draw_line(fb, xcx - 9, xcy - 9, xcx + 9, xcy + 9, home_ink());
    pk_pfd_draw_line(fb, xcx - 9, xcy + 9, xcx + 9, xcy - 9, home_ink());

    /* Chunky 4x4 Avionics Keypad */
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col) {
            const char key = s_home_keys[row][col];
            const int x = KP_GRID_X0 + col * KP_STEP_X;
            const int y = KP_GRID_Y0 + row * KP_STEP_Y;
            const int cx = x + KP_KEY_W / 2;
            const int cy = y + KP_KEY_H / 2;
            const bool is_special = (key == KP_KEY_GUARD || key == KP_KEY_AIR2AIR || key == KP_KEY_CANCEL);
            const bool enabled = is_special ? true : pk_airband_frequency_input_key_enabled(draft, key);
            const bool primary = enabled && key == PK_AIRBAND_FREQ_KEY_OK;
            const bool preset_key = (key == KP_KEY_GUARD || key == KP_KEY_AIR2AIR);
            const uint16_t face = primary ? home_teal()
                                : preset_key ? home_mist()
                                : enabled ? home_inset() : home_deep();
            const uint16_t rim  = primary ? home_teal()
                                : preset_key ? home_teal()
                                : home_line();
            const uint16_t ink  = primary ? pk_rgb565(0x0B, 0x11, 0x1A)
                                : enabled ? home_ink() : home_sub();
            home_panel(fb, x, y, x + KP_KEY_W, y + KP_KEY_H, 10, rim, face);
            if (key == PK_AIRBAND_FREQ_KEY_DELETE) {
                const char *lbl = "DEL";
                pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                           cx - pk_aa_text_width(lbl, PK_AA_M) / 2,
                           cy - PK_AA_M_H / 2, lbl, ink, PK_AA_M);
            } else if (key == KP_KEY_GUARD) {
                pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                           cx - pk_aa_text_width("121.5", PK_AA_M) / 2,
                           y + 14, "121.5", home_teal(), PK_AA_M);
                pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                           cx - pk_aa_text_width("GUARD", PK_AA_XS) / 2,
                           y + 42, "GUARD", home_sub(), PK_AA_XS);
            } else if (key == KP_KEY_AIR2AIR) {
                pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                           cx - pk_aa_text_width("123.45", PK_AA_M) / 2,
                           y + 14, "123.45", home_teal(), PK_AA_M);
                pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                           cx - pk_aa_text_width("AIR-AIR", PK_AA_XS) / 2,
                           y + 42, "AIR-AIR", home_sub(), PK_AA_XS);
            } else if (key == KP_KEY_CANCEL) {
                const char *lbl = zh ? "取消" : "CANCEL";
                pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                           cx - pk_aa_text_width(lbl, PK_AA_M) / 2,
                           cy - PK_AA_M_H / 2, lbl, home_sub(), PK_AA_M);
            } else if (key == PK_AIRBAND_FREQ_KEY_OK) {
                pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                           cx - pk_aa_text_width("OK", PK_AA_L) / 2,
                           cy - PK_AA_L_H / 2, "OK", ink, PK_AA_L);
            } else {
                const char digit[] = {key, 0};
                pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                           cx - pk_aa_text_width(digit, PK_AA_L) / 2,
                           cy - PK_AA_L_H / 2, digit, ink, PK_AA_L);
            }
        }
    }
}

static bool home_keypad_release(int x, int y)
{
    char normalized[PK_AIRBAND_FREQ_INPUT_TEXT_MAX + 1];
    uint32_t hz;
    bool commit = false;
    portENTER_CRITICAL(&s_lock);
    const bool open = s_home_keypad_open;
    if (open) {
        if (x < KP_MOD_X0 || x >= KP_MOD_X1 || y < KP_MOD_Y0 || y >= KP_MOD_Y1) {
            /* Tap outside modal backdrop dismisses cleanly */
            s_home_keypad_open = false;
        } else if (y >= KP_DISP_Y0 && y < KP_DISP_Y1 && x >= KP_CLR_X0 && x < KP_CLR_X1) {
            pk_airband_frequency_input_init(&s_home_draft, NULL);
        } else if (y >= KP_DISP_Y0 && y < KP_DISP_Y1 && x >= KP_CLS_X0 && x < KP_CLS_X1) {
            s_home_keypad_open = false;
        } else if (x >= KP_GRID_X0 && x < KP_GRID_X0 + KP_STEP_X * 4 &&
                   y >= KP_GRID_Y0 && y < KP_GRID_Y0 + KP_STEP_Y * 4 &&
                   (x - KP_GRID_X0) % KP_STEP_X < KP_KEY_W &&
                   (y - KP_GRID_Y0) % KP_STEP_Y < KP_KEY_H) {
            const char key = s_home_keys[(y - KP_GRID_Y0) / KP_STEP_Y][(x - KP_GRID_X0) / KP_STEP_X];
            if (key == KP_KEY_CANCEL) {
                s_home_keypad_open = false;
            } else if (key == KP_KEY_GUARD) {
                pk_airband_frequency_input_init(&s_home_draft, "121.500");
            } else if (key == KP_KEY_AIR2AIR) {
                pk_airband_frequency_input_init(&s_home_draft, "123.450");
            } else if (key == PK_AIRBAND_FREQ_KEY_OK) {
                commit = pk_airband_frequency_input_commit(&s_home_draft, normalized, &hz);
                if (commit) s_home_keypad_open = false;
            } else {
                (void)pk_airband_frequency_input_apply(&s_home_draft, key);
            }
        }
    }
    portEXIT_CRITICAL(&s_lock);
    if (commit) manual_frequency_commit(normalized);
    return open;
}

static void draw_home_record_button(uint16_t *fb, const pk_airband_record_status_t *rec,
                                    pk_airband_record_visual_t visual, const char *label)
{
    const int x = 179, y = HOME_CONTROL_Y;
    const int y1 = HOME_CONTROL_END;
    const uint16_t panel = rec->enabled ? home_red_bg() : home_inset();
    const uint16_t rim   = rec->enabled ? home_red() : home_line();
    const uint16_t ink   = (!rec->started || rec->sd_missing) ? home_sub() : home_red();
    home_panel(fb, x, y, HOME_FREQ_X1, y1, 9, rim, panel);
    const int cy = (y + y1) / 2;
    const int lw = pk_aa_text_width(label, PK_AA_S);
    const int tot_w = 22 + 8 + lw;
    const int sx = x + ((HOME_FREQ_X1 - x) - tot_w) / 2;
    const int icx = sx + 10;
    if (!rec->started || rec->sd_missing) {
        pk_pfd_fill_round_rect(fb, icx - 6, cy - 6, icx + 6, cy + 6, 3, home_amber());
    } else if (visual.label == PK_AIRBAND_REC_VIS_ACTIVE) {
        const uint32_t phase = (uint32_t)((esp_timer_get_time() / 1000) % 2400);
        const uint32_t rise = phase <= 1200 ? phase : 2400 - phase;
        const uint32_t alpha = 135 + (120 * rise) / 1200;
        fill_circle(fb, icx, cy, 8, pk_rgb565(
            (48 * (255 - alpha) + 239 * alpha) / 255,
            (24 * (255 - alpha) + 68  * alpha) / 255,
            (29 * (255 - alpha) + 68  * alpha) / 255));
    } else {
        fill_circle(fb, icx, cy, 8, ink);
        fill_circle(fb, icx, cy, 5, panel);
    }
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, sx + 26, cy - PK_AA_S_H / 2,
               label, rec->enabled ? home_red() : home_ink(), PK_AA_S);
}

static bool home_sound_playback(void)
{
    pk_airband_playback_status_t pb = {0};
    return pk_airband_playback_get(&pb) && pb.selected;
}

enum { HOME_BAR_Y0 = 51, HOME_BAR_Y1 = 95 };

#include "airband_waterfall.inc"

void pk_airband_waterfall_leave(void)
{
    if (!atomic_load(&s_waterfall_open)) return;
    xSemaphoreTake(s_home_audio_lock, portMAX_DELAY);
    atomic_store(&s_waterfall_open, false);
    pk_airband_scan_status_t live;
    pk_airband_scan_read(0, NULL, 0, &live);
    if (live.scanning && live.session == s_wf_owned_session) pk_airband_scan_stop();
    s_wf_owned_session = 0;
    portENTER_CRITICAL(&s_lock);
    s_gesture.active = false;
    portEXIT_CRITICAL(&s_lock);
    xSemaphoreGive(s_home_audio_lock);
}

static bool wf_entry(int x, int y)
{
    return x >= 350 && x < 487 && y >= HOME_BAR_Y0 && y < HOME_BAR_Y1;
}

static void draw_home_title_controls(uint16_t *fb)
{
    const bool playback = home_sound_playback();
    const bool zh = pk_i18n_get_lang() == PK_LANG_ZH;
    pk_airband_page_gesture_t gesture;
    pk_airband_page_action_kind_t pressed;
    portENTER_CRITICAL(&s_lock);
    gesture = s_gesture;
    pressed = s_home_volume_playback == playback ? s_home_volume_pressed : PK_AIRBAND_PAGE_ACT_NONE;
    portEXIT_CRITICAL(&s_lock);
    if (!gesture.active || gesture.moved) pressed = PK_AIRBAND_PAGE_ACT_NONE;
    pk_airband_volume_control_draw(fb, 746, HOME_BAR_Y0, playback,
                                   pk_airband_volume_control_get(playback), pressed);
    /* Left RF status pill + RF waterfall entry (Pair moved to unified APP/Connect page) */
    pk_airband_state_t rf = {0};
    const bool rf_ok = pk_airband_get(&rf) && rf.online;
    home_panel(fb, 10, HOME_BAR_Y0, 342, HOME_BAR_Y1, 8, home_line(), home_paper());
    pk_pfd_fill_round_rect(fb, 22, HOME_BAR_Y0 + 17, 32, HOME_BAR_Y0 + 27, 5,
                           rf_ok ? home_green() : home_amber());
    char rf_lbl[44];
    if (rf_ok) {
        snprintf(rf_lbl, sizeof(rf_lbl), "%s  RSSI %.0f dBm",
                 zh ? "VHF 射频在线" : "VHF AM ONLINE",
                 rf.reference_rssi_dbm_x2 / 2.0);
    } else {
        snprintf(rf_lbl, sizeof(rf_lbl), "%s",
                 zh ? "VHF 射频离线" : "VHF AM OFFLINE");
    }
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, 42,
               HOME_BAR_Y0 + (HOME_BAR_Y1 - HOME_BAR_Y0 - PK_AA_S_H) / 2,
               rf_lbl, rf_ok ? home_ink() : home_sub(), PK_AA_S);
    home_button(fb, 350, HOME_BAR_Y0, 487, HOME_BAR_Y1,
                zh ? "射频扫描图" : "RF waterfall", false);
}

#include "airband_dial_digits.h"

static int draw_home_dial_digits(uint16_t *fb, int x, int baseline,
                                 const char *text, bool editing)
{
    const uint8_t *face = editing ? dial_edit : dial_normal;
    const int w = editing ? DIAL_EDIT_W : DIAL_NORMAL_W;
    const int h = editing ? DIAL_EDIT_H : DIAL_NORMAL_H;
    const size_t stride = ((size_t)w * h + 1) / 2;
    for (; *text; ++text, x += w) {
        int glyph = *text >= '0' && *text <= '9' ? *text - '0' :
                    *text == '.' ? 10 : 11;
        pk_aa_blit_4bpp(fb, PK_DISPLAY_W, PK_DISPLAY_H, x, baseline - h + 1,
                       face + (size_t)glyph * stride, w, h, home_ink());
    }
    return x;
}

static void draw_home(uint16_t *fb, const pk_airband_control_status_t *ctl,
                      bool have_ctl, bool failed, bool complete, uint32_t now)
{
    const bool zh = pk_i18n_get_lang() == PK_LANG_ZH;
    uint32_t confirmed = 0, carrier = 0;
    bool have_channel = pk_airband_get_confirmed_channel(&confirmed, &carrier);
    uint32_t display = confirmed ? confirmed : carrier / 1000u;
    char name[48];
    const char *tune_status = NULL;
    bool pending = false;
    bool listen = have_ctl && !ctl->speaker_muted;
    xSemaphoreTake(s_home_audio_lock, portMAX_DELAY);
    pk_airband_local_tune_status_t tune;
    const bool have_tune = pk_airband_get_local_tune_status(&tune);
    if (s_home_request && have_tune && tune.request_id == s_home_request) {
        if (tune.state == PK_AIRBAND_LOCAL_TUNE_PENDING) {
            pending = true;
            display = tune.requested_channel_khz;
        } else if (pk_airband_home_tune_can_resolve(true, s_home_audio_press)) {
            s_home_request = 0;
            if (tune.state == PK_AIRBAND_LOCAL_TUNE_CONFIRMED) {
                s_home_named_channel = tune.confirmed_channel_khz;
                memcpy(s_home_confirmed_name, s_home_pending_name, sizeof(s_home_confirmed_name));
                if (s_home_may_listen) {
                    pk_airband_playback_stop();
                    pk_airband_set_speaker_muted(false);
                    listen = true;
                }
            } else if (tune.state == PK_AIRBAND_LOCAL_TUNE_FAILED) {
                s_home_tune_error = true;
            }
            s_home_may_listen = false;
        }
    }
    if (!have_channel && !pending && have_tune && tune.confirmed_carrier_hz) {
        confirmed = tune.confirmed_channel_khz;
        display = confirmed ? confirmed : tune.confirmed_carrier_hz / 1000u;
    }
    snprintf(name, sizeof(name), "%s", pending ? s_home_pending_name :
             confirmed == s_home_named_channel ? s_home_confirmed_name : "");
    if (pending) tune_status = zh ? "调台中" : "Tuning";
    else if (s_home_tune_error) {
        tune_status = !have_channel && display ?
            (zh ? "调台失败 · 上次确认频道" : "Tune failed · Last confirmed") :
            (zh ? "调台失败" : "Tune failed");
    } else if (!have_channel && display) {
        tune_status = zh ? "上次确认频道" : "Last confirmed";
    }
    xSemaphoreGive(s_home_audio_lock);

    portENTER_CRITICAL(&s_lock);
    const bool editing = s_home_keypad_open;
    const pk_airband_frequency_input_t draft = s_home_draft;
    portEXIT_CRITICAL(&s_lock);

    home_panel(fb, 10, HOME_CONTENT_Y, 342, HOME_DIAL_BOTTOM, 12, home_line(), home_dial());
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, HOME_FREQ_X0, 107,
               pending ? (zh ? "目标频道" : "Target channel") :
               (zh ? "已确认频道" : "Confirmed channel"), home_ink(), PK_AA_XS);
    {
        char sub_fit[56];
        const char *sub_src = name[0] ? name :
            display ? (zh ? "手动频道 · 名称未知" : "Manual · Unknown") :
            pk_i18n_text(PK_TR_AIRBAND_RF_OFFLINE);
        truncate_text_fit(sub_src, sub_fit, sizeof(sub_fit), PK_AA_XS, HOME_FREQ_X1 - HOME_FREQ_X0);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, HOME_FREQ_X0, 130, sub_fit, home_sub(), PK_AA_XS);
    }
    /* Clear tap-to-tune frequency box with generous outer & inner padding */
    home_panel(fb, HOME_FREQ_X0, HOME_FREQ_Y0, HOME_FREQ_X1, HOME_FREQ_Y1, 10, home_line(), home_deep());
    char line[20];
    if (display)
        snprintf(line, sizeof(line), "%lu.%03lu", (unsigned long)(display / 1000u),
                 (unsigned long)(display % 1000u));
    else
        snprintf(line, sizeof(line), "--.---");
    const int end_x = draw_home_dial_digits(fb, HOME_FREQ_X0 + 12, HOME_FREQ_Y1 - 14, line, false);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, end_x + 6, HOME_FREQ_Y1 - 30, "MHz", home_sub(), PK_AA_XS);
    {
        const char *edit_lbl = zh ? "调频" : "TUNE";
        const int ew = pk_aa_text_width(edit_lbl, PK_AA_XS) + 14;
        const int pill_r = HOME_FREQ_X1 - 12;
        const int pill_y0 = HOME_FREQ_Y0 + 14;
        const int pill_y1 = HOME_FREQ_Y1 - 14;
        home_panel(fb, pill_r - ew, pill_y0, pill_r, pill_y1, 6, home_teal(), home_mist());
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, pill_r - ew + 7,
                   pill_y0 + (pill_y1 - pill_y0 - PK_AA_XS_H) / 2,
                   edit_lbl, home_teal(), PK_AA_XS);
    }

    /* Tactile UI v2 Listen & REC dual buttons with inline icon + label */
    pk_airband_state_t rf = {0};
    pk_airband_get(&rf);
    pk_airband_playback_status_t pb = {0};
    pk_airband_playback_get(&pb);
    const char *audio = pb.playing ? (zh ? "回放中" : "Playback") :
        !listen ? (zh ? "收听" : "Listen") :
        !rf.speaker_online ? (zh ? "无喇叭" : "No spk") :
        rf.squelch_enabled && !rf.squelch_open ? (zh ? "静噪中" : "Squelch") :
        (zh ? "收听中" : "Live");
    {
        const int ly0 = HOME_CONTROL_Y, ly1 = HOME_CONTROL_END;
        const int cy = (ly0 + ly1) / 2;
        home_panel(fb, HOME_FREQ_X0, ly0, 173, ly1, 9,
                   listen ? home_green() : home_line(),
                   listen ? home_green_bg() : home_inset());
        const int lw = pk_aa_text_width(audio, PK_AA_S);
        const int sx = HOME_FREQ_X0 + ((173 - HOME_FREQ_X0) - (16 + 8 + lw)) / 2;
        pk_pfd_fill_round_rect(fb, sx, cy - 5, sx + 10, cy + 5, 5,
                               listen ? home_green() : home_sub());
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, sx + 18, cy - PK_AA_S_H / 2,
                   audio, listen ? home_green() : home_ink(), PK_AA_S);
    }

    pk_airband_record_status_t rec;
    pk_airband_record_get(&rec);
    const pk_airband_record_visual_t visual =
        pk_airband_record_visual_resolve(rec.stopping, rec.error, rec.sd_missing,
                                         rec.interrupted, rec.active, rec.enabled);
    const char *record;
    switch (visual.label) {
    case PK_AIRBAND_REC_VIS_ACTIVE:     record = zh ? "录音中" : "REC"; break;
    case PK_AIRBAND_REC_VIS_ARMED:      record = zh ? "待录音" : "Armed"; break;
    case PK_AIRBAND_REC_VIS_WRITING:    record = zh ? "保存中" : "Saving"; break;
    case PK_AIRBAND_REC_VIS_SD_MISSING: record = zh ? "无SD卡" : "No SD"; break;
    case PK_AIRBAND_REC_VIS_ERROR:      record = zh ? "录音错" : "Rec err"; break;
    default:                            record = zh ? "录音" : "REC"; break;
    }
    draw_home_record_button(fb, &rec, visual, record);
    draw_home_recent(fb, zh);
    draw_home_nearby(fb, confirmed, failed, complete, zh);
    if (tune_status) {
        char ts_fit[64];
        truncate_text_fit(tune_status, ts_fit, sizeof(ts_fit), PK_AA_XS, 308);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, 19, 458, ts_fit,
                   home_amber(), PK_AA_XS);
    }
    (void)now;
    draw_home_title_controls(fb);
    if (editing) {
        draw_home_keypad(fb, &draft, zh);
    }
}

static pk_airband_page_action_t home_action(int x, int y)
{
    pk_airband_page_action_t action = {PK_AIRBAND_PAGE_ACT_NONE, -1};
    if (((x >= 364 && x < 568) || (x >= 576 && x < 778)) && y >= 144 && y < 186) {
        const bool services = x < 568;
        if (services != s_nearby_services) {
            s_nearby_services = services;
            s_scroll = 0;
            nearby_recount();
        }
        return action;
    }
    if (x >= HOME_LIST_X && x < 776 && y >= HOME_LIST_Y &&
        y < HOME_LIST_Y + HOME_LIST_ROWS * PAGE_ROW_H) {
        pk_airband_nearby_row_t row = {0};
        pk_airband_nearby_rows(&s_page_list.stations, s_nearby_services, *nearby_expansion(),
                              (size_t)(y - HOME_LIST_Y + s_scroll) / PAGE_ROW_H, &row, 1);
        if (row.header) {
            uint32_t *expanded = nearby_expansion();
            const bool was_open = *expanded == row.group ||
                (!s_nearby_services && *expanded == HOME_NEARBY_AUTO_AIRPORT &&
                 s_page_list.stations.count &&
                 s_page_list.stations.rows[0].airport_idx == row.group);
            *expanded = was_open ? UINT32_MAX : row.group;
            nearby_recount();
        } else if (row.valid) {
            action.kind = PK_AIRBAND_PAGE_ACT_TUNE;
            action.station_index = (int)row.index;
        }
        return action;
    }
    if (x >= HOME_FREQ_X0 && x < HOME_FREQ_X1 && y >= HOME_FREQ_Y0 && y < HOME_CONTROL_Y)
        action.kind = PK_AIRBAND_PAGE_ACT_MANUAL_FREQUENCY;
    else if (y >= HOME_CONTROL_Y && y < HOME_CONTROL_END) {
        if (x >= HOME_FREQ_X0 && x < 173) action.kind = PK_AIRBAND_PAGE_ACT_MUTE;
        else if (x >= 179 && x < HOME_FREQ_X1) action.kind = PK_AIRBAND_PAGE_ACT_RECORD;
    }
    return action;
}
#endif

void pk_airband_page_render(uint16_t *fb)
{
    const uint32_t now = (uint32_t)xTaskGetTickCount();
    portENTER_CRITICAL(&s_lock);
    const bool nearby_loaded=s_page_list.complete;
    const bool list_failed=s_page_list.failed;
    portEXIT_CRITICAL(&s_lock);
    if (pk_airband_page_should_retry_loader(
            atomic_load(&s_loader_running), nearby_loaded,
            now, (uint32_t)atomic_load(&s_last_loader_tick),
            (uint32_t)pdMS_TO_TICKS(2000))) {
        start_nearby_loader();
    }

#ifdef PK_AIRBAND_DOC22_UI
    pk_pfd_fill_rect(fb, 0, 48, PK_DISPLAY_W, PK_DISPLAY_H, home_bg());
    if (atomic_load(&s_waterfall_open)) {
        xSemaphoreTake(s_home_audio_lock, portMAX_DELAY);
        wf_draw(fb);
        xSemaphoreGive(s_home_audio_lock);
        return;
    }
    home_panel(fb, 746, HOME_BAR_Y0, 790, HOME_BAR_Y1, 8, home_line(), home_paper());
    for (int i = 0; i < 4; ++i)
        pk_pfd_draw_line(fb, 758, HOME_BAR_Y0 + 13 + i * 5, 777, HOME_BAR_Y0 + 13 + i * 5, home_teal());
    pk_airband_control_status_t v5_ctl = {0};
    bool v5_have_ctl = pk_airband_control_get(&v5_ctl);
    draw_home(fb, &v5_ctl, v5_have_ctl, list_failed, nearby_loaded, now);
    return;
#endif
    pk_pfd_fill_rect(fb, 0, 0, PK_DISPLAY_W, PK_DISPLAY_H, col_bg());
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, PK_UI_PAD_L, PK_UI_TITLE_Y,
               pk_i18n_text(PK_TR_APTD_AIRBAND), PK_UI_TITLE_COL,
               PK_UI_TITLE_SIZE);
    EXT_RAM_BSS_ATTR static aircraft_t aircraft[AIRCRAFT_TABLE_CAPACITY];
    pk_pfd_status_t topbar = {
        .aircraft_count = aircraft_state_snapshot(aircraft, AIRCRAFT_TABLE_CAPACITY,
                                                  esp_timer_get_time(), AIRCRAFT_STALE_AGE_US),
    };
    pk_ui_topbar_status_collect(&topbar);
    pk_ui_topbar_status_render(fb, &topbar);

    pk_airband_state_t state = {0};
    pk_airband_control_status_t ctl = {0};
    const bool have_state = pk_airband_get(&state);
    const bool have_ctl = pk_airband_control_get(&ctl);

    const uint32_t hz = have_ctl ? ctl.requested_hz : state.frequency_hz;
    const uint32_t display_khz = have_ctl && ctl.requested_channel_khz != 0
                                     ? ctl.requested_channel_khz
                                     : hz / 1000u;
    char line[96];
    draw_button_at(fb, PAGE_MANUAL_X0, PAGE_MANUAL_Y0, PAGE_MANUAL_X1,
                   PAGE_MANUAL_Y1,
                   pk_i18n_text(PK_TR_AIRBAND_FREQ_INPUT), false);

    (void)snprintf(line, sizeof(line), "%lu.%03lu MHz  RSSI %.1f",
                   (unsigned long)(display_khz / 1000u),
                   (unsigned long)(display_khz % 1000u),
                   have_state && state.online ? state.reference_rssi_dbm_x2 / 2.0 : 0.0);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, 210, 66, line,
               col_text(), PK_AA_M);

    const char *status = list_failed ? pk_i18n_text(PK_TR_AIRBAND_LIST_ERROR)
                       : !have_state || !state.online
                           ? pk_i18n_text(PK_TR_AIRBAND_RF_OFFLINE)
                       : !state.speaker_online
                             ? pk_i18n_text(PK_TR_APTD_SPEAKER_OFFLINE)
                       : have_ctl && ctl.speaker_muted
                             ? pk_i18n_text(PK_TR_APTD_MUTED)
                       : state.squelch_enabled && !state.squelch_open
                             ? pk_i18n_text(PK_TR_APTD_SQUELCH_CLOSED)
                             : pk_i18n_text(PK_TR_APTD_PLAYING);
    const int status_x = 784 - pk_aa_text_width(status, PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, status_x, 70, status,
               !list_failed && have_state && state.online && state.speaker_online
                   ? col_green() : col_amber(), PK_AA_XS);

    pk_airband_station_t stations[PAGE_VISIBLE_ROWS];
    pk_airband_page_gesture_t gesture;
    size_t count, total, first;
    portENTER_CRITICAL(&s_lock);
    gesture = s_gesture;
    total = s_page_list.stations.count;
    first = (size_t)s_scroll / PAGE_ROW_H;
    count = total - first;
    if (count > PAGE_VISIBLE_ROWS) count = PAGE_VISIBLE_ROWS;
    if (count) memcpy(stations, s_page_list.stations.rows + first, count * sizeof(*stations));
    portEXIT_CRITICAL(&s_lock);
    for (size_t i = 0; i < count; ++i) {
        const int y = PAGE_LIST_TOP + (int)i * PAGE_ROW_H;
        const int right = pk_airband_page_station_row_right();
        const bool selected = hz == stations[i].frequency_hz;
        pk_pfd_fill_round_rect(fb, 16, y + 2, right, y + PAGE_ROW_H - 3, 8,
                               selected ? col_blue() : col_panel());
        const char *station_label = stations[i].label;
        if (stations[i].airport_idx == UINT32_MAX) {
            if (stations[i].channel_khz == 121500u)
                station_label = pk_i18n_text(PK_TR_AIRBAND_PRESET_GUARD);
            else if (stations[i].channel_khz == 123450u)
                station_label = pk_i18n_text(PK_TR_AIRBAND_PRESET_AIR_AIR);
        }
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, 32, y + 14,
                   station_label, col_text(), PK_AA_S);
        char freq[20];
        (void)snprintf(freq, sizeof(freq), "%lu.%03lu",
                       (unsigned long)(stations[i].channel_khz / 1000u),
                       (unsigned long)(stations[i].channel_khz % 1000u));
        const int fw = pk_aa_text_width(freq, PK_AA_M);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, right - 20 - fw, y + 10,
                   freq, col_text(), PK_AA_M);
    }
    if (total > PAGE_VISIBLE_ROWS) {
        const int height = PAGE_VISIBLE_ROWS * PAGE_ROW_H;
        int thumb = (int)((size_t)height * PAGE_VISIBLE_ROWS / total);
        if (thumb < 12) thumb = 12;
        const int top = PAGE_LIST_TOP + (int)((size_t)(height - thumb) * first /
                                             (total - PAGE_VISIBLE_ROWS));
        pk_pfd_fill_rect(fb, 788, PAGE_LIST_TOP, 793, PAGE_LIST_TOP + height, col_panel());
        pk_pfd_fill_round_rect(fb, 788, top, 793, top + thumb, 2, col_sub());
    }

    const uint32_t owner_window_s = ble_gatt_airband_owner_window_remaining_s();
    char pair_label[24];
    if (owner_window_s) {
        (void)snprintf(pair_label, sizeof(pair_label), "%s %lu",
                       pk_i18n_text(PK_TR_AIRBAND_PAIR),
                       (unsigned long)owner_window_s);
    } else {
        (void)snprintf(pair_label, sizeof(pair_label), "%s",
                       pk_i18n_text(PK_TR_AIRBAND_PAIR));
    }
    draw_icon_label_button(fb, PAGE_PAIR_X0, PAGE_PAIR_X1, PK_ICON_BLE,
                           pair_label, owner_window_s != 0);
    pk_airband_record_status_t rec;
    pk_airband_record_get(&rec);
    draw_record_button(fb, &rec);
    const pk_airband_page_action_kind_t volume_feedback =
        pk_airband_volume_feedback_action(
            &gesture, s_volume_feedback_action, s_volume_feedback_active,
            now, s_volume_feedback_started,
            (uint32_t)pdMS_TO_TICKS(PAGE_VOLUME_FEEDBACK_MS));
    if (!gesture.active && volume_feedback == PK_AIRBAND_PAGE_ACT_NONE)
        s_volume_feedback_active = false;
    draw_icon_button(fb, PAGE_VOLUME_DOWN_X0,
                     PAGE_VOLUME_DOWN_X1,
                     pk_airband_control_icon_id(pk_airband_control_icon_role(
                         PK_AIRBAND_PAGE_ACT_VOLUME_DOWN, false)),
                     volume_feedback == PK_AIRBAND_PAGE_ACT_VOLUME_DOWN);
    draw_mute_button(fb, have_ctl && ctl.speaker_muted);
    draw_icon_button(fb, PAGE_VOLUME_UP_X0,
                     PAGE_VOLUME_UP_X1,
                     pk_airband_control_icon_id(pk_airband_control_icon_role(
                         PK_AIRBAND_PAGE_ACT_VOLUME_UP, false)),
                     volume_feedback == PK_AIRBAND_PAGE_ACT_VOLUME_UP);
    const uint32_t popup_duration = (uint32_t)pdMS_TO_TICKS(PAGE_VOLUME_POPUP_MS);
    if (pk_airband_volume_popup_visible(s_volume_popup_active, now,
                                        s_volume_popup_started,
                                        popup_duration)) {
        draw_volume_popup(fb, s_volume_popup_value);
    } else {
        s_volume_popup_active = false;
    }
}

bool pk_airband_page_keypad_active(void)
{
#ifdef PK_AIRBAND_DOC22_UI
    portENTER_CRITICAL(&s_lock);
    const bool open = s_home_keypad_open;
    portEXIT_CRITICAL(&s_lock);
    return open;
#else
    return false;
#endif
}

void pk_airband_page_keypad_close(void)
{
#ifdef PK_AIRBAND_DOC22_UI
    portENTER_CRITICAL(&s_lock);
    s_home_keypad_open = false;
    portEXIT_CRITICAL(&s_lock);
#endif
}

bool pk_airband_page_touch(int x, int y)
{
#ifdef PK_AIRBAND_DOC22_UI
    if (y < 48 || x >= PK_DISPLAY_W - 8) return false;
#else
    if (y < PFD_BAR_BOT || x >= PK_DISPLAY_W - 8) return false;
#endif
    int fx = 0, fy = 0, fw = 0, fh = 0;
    const bool fab_visible = pk_ui_nav_fab_rect(&fx, &fy, &fw, &fh);
    if (!pk_airband_page_owns_press(x, y, fab_visible, fx, fy, fw, fh))
        return false;
#ifdef PK_AIRBAND_DOC22_UI
    xSemaphoreTake(s_home_audio_lock, portMAX_DELAY);
    if (atomic_load(&s_waterfall_open)) {
        s_wf_press_channel = wf_channel_at(x, y);
        s_wf_press_session = s_wf_status.session;
        s_wf_press_scanning = s_wf_status.scanning;
        portENTER_CRITICAL(&s_lock);
        pk_airband_page_gesture_press(&s_gesture, x, y, 0);
        portEXIT_CRITICAL(&s_lock);
        xSemaphoreGive(s_home_audio_lock);
        return true;
    }
    const bool sound_playback = home_sound_playback();
    const pk_airband_page_action_kind_t sound_press = pk_airband_volume_control_hit(
        746, HOME_BAR_Y0, x, y, pk_airband_volume_control_get(sound_playback));
#endif
    portENTER_CRITICAL(&s_lock);
    pk_airband_page_gesture_press(&s_gesture,x,y,s_scroll);
#ifdef PK_AIRBAND_DOC22_UI
    const bool kp_open = s_home_keypad_open;
    s_home_volume_playback = sound_playback;
    s_home_volume_pressed = kp_open ? PK_AIRBAND_PAGE_ACT_NONE : sound_press;
    int recent = kp_open ? -1 : pk_airband_home_recent_index(x, y, s_recent_count);
    s_home_press_recording = recent >= 0 && !kp_open;
    s_home_audio_press = !kp_open && (s_home_press_recording ||
        (!sound_playback && sound_press == PK_AIRBAND_PAGE_ACT_MUTE) ||
        (x >= HOME_FREQ_X0 && x < 173 &&
         y >= HOME_CONTROL_Y && y < HOME_CONTROL_END));
    if (s_home_press_recording) {
        s_home_press_generation = s_recent_generation;
        s_home_press_id = s_recent[recent].id;
        s_home_scrub_x = HOME_X + (recent % 2) * HOME_COL_STEP;
    }
#endif
    pk_airband_volume_feedback_cancel_latch(&s_volume_feedback_action,
                                            &s_volume_feedback_active);
    portEXIT_CRITICAL(&s_lock);
#ifdef PK_AIRBAND_DOC22_UI
    xSemaphoreGive(s_home_audio_lock);
#endif
    return true;
}

bool pk_airband_page_drag(int x, int y)
{
    portENTER_CRITICAL(&s_lock);
    const bool active=s_gesture.active;
#ifdef PK_AIRBAND_DOC22_UI
    if (active && (abs(x - s_gesture.x) > 12 || abs(y - s_gesture.y) > 12))
        s_gesture.moved = true;
    if (!atomic_load(&s_waterfall_open) && active && !s_home_keypad_open && s_gesture.moved && s_gesture.x >= HOME_LIST_X &&
        s_gesture.y >= HOME_LIST_Y && s_gesture.y < HOME_LIST_Y + HOME_LIST_ROWS * PAGE_ROW_H) {
        int offset = s_gesture.initial_offset + s_gesture.y - y;
        s_scroll = offset < 0 ? 0 : (offset / PAGE_ROW_H) * PAGE_ROW_H;
        nearby_recount();
    }
#else
    s_scroll=pk_airband_page_gesture_drag(&s_gesture,x,y,s_page_list.stations.count,s_scroll);
#endif
    portEXIT_CRITICAL(&s_lock);
#ifdef PK_AIRBAND_DOC22_UI
    if (!atomic_load(&s_waterfall_open) && active && s_home_press_recording && s_gesture.moved && home_recording_press_has_media()) {
        if (!s_home_scrubbing && (s_gesture.y - HOME_REC_Y) % HOME_REC_STEP >= HOME_CARD_H - 25) {
            s_home_scrubbing = pk_airband_recording_row_press(
                s_gesture.x, s_gesture.y, s_home_scrub_x,
                HOME_REC_Y + ((s_gesture.y - HOME_REC_Y) / HOME_REC_STEP) * HOME_REC_STEP,
                HOME_CARD_W, HOME_CARD_H, s_home_press_id);
        }
        if (s_home_scrubbing) {
            home_finish_audio_press(true);
            pk_airband_recording_row_drag(x, s_home_scrub_x, HOME_CARD_W);
        }
    }
#endif
    return active;
}

void pk_airband_page_touch_up(void)
{
    pk_airband_station_t station = {0};
    portENTER_CRITICAL(&s_lock);
#ifdef PK_AIRBAND_DOC22_UI
    const bool tap = s_gesture.active && !s_gesture.moved;
    const bool kp_open = s_home_keypad_open;
    const pk_airband_page_action_kind_t sound = (tap && !kp_open) ? s_home_volume_pressed : PK_AIRBAND_PAGE_ACT_NONE;
    const bool sound_playback = s_home_volume_playback;
    const int tap_x = s_gesture.x;
    const int tap_y = s_gesture.y;
    const bool viewing_scan = atomic_load(&s_waterfall_open);
    if (viewing_scan || (tap && !kp_open && wf_entry(tap_x, tap_y))) {
        s_gesture.active = false;
        portEXIT_CRITICAL(&s_lock);
        if (!tap) return;
        xSemaphoreTake(s_home_audio_lock, portMAX_DELAY);

        if (!viewing_scan) {
            s_wf_start_failed = s_wf_tune_failed = false;
            atomic_store(&s_waterfall_open, true);
        } else {
            pk_airband_scan_status_t live = {0};
            pk_airband_scan_read(0, NULL, 0, &live);
            if (tap_y >= HOME_BAR_Y0 && tap_y < HOME_BAR_Y1 && tap_x >= 683 && tap_x < 785) {
                if (live.scanning && live.session == s_wf_owned_session) pk_airband_scan_stop();
                s_wf_owned_session = 0;
                atomic_store(&s_waterfall_open, false);
            } else if (live.session == s_wf_press_session) {
                if (tap_y >= HOME_BAR_Y0 && tap_y < HOME_BAR_Y1 && tap_x >= 480 && tap_x < 670) {
                    s_wf_tune_failed = false;
                    if (live.scanning && s_wf_press_scanning) pk_airband_scan_stop();
                    else if (!live.scanning && !s_wf_press_scanning && s_wf_rows) {
                        s_wf_start_failed = !pk_airband_scan_start_default();
                        pk_airband_scan_read(0, NULL, 0, &live);
                        s_wf_owned_session = s_wf_start_failed ? 0 : live.session;
                    }
                } else if (s_wf_press_channel) {
                    s_home_request = pk_airband_scan_tune(s_wf_press_channel);
                    s_wf_tune_failed = !s_home_request;
                    if (s_home_request) {
                        s_home_may_listen = true;
                        s_home_tune_error = false;
                        s_home_pending_name[0] = 0;
                        s_wf_owned_session = 0;
                        atomic_store(&s_waterfall_open, false);
                    }
                }
            }
        }
        s_home_audio_press = false;
        if (!viewing_scan) s_home_may_listen = false;
        xSemaphoreGive(s_home_audio_lock);
        return;
    }
    const bool archive = tap && !kp_open && s_gesture.x >= 746 && s_gesture.x < 790 &&
                         s_gesture.y >= HOME_BAR_Y0 && s_gesture.y < HOME_BAR_Y1;
    const pk_airband_page_action_t action = (tap && !kp_open) ?
        home_action(s_gesture.x, s_gesture.y) :
        (pk_airband_page_action_t){PK_AIRBAND_PAGE_ACT_NONE, -1};
    s_gesture.active = false;
#else
    const pk_airband_page_action_t action =
        pk_airband_page_gesture_release(&s_gesture,s_page_list.stations.count,s_scroll);
#endif
    if (action.kind == PK_AIRBAND_PAGE_ACT_TUNE)
        station=s_page_list.stations.rows[action.station_index];
    portEXIT_CRITICAL(&s_lock);
#ifdef PK_AIRBAND_DOC22_UI
    if (kp_open) {
        if (tap) (void)home_keypad_release(tap_x, tap_y);
        return;
    }
    if (s_home_scrubbing) {
        s_home_scrubbing = false;
        pk_airband_recording_row_release();
        return;
    }
    const bool play_recording = tap && s_home_press_recording && home_recording_press_has_media();
    home_finish_audio_press(play_recording || archive || action.kind == PK_AIRBAND_PAGE_ACT_MUTE ||
                            (sound == PK_AIRBAND_PAGE_ACT_MUTE && !sound_playback));
    if (sound != PK_AIRBAND_PAGE_ACT_NONE) {
        if (sound_playback == home_sound_playback())
            (void)pk_airband_volume_control_apply(sound_playback, sound);
        return;
    }
    s_home_press_recording = false;
    if (play_recording) {
        pk_airband_recording_row_activate(s_home_press_id);
        return;
    }
    if (archive) {
        pk_ui_set_mode(PK_UI_MODE_AIRBAND_RECORDINGS);
        pk_airband_recordings_page_open();
        return;
    }
#endif
    if (action.kind == PK_AIRBAND_PAGE_ACT_NONE) return;
    if (action.kind == PK_AIRBAND_PAGE_ACT_RECORD) {
        pk_airband_record_status_t rec;
        pk_airband_record_get(&rec);
#ifdef PK_AIRBAND_DOC22_UI
        if (!rec.started || rec.sd_missing || (rec.stopping && !rec.enabled)) return;
#endif
        (void)pk_airband_record_set_enabled(!rec.enabled);
        return;
    }
    if (action.kind == PK_AIRBAND_PAGE_ACT_MANUAL_FREQUENCY) {
#ifdef PK_AIRBAND_DOC22_UI
        uint32_t channel = 0, carrier = 0;
        if (!pk_airband_get_confirmed_channel(&channel, &carrier)) {
            pk_airband_local_tune_status_t tune;
            if (pk_airband_get_local_tune_status(&tune)) {
                channel = tune.confirmed_channel_khz;
                carrier = tune.confirmed_carrier_hz;
            }
        }
        open_manual_frequency(channel, carrier);
#else
        pk_airband_control_status_t ctl = {0};
        pk_airband_state_t state = {0};
        const bool have_ctl = pk_airband_control_get(&ctl);
        const bool have_state = pk_airband_get(&state);
        const uint32_t hz = have_ctl ? ctl.requested_hz
                            : have_state ? state.frequency_hz : 121500000u;
        open_manual_frequency(have_ctl ? ctl.requested_channel_khz : 0, hz);
#endif
        return;
    }
    if (action.kind == PK_AIRBAND_PAGE_ACT_AUTHORIZE_PHONE) {
        const bool active = ble_gatt_airband_owner_window_toggle();
        ESP_LOGI(TAG, "local AIRBAND phone owner enrollment %s",
                 active ? "authorized" : "cancelled");
        return;
    }
    if (action.kind == PK_AIRBAND_PAGE_ACT_TUNE) {
#ifdef PK_AIRBAND_DOC22_UI
        home_request_channel(station.channel_khz, &station);
#else
        const bool ok = pk_airband_set_channel(station.channel_khz);
        ESP_LOGI(TAG, "station tap: %s %lu Hz -> %s", station.label,
                     (unsigned long)station.frequency_hz,
                     ok ? "tuned" : "rejected");
#endif
        return;
    }
    pk_airband_control_status_t ctl = {0};
    uint32_t volume_feedback_started = 0;
    if (action.kind == PK_AIRBAND_PAGE_ACT_VOLUME_DOWN ||
        action.kind == PK_AIRBAND_PAGE_ACT_VOLUME_UP) {
        volume_feedback_started = (uint32_t)xTaskGetTickCount();
        s_volume_feedback_action = action.kind;
        s_volume_feedback_started = volume_feedback_started;
        s_volume_feedback_active = true;
    }
    if (!pk_airband_control_get(&ctl)) return;
    if (action.kind == PK_AIRBAND_PAGE_ACT_MUTE) {
#ifdef PK_AIRBAND_DOC22_UI
        xSemaphoreTake(s_home_audio_lock, portMAX_DELAY);
        s_home_may_listen = false;
        pk_airband_control_get(&ctl);
        const bool was_playback = home_sound_playback();
        if (was_playback) pk_airband_playback_stop();
        pk_airband_set_speaker_muted(was_playback ? false : !ctl.speaker_muted);
#else
        pk_airband_set_speaker_muted(!ctl.speaker_muted);
#endif
#ifdef PK_AIRBAND_DOC22_UI
        xSemaphoreGive(s_home_audio_lock);
#endif
    } else if (action.kind == PK_AIRBAND_PAGE_ACT_VOLUME_DOWN) {
        const uint8_t volume = ctl.speaker_volume > 5
                                   ? ctl.speaker_volume - 5 : 0;
        pk_airband_set_speaker_volume(volume);
        s_volume_popup_value = volume;
        s_volume_popup_started = volume_feedback_started;
        s_volume_popup_active = true;
    } else if (action.kind == PK_AIRBAND_PAGE_ACT_VOLUME_UP) {
        const uint8_t volume = ctl.speaker_volume < 95
                                   ? ctl.speaker_volume + 5 : 100;
        pk_airband_set_speaker_volume(volume);
        s_volume_popup_value = volume;
        s_volume_popup_started = volume_feedback_started;
        s_volume_popup_active = true;
    }
}
#endif
