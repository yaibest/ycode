/* os/tray.h where there is no tray: none. Linux's StatusNotifierItem (GNOME, KDE) is batch 11 step 8; until then the
 * window there starts a core process of its own and ends it when it closes (ui/main.c). */
#if !defined(__APPLE__) && !defined(_WIN32)
#include "os/tray.h"
#include <stddef.h>

bool yc_tray_init(const unsigned char *rgba, int w, int h, bool template_image, void (*clicked)(int id)) {
    (void)rgba; (void)w; (void)h; (void)template_image; (void)clicked;
    return false;
}
void yc_tray_on_reopen(void (*reopened)(void)) { (void)reopened; }
void yc_tray_menu(const yc_tray_item *items, int n) { (void)items; (void)n; }
void yc_tray_state(int state) { (void)state; }
void yc_tray_show(bool shown) { (void)shown; }
bool yc_tray_available(void) { return false; }
void yc_tray_run(void (*woken)(void)) { (void)woken; }
void yc_tray_wake(void) {}
void yc_tray_busy(bool busy) { (void)busy; }
void yc_tray_stop(void) {}
bool yc_tray_confirm(const char *title, const char *text, const char *ok, const char *cancel) { (void)title; (void)text; (void)ok; (void)cancel; return true; }
#endif
