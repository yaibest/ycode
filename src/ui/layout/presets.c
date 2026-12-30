/* The layouts (layout.h): what each does, and its tree (tree.h) of the window's parts between the title bar and the
 * status bar. A, the IDE; C, the thread page (research/ycode-界面形态.html 4). The parts are the views' (chrome.c's
 * frame, sidebar.c's A sidebar, threadpage.c's C page and panel, threadlist.c's lists, termpanel.c). */
#include "ui/ui_internal.h"
#include "ui/desk/desk.h"

/* ---- shared by both ---- */

static const ui_lnode side_top = { "side-top", LN_LEAF, .leaf = ui_frame_sidebar_top };
static const ui_lnode threads_list = { "threads-list", LN_LEAF, .leaf = ui_thread_list };
static const ui_lnode main_top = { "main-top", LN_LEAF, .leaf = ui_frame_main_top };
static const ui_lnode terminal = { "terminal", LN_LEAF, .leaf = ui_frame_term };
/* plan 19: the remote desktop -- its sidebar row (above the Bots, shown while the environment can be viewed) and its
 * page, a split over the main content (ui/desk/deskui.c: over it, the content fading; the terminal below stays) */
static const ui_lnode desk_list = { "desk-list", LN_LEAF, .leaf = ui_desk_list };
static const ui_lnode desk_page = { "desk-page", LN_LEAF, .leaf = ui_desk_page };

/* ---- A: the sidebar (the project, the view, Bots, project groups, the threads), the tabs and panes over the terminal ---- */

static const ui_lnode a_context = { "a-context", LN_LEAF, .leaf = ui_aside_context };
static const ui_lnode a_view_part = { "a-view", LN_LEAF, .leaf = ui_aside_view };
static const ui_lnode a_view = { "a-view-box", LN_BOX, .kids = { &a_view_part } };
static const ui_lnode a_bots_list = { "a-bots-list", LN_LEAF, .leaf = ui_aside_bots_list };
static const ui_lnode a_bots = { "a-bots", LN_SECTION, .section = ui_aside_bots, .kids = { &a_bots_list } };
static const ui_lnode a_groups_list = { "a-groups-list", LN_LEAF, .leaf = ui_groups_list };
static const ui_lnode a_groups = { "a-groups", LN_SECTION, .section = ui_aside_groups, .kids = { &a_groups_list } };   /* the project groups (plan 27), under the Bots in every layout */
static const ui_lnode a_threads = { "a-threads", LN_SECTION, .section = ui_aside_threads, .kids = { &threads_list } };
static const ui_lnode a_side = { "a-side", LN_SEQ, .kids = { &side_top, &a_context, &a_view, &desk_list, &a_bots, &a_groups, &a_threads } };
static const ui_lnode a_main = { "a-main", LN_LEAF, .leaf = ui_ide_main };
static const ui_lnode a_content = { "a-content", LN_SEQ, .kids = { &main_top, &a_main } };
static const ui_lnode a_desk = { "a-desk", LN_SPLIT, .split = ui_desk_split, .kids = { &desk_page, &a_content } };
static const ui_lnode a_column = { "a-column", LN_SPLIT, .split = ui_frame_term_split, .kids = { &a_desk, &terminal } };
static const ui_lnode a_split = { "a-split", LN_SPLIT, .split = ui_frame_sidebar_split, .kids = { &a_side, &a_column } };
static const ui_lnode rail = { "dock-rail", LN_LEAF, .leaf = ui_dock_rail };   /* the project Dock's rail, when it shows (dock.c) */
static const ui_lnode a_tree = { "a", LN_BOX, .box = ui_frame_row, .kids = { &rail, &a_split } };

/* ---- C: the sidebar (Bots, project groups, every project's threads), the page and its panel (the drawer, the tabs) ---- */

