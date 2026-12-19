/*
 * pk_map_sheet.c — V5 APP V3.0 Unified Map Right Context Sheet.
 */
#include "pk_map_sheet.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "adsb_drawer.h"
#include "airband.h"
#include "aircraft_db.h"
#include "airline_codes.h"
#include "apt_detail_page.h"
#include "display.h"
#include "geo.h"
#include "i18n.h"
#include "icao_country.h"
#include "keyboard_page.h"
#include "pfd_aa_text.h"
#include "pfd_draw.h"
#include "pfd_layout.h"
#include "pk_aero_db.h"
#include "pk_aviation_icons.h"
#include "pk_callsign.h"
#include "pk_ui_theme.h"
#include "search_page.h"
#include "traffic_geom.h"
#include "ui_state.h"

static const char *TAG = "map_sheet";

#define SHEET_TOP       PFD_BAR_BOT          /* 48 */
#define SHEET_BOT       PK_DISPLAY_H         /* 480 */
#define SHEET_SIDE_X0   (PK_DISPLAY_W - PK_MAP_SHEET_SIDE_W) /* 420 */
#define SHEET_FTR_H     44
#define SHEET_DRAG_SLOP 10

typedef enum {
    SFLT_ALL = 0,
    SFLT_APT,
    SFLT_NAV,
    SFLT_FIX,
} search_filter_t;

typedef enum {
    ATAB_INFO = 0,
    ATAB_RWY,
    ATAB_FREQ,
    ATAB_NEAR,
} apt_tab_t;

typedef struct {
    int  x0, y0, x1, y1;
    int  action;
    int  arg;
} hit_rect_t;

enum {
    ACT_NONE = 0,
    ACT_CLOSE,
    ACT_EXPAND,
    ACT_BACK_SEARCH,
    ACT_OPEN_KBD,
    ACT_CLEAR_QUERY,
    ACT_RECENT_CHIP,
    ACT_FILTER_TAB,
    ACT_SEARCH_ROW,
    ACT_SEARCH_LOC,
    ACT_APT_TAB,
    ACT_FREQ_TUNE,
    ACT_APT_CENTER,
    ACT_APT_FULLMAP,
    ACT_NEAR_NAV,
    ACT_NEAR_ADSB,
    ACT_ADSB_BIND,
    ACT_ADSB_FULLMAP,
    ACT_NAV_CENTER,
    ACT_NAV_FULLMAP,
};

typedef struct {
    bool     valid;
    uint32_t idx;
    char     icao[8];
    char     iata[6];
    char     country[4];
    char     name[PK_APT_DETAIL_NAME_MAX];
    char     city[PK_APT_DETAIL_NAME_MAX];
    double   lat, lon;
    int16_t  elev_ft;
    uint16_t longest_rwy_ft;
    uint8_t  ctrl;
    uint8_t  type;
    int      n_rwy;
    pk_apt_rwy_item_t rwy[PK_APT_DETAIL_RWY_MAX];
    int16_t  rwy_thr_ft[PK_APT_DETAIL_RWY_MAX];
    int      n_freq;
    pk_apt_freq_item_t freq[PK_APT_DETAIL_FREQ_MAX];
    /* Cached nearby navaids around this airport (loaded once on open). */
    int      n_near_nav;
    struct {
        uint32_t idx;
        char     ident[8];
        char     name[32];
        uint8_t  type;
        uint32_t freq_khz;
        double   dist_nm;
        double   brg_deg;
    } near_nav[6];
} apt_snap_t;

typedef struct {
    bool     valid;
    bool     is_fix;
    uint32_t idx;
    char     ident[8];
    char     name[48];
    uint8_t  sub_type;
    uint32_t freq_khz;
    double   lat, lon;
} nav_snap_t;

static pk_map_sheet_host_t s_host;
static pk_msheet_view_t    s_view = PK_MSHEET_NONE;
static bool                s_expanded;
static bool                s_from_search;
static search_filter_t     s_filter = SFLT_ALL;
static apt_tab_t           s_apt_tab = ATAB_INFO;
static char                s_query[PK_SEARCH_QUERY_MAX + 1];
static double              s_last_ref_lat = 23.1291, s_last_ref_lon = 113.2644;

/* Selection & collapsed resume state. */
static pk_msheet_view_t    s_resume_view = PK_MSHEET_NONE;
static uint32_t            s_resume_idx;
static bool                s_resume_is_fix;
static double              s_sel_lat, s_sel_lon;
static bool                s_sel_valid;
static char                s_sel_code[16];
static uint32_t            s_adsb_icao;

/* Scroll & press state. */
static int   s_scroll_y;
static int   s_scroll_max;
static int   s_body_y0, s_body_y1;
static bool  s_press_owned;
static bool  s_dragging;
static int   s_down_x, s_down_y, s_last_y;

/* Large snapshots live in PSRAM to keep internal .bss near 0. */
EXT_RAM_BSS_ATTR static apt_snap_t        s_apt;
EXT_RAM_BSS_ATTR static nav_snap_t        s_nav;
EXT_RAM_BSS_ATTR static pk_search_item_t  s_sitems[PK_SEARCH_MAX_RESULTS];
EXT_RAM_BSS_ATTR static char              s_shist[PK_SEARCH_HIST_MAX][PK_SEARCH_QUERY_MAX + 1];
EXT_RAM_BSS_ATTR static hit_rect_t        s_hits[96];
static int s_n_hits;

static bool is_zh(void) { return pk_i18n_get_lang() == PK_LANG_ZH; }

static void add_hit(int x0, int y0, int x1, int y1, int action, int arg)
{
    if (s_n_hits >= (int)(sizeof(s_hits) / sizeof(s_hits[0]))) return;
    if (x0 >= x1 || y0 >= y1) return;
    s_hits[s_n_hits++] = (hit_rect_t){ x0, y0, x1, y1, action, arg };
}

static void draw_text_clip(uint16_t *fb, int x, int y, int max_w,
                           const char *s, uint16_t col, pk_aa_size_t sz)
{
    if (!s || !s[0] || max_w <= 6) return;
    if (pk_aa_text_width(s, sz) <= max_w) {
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x, y, s, col, sz);
        return;
    }
    const int dots_w = pk_aa_text_width("..", sz);
    char tmp[80];
    size_t out = 0;
    int w = 0;
    for (const char *p = s; *p && out + 7 < sizeof(tmp); ) {
        int n = 1;
        unsigned char c = (unsigned char)*p;
        if      ((c & 0xE0) == 0xC0) n = 2;
        else if ((c & 0xF0) == 0xE0) n = 3;
        else if ((c & 0xF8) == 0xF0) n = 4;
        char one[5] = {0};
        memcpy(one, p, (size_t)n);
        int cw = pk_aa_text_width(one, sz);
        if (w + cw + dots_w > max_w) break;
        memcpy(tmp + out, one, (size_t)n);
        out += (size_t)n;
        w += cw;
        p += n;
    }
    tmp[out++] = '.';
    tmp[out++] = '.';
    tmp[out] = '\0';
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x, y, tmp, col, sz);
}

static void draw_pill(uint16_t *fb, int x0, int y0, int x1, int y1, int r,
                      uint16_t bg, uint16_t border, const char *txt,
                      uint16_t fg, pk_aa_size_t sz)
{
    pk_pfd_fill_round_rect(fb, x0, y0, x1, y1, r, bg);
    pk_gfx_draw_round_rect_border(fb, x0, y0, x1, y1, r, 1, border);
    if (txt && txt[0]) {
        const int tw = pk_aa_text_width(txt, sz);
        const int th = pk_aa_cell_h(sz);
        const int avail = (x1 - x0) - 8;
        int tx = x0 + ((x1 - x0) - (tw < avail ? tw : avail)) / 2;
        int ty = y0 + ((y1 - y0) - th) / 2;
        draw_text_clip(fb, tx, ty, avail, txt, fg, sz);
    }
}

static void format_flight_label(const aircraft_t *ac, char *out, size_t cap)
{
    if (ac->have_callsign) {
        const char *fnum = NULL;
        const pk_airline_t *al = pk_airline_from_callsign(ac->callsign, &fnum);
        if (al && al->iata2 && al->iata2[0] && fnum && fnum[0]) {
            snprintf(out, cap, "%s%s", al->iata2, fnum);
            return;
        }
    }
    pk_callsign_display(ac->have_callsign, ac->callsign,
                        pk_aircraft_registration(ac->icao24), ac->icao24, out, cap);
}

static const char *navaid_type_tag(uint8_t t)
{
    switch (t) {
    case 1: return "VOR";
    case 2: return "VOR/DME";
    case 3: return "VORTAC";
    case 4: return "TACAN";
    case 5: return "DME";
    case 6: return "NDB";
    case 7: return "NDB/DME";
    default: return "NAV";
    }
}

static void format_coord(char *out, size_t cap, double deg, char pos_c, char neg_c)
{
    char hemi = (deg < 0.0) ? neg_c : pos_c;
    double a = fabs(deg);
    int d = (int)a;
    double m = (a - (double)d) * 60.0;
    snprintf(out, cap, "%d %04.1f'%c", d, m, hemi);
}

