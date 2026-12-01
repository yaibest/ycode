/* The application's own menus in the system menu bar (macOS, L7; docs/ui.md). It knows nothing of ycode's commands:
 * plain rows, each `menu` row starting a top-level menu, the rows after it its items. A row's keys are shown at the
 * right only, never bound: the window's own key handling stays the one place keys act (keys.c), so nothing runs
 * twice and rebinding needs no menu. picked(id) on the UI thread. menubar_mac.m; menubar_other.c (none). */
#ifndef YC_MENUBAR_H
#define YC_MENUBAR_H
#include <stdbool.h>

typedef struct {
    const char *label;   /* NULL with separator */
    const char *keys;    /* "⇧⌘P", shown dim at the right; NULL none */
    int id;              /* given to picked; 0 not clickable */
    bool menu, separator, disabled;
} yc_menubar_item;

/* The menus replaced (copied); they go between the application's menu and the Window menu. UI thread only. */
void yc_menubar_set(const yc_menubar_item *items, int n, void (*picked)(int id));
/* self test: the menus put there, their titles joined by "|" into out; -1 where there is no menu bar */
int yc_menubar_test(char *out, int cap);
/* self test: the item of that menu with that title (its label, the keys after a tab left out) clicked; false none */
bool yc_menubar_test_pick(const char *menu, const char *label);

#endif
