/* The layouts (PREF_LAYOUT) as what they do, not which they are (docs/design/product/layout-composition.md,
 * batch 14). A part of the window that acts differently in A and C asks one of these, never "is this C":
 * a new layout is then one more row in presets.c. The geometry (which parts, where) is its tree
 * (tree.h, step L5). */
#ifndef YC_UI_LAYOUT_H
#define YC_UI_LAYOUT_H

#include <stdbool.h>
#include "ui/layout/tree.h"

struct cui_ctx;

enum { UI_DOCK_NEVER = 0, UI_DOCK_OPTIONAL, UI_DOCK_ALWAYS };   /* ui_layout.dock */

typedef struct ui_layout {
    int id;                       /* LAYOUT_* (settings.h) */
    bool thread_page;             /* a thread shows as the page beside a panel, not as a tab; the panel's tabs are files
                                   * and diffs only (C) */
    bool scope_all;               /* the thread list has every project's threads (C); else the current project's (A) */
    bool list_spaces;             /* with spaces made (batch 23): the thread list chooses between them or has a section for each, and the
                                   * activity of all of them at its foot; the page says its thread's project (C) */
    bool views_in_panel;          /* ⌘1–3 and the view switch open the panel's drawer (C); else the sidebar's view (A) */
    bool threads_key_sidebar;     /* ⌘0 shows and hides the sidebar (C); else it goes to the threads (A) */
    bool own_bars;                /* the page and the panel have their own bars in the title bar's band, the sidebar no
                                   * top bar of its own (C); else the sidebar's and the main card's top bars (A) */
    bool term_in_panel;           /* the terminals are a tab of the panel, unless PREF_TERM_PLACE puts them at the
                                   * bottom (C); else always at the bottom (A) */
    bool sidebar_bar;             /* the sidebar has its own top bar (the view switch, back and forward): A, the workbench */
    bool project_list;            /* the sidebar's project button opens a menu listing the projects (A); the workbench's
                                   * is its name alone (its Dock switches and adds projects) */
    bool launcher;                /* the panel with nothing in it shows the launcher (C) */
    bool threads_flat;            /* the thread list is the current project's rows alone: no search (its "N more" popover
                                   * has one), no project header, as many rows as its height fits (the workbench) */
    bool focus_last;              /* a switch to a project goes, past an error not seen, a thread waiting, one to review, one
                                   * running, to what it last showed (a thread, its blank page): ui_project_focus (the workbench) */
    bool panel_auto;              /* the panel opens for a file or a diff opened, closes once its last tab is (the workbench) */
    float sidebar_floats_below;   /* a window narrower than this: the sidebar floats over the content (the workbench), 0 never */
    int dock;                     /* the project Dock (views/dock.c): UI_DOCK_NEVER (C), _OPTIONAL (A), _ALWAYS (the workbench) */
    const ui_lnode *tree;         /* its geometry (tree.h): between the window's title bar and its status bar */
} ui_layout;

const ui_layout *ui_lay(void);    /* the one PREF_LAYOUT chooses (A when it names none) */

#endif