static void load_airport_snap(uint32_t apt_idx)
{
    memset(&s_apt, 0, sizeof(s_apt));
    s_apt.idx = apt_idx;
    pk_aero_airport_t a;
    if (!pk_aero_db_airport_get(apt_idx, &a)) return;
    s_apt.valid = true;
    snprintf(s_apt.icao, sizeof(s_apt.icao), "%s", a.icao[0] ? a.icao : a.iata);
    snprintf(s_apt.iata, sizeof(s_apt.iata), "%s", a.iata);
    snprintf(s_apt.country, sizeof(s_apt.country), "%s", a.country);
    snprintf(s_apt.name, sizeof(s_apt.name), "%s", a.name ? a.name : "");
    snprintf(s_apt.city, sizeof(s_apt.city), "%s", a.city ? a.city : "");
    s_apt.lat = a.lat;
    s_apt.lon = a.lon;
    s_apt.elev_ft = a.elev_ft;
    s_apt.longest_rwy_ft = a.longest_rwy_ft;
    s_apt.ctrl = a.ctrl;
    s_apt.type = a.type;

    uint32_t first = 0, count = 0;
    if (pk_aero_db_airport_runways(apt_idx, &first, &count)) {
        for (uint32_t i = 0; i < count && s_apt.n_rwy < PK_APT_DETAIL_RWY_MAX; ++i) {
            pk_aero_rwy_dir_t r;
            if (!pk_aero_db_rwy_dir_get(first + i, &r)) continue;
            pk_apt_rwy_item_t *e = &s_apt.rwy[s_apt.n_rwy];
            snprintf(e->desig, sizeof(e->desig), "%s", r.designator);
            e->length_ft      = r.length_ft;
            e->width_ft       = r.width_ft;
            e->surface        = r.surface;
            e->has_bearing    = r.has_bearing;
            e->mag_bearing_dd = r.mag_bearing_dd;
            e->has_coord      = r.has_coord;
            s_apt.rwy_thr_ft[s_apt.n_rwy] = r.thr_elev_ft;
            s_apt.n_rwy++;
        }
    }
    if (pk_aero_db_airport_freqs(apt_idx, &first, &count)) {
        for (uint32_t i = 0; i < count && s_apt.n_freq < PK_APT_DETAIL_FREQ_MAX; ++i) {
            pk_aero_freq_t f;
            char call[PK_APT_DETAIL_CALL_MAX];
            if (!pk_aero_db_freq_get_copy(first + i, &f, call, sizeof(call))) continue;
            pk_apt_freq_item_t *e = &s_apt.freq[s_apt.n_freq++];
            e->freq_khz = f.freq_khz;
            e->service  = f.service;
            snprintf(e->callsign, sizeof(e->callsign), "%s", call);
        }
        pk_apt_freq_sort(s_apt.freq, s_apt.n_freq);
    }

    pk_aero_near_t near[6];
    int nn = pk_aero_db_nearest_navaids(a.lat, a.lon, near, 6);
    for (int i = 0; i < nn && s_apt.n_near_nav < 6; ++i) {
        pk_aero_navaid_t nv;
        if (!pk_aero_db_navaid_get(near[i].idx, &nv)) continue;
        int k = s_apt.n_near_nav++;
        s_apt.near_nav[k].idx      = near[i].idx;
        s_apt.near_nav[k].type     = nv.type;
        s_apt.near_nav[k].freq_khz = nv.freq_khz;
        s_apt.near_nav[k].dist_nm  = near[i].dist_nm;
        s_apt.near_nav[k].brg_deg  = near[i].brg_deg;
        snprintf(s_apt.near_nav[k].ident, sizeof(s_apt.near_nav[k].ident), "%s", nv.ident);
        snprintf(s_apt.near_nav[k].name, sizeof(s_apt.near_nav[k].name), "%s", nv.name ? nv.name : "");
    }
}

static void load_navaid_snap(bool is_fix, uint32_t idx)
{
    memset(&s_nav, 0, sizeof(s_nav));
    s_nav.is_fix = is_fix;
    s_nav.idx    = idx;
    if (is_fix) {
        pk_aero_fix_t fx;
        if (!pk_aero_db_fix_get(idx, &fx)) return;
        s_nav.valid    = true;
        s_nav.sub_type = fx.scope;
        s_nav.lat      = fx.lat;
        s_nav.lon      = fx.lon;
        snprintf(s_nav.ident, sizeof(s_nav.ident), "%s", fx.ident);
        snprintf(s_nav.name, sizeof(s_nav.name), "%s", fx.name ? fx.name : "");
    } else {
        pk_aero_navaid_t nv;
        if (!pk_aero_db_navaid_get(idx, &nv)) return;
        s_nav.valid    = true;
        s_nav.sub_type = nv.type;
        s_nav.freq_khz = nv.freq_khz;
        s_nav.lat      = nv.lat;
        s_nav.lon      = nv.lon;
        snprintf(s_nav.ident, sizeof(s_nav.ident), "%s", nv.ident);
        snprintf(s_nav.name, sizeof(s_nav.name), "%s", nv.name ? nv.name : "");
    }
}

/* ── Public Lifecycle ─────────────────────────────────────────────── */
void pk_map_sheet_set_host(const pk_map_sheet_host_t *host)
{
    if (host) s_host = *host;
}

static void on_kbd_commit(const char *text)
{
    char clean[PK_SEARCH_QUERY_MAX + 1];
    pk_search_norm_query(text ? text : "", clean, sizeof(clean));
    snprintf(s_query, sizeof(s_query), "%s", clean);
    if (s_query[0]) pk_search_record_history(s_query);
    s_scroll_y = 0;
    pk_search_submit_query(s_query, s_last_ref_lat, s_last_ref_lon, true);
}

void pk_map_sheet_open_search(double ref_lat, double ref_lon)
{
    s_last_ref_lat = ref_lat;
    s_last_ref_lon = ref_lon;
    s_view = PK_MSHEET_SEARCH;
    s_scroll_y = 0;
    pk_search_submit_query(s_query, ref_lat, ref_lon, true);
}

void pk_map_sheet_open_airport(uint32_t apt_idx, double ref_lat, double ref_lon, bool from_search)
{
    s_last_ref_lat = ref_lat;
    s_last_ref_lon = ref_lon;
    s_from_search  = from_search;
    load_airport_snap(apt_idx);
    s_view    = PK_MSHEET_AIRPORT;
    s_apt_tab = ATAB_INFO;
    s_scroll_y = 0;
    s_adsb_icao = 0;
    if (s_apt.valid) {
        s_sel_valid = true;
        s_sel_lat   = s_apt.lat;
        s_sel_lon   = s_apt.lon;
        snprintf(s_sel_code, sizeof(s_sel_code), "%s", s_apt.icao);
        s_resume_view = PK_MSHEET_AIRPORT;
        s_resume_idx  = apt_idx;
        if (s_host.focus_target) {
            s_host.focus_target(s_apt.lat, s_apt.lon, 11, !s_expanded);
        }
    }
}

void pk_map_sheet_open_navaid(bool is_fix, uint32_t idx, double ref_lat, double ref_lon, bool from_search)
{
    s_last_ref_lat = ref_lat;
    s_last_ref_lon = ref_lon;
    s_from_search  = from_search;
    load_navaid_snap(is_fix, idx);
    s_view = PK_MSHEET_NAVAID;
    s_scroll_y = 0;
    s_adsb_icao = 0;
    if (s_nav.valid) {
        s_sel_valid = true;
        s_sel_lat   = s_nav.lat;
        s_sel_lon   = s_nav.lon;
        snprintf(s_sel_code, sizeof(s_sel_code), "%s", s_nav.ident);
        s_resume_view   = PK_MSHEET_NAVAID;
        s_resume_idx    = idx;
        s_resume_is_fix = is_fix;
        if (s_host.focus_target) {
            s_host.focus_target(s_nav.lat, s_nav.lon, 11, !s_expanded);
        }
    }
}

void pk_map_sheet_open_adsb(uint32_t icao24)
{
    s_adsb_icao   = icao24;
    s_view        = PK_MSHEET_ADSB;
    s_resume_view = PK_MSHEET_ADSB;
    s_scroll_y    = 0;
    s_sel_valid   = false;
    snprintf(s_sel_code, sizeof(s_sel_code), "%06lX", (unsigned long)icao24);
}

void pk_map_sheet_close(bool clear_selection)
{
    s_view     = PK_MSHEET_NONE;
    s_expanded = false;
    s_scroll_y = 0;
    if (clear_selection) {
        s_sel_valid   = false;
        s_resume_view = PK_MSHEET_NONE;
        s_adsb_icao   = 0;
    }
}

bool pk_map_sheet_restore(void)
{
    if (s_resume_view == PK_MSHEET_AIRPORT) {
        pk_map_sheet_open_airport(s_resume_idx, s_last_ref_lat, s_last_ref_lon, s_from_search);
        return true;
    }
    if (s_resume_view == PK_MSHEET_NAVAID) {
        pk_map_sheet_open_navaid(s_resume_is_fix, s_resume_idx, s_last_ref_lat, s_last_ref_lon, s_from_search);
        return true;
    }
    if (s_resume_view == PK_MSHEET_ADSB && s_adsb_icao != 0) {
        pk_map_sheet_open_adsb(s_adsb_icao);
        return true;
    }
    return false;
}

bool pk_map_sheet_is_open(void)     { return s_view != PK_MSHEET_NONE; }
bool pk_map_sheet_is_expanded(void) { return s_view != PK_MSHEET_NONE && s_expanded; }

int pk_map_sheet_left_x(void)
{
    if (s_view == PK_MSHEET_NONE) return PK_DISPLAY_W;
    return s_expanded ? 0 : SHEET_SIDE_X0;
}

bool pk_map_sheet_has_resume(char *out_label, size_t cap)
{
    if (s_view != PK_MSHEET_NONE || s_resume_view == PK_MSHEET_NONE || !s_sel_code[0])
        return false;
    if (out_label && cap > 0) {
        snprintf(out_label, cap, "%s  %s >", s_sel_code, is_zh() ? "详情" : "INFO");
    }
    return true;
}

bool pk_map_sheet_selected_target(double *out_lat, double *out_lon,
                                  char *out_code, size_t code_cap,
                                  uint32_t *out_adsb_icao)
{
    if (out_adsb_icao) *out_adsb_icao = s_adsb_icao;
    if (s_adsb_icao != 0) {
        if (out_code && code_cap > 0) snprintf(out_code, code_cap, "%s", s_sel_code);
        return true;
    }
    if (!s_sel_valid) return false;
    if (out_lat) *out_lat = s_sel_lat;
    if (out_lon) *out_lon = s_sel_lon;
    if (out_code && code_cap > 0) snprintf(out_code, code_cap, "%s", s_sel_code);
    return true;
}

