/* The layouts' rows (layout.h): A, the IDE; C, the thread page (research/ycode-界面形态.html 4). */
#include "ui/ui_internal.h"

static const ui_layout layouts[] = {
    [LAYOUT_IDE] = { .id = LAYOUT_IDE, .sidebar = ui_sidebar, .main = ui_ide_main },
    [LAYOUT_THREAD] = { .id = LAYOUT_THREAD, .thread_page = true, .scope_all = true, .views_in_panel = true, .threads_key_sidebar = true,
                        .own_bars = true, .term_in_panel = true, .sidebar = ui_threadpage_sidebar, .main = ui_threadpage_main },
};

const ui_layout *ui_lay(void) {
    int p = ui_pref(PREF_LAYOUT);
    return p >= 0 && p < (int)(sizeof layouts / sizeof layouts[0]) ? &layouts[p] : &layouts[LAYOUT_IDE];
}
