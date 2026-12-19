/*
 * cc -std=gnu11 -ffunction-sections -fdata-sections -DPK_SIM_BUILD -DCONFIG_PK_BOARD_PROFILE_V5=1 \
 *   -Wl,$(if [ "$(uname -s)" = Darwin ]; then echo -dead_strip; else echo --gc-sections; fi) \
 *   -I firmware/test/host_stubs -I firmware/main -I firmware/components/adsb_link_codec \
 *   firmware/test/test_rf_v5_settings_touch.c -o /tmp/test_pk_rf_v5_settings_touch
 */
#include "../main/settings_draw.c"
#include <assert.h>

static pk_rf_v5_status_t rf = {.supported = true, .requested_known = true};
static int action = -1;
static int value = -1;

void pk_adsb_rf_v5_status_get(pk_rf_v5_status_t *out) { *out = rf; }
int pk_thresh_1090_get(void) { return 600; }
bool ble_gatt_raw_uat_enabled(void) { return false; }
const char *pk_i18n_text(pk_tr_id_t id) { (void)id; return "text"; }
int pk_aa_text_width(const char *s, pk_aa_size_t size)
{
    (void)size;
    return (int)strlen(s) * 11;
}
int pk_aa_puts(uint16_t *fb, int fb_w, int fb_h, int x, int y, const char *s,
               uint16_t color, pk_aa_size_t size)
{
    (void)fb; (void)fb_w; (void)x; (void)color;
    assert(y >= 0 && y < fb_h);
    return pk_aa_text_width(s, size);
}
void pk_pfd_fill_round_rect(uint16_t *fb, int x0, int y0, int x1, int y1,
                            int radius, uint16_t color)
{
    (void)fb; (void)x0; (void)x1; (void)radius; (void)color;
    assert(y0 >= 0 && y1 <= PK_DISPLAY_H);
}
void pk_gfx_draw_round_rect_border(uint16_t *fb, int x0, int y0, int x1, int y1,
                                   int radius, int thickness, uint16_t color)
{
    (void)fb; (void)x0; (void)y0; (void)x1; (void)y1; (void)radius; (void)thickness; (void)color;
}
void pk_settings_apply(int row, int selected) { action = row; value = selected; }

static void tap(int row, int option)
{
    const row_hit_t h = s_hit[row];
    assert(h.kind != 0);
    const int x = h.x0 + option * h.w + h.w / 2;
    const int y = (h.y0 + h.y1) / 2;
    assert(pk_settings_page_touch(x, y));
    pk_settings_page_touch_up();
}

int main(void)
{
    hit_set(PK_SETTINGS_ROW_RECEIVERS, 3, SET_CTL_R - 112, 112, 0, 200);
    tap(PK_SETTINGS_ROW_RECEIVERS, 0);
    assert(s_rf_view && s_rf_channel == 0 && action == -1);

    rf_settings_render(NULL);
    tap(PK_SETTINGS_RF_SOURCE, 1);
    assert(action == PK_SETTINGS_RF_SOURCE && value == 1);

    tap(SET_RF_TAB, 1);
    assert(s_rf_channel == 1 && !s_hit[PK_SETTINGS_RF_SOURCE].kind);
    rf_settings_render(NULL);
    tap(PK_SETTINGS_RF_GAIN + 1, 0);
    assert(action == PK_SETTINGS_RF_GAIN + 1 && value == 0);
    tap(PK_SETTINGS_ROW_ANT_ADV, 0);
    assert(action == PK_SETTINGS_ROW_ANT_ADV);

    tap(SET_RF_TAB, 2);
    rf_settings_render(NULL);
    assert(s_rf_channel == 2 && !s_hit[PK_SETTINGS_RF_BIAS + 1].kind);
    tap(PK_SETTINGS_ROW_RAW_UAT, 1);
    assert(action == PK_SETTINGS_ROW_RAW_UAT && value == 1);
    tap(SET_RF_BACK, 0);
    assert(!s_rf_view && !s_hit[PK_SETTINGS_ROW_RAW_UAT].kind);
    return 0;
}