/* ── Rendering Helpers ────────────────────────────────────────────── */
static void draw_metric_card(uint16_t *fb, const pk_theme_t *th,
                             int x0, int y0, int x1, int y1,
                             const char *key, const char *val, uint16_t val_col)
{
    if (y1 <= s_body_y0 || y0 >= s_body_y1) return;
    if (y0 < s_body_y0 || y1 > s_body_y1) return; /* clean full-card clip */
    pk_pfd_fill_round_rect(fb, x0, y0, x1, y1, 10, th->surface2);
    pk_gfx_draw_round_rect_border(fb, x0, y0, x1, y1, 10, 1, th->border);
    draw_text_clip(fb, x0 + 9, y0 + 7, (x1 - x0) - 16, key, th->muted, PK_AA_XS);
    draw_text_clip(fb, x0 + 9, y0 + 25, (x1 - x0) - 16, val, val_col, PK_AA_S);
}

static void draw_freq_card(uint16_t *fb, const pk_theme_t *th,
                           int x0, int y0, int x1, int y1,
                           const pk_apt_freq_item_t *f, int freq_idx)
{
    if (y0 < s_body_y0 || y1 > s_body_y1) return;
    const char *stag = pk_apt_service_tag(f->service);
    uint16_t sbg = th->accent_bg, sfg = th->accent;
    if (strcmp(stag, "TWR") == 0)       { sbg = th->deep; sfg = th->amber; }
    else if (strcmp(stag, "ATIS") == 0) { sbg = th->green_bg; sfg = th->green; }

    pk_gfx_draw_accent_card(fb, x0, y0, x1, y1, 10, 5, sfg, th->surface2, th->border);

    /* Service badge */
    draw_pill(fb, x0 + 11, y0 + 11, x0 + 61, y0 + 35, 6, sbg, sfg, stag, sfg, PK_AA_XS);

    /* Right side: Tune button (if valid VHF airband) + MHz value */
    uint32_t hz = 0;
    const bool tunable = pk_apt_airband_frequency_hz(f->freq_khz, &hz);
    int right_edge = x1 - 8;
    if (tunable) {
        const int bx0 = right_edge - 56;
        draw_pill(fb, bx0, y0 + 9, right_edge, y0 + 37, 8,
                  th->green_bg, th->green, is_zh() ? "收听" : "TUNE", th->green, PK_AA_XS);
        add_hit(bx0, y0 + 4, right_edge + 4, y1 - 4, ACT_FREQ_TUNE, freq_idx);
        right_edge = bx0 - 8;
    }

    char fbuf[16];
    pk_apt_format_freq(fbuf, sizeof(fbuf), f->freq_khz);
    const int fw = pk_aa_text_width(fbuf, PK_AA_S);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, right_edge - fw, y0 + 14, fbuf, th->text, PK_AA_S);

    /* Callsign middle */
    int cx0 = x0 + 66;
    int cw = (right_edge - fw - 8) - cx0;
    if (cw > 24) {
        draw_text_clip(fb, cx0, y0 + 16, cw, f->callsign[0] ? f->callsign : stag,
                       th->muted, PK_AA_XS);
    }
}

/* ── View 1: Search & Nearby ──────────────────────────────────────── */
static void render_search_view(uint16_t *fb, const pk_theme_t *th, int x0, int w)
{
    const int x1 = x0 + w;
    const int pad = 10;

    /* Header (122 px): Title + Expand/Close | Search Box + Recent Chips | Type Filter Chips */
    const int hdr_h = 122;
    const int hdr_y1 = SHEET_TOP + hdr_h;
    pk_pfd_fill_rect(fb, x0, SHEET_TOP, x1, hdr_y1, th->topbar);
    pk_pfd_draw_line(fb, x0, hdr_y1 - 1, x1 - 1, hdr_y1 - 1, th->border);

    /* Top row: reflect whether showing Nearby or Search Results */
    const char *title = s_query[0]
        ? (is_zh() ? "搜索" : "SEARCH")
        : (is_zh() ? "附近" : "NEARBY");
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + pad, SHEET_TOP + 10, title, th->text, PK_AA_S);

    /* Expand & Close buttons */
    draw_pill(fb, x1 - 80, SHEET_TOP + 6, x1 - 46, SHEET_TOP + 34, 8,
              th->surface2, th->border, s_expanded ? "><" : "<>", th->text, PK_AA_XS);
    add_hit(x1 - 82, SHEET_TOP + 4, x1 - 44, SHEET_TOP + 36, ACT_EXPAND, 0);

    draw_pill(fb, x1 - 40, SHEET_TOP + 6, x1 - 8, SHEET_TOP + 34, 8,
              th->surface2, th->border, "X", th->text, PK_AA_XS);
    add_hit(x1 - 42, SHEET_TOP + 4, x1 - 4, SHEET_TOP + 36, ACT_CLOSE, 0);

    /* Row 2: Search input + Horizontal Recent Chips (APP V3.0 single-row pattern!) */
    const int sry0 = SHEET_TOP + 42, sry1 = sry0 + 34;
    int n_hist = pk_search_get_history(s_shist, 4);
    const bool show_hist = (s_query[0] == '\0' && n_hist > 0);
    int box_x1 = show_hist ? (x0 + (w * 46) / 100) : (x1 - pad);

    pk_pfd_fill_round_rect(fb, x0 + pad, sry0, box_x1, sry1, 9, th->surface2);
    pk_gfx_draw_round_rect_border(fb, x0 + pad, sry0, box_x1, sry1, 9, 1,
                                  s_query[0] ? th->accent : th->border);
    if (s_query[0]) {
        draw_text_clip(fb, x0 + pad + 10, sry0 + 8, (box_x1 - (x0 + pad)) - 42,
                       s_query, th->text, PK_AA_S);
        draw_pill(fb, box_x1 - 30, sry0 + 3, box_x1 - 3, sry1 - 3, 6,
                  th->surface, th->border, "X", th->muted, PK_AA_XS);
        add_hit(box_x1 - 34, sry0, box_x1, sry1, ACT_CLEAR_QUERY, 0);
        add_hit(x0 + pad, sry0, box_x1 - 34, sry1, ACT_OPEN_KBD, 0);
    } else {
        draw_text_clip(fb, x0 + pad + 10, sry0 + 10, (box_x1 - (x0 + pad)) - 16,
                       "ICAO / NAME...", th->muted, PK_AA_XS);
        add_hit(x0 + pad, sry0, box_x1, sry1, ACT_OPEN_KBD, 0);
    }

    if (show_hist) {
        int cx = box_x1 + 6;
        for (int i = 0; i < n_hist && cx + 50 < x1 - pad; ++i) {
            int cw = pk_aa_text_width(s_shist[i], PK_AA_XS) + 16;
            if (cw < 48) cw = 48;
            if (cx + cw > x1 - pad) break;
            draw_pill(fb, cx, sry0 + 2, cx + cw, sry1 - 2, 12,
                      th->surface2, th->border, s_shist[i], th->accent, PK_AA_XS);
            add_hit(cx, sry0, cx + cw, sry1, ACT_RECENT_CHIP, i);
            cx += cw + 5;
        }
    }

    /* Row 3: Type Filter Chips (ALL / APT / NAV / FIX) */
    const int fy0 = SHEET_TOP + 84, fy1 = fy0 + 30;
    const char *flbl[4] = {
        is_zh() ? "全部" : "ALL",
        is_zh() ? "机场" : "APT",
        is_zh() ? "导航台" : "NAV",
        is_zh() ? "航路点" : "FIX",
    };
    int fx = x0 + pad;
    const int fw = (w - pad * 2 - 18) / 4;
    for (int i = 0; i < 4; ++i) {
        bool sel = ((int)s_filter == i);
        draw_pill(fb, fx, fy0, fx + fw, fy1, 12,
                  sel ? th->accent_bg : th->surface2,
                  sel ? th->accent : th->border,
                  flbl[i], sel ? th->accent : th->muted, PK_AA_XS);
        add_hit(fx, fy0, fx + fw, fy1, ACT_FILTER_TAB, i);
        fx += fw + 6;
    }

    /* Body */
    s_body_y0 = hdr_y1;
    s_body_y1 = SHEET_BOT;
    pk_pfd_fill_rect(fb, x0, s_body_y0, x1, s_body_y1, th->surface);

    bool busy = false, no_db = false;
    int n_raw = pk_search_get_snapshot(s_sitems, PK_SEARCH_MAX_RESULTS, &busy, &no_db);

    if (busy) {
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + pad + 8, s_body_y0 + 24,
                   pk_i18n_text(PK_TR_SEARCH_BUSY), th->muted, PK_AA_S);
        s_scroll_max = 0;
        return;
    }
    if (no_db) {
        draw_text_clip(fb, x0 + pad + 8, s_body_y0 + 24, w - 32,
                       pk_i18n_text(PK_TR_SEARCH_NO_DB), th->amber, PK_AA_S);
        s_scroll_max = 0;
        return;
    }

    /* Filter items by selected type tab */
    int shown_idx[PK_SEARCH_MAX_RESULTS];
    int n_shown = 0;
    for (int i = 0; i < n_raw; ++i) {
        if (s_filter == SFLT_APT && s_sitems[i].kind != PK_SEARCH_KIND_AIRPORT) continue;
        if (s_filter == SFLT_NAV && s_sitems[i].kind != PK_SEARCH_KIND_NAVAID)  continue;
        if (s_filter == SFLT_FIX && s_sitems[i].kind != PK_SEARCH_KIND_FIX)     continue;
        shown_idx[n_shown++] = i;
    }

    if (n_shown == 0) {
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + pad + 8, s_body_y0 + 24,
                   pk_i18n_text(PK_TR_SEARCH_NO_MATCH), th->muted, PK_AA_S);
        s_scroll_max = 0;
        return;
    }

    const int row_h = 62, gap = 7;
    const int content_h = 10 + n_shown * (row_h + gap);
    const int view_h = s_body_y1 - s_body_y0;
    s_scroll_max = (content_h > view_h) ? (content_h - view_h) : 0;
    if (s_scroll_y > s_scroll_max) s_scroll_y = s_scroll_max;
    if (s_scroll_y < 0) s_scroll_y = 0;

    int ry = s_body_y0 + 8 - s_scroll_y;
    for (int k = 0; k < n_shown; ++k, ry += row_h + gap) {
        const int idx = shown_idx[k];
        const pk_search_item_t *it = &s_sitems[idx];
        const int cy0 = ry, cy1 = ry + row_h;
        if (cy0 < s_body_y0 || cy1 > s_body_y1) continue;

        const bool is_sel = s_sel_valid && strcmp(s_sel_code, it->code) == 0;
        /* Left kind badge color also drives the curved left accent arc */
        const char *ktag = (it->kind == PK_SEARCH_KIND_AIRPORT) ? "APT"
                         : (it->kind == PK_SEARCH_KIND_NAVAID)  ? "NAV" : "FIX";
        uint16_t kcol = (it->kind == PK_SEARCH_KIND_AIRPORT) ? th->accent
                      : (it->kind == PK_SEARCH_KIND_NAVAID)  ? th->green
                                                             : pk_rgb565(0xC0, 0x84, 0xFC);
        pk_gfx_draw_accent_card(fb, x0 + pad, cy0, x1 - pad, cy1, 11, 5,
                                is_sel ? th->amber : kcol,
                                is_sel ? th->accent_bg : th->surface2,
                                is_sel ? th->amber : th->border);
        draw_pill(fb, x0 + pad + 11, cy0 + 15, x0 + pad + 51, cy0 + 45, 8,
                  th->deep, kcol, ktag, kcol, PK_AA_XS);

        /* Right quick "LOC / 定位" button + distance/bearing above it */
        const int loc_w = 56;
        const int loc_x0 = x1 - pad - 8 - loc_w;
        const int loc_x1 = x1 - pad - 8;
        if (it->have_dist) {
            char dbuf[20];
            snprintf(dbuf, sizeof(dbuf), "%.1fNM %03d", it->dist_nm,
                     ((int)lround(it->brg_deg) % 360 + 360) % 360);
            int dw = pk_aa_text_width(dbuf, PK_AA_XS);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, loc_x1 - dw, cy0 + 8, dbuf, th->text, PK_AA_XS);
        }
        draw_pill(fb, loc_x0, cy0 + 28, loc_x1, cy1 - 7, 7,
                  th->surface, th->border, is_zh() ? "定位" : "LOC", th->accent, PK_AA_XS);
        add_hit(loc_x0 - 4, cy0 + 22, loc_x1 + 4, cy1, ACT_SEARCH_LOC, idx);

        /* Middle: bold ICAO + name */
        const int tx = x0 + pad + 59;
        const int tw = (loc_x0 - 10) - tx;
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, tx, cy0 + 9, it->code, th->text, PK_AA_S);
        draw_text_clip(fb, tx, cy0 + 34, tw, it->name, th->muted, PK_AA_XS);

        /* Row body tap -> focus map + open Airport/Navaid sheet */
        add_hit(x0 + pad, cy0, loc_x0 - 5, cy1, ACT_SEARCH_ROW, idx);
    }
}

