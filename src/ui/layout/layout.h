/* The layouts (PREF_LAYOUT) as what they do, not which they are (docs/design/product/layout-composition.md,
 * batch 14). A part of the window that acts differently in A and C asks one of these, never "is this C":
 * a new layout is then one more row in presets.c. Step L1 of the batch: only the behavior; the geometry
 * (which parts, where) is still the two frame bodies, until the tree replaces them (step L5). */
#ifndef YC_UI_LAYOUT_H
#define YC_UI_LAYOUT_H

#include <stdbool.h>

struct cui_ctx;

typedef struct ui_layout {
    int id;                       /* LAYOUT_* (settings.h) */
    bool thread_page;             /* a thread shows as the page beside a panel, not as a tab; the panel's tabs are files
                                   * and diffs only (C) */
    bool scope_all;               /* the thread list has every project's threads (C); else the current project's (A) */
    bool views_in_panel;          /* ⌘1–3 and the view switch open the panel's drawer (C); else the sidebar's view (A) */
    bool threads_key_sidebar;     /* ⌘0 shows and hides the sidebar (C); else it goes to the threads (A) */
    bool own_bars;                /* the page and the panel have their own bars in the title bar's band, the sidebar no
                                   * top bar of its own (C); else the sidebar's and the main card's top bars (A) */
    bool term_in_panel;           /* the terminals are a tab of the panel, unless PREF_TERM_PLACE puts them at the
                                   * bottom (C); else always at the bottom (A) */
    void (*sidebar)(struct cui_ctx *ui); /* until the tree (L5): what the sidebar card builds */
    void (*main)(struct cui_ctx *ui); /* ...and the main card */
} ui_layout;

const ui_layout *ui_lay(void);    /* the one PREF_LAYOUT chooses (A when it names none) */

#endif
