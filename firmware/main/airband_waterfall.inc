/* V5 航空电台子页。像素列保存该频段内最强的实测值及其实际频道。 */
enum { WF_X = 18, WF_Y = 143, WF_COLS = 761, WF_ROWS = 6, WF_ROW_H = 23,
       WF_CARD_Y = 365, WF_CARD_W = 232 };
typedef struct {
    uint32_t seconds_plus_one;
    uint16_t channel_offset;
    int16_t dbm_x2;

} wf_cell_t;
typedef struct {
    uint32_t round;
    wf_cell_t cells[WF_COLS];
} wf_row_t;
static wf_row_t *s_wf_rows; /* 仅在打开时分配于外部 RAM。 */
static pk_airband_scan_status_t s_wf_status;
static uint32_t s_wf_after, s_wf_round;
static bool s_wf_gap, s_wf_start_failed, s_wf_tune_failed;
static uint32_t s_wf_owned_session;
static const wf_cell_t *s_wf_peaks[3];
static uint32_t s_wf_press_channel, s_wf_press_session;
static bool s_wf_press_scanning;

static void wf_refresh(void)
{
    pk_airband_scan_sample_t batch[16];
    pk_airband_scan_status_t status;
    size_t n = pk_airband_scan_read(s_wf_after, batch, 16, &status);
    if (status.session != s_wf_status.session) {
        memset(s_wf_rows, 0, WF_ROWS * sizeof(*s_wf_rows));
        s_wf_after = s_wf_round = 0;
        s_wf_gap = false;
        n = pk_airband_scan_read(0, batch, 16, &status);
    }
    s_wf_status = status;
    s_wf_gap |= status.gap || (!s_wf_after && n && batch[0].round > 1);
    for (size_t i = 0; i < n; ++i) {
        const pk_airband_scan_sample_t *s = &batch[i];
        s_wf_after = s->seq;
        if (!s->round || status.end_hz <= status.start_hz ||
            s->carrier_hz < status.start_hz || s->carrier_hz > status.end_hz) continue;
        wf_row_t *row = &s_wf_rows[s->round % WF_ROWS];
        if (row->round != s->round) {
            memset(row, 0, sizeof(*row));
            row->round = s->round;
        }
        s_wf_round = s->round;
        if (!s->valid) continue;
        size_t x = (uint64_t)(s->carrier_hz - status.start_hz) * (WF_COLS - 1) /
                   (status.end_hz - status.start_hz);
        wf_cell_t *cell = &row->cells[x];
        if (cell->seconds_plus_one && cell->dbm_x2 > s->rssi_dbm_x2) continue;
        cell->dbm_x2 = s->rssi_dbm_x2;
        cell->channel_offset = s->channel_khz >= 118000 && s->channel_khz <= 137000 ?
            s->channel_khz - 118000 + 1 : 0;
        cell->seconds_plus_one = (uint32_t)(s->time_ms / 1000) + 1;
    }
}

static uint16_t wf_color(int dbm_x2)
{
    int level = dbm_x2 + 240; /* -120 至 -40 dBm 的连续色阶 */
    if (level < 0) level = 0;
    if (level > 160) level = 160;
    if (level < 80)
        return pk_rgb565(26 + level / 2, 47 + level, 108 + level / 2);
    return pk_rgb565(66 + (level - 80) * 2, 127 + level - 80, 148 - (level - 80));
}

static void wf_text(uint16_t *fb, int x, int y, const char *s, uint16_t color)
{
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x, y, s, color, PK_AA_S);
}

static void wf_rank(const wf_cell_t *cell)
{
    /* 同一频道只保留最近一轮的强度。调用方按新到旧扫描每列。 */
    if (!cell->channel_offset) return;
    for (size_t i = 0; i < 3; ++i) {
        const wf_cell_t *other = s_wf_peaks[i];
        if (other && other->channel_offset == cell->channel_offset) return;
        if (!other || cell->dbm_x2 > other->dbm_x2 ||
            (cell->dbm_x2 == other->dbm_x2 && cell->seconds_plus_one > other->seconds_plus_one)) {
            for (size_t j = 2; j > i; --j) s_wf_peaks[j] = s_wf_peaks[j-1];
            s_wf_peaks[i] = cell;
            return;
        }
    }
}