/* ── View 2: 4-Tab Airport Info Sheet (INFO / RWY / FREQ / NEAR) ──── */
static void render_airport_view(uint16_t *fb, const pk_theme_t *th, int x0, int w,
                                double ref_lat, double ref_lon, bool ref_valid,
                                const aircraft_t *ac_list, size_t n_ac)
{
    const int x1 = x0 + w;
    const int pad = 10;

    /* Pinned Header (100 px): ICAO + badges + actions | Name | 4 Tab Chips */
    const int hdr_h = 102;
    const int hdr_y1 = SHEET_TOP + hdr_h;
    pk_pfd_fill_rect(fb, x0, SHEET_TOP, x1, hdr_y1, th->topbar);
    pk_pfd_draw_line(fb, x0, hdr_y1 - 1, x1 - 1, hdr_y1 - 1, th->border);

    /* Action buttons top-right: [<-] [<>] [X] */
    int ax = x1 - 8;
    draw_pill(fb, ax - 32, SHEET_TOP + 6, ax, SHEET_TOP + 34, 8,
              th->surface2, th->border, "X", th->text, PK_AA_XS);
    add_hit(ax - 34, SHEET_TOP + 4, ax + 2, SHEET_TOP + 36, ACT_CLOSE, 0);
    ax -= 38;
    draw_pill(fb, ax - 34, SHEET_TOP + 6, ax, SHEET_TOP + 34, 8,
              th->surface2, th->border, s_expanded ? "><" : "<>", th->text, PK_AA_XS);
    add_hit(ax - 36, SHEET_TOP + 4, ax + 2, SHEET_TOP + 36, ACT_EXPAND, 0);
    ax -= 40;
    draw_pill(fb, ax - 32, SHEET_TOP + 6, ax, SHEET_TOP + 34, 8,
              th->surface2, th->border, "<", th->accent, PK_AA_XS);
    add_hit(ax - 34, SHEET_TOP + 4, ax + 2, SHEET_TOP + 36, ACT_BACK_SEARCH, 0);
    ax -= 38;

    /* ICAO + Control badge */
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + pad, SHEET_TOP + 8,
               s_apt.valid ? s_apt.icao : "----", th->text, PK_AA_M);
    int icao_w = pk_aa_text_width(s_apt.valid ? s_apt.icao : "----", PK_AA_M);
    if (s_apt.valid && x0 + pad + icao_w + 76 < ax) {
        /* pk_aero_reader.h / apt_detail_page.c: ctrl==2 is Controlled, ctrl==1 is Uncontrolled. */
        const char *ct = (s_apt.ctrl == 2) ? pk_i18n_text(PK_TR_APTD_CTRL)
                       : (s_apt.ctrl == 1) ? pk_i18n_text(PK_TR_APTD_UNCTRL) : "APT";
        uint16_t cc = (s_apt.ctrl == 2) ? th->accent : th->amber;
        int cw = pk_aa_text_width(ct, PK_AA_XS) + 14;
        if (x0 + pad + icao_w + 8 + cw < ax) {
            draw_pill(fb, x0 + pad + icao_w + 8, SHEET_TOP + 10,
                      x0 + pad + icao_w + 8 + cw, SHEET_TOP + 32, 10,
                      th->deep, cc, ct, cc, PK_AA_XS);
        }
    }

    /* Subtitle: Airport name */
    draw_text_clip(fb, x0 + pad, SHEET_TOP + 40, (x1 - pad) - (x0 + pad),
                   s_apt.valid ? s_apt.name : pk_i18n_text(PK_TR_APTD_UNAVAILABLE),
                   th->muted, PK_AA_XS);

    /* 4 Segmented Tab Pills */
    const int ty0 = SHEET_TOP + 64, ty1 = ty0 + 30;
    char t_rwy[20], t_frq[20];
    snprintf(t_rwy, sizeof(t_rwy), "%s(%d)", is_zh() ? "跑道" : "RWY", s_apt.n_rwy);
    snprintf(t_frq, sizeof(t_frq), "%s(%d)", is_zh() ? "频率" : "FRQ", s_apt.n_freq);
    const char *tlbl[4] = {
        is_zh() ? "信息" : "INFO",
        t_rwy,
        t_frq,
        is_zh() ? "周边" : "NEAR",
    };
    const int tw = (w - pad * 2 - 18) / 4;
    int tx = x0 + pad;
    for (int i = 0; i < 4; ++i) {
        bool sel = ((int)s_apt_tab == i);
        draw_pill(fb, tx, ty0, tx + tw, ty1, 12,
                  sel ? th->accent_bg : th->surface2,
                  sel ? th->accent : th->border,
                  tlbl[i], sel ? th->accent : th->muted, PK_AA_XS);
        add_hit(tx, ty0, tx + tw, ty1, ACT_APT_TAB, i);
        tx += tw + 6;
    }

    /* Body & Bottom Action Footer */
    s_body_y0 = hdr_y1;
    s_body_y1 = SHEET_BOT - SHEET_FTR_H;
    pk_pfd_fill_rect(fb, x0, s_body_y0, x1, s_body_y1, th->surface);

    double dist_nm = 0.0, brg_deg = 0.0;
    if (s_apt.valid && ref_valid) {
        geo_dist_brg(ref_lat, ref_lon, s_apt.lat, s_apt.lon, &dist_nm, &brg_deg);
    }

    if (!s_apt.valid) {
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + pad + 8, s_body_y0 + 24,
                   pk_i18n_text(PK_TR_APTD_UNAVAILABLE), th->muted, PK_AA_S);
        s_scroll_max = 0;
    } else if (s_apt_tab == ATAB_INFO) {
        /* 2x3 (or 3x2 expanded) metric cards + Top 2 primary freqs */
        const int cols = s_expanded ? 3 : 2;
        const int cw = (w - pad * 2 - (cols - 1) * 8) / cols;
        const int ch = 50, gap = 7;

        char v_elev[20], v_rwy[24], v_dist[24], v_lat[24], v_lon[24];
        snprintf(v_elev, sizeof(v_elev), "%d ft", (int)s_apt.elev_ft);
        if (s_apt.longest_rwy_ft > 0)
            snprintf(v_rwy, sizeof(v_rwy), "%u ft", (unsigned)s_apt.longest_rwy_ft);
        else
            snprintf(v_rwy, sizeof(v_rwy), "--");
        if (ref_valid)
            snprintf(v_dist, sizeof(v_dist), "%.1f NM / %03d", dist_nm,
                     ((int)lround(brg_deg) % 360 + 360) % 360);
        else
            snprintf(v_dist, sizeof(v_dist), "--");
        format_coord(v_lat, sizeof(v_lat), s_apt.lat, 'N', 'S');
        format_coord(v_lon, sizeof(v_lon), s_apt.lon, 'E', 'W');
        const char *v_ctrl = (s_apt.ctrl == 2) ? pk_i18n_text(PK_TR_APTD_CTRL)
                           : (s_apt.ctrl == 1) ? pk_i18n_text(PK_TR_APTD_UNCTRL) : "--";

        const char *mk[6] = {
            pk_i18n_text(PK_TR_APTD_ELEV),
            is_zh() ? "最长跑道" : "LONGEST RWY",
            is_zh() ? "管制" : "CONTROL",
            is_zh() ? "距离 / 方位" : "DIST / BRG",
            "LAT",
            "LON",
        };
        const char *mv[6] = { v_elev, v_rwy, v_ctrl, v_dist, v_lat, v_lon };
        const uint16_t mc[6] = {
            th->text, th->accent, (s_apt.ctrl == 2) ? th->green : th->amber,
            th->text, th->muted, th->muted
        };

        const int rows = (6 + cols - 1) / cols;
        const int top_freqs = s_apt.n_freq < 2 ? s_apt.n_freq : 2;
        const int content_h = 10 + rows * (ch + gap) + (top_freqs > 0 ? (22 + top_freqs * 52) : 0);
        const int view_h = s_body_y1 - s_body_y0;
        s_scroll_max = (content_h > view_h) ? (content_h - view_h) : 0;
        if (s_scroll_y > s_scroll_max) s_scroll_y = s_scroll_max;
        if (s_scroll_y < 0) s_scroll_y = 0;

        int y = s_body_y0 + 8 - s_scroll_y;
        for (int i = 0; i < 6; ++i) {
            int r = i / cols, c = i % cols;
            int cx0 = x0 + pad + c * (cw + 8);
            int cy0 = y + r * (ch + gap);
            draw_metric_card(fb, th, cx0, cy0, cx0 + cw, cy0 + ch, mk[i], mv[i], mc[i]);
        }
        y += rows * (ch + gap) + 4;
        if (top_freqs > 0) {
            if (y >= s_body_y0 && y + 16 <= s_body_y1) {
                pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + pad + 2, y,
                           is_zh() ? "频率" : "PRIMARY FREQ", th->muted, PK_AA_XS);
            }
            y += 20;
            for (int i = 0; i < top_freqs; ++i, y += 52) {
                draw_freq_card(fb, th, x0 + pad, y, x1 - pad, y + 46, &s_apt.freq[i], i);
            }
        }
    } else if (s_apt_tab == ATAB_RWY) {
        if (s_apt.n_rwy == 0) {
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + pad + 8, s_body_y0 + 24,
                       pk_i18n_text(PK_TR_APTD_NO_RUNWAY), th->muted, PK_AA_S);
            s_scroll_max = 0;
        } else {
            const int ch = 64, gap = 7;
            const int content_h = 10 + s_apt.n_rwy * (ch + gap);
            const int view_h = s_body_y1 - s_body_y0;
            s_scroll_max = (content_h > view_h) ? (content_h - view_h) : 0;
            if (s_scroll_y > s_scroll_max) s_scroll_y = s_scroll_max;
            if (s_scroll_y < 0) s_scroll_y = 0;

            int y = s_body_y0 + 8 - s_scroll_y;
            for (int i = 0; i < s_apt.n_rwy; ++i, y += ch + gap) {
                if (y < s_body_y0 || y + ch > s_body_y1) continue;
                const pk_apt_rwy_item_t *r = &s_apt.rwy[i];
                pk_pfd_fill_round_rect(fb, x0 + pad, y, x1 - pad, y + ch, 10, th->surface2);
                pk_gfx_draw_round_rect_border(fb, x0 + pad, y, x1 - pad, y + ch, 10, 1, th->border);

                char rbuf[24];
                snprintf(rbuf, sizeof(rbuf), "RWY %s", r->desig);
                pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + pad + 10, y + 8, rbuf, th->text, PK_AA_S);

                const char *surf = pk_apt_surface_tag(r->surface);
                if (surf) {
                    int sw = pk_aa_text_width(surf, PK_AA_XS) + 14;
                    draw_pill(fb, x1 - pad - 10 - sw, y + 7, x1 - pad - 10, y + 29, 6,
                              th->deep, th->border, surf, th->muted, PK_AA_XS);
                }

                char dbuf[64] = "";
                int pos = 0;
                if (r->length_ft > 0) {
                    int lm = (int)lround((double)r->length_ft * 0.3048);
                    int wm = (int)lround((double)r->width_ft * 0.3048);
                    pos += snprintf(dbuf + pos, sizeof(dbuf) - (size_t)pos, "%dm x %dm (%uft)",
                                    lm, wm, (unsigned)r->length_ft);
                }
                int hdg_deg = 0;
                if (pk_apt_rwy_bearing_deg(r, &hdg_deg)) {
                    pos += snprintf(dbuf + pos, sizeof(dbuf) - (size_t)pos, "  MAG %03d", hdg_deg);
                }
                draw_text_clip(fb, x0 + pad + 10, y + 36, (x1 - x0) - pad * 2 - 20,
                               dbuf[0] ? dbuf : "--", th->accent, PK_AA_XS);
            }
        }
    } else if (s_apt_tab == ATAB_FREQ) {
        if (s_apt.n_freq == 0) {
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + pad + 8, s_body_y0 + 24,
                       pk_i18n_text(PK_TR_APTD_NO_FREQ), th->muted, PK_AA_S);
            s_scroll_max = 0;
        } else {
            const int ch = 46, gap = 6;
            const int content_h = 10 + s_apt.n_freq * (ch + gap);
            const int view_h = s_body_y1 - s_body_y0;
            s_scroll_max = (content_h > view_h) ? (content_h - view_h) : 0;
            if (s_scroll_y > s_scroll_max) s_scroll_y = s_scroll_max;
            if (s_scroll_y < 0) s_scroll_y = 0;

            int y = s_body_y0 + 8 - s_scroll_y;
            for (int i = 0; i < s_apt.n_freq; ++i, y += ch + gap) {
                draw_freq_card(fb, th, x0 + pad, y, x1 - pad, y + ch, &s_apt.freq[i], i);
            }
        }
    } else { /* ATAB_NEAR: Nearby Navaids + Live ADS-B within 30 NM of airport */
        int near_ac_idx[8];
        double near_ac_dist[8];
        int n_near_ac = 0;
        for (size_t i = 0; i < n_ac && n_near_ac < 8; ++i) {
            if (!ac_list[i].have_position) continue;
            double d = 0.0, b = 0.0;
            geo_dist_brg(s_apt.lat, s_apt.lon, ac_list[i].lat, ac_list[i].lon, &d, &b);
            if (d <= 35.0) {
                near_ac_idx[n_near_ac] = (int)i;
                near_ac_dist[n_near_ac] = d;
                n_near_ac++;
            }
        }
        const int total_rows = s_apt.n_near_nav + n_near_ac;
        const int ch = 50, gap = 6;
        const int content_h = 10 + total_rows * (ch + gap);
        const int view_h = s_body_y1 - s_body_y0;
        s_scroll_max = (content_h > view_h) ? (content_h - view_h) : 0;
        if (s_scroll_y > s_scroll_max) s_scroll_y = s_scroll_max;
        if (s_scroll_y < 0) s_scroll_y = 0;

        int y = s_body_y0 + 8 - s_scroll_y;
        for (int i = 0; i < s_apt.n_near_nav; ++i, y += ch + gap) {
            if (y < s_body_y0 || y + ch > s_body_y1) continue;
            pk_gfx_draw_accent_card(fb, x0 + pad, y, x1 - pad, y + ch, 10, 5,
                                    th->green, th->surface2, th->border);
            draw_pill(fb, x0 + pad + 11, y + 12, x0 + pad + 59, y + 38, 7,
                      th->green_bg, th->green, navaid_type_tag(s_apt.near_nav[i].type),
                      th->green, PK_AA_XS);
            char dbuf[20];
            snprintf(dbuf, sizeof(dbuf), "%.1f NM", s_apt.near_nav[i].dist_nm);
            int dw = pk_aa_text_width(dbuf, PK_AA_XS);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x1 - pad - 10 - dw, y + 17, dbuf, th->text, PK_AA_XS);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + pad + 67, y + 7,
                       s_apt.near_nav[i].ident, th->text, PK_AA_S);
            char fbuf[24];
            if (s_apt.near_nav[i].freq_khz > 0)
                snprintf(fbuf, sizeof(fbuf), "%.2f MHz", (double)s_apt.near_nav[i].freq_khz / 1000.0);
            else
                snprintf(fbuf, sizeof(fbuf), "%s", s_apt.near_nav[i].name);
            draw_text_clip(fb, x0 + pad + 67, y + 29, (x1 - pad - 16 - dw) - (x0 + pad + 67),
                           fbuf, th->muted, PK_AA_XS);
            add_hit(x0 + pad, y, x1 - pad, y + ch, ACT_NEAR_NAV, i);
        }
        for (int i = 0; i < n_near_ac; ++i, y += ch + gap) {
            if (y < s_body_y0 || y + ch > s_body_y1) continue;
            const aircraft_t *ac = &ac_list[near_ac_idx[i]];
            pk_gfx_draw_accent_card(fb, x0 + pad, y, x1 - pad, y + ch, 10, 5,
                                    th->accent, th->surface2, th->border);
            draw_pill(fb, x0 + pad + 11, y + 12, x0 + pad + 59, y + 38, 7,
                      th->accent_bg, th->accent, "ADSB", th->accent, PK_AA_XS);
            char cs[16];
            format_flight_label(ac, cs, sizeof(cs));
            char dbuf[20];
            snprintf(dbuf, sizeof(dbuf), "%.1f NM", near_ac_dist[i]);
            int dw = pk_aa_text_width(dbuf, PK_AA_XS);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x1 - pad - 10 - dw, y + 17, dbuf, th->text, PK_AA_XS);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + pad + 67, y + 7, cs, th->text, PK_AA_S);
            char abuf[32];
            if (ac->have_altitude) snprintf(abuf, sizeof(abuf), "%d ft", ac->altitude_ft);
            else snprintf(abuf, sizeof(abuf), "ALT --");
            draw_text_clip(fb, x0 + pad + 67, y + 29, (x1 - pad - 16 - dw) - (x0 + pad + 67),
                           abuf, th->muted, PK_AA_XS);
            add_hit(x0 + pad, y, x1 - pad, y + ch, ACT_NEAR_ADSB, (int)ac->icao24);
        }
    }

    /* Bottom Action Bar */
    pk_pfd_fill_rect(fb, x0, s_body_y1, x1, SHEET_BOT, th->topbar);
    pk_pfd_draw_line(fb, x0, s_body_y1, x1 - 1, s_body_y1, th->border);
    const int bw = (w - pad * 2 - 8) / 2;
    draw_pill(fb, x0 + pad, s_body_y1 + 6, x0 + pad + bw, SHEET_BOT - 6, 9,
              th->surface2, th->border, is_zh() ? "定位" : "CENTER", th->text, PK_AA_XS);
    add_hit(x0 + pad, s_body_y1 + 2, x0 + pad + bw, SHEET_BOT, ACT_APT_CENTER, 0);

    draw_pill(fb, x0 + pad + bw + 8, s_body_y1 + 6, x1 - pad, SHEET_BOT - 6, 9,
              th->accent, th->accent, is_zh() ? "全屏地图" : "FULL MAP",
              pk_ui_theme_is_day() ? pk_rgb565(255,255,255) : pk_rgb565(6,16,26), PK_AA_XS);
    add_hit(x0 + pad + bw + 8, s_body_y1 + 2, x1 - pad, SHEET_BOT, ACT_APT_FULLMAP, 0);
}