static const ui_lnode c_bots_list = { "c-bots-list", LN_LEAF, .leaf = ui_cbots_list };
static const ui_lnode c_bots = { "c-bots", LN_SECTION, .section = ui_csection_bots, .kids = { &c_bots_list } };
static const ui_lnode c_groups_list = { "c-groups-list", LN_LEAF, .leaf = ui_groups_list };
static const ui_lnode c_groups = { "c-groups", LN_SECTION, .section = ui_csection_groups, .kids = { &c_groups_list } };
static const ui_lnode c_threads = { "c-threads", LN_SECTION, .section = ui_csection_threads, .kids = { &threads_list } };
static const ui_lnode c_side = { "c-side", LN_SEQ, .kids = { &side_top, &desk_list, &c_bots, &c_groups, &c_threads } };   /* (the gap under the Bots theirs: it goes with them) */
static const ui_lnode c_page = { "c-page", LN_LEAF, .leaf = ui_cpage_page };
static const ui_lnode c_panel_head = { "c-panel-head", LN_LEAF, .leaf = ui_cpanel_head };
static const ui_lnode c_views = { "c-views", LN_LEAF, .leaf = ui_cpanel_views };
static const ui_lnode c_panel_content = { "c-panel-content", LN_LEAF, .leaf = ui_cpanel_content };
static const ui_lnode c_drawer = { "c-drawer", LN_SPLIT, .split = ui_cpanel_drawer, .kids = { &c_views, &c_panel_content } };
static const ui_lnode c_body = { "c-panel-body", LN_BOX, .box = ui_cpanel_body, .kids = { &c_drawer } };
static const ui_lnode c_panel = { "c-panel", LN_SEQ, .kids = { &c_panel_head, &c_body } };
static const ui_lnode b_body = { "b-panel-body", LN_BOX, .box = ui_cpanel_body, .kids = { &c_panel_content } };
static const ui_lnode c_panel_head_body = { "b-panel", LN_SEQ, .kids = { &c_panel_head, &b_body } };
static const ui_lnode c_split = { "c-split", LN_SPLIT, .split = ui_cpage_split, .kids = { &c_page, &c_panel } };
static const ui_lnode c_picker = { "c-picker", LN_LEAF, .leaf = ui_cpage_picker };
static const ui_lnode c_card = { "c-card", LN_BOX, .box = ui_cpage_card, .kids = { &c_split, &c_picker } };
static const ui_lnode c_content = { "c-content", LN_SEQ, .kids = { &main_top, &c_card } };
static const ui_lnode c_desk = { "c-desk", LN_SPLIT, .split = ui_desk_split, .kids = { &desk_page, &c_content } };
static const ui_lnode c_column = { "c-column", LN_SPLIT, .split = ui_frame_term_split, .kids = { &c_desk, &terminal } };
static const ui_lnode c_tree = { "c", LN_SPLIT, .split = ui_frame_sidebar_split, .kids = { &c_side, &c_column } };

/* ---- the workbench (docs/design/product/layout-bench.md): A's sidebar (the current project's threads, the views),
 * C's page with an editor beside it (no drawer: the views are the sidebar's; the launcher only when "+" asks for it: it closes when empty) ---- */

static const ui_lnode b_split = { "b-split", LN_SPLIT, .split = ui_cpage_split, .kids = { &c_page, &c_panel_head_body } };
static const ui_lnode b_card = { "b-card", LN_BOX, .box = ui_cpage_card, .kids = { &b_split, &c_picker } };
static const ui_lnode b_content = { "b-content", LN_SEQ, .kids = { &main_top, &b_card } };
static const ui_lnode b_desk = { "b-desk", LN_SPLIT, .split = ui_desk_split, .kids = { &desk_page, &b_content } };
static const ui_lnode b_column = { "b-column", LN_SPLIT, .split = ui_frame_term_split, .kids = { &b_desk, &terminal } };
/* its sidebar, top to bottom: the Bots and the project groups (folding), the project's threads (not folding; the edge under them drags
 * their height), the project's row with the view's tools, the view (the files, search, Git) filling the rest */
static const ui_lnode b_threads = { "b-threads", LN_SECTION, .section = ui_bench_threads, .kids = { &threads_list } };
static const ui_lnode b_side = { "b-side", LN_SEQ, .kids = { &side_top, &desk_list, &a_bots, &a_groups, &b_threads, &a_context, &a_view } };
static const ui_lnode b_side_split = { "bench-split", LN_SPLIT, .split = ui_frame_sidebar_split, .kids = { &b_side, &b_column } };
static const ui_lnode b_tree = { "bench", LN_BOX, .box = ui_frame_row, .kids = { &rail, &b_side_split } };

static const ui_layout layouts[] = {
    [LAYOUT_IDE] = { .id = LAYOUT_IDE, .sidebar_bar = true, .project_list = true, .dock = UI_DOCK_OPTIONAL, .tree = &a_tree },
    [LAYOUT_THREAD] = { .id = LAYOUT_THREAD, .thread_page = true, .scope_all = true, .list_spaces = true, .views_in_panel = true, .threads_key_sidebar = true,
                        .own_bars = true, .term_in_panel = true, .launcher = true, .tree = &c_tree },
    [LAYOUT_BENCH] = { .id = LAYOUT_BENCH, .thread_page = true, .threads_key_sidebar = true, .own_bars = true, .term_in_panel = true,
                       .sidebar_bar = true, .threads_flat = true, .focus_last = true, .panel_auto = true, .sidebar_floats_below = 1000, .dock = UI_DOCK_ALWAYS, .tree = &b_tree },
};

const ui_layout *ui_lay(void) {
    int p = ui_pref(PREF_LAYOUT);
    return p >= 0 && p < (int)(sizeof layouts / sizeof layouts[0]) ? &layouts[p] : &layouts[LAYOUT_IDE];
}
