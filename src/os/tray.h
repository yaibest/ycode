/* A menu bar item (macOS NSStatusItem) with its menu, for the tray (ui/tray/tray.c; docs/design/product/tray-resident.md).
 * It knows nothing of bots or threads: an icon, a menu described by plain rows, which row was clicked. The main thread
 * only; yc_tray_wake is the one call from any thread. tray_mac.m; tray_win.c (the notification area); tray_other.c
 * (none yet: Linux's StatusNotifierItem is batch 11 step 8; without a tray the window's core ends with the window). */
#ifndef YC_TRAY_H
#define YC_TRAY_H
#include <stdbool.h>

enum { YC_TRAY_PLAIN = 0, YC_TRAY_DOT, YC_TRAY_WARN };   /* the icon: as it is; a dot (something waits); a warning mark */

typedef struct {
    const char *label;     /* NULL with separator */
    const char *detail;    /* at the right, dim (a bot's "next 18:00"); NULL none */
    int id;                /* given back when clicked; 0 not clickable */
    bool checked, disabled, separator, child;   /* child: indented under the row before (a group's item) */
} yc_tray_item;

/* the icon from w x h RGBA pixels (template: macOS draws it in the menu bar's color); false: no tray here */
bool yc_tray_init(const unsigned char *rgba, int w, int h, bool template_image, void (*clicked)(int id));
/* The app opened again while only the tray runs (macOS: the Dock, the Finder, Spotlight or `open` find this process
 * running as dev.ycode.app and send it a reopen instead of starting a window): reopened() on the main thread. Nothing
 * on Windows and Linux, where opening the app starts a window of its own. */
void yc_tray_on_reopen(void (*reopened)(void));
void yc_tray_menu(const yc_tray_item *items, int n);   /* the menu replaced (copied) */
void yc_tray_state(int state);                         /* YC_TRAY_* */
void yc_tray_show(bool shown);                         /* the icon in the menu bar or not (the setting "show in the menu bar") */
bool yc_tray_available(void);                          /* this system has a tray (before yc_tray_init: whether to keep a core resident) */
void yc_tray_run(void (*woken)(void));                 /* the main loop; woken() on the main thread after each yc_tray_wake */
void yc_tray_wake(void);                               /* any thread */
/* The process has work (a window connected, an agent or a bot running): the system does not throttle it meanwhile.
 * macOS puts an accessory app with no window into App Nap after a while (2026-12-09: the core at priority 4, starved
 * for over 15 s while builds took every core, and the window said it did not answer); Windows 11 likewise runs a
 * windowless process at EcoQoS. Off again when idle, so a resident core still saves power. Main thread. */
void yc_tray_busy(bool busy);
void yc_tray_stop(void);                               /* yc_tray_run returns */
/* a system alert with two buttons, over everything: true for ok */
bool yc_tray_confirm(const char *title, const char *text, const char *ok, const char *cancel);

#endif