/* ── View 3: Unified ADS-B Aircraft Card ──────────────────────────── */
static void render_adsb_view(uint16_t *fb, const pk_theme_t *th, int x0, int w,
                             double ref_lat, double ref_lon, bool ref_valid,
                             const aircraft_t *ac_list, size_t n_ac,
                             int own_palt, int64_t now_us)
{
    const aircraft_t *ac = NULL;
    for (size_t i = 0; i < n_ac; ++i) {
        if (ac_list[i].icao24 == s_adsb_icao) { ac = &ac_list[i]; break; }
    }
    if (!ac) {
        pk_map_sheet_close(true);
        return;
    }

    const int x1 = x0 + w;
    const int pad = 10;
    const int hdr_y1 = SHEET_TOP + 70;
    pk_pfd_fill_rect(fb, x0, SHEET_TOP, x1, hdr_y1, th->topbar);
    pk_pfd_draw_line(fb, x0, hdr_y1 - 1, x1 - 1, hdr_y1 - 1, th->border);

    /* Expand & Close buttons */
    draw_pill(fb, x1 - 80, SHEET_TOP + 6, x1 - 46, SHEET_TOP + 34, 8,
              th->surface2, th->border, s_expanded ? "><" : "<>", th->text, PK_AA_XS);
    add_hit(x1 - 82, SHEET_TOP + 4, x1 - 44, SHEET_TOP + 36, ACT_EXPAND, 0);

    draw_pill(fb, x1 - 40, SHEET_TOP + 6, x1 - 8, SHEET_TOP + 34, 8,
              th->surface2, th->border, "X", th->text, PK_AA_XS);
    add_hit(x1 - 42, SHEET_TOP + 4, x1 - 4, SHEET_TOP + 36, ACT_CLOSE, 0);

    const char *fnum = NULL;
    const pk_airline_t *al = ac->have_callsign
                           ? pk_airline_from_callsign(ac->callsign, &fnum) : NULL;
    const pk_country_t *cn = pk_country_from_icao24(ac->icao24);
    const char *reg = pk_aircraft_registration(ac->icao24);
    const char *tc  = pk_aircraft_type_code(ac->icao24);
    const char *tm  = pk_aircraft_type_model(ac->icao24);

    char cs[16];
    format_flight_label(ac, cs, sizeof(cs));
    snprintf(s_sel_code, sizeof(s_sel_code), "%s", cs);

    /* Header row 1: Country flag + Airline livery badge + Decoded Flight No + Emergency */
    int hx = x0 + pad;
    if (cn && cn->iso2 && cn->iso2[0]) {
        hx += pk_draw_country_flag(fb, hx, SHEET_TOP + 13, cn->iso2, th->border) + 6;
    }
    if (al) {
        hx += pk_draw_airline_badge(fb, hx, SHEET_TOP + 12, al, th) + 6;
    }
    const int title_max = (x1 - 86) - hx;
    draw_text_clip(fb, hx, SHEET_TOP + 8, title_max > 40 ? title_max : 40, cs, th->text, PK_AA_M);

    const char *emg = pk_adsb_emergency_tag(ac);
    if (emg) {
        int cw = pk_aa_text_width(cs, PK_AA_M);
        if (hx + cw + 56 < x1 - 86) {
            draw_pill(fb, hx + cw + 6, SHEET_TOP + 10, hx + cw + 50, SHEET_TOP + 32,
                      8, th->red_bg, th->red, emg, th->red, PK_AA_XS);
        }
    }

    /* Header row 2: Airline name + Raw ICAO callsign / age */
    int age_s = (int)((now_us - ac->last_seen_us) / 1000000LL);
    if (age_s < 0) age_s = 0;
    if (age_s > 99) age_s = 99;
    char sub[96];
    if (al && al->name && al->name[0] && ac->have_callsign) {
        snprintf(sub, sizeof(sub), "%s · %s", al->name, ac->callsign);
    } else if (cn && cn->name && cn->name[0]) {
        snprintf(sub, sizeof(sub), "%s · ICAO %06lX · %ds", cn->name, (unsigned long)ac->icao24, age_s);
    } else {
        snprintf(sub, sizeof(sub), "ICAO %06lX · %ds", (unsigned long)ac->icao24, age_s);
    }
    draw_text_clip(fb, x0 + pad, SHEET_TOP + 43, w - 20, sub, th->muted, PK_AA_XS);

    s_body_y0 = hdr_y1;
    s_body_y1 = SHEET_BOT - SHEET_FTR_H;
    pk_pfd_fill_rect(fb, x0, s_body_y0, x1, s_body_y1, th->surface);

    /* Build all identity + telemetry strings */
    char v_airline[56], v_country[40], v_reg[24], v_model[64];
    char v_alt[24], v_rel[24], v_gs[20], v_hdg[28], v_dist[28], v_rssi[24], v_sqk[28], v_age[20];

    snprintf(v_airline, sizeof(v_airline), "%s", (al && al->name && al->name[0]) ? al->name : "---");
    if (cn && cn->name && cn->name[0])
        snprintf(v_country, sizeof(v_country), "%s (%s)", cn->name, cn->iso2 ? cn->iso2 : "");
    else
        snprintf(v_country, sizeof(v_country), "---");
    snprintf(v_reg, sizeof(v_reg), "%s", (reg && reg[0]) ? reg : "---");
    if (tc && tc[0] && tm && tm[0])
        snprintf(v_model, sizeof(v_model), "%s · %s", tc, tm);
    else if (tm && tm[0])
        snprintf(v_model, sizeof(v_model), "%s", tm);
    else if (tc && tc[0])
        snprintf(v_model, sizeof(v_model), "%s", tc);
    else
        snprintf(v_model, sizeof(v_model), "---");

    if (ac->have_altitude) snprintf(v_alt, sizeof(v_alt), "%d ft", ac->altitude_ft);
    else snprintf(v_alt, sizeof(v_alt), "---");
    if (own_palt != PK_ALT_UNAVAIL && ac->have_altitude) {
        int diff = ac->altitude_ft - own_palt;
        snprintf(v_rel, sizeof(v_rel), "%+d ft", diff);
    } else snprintf(v_rel, sizeof(v_rel), "---");
    if (ac->have_ground_speed) snprintf(v_gs, sizeof(v_gs), "%d kt", ac->ground_speed_kt);
    else snprintf(v_gs, sizeof(v_gs), "---");
    if (ac->have_heading && ac->have_vertical_rate)
        snprintf(v_hdg, sizeof(v_hdg), "%03d / %+d", ac->heading_deg, ac->vert_rate_fpm);
    else if (ac->have_heading)
        snprintf(v_hdg, sizeof(v_hdg), "%03d", ac->heading_deg);
    else
        snprintf(v_hdg, sizeof(v_hdg), "---");
    if (ref_valid && ac->have_position) {
        double d = 0.0, b = 0.0;
        geo_dist_brg(ref_lat, ref_lon, ac->lat, ac->lon, &d, &b);
        snprintf(v_dist, sizeof(v_dist), "%.1f NM / %03d", d, ((int)lround(b) % 360 + 360) % 360);
    } else {
        snprintf(v_dist, sizeof(v_dist), "---");
    }
    if (ac->have_rssi)
        snprintf(v_rssi, sizeof(v_rssi), "%.1f dBm", (double)ac->rssi_dbm_x2 * 0.5);
    else
        snprintf(v_rssi, sizeof(v_rssi), "---");
    if (ac->have_squawk)
        snprintf(v_sqk, sizeof(v_sqk), "%04d · %06lX", ac->squawk, (unsigned long)ac->icao24);
    else
        snprintf(v_sqk, sizeof(v_sqk), "--- · %06lX", (unsigned long)ac->icao24);
    snprintf(v_age, sizeof(v_age), "%d %s", age_s, pk_i18n_text(PK_TR_LIST_D_AGO));

    /* Scrollable 7-row layout (Airline+Model full-width + 5 two-column rows) */
    const int ch = 48, gap = 7;
    const int content_h = 10 + 7 * (ch + gap);
    const int view_h = s_body_y1 - s_body_y0;
    s_scroll_max = (content_h > view_h) ? (content_h - view_h) : 0;
    if (s_scroll_y > s_scroll_max) s_scroll_y = s_scroll_max;
    if (s_scroll_y < 0) s_scroll_y = 0;

    const int cw = (w - pad * 2 - 8) / 2;
    int y = s_body_y0 + 8 - s_scroll_y;

    /* Row 0: Full-width Airline */
    draw_metric_card(fb, th, x0 + pad, y, x1 - pad, y + ch,
                     pk_i18n_text(PK_TR_LIST_D_AIRLINE), v_airline, th->text);
    y += ch + gap;
    /* Row 1: Country | Registration */
    draw_metric_card(fb, th, x0 + pad, y, x0 + pad + cw, y + ch,
                     pk_i18n_text(PK_TR_LIST_D_COUNTRY), v_country, th->accent);
    draw_metric_card(fb, th, x0 + pad + cw + 8, y, x1 - pad, y + ch,
                     pk_i18n_text(PK_TR_LIST_D_REG), v_reg, th->text);
    y += ch + gap;
    /* Row 2: Full-width Model */
    draw_metric_card(fb, th, x0 + pad, y, x1 - pad, y + ch,
                     pk_i18n_text(PK_TR_LIST_D_MODEL), v_model, th->text);
    y += ch + gap;
    /* Row 3: Press Alt | Rel Alt */
    draw_metric_card(fb, th, x0 + pad, y, x0 + pad + cw, y + ch,
                     is_zh() ? "气压高度" : "PRESS ALT", v_alt, th->text);
    draw_metric_card(fb, th, x0 + pad + cw + 8, y, x1 - pad, y + ch,
                     is_zh() ? "相对高度" : "REL ALT", v_rel, th->amber);
    y += ch + gap;
    /* Row 4: GS | HDG / VS */
    draw_metric_card(fb, th, x0 + pad, y, x0 + pad + cw, y + ch,
                     is_zh() ? "地速 GS" : "GS", v_gs, th->accent);
    draw_metric_card(fb, th, x0 + pad + cw + 8, y, x1 - pad, y + ch,
                     is_zh() ? "航向 HDG" : "HDG / VS", v_hdg, th->text);
    y += ch + gap;
    /* Row 5: Dist/Brg | Signal RSSI (immediately visible without scrolling) */
    draw_metric_card(fb, th, x0 + pad, y, x0 + pad + cw, y + ch,
                     is_zh() ? "距离 / 方位" : "DIST / BRG", v_dist, th->text);
    draw_metric_card(fb, th, x0 + pad + cw + 8, y, x1 - pad, y + ch,
                     is_zh() ? "信号 RSSI" : "SIGNAL RSSI", v_rssi,
                     ac->have_rssi ? th->accent : th->muted);
    y += ch + gap;
    /* Row 6: Squawk/ICAO | Last Seen */
    draw_metric_card(fb, th, x0 + pad, y, x0 + pad + cw, y + ch,
                     pk_i18n_text(PK_TR_LIST_D_SQUAWK), v_sqk, th->muted);
    draw_metric_card(fb, th, x0 + pad + cw + 8, y, x1 - pad, y + ch,
                     pk_i18n_text(PK_TR_LIST_D_LAST_SEEN), v_age, th->muted);

    pk_pfd_fill_rect(fb, x0, s_body_y1, x1, SHEET_BOT, th->topbar);
    pk_pfd_draw_line(fb, x0, s_body_y1, x1 - 1, s_body_y1, th->border);
    const bool bound = (pk_ui_get_own_icao() == ac->icao24);
    const int bw = (w - pad * 2 - 8) / 2;
    draw_pill(fb, x0 + pad, s_body_y1 + 6, x0 + pad + bw, SHEET_BOT - 6, 9,
              bound ? th->green_bg : th->accent,
              bound ? th->green : th->accent,
              bound ? (is_zh() ? "取消绑定" : "UNBIND") : (is_zh() ? "绑定本机" : "BIND OWN"),
              bound ? th->green : (pk_ui_theme_is_day() ? pk_rgb565(255,255,255) : pk_rgb565(6,16,26)),
              PK_AA_XS);
    add_hit(x0 + pad, s_body_y1 + 2, x0 + pad + bw, SHEET_BOT, ACT_ADSB_BIND, (int)ac->icao24);

    draw_pill(fb, x0 + pad + bw + 8, s_body_y1 + 6, x1 - pad, SHEET_BOT - 6, 9,
              th->surface2, th->border, is_zh() ? "全屏地图" : "FULL MAP", th->text, PK_AA_XS);
    add_hit(x0 + pad + bw + 8, s_body_y1 + 2, x1 - pad, SHEET_BOT, ACT_ADSB_FULLMAP, 0);
}

