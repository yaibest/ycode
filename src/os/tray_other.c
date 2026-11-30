/* os/tray.h where there is no tray yet (Windows comes in batch 7; Linux has no common one): none. */
#ifndef __APPLE__
#include "os/tray.h"
#include <stddef.h>

bool yc_tray_init(const unsigned char *rgba, int w, int h, bool template_image, void (*clicked)(int id)) {
    (void)rgba; (void)w; (void)h; (void)template_image; (void)clicked;
    return false;
}
void yc_tray_menu(const yc_tray_item *items, int n) { (void)items; (void)n; }
void yc_tray_state(int state) { (void)state; }
void yc_tray_run(void (*woken)(void)) { (void)woken; }
void yc_tray_wake(void) {}
void yc_tray_stop(void) {}
bool yc_tray_confirm(const char *title, const char *text, const char *ok, const char *cancel) { (void)title; (void)text; (void)ok; (void)cancel; return true; }
#endif
