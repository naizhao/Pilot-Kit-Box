/*
 * cc -std=gnu11 -I firmware/test/host_stubs -I firmware/main \
 *   firmware/test/test_keyboard_wifi.c firmware/main/keyboard_page.c firmware/main/keyboard_numeric.c \
 *   firmware/main/airband_frequency_input.c -lm -o /tmp/test_pk_keyboard_wifi
 */
/* Host touch/render regression for the production keyboard. Link with
 * keyboard_page.c, keyboard_numeric.c and airband_frequency_input.c. */
#include "keyboard_page.h"
#include "i18n.h"
#include "pfd_aa_text.h"
#include "pfd_draw.h"
#include "apt_detail_page.h"

#include <assert.h>
#include <string.h>

static char submitted[65];
static unsigned commits, cancels;
static char editor[65];

void pk_ui_fab_sync(void) {}
pk_lang_t pk_i18n_get_lang(void) { return PK_LANG_EN; }
const char *pk_i18n_text(pk_tr_id_t id) { (void)id; return ""; }
int pk_aa_cell_h(pk_aa_size_t size) { (void)size; return 26; }
int pk_aa_text_width(const char *text, pk_aa_size_t size)
{
    (void)size;
    return (int)strlen(text) * 15;
}
int pk_aa_puts(uint16_t *fb, int w, int h, int x, int y, const char *text,
               uint16_t color, pk_aa_size_t size)
{
    (void)fb; (void)w; (void)h; (void)x; (void)color;
    if (size == PK_AA_M && y >= 60 && y < 110) strcpy(editor, text);
    return pk_aa_text_width(text, size);
}
void pk_pfd_fill_rect(uint16_t *fb, int x0, int y0, int x1, int y1, uint16_t c)
{
    (void)fb; (void)x0; (void)y0; (void)x1; (void)y1; (void)c;
}
void pk_pfd_fill_round_rect(uint16_t *fb, int x0, int y0, int x1, int y1,
                            int r, uint16_t c)
{
    (void)r;
    pk_pfd_fill_rect(fb, x0, y0, x1, y1, c);
}
void pk_gfx_draw_round_rect_border(uint16_t *fb, int x0, int y0, int x1, int y1,
                                   int r, int t, uint16_t c)
{
    (void)fb; (void)x0; (void)y0; (void)x1; (void)y1; (void)r; (void)t; (void)c;
}
static void tap(int x, int y)
{
    assert(pk_keyboard_page_touch(x, y));
    pk_keyboard_page_touch_up();
}
static void commit(const char *value)
{
    assert(!pk_keyboard_page_active());
    strcpy(submitted, value);
    commits++;
}
static void cancel(void) { cancels++; }

int main(void)
{
    static uint16_t fb[800 * 480];
    pk_keyboard_page_open_wifi("Password", "", 64, true, commit, cancel);
    tap(40, 260);  /* row 1 col 0 = q (default layer a) */
    tap(380, 136); /* direct button 'A' -> uppercase */
    tap(40, 260);  /* row 1 col 0 = Q */
    tap(240, 136); /* direct button '123' -> digits + punctuation */
    tap(40, 190);  /* row 0 col 0 = 1 */
    tap(90, 136);  /* direct button '#+=' -> symbols (1 tap, no cycling!) */
    tap(40, 190);  /* row 0 col 0 = ! */
    tap(490, 136); /* direct button 'a' -> back to lowercase */
    tap(120, 260); /* row 1 col 1 = w */
    tap(660, 136); /* direct button 'SPACE' */
    tap(760, 350); /* DEL -> delete space */
    pk_keyboard_page_render(fb);
    assert(strcmp(editor, "*****") == 0);
    tap(760, 440); /* OK */
    assert(commits == 1 && strcmp(submitted, "qQ1!w") == 0);

    pk_keyboard_page_open_wifi("Password", "", 64, true, commit, cancel);
    for (unsigned i = 0; i < 65; i++) tap(40, 190);
    tap(760, 440);
    assert(commits == 2 && strlen(submitted) == 64);

    pk_keyboard_page_open_wifi("Password", "", 64, true, commit, cancel);
    tap(40, 190);
    tap(720, 28);  /* Cancel */
    assert(commits == 2 && cancels == 1 && !pk_keyboard_page_active());
    pk_keyboard_page_open_wifi("Password", "", 64, true, commit, cancel);
    tap(40, 190);
    tap(600, 28);  /* Clear */
    tap(760, 440);
    assert(commits == 3 && submitted[0] == '\0');

    /* Non-Wi-Fi device name keyboard retains original header & 26-char limit */
    pk_keyboard_page_open("Device name", "", 64, commit, cancel);
    tap(40, 260);
    tap(660, 136); /* Toolbar is Wi-Fi only; tapping input band must be ignored */
    for (unsigned i = 0; i < 40; i++) tap(40, 180);
    tap(760, 440);
    assert(commits == 4 && submitted[0] == 'Q' && submitted[1] == '1');
    assert(strlen(submitted) == PK_KBD_TEXT_MAX && PK_KBD_TEXT_MAX == 26);
    return 0;
}