/* ── View 4: Unified Navaid / FIX Card ────────────────────────────── */
static void render_navaid_view(uint16_t *fb, const pk_theme_t *th, int x0, int w,
                               double ref_lat, double ref_lon, bool ref_valid)
{
    const int x1 = x0 + w;
    const int pad = 10;
    const int hdr_y1 = SHEET_TOP + 68;
    pk_pfd_fill_rect(fb, x0, SHEET_TOP, x1, hdr_y1, th->topbar);
    pk_pfd_draw_line(fb, x0, hdr_y1 - 1, x1 - 1, hdr_y1 - 1, th->border);

    draw_pill(fb, x1 - 40, SHEET_TOP + 6, x1 - 8, SHEET_TOP + 34, 8,
              th->surface2, th->border, "X", th->text, PK_AA_XS);
    add_hit(x1 - 42, SHEET_TOP + 4, x1 - 4, SHEET_TOP + 36, ACT_CLOSE, 0);
    draw_pill(fb, x1 - 78, SHEET_TOP + 6, x1 - 46, SHEET_TOP + 34, 8,
              th->surface2, th->border, "<", th->accent, PK_AA_XS);
    add_hit(x1 - 80, SHEET_TOP + 4, x1 - 44, SHEET_TOP + 36, ACT_BACK_SEARCH, 0);

    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + pad, SHEET_TOP + 8,
               s_nav.valid ? s_nav.ident : "----", th->text, PK_AA_M);
    int iw = pk_aa_text_width(s_nav.valid ? s_nav.ident : "----", PK_AA_M);
    const char *ttag = s_nav.is_fix ? "FIX" : navaid_type_tag(s_nav.sub_type);
    uint16_t tcol = s_nav.is_fix ? pk_rgb565(0xC0, 0x84, 0xFC) : th->green;
    int tw = pk_aa_text_width(ttag, PK_AA_XS) + 14;
    if (x0 + pad + iw + 8 + tw < x1 - 84) {
        draw_pill(fb, x0 + pad + iw + 8, SHEET_TOP + 10,
                  x0 + pad + iw + 8 + tw, SHEET_TOP + 32, 10,
                  th->deep, tcol, ttag, tcol, PK_AA_XS);
    }
    draw_text_clip(fb, x0 + pad, SHEET_TOP + 42, w - 24,
                   s_nav.name[0] ? s_nav.name : ttag, th->muted, PK_AA_XS);

    s_body_y0 = hdr_y1;
    s_body_y1 = SHEET_BOT - SHEET_FTR_H;
    pk_pfd_fill_rect(fb, x0, s_body_y0, x1, s_body_y1, th->surface);
    s_scroll_max = 0;

    char v_freq[24], v_dist[24], v_lat[24], v_lon[24];
    if (!s_nav.is_fix && s_nav.freq_khz > 0)
        snprintf(v_freq, sizeof(v_freq), "%.2f MHz", (double)s_nav.freq_khz / 1000.0);
    else
        snprintf(v_freq, sizeof(v_freq), s_nav.is_fix ? "WAYPOINT" : "--");
    if (s_nav.valid && ref_valid) {
        double d = 0.0, b = 0.0;
        geo_dist_brg(ref_lat, ref_lon, s_nav.lat, s_nav.lon, &d, &b);
        snprintf(v_dist, sizeof(v_dist), "%.1f NM / %03d", d,
                 ((int)lround(b) % 360 + 360) % 360);
    } else snprintf(v_dist, sizeof(v_dist), "--");
    format_coord(v_lat, sizeof(v_lat), s_nav.lat, 'N', 'S');
    format_coord(v_lon, sizeof(v_lon), s_nav.lon, 'E', 'W');

    const int cw = (w - pad * 2 - 8) / 2;
    const int ch = 54, gap = 8;
    draw_metric_card(fb, th, x0 + pad, s_body_y0 + 12, x0 + pad + cw, s_body_y0 + 12 + ch,
                     is_zh() ? "频率" : "FREQ", v_freq, th->accent);
    draw_metric_card(fb, th, x0 + pad + cw + 8, s_body_y0 + 12, x1 - pad, s_body_y0 + 12 + ch,
                     is_zh() ? "距离 / 方位" : "DIST / BRG", v_dist, th->text);
    draw_metric_card(fb, th, x0 + pad, s_body_y0 + 12 + ch + gap, x0 + pad + cw, s_body_y0 + 12 + 2 * ch + gap,
                     "LAT", v_lat, th->muted);
    draw_metric_card(fb, th, x0 + pad + cw + 8, s_body_y0 + 12 + ch + gap, x1 - pad, s_body_y0 + 12 + 2 * ch + gap,
                     "LON", v_lon, th->muted);

    pk_pfd_fill_rect(fb, x0, s_body_y1, x1, SHEET_BOT, th->topbar);
    pk_pfd_draw_line(fb, x0, s_body_y1, x1 - 1, s_body_y1, th->border);
    const int bw = (w - pad * 2 - 8) / 2;
    draw_pill(fb, x0 + pad, s_body_y1 + 6, x0 + pad + bw, SHEET_BOT - 6, 9,
              th->surface2, th->border, is_zh() ? "定位" : "CENTER", th->text, PK_AA_XS);
    add_hit(x0 + pad, s_body_y1 + 2, x0 + pad + bw, SHEET_BOT, ACT_NAV_CENTER, 0);
    draw_pill(fb, x0 + pad + bw + 8, s_body_y1 + 6, x1 - pad, SHEET_BOT - 6, 9,
              th->accent, th->accent, is_zh() ? "全屏地图" : "FULL MAP",
              pk_ui_theme_is_day() ? pk_rgb565(255,255,255) : pk_rgb565(6,16,26), PK_AA_XS);
    add_hit(x0 + pad + bw + 8, s_body_y1 + 2, x1 - pad, SHEET_BOT, ACT_NAV_FULLMAP, 0);
}

