/* A menu bar item (macOS NSStatusItem) with its menu, for the tray (ui/tray/tray.c; docs/design/product/tray-resident.md).
 * It knows nothing of bots or threads: an icon, a menu described by plain rows, which row was clicked. The main thread
 * only; yc_tray_wake is the one call from any thread. tray_mac.m; tray_win.c (the notification area); tray_other.c
 * (none yet: Linux's StatusNotifierItem is batch 11 step 8; without a tray the window runs the core in its process). */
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
void yc_tray_menu(const yc_tray_item *items, int n);   /* the menu replaced (copied) */
void yc_tray_state(int state);                         /* YC_TRAY_* */
void yc_tray_show(bool shown);                         /* the icon in the menu bar or not (the setting "show in the menu bar") */
bool yc_tray_available(void);                          /* this system has a tray (before yc_tray_init: whether to keep a core resident) */
void yc_tray_run(void (*woken)(void));                 /* the main loop; woken() on the main thread after each yc_tray_wake */
void yc_tray_wake(void);                               /* any thread */
void yc_tray_stop(void);                               /* yc_tray_run returns */
/* a system alert with two buttons, over everything: true for ok */
bool yc_tray_confirm(const char *title, const char *text, const char *ok, const char *cancel);

#endif