static void wf_draw(uint16_t *fb)
{
    const bool zh = pk_i18n_get_lang() == PK_LANG_ZH;
    if (!s_wf_rows) {
#ifdef PK_SIM_BUILD
        s_wf_rows = calloc(WF_ROWS, sizeof(*s_wf_rows));
#else
        s_wf_rows = heap_caps_calloc(WF_ROWS, sizeof(*s_wf_rows), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#endif
    }
    if (s_wf_rows) wf_refresh();
    const bool scanning = s_wf_status.scanning;
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, 18, 60,
               zh ? "射频扫描图" : "RF waterfall", home_ink(), PK_AA_M);
    home_button(fb, 480, HOME_BAR_Y0, 670, HOME_BAR_Y1, scanning ?
        (zh ? "停止并回原台" : "Stop + restore") :
        (zh ? "开始扫描" : "Start scan"), scanning);
    home_button(fb, 683, HOME_BAR_Y0, 785, HOME_BAR_Y1, zh ? "返回" : "Back", false);
    char text[100];
    snprintf(text, sizeof(text), "%s  %s", scanning ? (zh ? "扫描中" : "Scanning") :
             (zh ? "已停止" : "Stopped"), zh ? "最新在上 · 每行一次扫描" : "Newest at top · one sweep per row");
    wf_text(fb, WF_X, 103, text, home_ink());
    wf_text(fb, 500, 103, zh ? "黑色：无测量" : "Black: no measurement", home_sub());
    const uint16_t empty = pk_rgb565(4, 9, 12);
    bool ranked[WF_COLS] = {0};
    memset(s_wf_peaks, 0, sizeof(s_wf_peaks));
    pk_airband_control_status_t ctl = {0};
    const bool have_ctl = pk_airband_control_get(&ctl);
    for (unsigned r = 0; r < WF_ROWS; ++r) {
        const int y = WF_Y + r * WF_ROW_H;
        pk_pfd_fill_rect(fb, WF_X, y, WF_X + WF_COLS, y + WF_ROW_H - 1, empty);
        if (!s_wf_rows || s_wf_round <= r) continue;
        const wf_row_t *row = &s_wf_rows[(s_wf_round - r) % WF_ROWS];
        if (row->round != s_wf_round - r) continue;
        for (int x = 0; x < WF_COLS; ++x) {
            const wf_cell_t *c = &row->cells[x];
            if (!c->seconds_plus_one) continue;
            pk_pfd_draw_line(fb, WF_X+x, y, WF_X+x, y+WF_ROW_H-2, wf_color(c->dbm_x2));
            if (!ranked[x] && have_ctl && c->dbm_x2 >= ctl.squelch_open_dbm_x2)
                wf_rank(c);
            ranked[x] = true;
        }
    }
    const uint32_t lo = s_wf_status.start_hz, hi = s_wf_status.end_hz;
    if (lo && hi) {
        snprintf(text, sizeof(text), "%.3f MHz", lo / 1e6);
        wf_text(fb, WF_X, 286, text, home_sub());
        snprintf(text, sizeof(text), "%.3f MHz", hi / 1e6);
        wf_text(fb, 780 - pk_aa_text_width(text, PK_AA_S), 286, text, home_sub());
    }
    wf_text(fb, 265, 286, "-120", home_sub());
    for (int i = 0; i <= 160; ++i)
        pk_pfd_draw_line(fb, 316+i, 291, 316+i, 301, wf_color(i-240));
    wf_text(fb, 483, 286, "-40 dBm", home_sub());
    wf_text(fb, WF_X, 331, zh ? "强信号 · 点选收听" : "Strong signals · tap to listen", home_ink());
    if (s_wf_gap) wf_text(fb, 520, 331, zh ? "部分数据缺失" : "History has gaps", col_amber());
    for (unsigned i = 0; i < 3; ++i) {
        const wf_cell_t *p = s_wf_peaks[i];
        if (!p) continue;
        const int x = WF_X + i*(WF_CARD_W+12);
        const unsigned ch = 118000u + p->channel_offset - 1u;
        home_panel(fb, x, WF_CARD_Y, x+WF_CARD_W, WF_CARD_Y+67, 8, home_line(), home_dial());
        snprintf(text, sizeof(text), "%u.%03u MHz", ch/1000, ch%1000);
        wf_text(fb, x+12, WF_CARD_Y+6, text, home_ink());
        long long age = (long long)(s_wf_status.now_ms / 1000) - (p->seconds_plus_one - 1u);
        snprintf(text, sizeof(text), "%.1f dBm  ·  %lld %s", p->dbm_x2 / 2.0,
                 age < 0 ? 0 : age, zh ? "秒前" : "s ago");
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x+12, WF_CARD_Y+36, text, home_sub(), PK_AA_XS);
    }
    if (!s_wf_peaks[0])
        wf_text(fb, WF_X, WF_CARD_Y+9, zh ? "尚无强信号" : "No strong signals yet", home_sub());
    if (!s_wf_rows || s_wf_start_failed || s_wf_tune_failed)
        wf_text(fb, WF_X, 443, !s_wf_rows ? (zh ? "内存不足" : "Out of memory") :
                s_wf_tune_failed ? (zh ? "调台失败" : "Tune failed") :
                (zh ? "扫描启动失败" : "Scan could not start"), col_amber());
}

static uint32_t wf_channel_at(int x, int y)
{
    const wf_cell_t *cell = NULL;
    if (y >= WF_CARD_Y && y < WF_CARD_Y+67 && x >= WF_X) {
        unsigned i = (x-WF_X)/(WF_CARD_W+12);
        if (i < 3 && (x-WF_X)%(WF_CARD_W+12) < WF_CARD_W) cell = s_wf_peaks[i];
    } else if (s_wf_rows && x >= WF_X && x < WF_X+WF_COLS && y >= WF_Y &&
               y < WF_Y + WF_ROWS*WF_ROW_H && (y-WF_Y)%WF_ROW_H < WF_ROW_H-1) {
        unsigned r = (y-WF_Y)/WF_ROW_H;
        if (s_wf_round > r) {
            wf_row_t *row = &s_wf_rows[(s_wf_round-r)%WF_ROWS];
            if (row->round == s_wf_round-r) cell = &row->cells[x-WF_X];
        }
    }
    return cell && cell->seconds_plus_one && cell->channel_offset ? 117999u + cell->channel_offset : 0;
}