/* ── Main Render Entry ────────────────────────────────────────────── */
void pk_map_sheet_render(uint16_t *fb,
                         double ref_lat, double ref_lon, bool ref_valid,
                         const aircraft_t *ac_list, size_t n_ac,
                         int own_palt, int64_t now_us)
{
    s_n_hits = 0;
    if (s_view == PK_MSHEET_NONE) return;
    if (ref_valid) {
        s_last_ref_lat = ref_lat;
        s_last_ref_lon = ref_lon;
    }

    const pk_theme_t th = pk_ui_theme_current();
    const int x0 = s_expanded ? 0 : SHEET_SIDE_X0;
    const int w  = PK_DISPLAY_W - x0;

    /* Subtle drop shadow to the left of the side sheet */
    if (!s_expanded && x0 >= 8) {
        pk_pfd_darken_rect(fb, x0 - 8, SHEET_TOP, x0, SHEET_BOT, 75);
    }

    switch (s_view) {
    case PK_MSHEET_SEARCH:
        render_search_view(fb, &th, x0, w);
        break;
    case PK_MSHEET_AIRPORT:
        render_airport_view(fb, &th, x0, w, ref_lat, ref_lon, ref_valid, ac_list, n_ac);
        break;
    case PK_MSHEET_ADSB:
        render_adsb_view(fb, &th, x0, w, ref_lat, ref_lon, ref_valid, ac_list, n_ac, own_palt, now_us);
        break;
    case PK_MSHEET_NAVAID:
        render_navaid_view(fb, &th, x0, w, ref_lat, ref_lon, ref_valid);
        break;
    default:
        break;
    }

    if (!s_expanded) {
        pk_pfd_draw_line(fb, x0, SHEET_TOP, x0, SHEET_BOT - 1, th.border);
    }
}

