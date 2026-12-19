/*
 * pk_ui_nav.c — Zero-LVGL compatibility shim for legacy pages during UI v2 migration.
 *
 * Replaces the old LVGL FAB / backbar / toast / demo widget layer completely.
 * Legacy pages call pk_ui_nav_fab_rect(), pk_ui_nav_set_subpage(),
 * pk_ui_nav_toast(), etc. — all forwarded cleanly to pk_shell with zero LVGL.
 */
#include "pk_ui_nav.h"
#include "pk_shell.h"

void pk_ui_nav_init(void) {}
void pk_ui_nav_set_fab_side(bool left) { (void)left; }
void pk_ui_nav_set_fab_y_pct(int y_pct) { (void)y_pct; }
void pk_ui_nav_set_fab_hidden(bool hidden) { (void)hidden; }
void pk_ui_nav_set_radio_home(bool active, bool recordings)
{
    (void)active;
    (void)recordings;
}

/* FAB is retired in UI v2 (replaced by fixed top-left Home/Back bar). */
bool pk_ui_nav_fab_rect(int *out_x, int *out_y, int *out_w, int *out_h)
{
    if (out_x) *out_x = 0;
    if (out_y) *out_y = 0;
    if (out_w) *out_w = 0;
    if (out_h) *out_h = 0;
    return false;
}

void pk_ui_nav_toast(const char *msg, bool is_error)
{
    pk_shell_set_toast(msg, is_error);
}

void pk_ui_nav_set_subpage(bool on, const char *parent_title)
{
    pk_shell_set_subpage(on, parent_title);
}

void pk_ui_nav_set_demo(bool on)
{
    pk_shell_set_demo(on);
}

__attribute__((weak)) void pk_ui_nav_on_menu(void) {}
__attribute__((weak)) void pk_ui_nav_on_level(void) {}
__attribute__((weak)) void pk_ui_nav_on_level_hint(void) {}
__attribute__((weak)) void pk_ui_nav_on_fab_moved(bool left, int y_pct) { (void)left; (void)y_pct; }
__attribute__((weak)) void pk_ui_nav_on_back(void) {}