/* ── Touch Handling ───────────────────────────────────────────────── */
bool pk_map_sheet_touch_down(int x, int y)
{
    if (s_view == PK_MSHEET_NONE) return false;
    const int x0 = s_expanded ? 0 : SHEET_SIDE_X0;
    if (x < x0 || y < SHEET_TOP) return false;

    s_press_owned = true;
    s_dragging    = false;
    s_down_x = x;
    s_down_y = y;
    s_last_y = y;
    return true;
}

bool pk_map_sheet_touch_move(int x, int y)
{
    (void)x;
    if (!s_press_owned) return false;
    if (!s_dragging && abs(y - s_down_y) >= SHEET_DRAG_SLOP) {
        if (s_down_y >= s_body_y0 && s_down_y < s_body_y1 && s_scroll_max > 0) {
            s_dragging = true;
        }
    }
    if (s_dragging) {
        int dy = y - s_last_y;
        s_scroll_y -= dy;
        if (s_scroll_y < 0) s_scroll_y = 0;
        if (s_scroll_y > s_scroll_max) s_scroll_y = s_scroll_max;
    }
    s_last_y = y;
    return true;
}

bool pk_map_sheet_owns_press(void) { return s_press_owned; }

static void execute_hit(int action, int arg)
{
    switch (action) {
    case ACT_CLOSE:
        if (s_view == PK_MSHEET_SEARCH) {
            s_query[0] = '\0';
        }
        /* Closing with 'X' explicitly dismisses & clears the selected target
         * (use '定位' / '全屏地图' to collapse while keeping the resume pill). */
        pk_map_sheet_close(true);
        break;
    case ACT_EXPAND:
        s_expanded = !s_expanded;
        s_scroll_y = 0;
        break;
    case ACT_BACK_SEARCH:
        pk_map_sheet_open_search(s_last_ref_lat, s_last_ref_lon);
        break;
    case ACT_OPEN_KBD:
        pk_keyboard_page_open(pk_i18n_text(PK_TR_SEARCH_TITLE),
                              s_query, PK_SEARCH_QUERY_MAX,
                              on_kbd_commit, NULL);
        break;
    case ACT_CLEAR_QUERY:
        s_query[0] = '\0';
        s_scroll_y = 0;
        pk_search_submit_query("", s_last_ref_lat, s_last_ref_lon, true);
        break;
    case ACT_RECENT_CHIP:
        if (arg >= 0 && arg < PK_SEARCH_HIST_MAX && s_shist[arg][0]) {
            snprintf(s_query, sizeof(s_query), "%s", s_shist[arg]);
            s_scroll_y = 0;
            pk_search_submit_query(s_query, s_last_ref_lat, s_last_ref_lon, true);
        }
        break;
    case ACT_FILTER_TAB:
        if (arg >= 0 && arg <= 3) {
            s_filter = (search_filter_t)arg;
            s_scroll_y = 0;
        }
        break;
    case ACT_SEARCH_ROW:
        if (arg >= 0 && arg < PK_SEARCH_MAX_RESULTS) {
            const pk_search_item_t it = s_sitems[arg];
            pk_search_record_history(it.code);
            if (it.kind == PK_SEARCH_KIND_AIRPORT) {
                pk_map_sheet_open_airport(it.idx, s_last_ref_lat, s_last_ref_lon, true);
            } else {
                pk_map_sheet_open_navaid(it.kind == PK_SEARCH_KIND_FIX, it.idx,
                                         s_last_ref_lat, s_last_ref_lon, true);
            }
        }
        break;
    case ACT_SEARCH_LOC:
        if (arg >= 0 && arg < PK_SEARCH_MAX_RESULTS) {
            const pk_search_item_t it = s_sitems[arg];
            pk_search_record_history(it.code);
            s_sel_valid = true;
            s_sel_lat   = it.lat;
            s_sel_lon   = it.lon;
            snprintf(s_sel_code, sizeof(s_sel_code), "%s", it.code);
            if (it.kind == PK_SEARCH_KIND_AIRPORT) {
                s_resume_view = PK_MSHEET_AIRPORT;
                s_resume_idx  = it.idx;
            } else {
                s_resume_view   = PK_MSHEET_NAVAID;
                s_resume_idx    = it.idx;
                s_resume_is_fix = (it.kind == PK_SEARCH_KIND_FIX);
            }
            pk_map_sheet_close(false);
            if (s_host.focus_target) {
                s_host.focus_target(it.lat, it.lon, 11, false);
            }
        }
        break;
    case ACT_APT_TAB:
        if (arg >= 0 && arg <= 3) {
            s_apt_tab = (apt_tab_t)arg;
            s_scroll_y = 0;
        }
        break;
    case ACT_FREQ_TUNE:
        if (arg >= 0 && arg < s_apt.n_freq) {
            const uint32_t khz = s_apt.freq[arg].freq_khz;
            const bool ok = pk_airband_set_channel(khz);
            char fbuf[16], msg[48];
            pk_apt_format_freq(fbuf, sizeof(fbuf), khz);
            if (ok) {
                snprintf(msg, sizeof(msg), "VHF %s MHz", fbuf);
                ESP_LOGI(TAG, "Airband tuned to %s MHz (%s)", fbuf, s_apt.freq[arg].callsign);
            } else {
                snprintf(msg, sizeof(msg), "VHF %s ERR", fbuf);
            }
            if (s_host.show_toast) s_host.show_toast(msg, !ok);
        }
        break;
    case ACT_APT_CENTER:
        if (s_apt.valid && s_host.focus_target) {
            s_host.focus_target(s_apt.lat, s_apt.lon, 12, !s_expanded);
        }
        break;
    case ACT_APT_FULLMAP:
        pk_map_sheet_close(false);
        if (s_apt.valid && s_host.focus_target) {
            s_host.focus_target(s_apt.lat, s_apt.lon, 12, false);
        }
        break;
    case ACT_NEAR_NAV:
        if (arg >= 0 && arg < s_apt.n_near_nav) {
            pk_map_sheet_open_navaid(false, s_apt.near_nav[arg].idx,
                                     s_last_ref_lat, s_last_ref_lon, true);
        }
        break;
    case ACT_NEAR_ADSB:
        pk_map_sheet_open_adsb((uint32_t)arg);
        break;
    case ACT_ADSB_BIND:
        pk_adsb_drawer_bind_activate((uint32_t)arg);
        break;
    case ACT_ADSB_FULLMAP:
        pk_map_sheet_close(false);
        break;
    case ACT_NAV_CENTER:
        if (s_nav.valid && s_host.focus_target) {
            s_host.focus_target(s_nav.lat, s_nav.lon, 11, !s_expanded);
        }
        break;
    case ACT_NAV_FULLMAP:
        pk_map_sheet_close(false);
        if (s_nav.valid && s_host.focus_target) {
            s_host.focus_target(s_nav.lat, s_nav.lon, 11, false);
        }
        break;
    default:
        break;
    }
}

void pk_map_sheet_touch_up(void)
{
    if (!s_press_owned) return;
    const bool was_drag = s_dragging;
    const int x = s_down_x, y = s_down_y;
    s_press_owned = false;
    s_dragging    = false;
    if (was_drag) return;

    /* Walk hitboxes in reverse order so later/overlay buttons win. */
    for (int i = s_n_hits - 1; i >= 0; --i) {
        const hit_rect_t *h = &s_hits[i];
        if (x >= h->x0 && x < h->x1 && y >= h->y0 && y < h->y1) {
            execute_hit(h->action, h->arg);
            return;
        }
    }
}
