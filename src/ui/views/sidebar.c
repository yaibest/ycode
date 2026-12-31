/* The sidebar: the project button and the view's tools, the view (files, search, Git), and at its
 * foot the threads panel: every project's threads (threadlist.c). */
#include "ui/ui_internal.h"
#include "ui/desk/desk.h"
#include "ui/views/projpick.h"
#include "client/res.h"
#include <ykit/stack.h>
#include <cui/cui_app.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* ---- the context bar: which project ---- */

static ui_project *current_project(void) { return model_current_project(); }

/* The project button, Winc's (crates/winc-app/src/view/workspace/sidebar.rs,
 * draw_context_bar and draw_badge): a badge of 20 at 6 in from the left with
 * the name's first two letters on one of ten colors kept per project, the
 * name 34 in, a chevron 9 past it; 24 high, hover and open filled. */
typedef struct {
    char name[128], initials[8];
    int color;
    bool hovered, open, have, menu;   /* menu: a chevron (A); the workbench's is a label */
} project_paint;

static void paint_project(cui_ctx *ui, cui_rect r, void *user) {
    const project_paint *b = user;
    const kit_palette *p = kit_pal();
    if (b->hovered || b->open) cui_draw_rect(ui, r, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(b->open ? p->selected_inactive : p->hover));
    float cy = r.y + r.h / 2, x = r.x + 8;
    if (b->have) {
        const kit_badge_colors *c = &p->badges[b->color % KIT_BADGE_COLORS];
        cui_rect badge = { r.x + 6, cy - 10, 20, 20 };
        cui_draw_rect(ui, badge, CUI_CORNERS(6), kit_c(c->bg));
        cui_text_metrics m = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_INITIALS, b->initials, -1);
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_INITIALS, (cui_vec2){ badge.x + (badge.w - m.width) / 2, cy - m.height / 2 }, kit_c(c->fg), b->initials, -1);
        x = r.x + 34;
    }
    cui_text_metrics m = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, b->name, -1);
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ x, cy - m.height / 2 }, kit_c(b->have ? p->text : p->text_muted), b->name, -1);
    if (b->menu) kit_icon_chevron(ui, x + m.width + 9, cy, 6.5f, 1.57079633f, kit_c(p->text_muted));
}

static bool test_project_menu;   /* self test: open the menu as a click on the button would */
void ui_sidebar_test_project_menu(void) { test_project_menu = true; }

static void project_go(ui_project *pr) {
    /* the project's own folder: its tabs as they were left (session.c), else its newest thread there */
    bool any = false;
    for (int k = 0; k < M.nthreads && !any; k++) any = M.threads[k]->project == pr->id;
    M.current_project = pr->id;
    M.selected = 0;
    if (!any) M.select_next_new = pr->id;   /* its folder still browses (model_browse_thread) */
    int64_t focus = ui_project_focus(pr->id);   /* 12-10: its first thread to accept, else running, in front */
    if (focus) ui_select_thread(focus);
    else ui_desk_leave();
}

/* the projects to switch to (projpick.h: the search, the last used, the spaces or folders), then what else there is to do,
 * always in view under them */
#define PL_WIDTH 320.0f
#define PL_ACTION 28.0f        /* an action's height (KIT_MENU_ROW) */
static ui_projpick_state PL = { .section = UI_PROJPICK_ALL, .at = -1 };
static bool pl_was;            /* the menu was open last frame */
int ui_sidebar_test_projects(int *built) { return ui_projpick_test(built, NULL); }
void ui_sidebar_test_project_query(const char *q) { yb_snprintf(PL.query, sizeof PL.query, "%s", q); PL.at = *q ? 0 : -1; }

static void project_menu(cui_ctx *ui, ui_project *cur) {
    bool intro = cur && !cur->bot && !cur->group;
    int actions = 5 + (ui_bots_on() ? 1 : 0) + (cur && cur->bot && ui_bot_shown(model_bot(cur->bot)) ? 1 : 0) + (cur && !cur->bot ? 1 : 0) + (intro || (cur && cur->group) ? 1 : 0);
    float room = cui_viewport_size(ui).y - 90 - 40 - (float)actions * PL_ACTION - 24;   /* under the button, less the field and the actions */
    int64_t to = ui_projpick_one(ui, "projects", &PL, .cur = cur ? cur->id : 0, .bots = ui_bots_on(), .groups = true, .sums = true, .max_height = room < 380 ? room : 380);
    if (to) { ui_project *p = model_project(to); if (p) project_go(p); cui_popover_close(ui, "project-menu"); }
    kit_menu_separator(ui);
    if (kit_menu_item(ui, TR(sidebar_add_project), .icon = CUI_ICON_FOLDER_OPEN)) ui_add_project();
    if (kit_menu_item(ui, TR(group_new), .icon = CUI_ICON_PACKAGE)) ui_group_new_open(0);
    if (kit_menu_item(ui, TR(space_new), .icon = CUI_ICON_LAYERS)) ui_space_new_open(0);
    if (ui_bots_on() && kit_menu_item(ui, TR(sidebar_new_bot), .icon = CUI_ICON_SPARKLES)) ui_new_bot();
    if (!cur) return;
    kit_menu_separator(ui);
    if (cur->bot && ui_bot_shown(model_bot(cur->bot)) && kit_menu_item(ui, TR(sidebar_bot_automations), .icon = CUI_ICON_CLOCK)) ui_bot_automations(cur->bot);
    if (!cur->bot && ui_lead_menu_item(ui)) ui_lead_open(cur->id);
    if (cur->group && kit_menu_item(ui, TR(group_members_menu), .icon = CUI_ICON_FOLDER)) ui_group_edit_open(cur->id);
    if (intro && kit_menu_item(ui, TR(intro_menu), .icon = CUI_ICON_INFO)) ui_intro_open(cur->id);
    if (kit_menu_item(ui, ui_remove_text(cur), .icon = CUI_ICON_TRASH_2, .danger = true)) ui_confirm_remove_project(cur->id);
}

static void project_button(cui_ctx *ui, ui_project *cur) {
    project_paint b;
    memset(&b, 0, sizeof b);
    b.menu = ui_lay()->project_list;   /* the workbench: its name only, no menu (the Dock switches and adds projects) */
    b.have = cur != NULL;
    yb_snprintf(b.name, sizeof b.name, "%s", cur ? cur->name : TR(sidebar_no_project));
    if (cur) {
        int n = 0;
        for (const char *s = cur->name; *s && n < 2; s++)
            if ((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9')) b.initials[n++] = (char)(*s >= 'a' && *s <= 'z' ? *s - 32 : *s);
        if (!n) b.initials[0] = '#';
        b.color = ui_badge_color(cur);
    }
    b.hovered = b.menu && kit_hovering(ui, "project");
    b.open = b.menu && cui_popover_is_open(ui, "project-menu");
    float w = (b.have ? 34 : 8) + cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, b.name, -1).width + (b.menu ? 18 : 6);
    cui_canvas_result r = kit_painted(ui, "project", CUI_PX(w), CUI_PX(KIT_BUTTON_SMALL), paint_project, &b, sizeof b);
    if (!b.menu) return;
    if (r.clicked || test_project_menu) cui_popover_toggle(ui, "project-menu");
    test_project_menu = false;
    if (b.open && !pl_was) { ui_projpick_init(&PL, NULL, 0); PL.focus = true; }
    pl_was = b.open;
    if (b.open) ui_projpick_escape(ui, &PL);
    kit_menu(ui, "project-menu", .placement = CUI_PLACE_BOTTOM_START, .width = PL_WIDTH, .max_height = cui_viewport_size(ui).y - 80) { project_menu(ui, cur); }
}

/* a project's badge color (Winc's badge_color and preferred_color, crates/winc-config/src/state.rs,
 * Apache-2.0): FNV-1a of the folder's name; the first KIT_BADGE_COLORS projects each a different
 * one, a later one taking the next free color from its own */
static int preferred_color(const char *path) {
    const char *name = strrchr(path, '/');
    name = name && name[1] ? name + 1 : path;
    uint32_t h = 0x811c9dc5u;
    for (const unsigned char *q = (const unsigned char *)name; *q; q++) h = (h ^ *q) * 0x01000193u;
    return (int)(h % KIT_BADGE_COLORS);
}

int ui_badge_color(const ui_project *pr) {
    /* the first ones by id (the order they were added in), not by their place in the list: moving a project
     * (batch 14, CMD_PROJECT_MOVE) does not change another's color */
    bool taken[KIT_BADGE_COLORS] = { false };
    int64_t after = 0;
    for (int n = 0; n < KIT_BADGE_COLORS; n++) {
        const ui_project *next = NULL;   /* the lowest id above the last one */
        for (int i = 0; i < M.nprojects; i++)
            if (M.projects[i].id > after && (!next || M.projects[i].id < next->id)) next = &M.projects[i];
        if (!next) break;
        after = next->id;
        int c = preferred_color(next->path ? next->path : "");
        for (int k = 0; k < KIT_BADGE_COLORS && taken[c]; k++) c = (c + 1) % KIT_BADGE_COLORS;
        taken[c] = true;
        if (next == pr) return c;
    }
    return preferred_color(pr && pr->path ? pr->path : "");
}

void ui_aside_context(cui_ctx *ui) {   /* A's sidebar's first row: the project button, the view's tools */
    ui_project *cur = current_project();
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(KIT_SIDEBAR_HEADER), .align = CUI_ALIGN_CENTER, .pad_left = 8, .pad_right = 8, .gap = KIT_BUTTON_GAP) {
        project_button(ui, cur);
        cui_box(ui, .width = CUI_FILL) {}
        int64_t t = model_view_root();   /* the views' folder: the selected thread's, else the project's */
        if (M.sidebar_view == VIEW_FILES) {
            /* Winc's tree tools, in its order */
            if (t && ui_icon_button(ui, "new-file", ICON_ADD_FILE, KIT_BUTTON_SMALL, TR(sidebar_new_file))) ui_files_new(t, false);
            if (t && ui_icon_button(ui, "new-folder", ICON_ADD_FOLDER, KIT_BUTTON_SMALL, TR(sidebar_new_folder))) ui_files_new(t, true);
            if (t && ui_icon_button(ui, "refresh", ICON_REFRESH, KIT_BUTTON_SMALL, TR(common_refresh))) ui_files_refresh();
            if (t && ui_icon_button(ui, "collapse", ICON_COLLAPSE_ALL, KIT_BUTTON_SMALL, TR(sidebar_collapse))) model_files_collapse();
            if (t && ui_icon_button(ui, "locate", ICON_LOCATE, KIT_BUTTON_SMALL, TR(sidebar_locate))) ui_files_locate(t);
        } else if (M.sidebar_view == VIEW_SEARCH) {
            if (t) ui_search_tools(ui, t);
        } else if (M.sidebar_view == VIEW_GIT) {
            if (t) ui_git_tools(ui, t);
        }
    }
}

/* ---- the threads panel at the sidebar's foot (A, research/ycode-界面形态.html 4.3) ----
 * Every project's threads (threadlist.c) under the view, whichever view it is, so they stay while
 * the files, search or Git view shows; above it the files view keeps its outline. Its header is the
 * outline's (a separator, a chevron, the name), with what waits and runs beside the name, so a
 * closed panel still tells; its top edge drags its height. */
#define THREADS_GAP 2.0f
#define THREADS_HEADER (1.0f + THREADS_GAP + KIT_TREE_ROW + THREADS_GAP)
#define THREADS_MIN (3 * KIT_TREE_ROW)
#define BOTS_ROWS_A 5   /* the bots' panel above (A): rows shown until dragged, then its list scrolls */

static float threads_shown_h;   /* the list's height last frame (self test) */
float ui_sidebar_test_threads_height(void) { return threads_shown_h; }

static void threads_tools(cui_ctx *ui, void *user) {
    (void)user;
    ui_project *cur = current_project();
    if (cur && ui_icon_button(ui, "new-thread", ICON_NEW_THREAD, KIT_BUTTON_SMALL, ui_tip(TR(cmd_new_thread), UI_K_NEW_THREAD))) {
        M.threads_open = true;
        ui_new_thread(cur->id, false);
    }
}

/* what the view keeps over the threads, which give first: Git has its commit box and two rows over the list. In a project
 * group its members' rows are over and under it: heights() */
#define VIEW_MIN 120.0f
#define VIEW_MIN_GIT 224.0f
#define VIEW_MIN_OUTLINE 173.0f   /* three rows of files, the outline's header, three of its rows (files.c OUTLINE_LEAST) */
#define VIEW_MIN_WHERE 38.0f   /* a project group's search: the field that chooses the member */
#define BENCH_FILES_MIN 160.0f
static float view_least(float least) {
    if (M.sidebar_view == VIEW_GIT && least < VIEW_MIN_GIT) least = VIEW_MIN_GIT;
    if (M.sidebar_view == VIEW_FILES && M.outline_open && least < VIEW_MIN_OUTLINE) least = VIEW_MIN_OUTLINE;
    return least + (M.sidebar_view == VIEW_SEARCH && ui_group_in_front() ? VIEW_MIN_WHERE : 0);
}
float ui_aside_view_least(void) { return view_least(ui_lay()->threads_flat ? BENCH_FILES_MIN : VIEW_MIN); }

/* the heights of A's and the workbench's sections. The view (the files) takes the rest and keeps its least; then the
 * threads theirs (closed: none), then the project groups, then the bots, who give first. A dragged height the window has no room for is kept,
 * and comes back with the room */
#define GRIP_FOOT 5.0f
typedef struct { float bots, bots_least, bots_most, groups, groups_least, groups_most, threads, threads_most, view; } side_heights;

static side_heights heights(cui_ctx *ui) {
    side_heights o;
    memset(&o, 0, sizeof o);
    bool bench = ui_lay()->threads_flat;   /* its threads over the view; they do not fold */
    bool bots = ui_bots_on() && !M.bots_panel_closed, any = ui_groups_count() > 0, groups = any && !M.groups_panel_closed;
    float avail = cui_viewport_size(ui).y - KIT_MARGIN - KIT_STATUS - KIT_TOP_BAR - KIT_SIDEBAR_HEADER - THREADS_HEADER
                - (ui_bots_on() ? THREADS_HEADER : 0) - (any ? THREADS_HEADER : 0) - (bench ? GRIP_FOOT * (float)(1 + bots + groups) : 0);
    float room = avail - ui_aside_view_least(), threads_least = bench || M.threads_open ? THREADS_MIN : 0;
    o.bots_least = ui_bots_count() ? ui_bots_height(1) : fminf(ui_bots_height(1), 2 * KIT_TREE_ROW);   /* (the card of none yet scrolls when there is no room) */
    o.groups_least = ui_groups_height(1);
    if (M.sidebar_view != VIEW_SEARCH) room -= ui_group_roots_least(room - threads_least - (bots ? o.bots_least : 0) - (groups ? o.groups_least : 0));
    if (groups) {
        o.groups = M.groups_height > 0 ? M.groups_height : ui_groups_height(BOTS_ROWS_A);
        o.groups = fmaxf(fminf(o.groups, room - threads_least - (bots ? o.bots_least : 0)), o.groups_least);
    }
    if (bots) o.bots = ui_bots_count() && M.bots_height > 0 ? M.bots_height : ui_bots_height(BOTS_ROWS_A);
    if (o.bots > room - threads_least - o.groups) o.bots = room - threads_least - o.groups;
    if (bots && o.bots < o.bots_least) o.bots = o.bots_least;
    float over = o.bots + o.groups, left = avail - over, h = bench ? M.bench_threads_height : M.threads_height;   /* never dragged: a part of what is left */
    if (h <= 0) h = bench ? roundf(left * 0.45f) : fminf(10 * KIT_TREE_ROW + 4, left / 2);
    o.threads_most = fmaxf(room - over, THREADS_MIN);
    o.threads = fmaxf(fminf(h, o.threads_most), THREADS_MIN);
    /* the workbench's bots and groups push the threads down, which give when the view has no more to give; A's grow up into the view */
    float rest = room - (bench ? threads_least : M.threads_open ? o.threads : 0);
    o.bots_most = fmaxf(rest - o.groups, o.bots_least);
    o.groups_most = fmaxf(rest - o.bots, o.groups_least);
    o.view = avail - over - (bench || M.threads_open ? o.threads : 0);
    return o;
}
/* the height the view has this frame, 0 not in the sidebar (C's drawer) */
float ui_aside_view_height(cui_ctx *ui) { return ui_lay()->views_in_panel ? 0 : heights(ui).view; }

/* A's sections (ui/layout/presets.c): the threads at the foot, their height dragged by their top edge */
void ui_aside_threads(cui_ctx *ui, kit_stack_section *s) {
    side_heights o = heights(ui);
    int waiting, running, review;
    ui_thread_list_counts(&waiting, &running, &review);
    threads_shown_h = M.threads_open ? o.threads : 0;
    *s = (kit_stack_section){ .title = TR(threads_title), .head_id = "threads-head", .fold_id = "threads-fold", .open = &M.threads_open,
                       .waiting = waiting, .review = review, .running = running, .tools = threads_tools,
                       .height = KIT_SEC_DRAG, .h = o.threads, .grip_id = "threads-grip", .drag = &M.threads_height,
                       .min = THREADS_MIN, .most = o.threads_most };
}

/* the workbench's threads (docs/design/product/layout-bench.md): under the Bots, over the project's row and the files;
 * they do not fold, and the edge between them and the files drags their height (the files take the rest) */
void ui_bench_threads(cui_ctx *ui, kit_stack_section *s) {
    side_heights o = heights(ui);
    int waiting, running, review;
    ui_thread_list_counts(&waiting, &running, &review);
    threads_shown_h = o.threads;
    *s = (kit_stack_section){ .title = TR(threads_title), .head_id = "threads-head", .waiting = waiting, .review = review, .running = running,
                       .tools = threads_tools, .height = KIT_SEC_DRAG, .h = o.threads, .grip_id = "bench-threads-grip", .grip_foot = true,
                       .drag = &M.bench_threads_height, .min = THREADS_MIN, .most = o.threads_most };
}

static void bots_tools(cui_ctx *ui, void *user) {
    (void)user;
    if (ui_icon_button(ui, "new-bot", ICON_PLUS, KIT_BUTTON_SMALL, TR(bot_new_title))) { M.bots_panel_closed = false; ui_bots_new(); }
}

/* the bots' panel above the threads' (docs/design/bot/page.md; A): folds as that one does; its header says what waits */
void ui_aside_bots(cui_ctx *ui, kit_stack_section *s) {
    side_heights o = heights(ui);
    bool foot = ui_lay()->threads_flat;   /* the workbench: over the threads, dragged by its foot; A: under the view, by its top edge */
    *s = (kit_stack_section){ .title = TR(threads_bots), .head_id = "bots-head", .fold_id = "bots-panel-fold", .closed = &M.bots_panel_closed,
                       .waiting = ui_bots_waiting(), .tools = bots_tools,
                       .height = ui_bots_count() ? KIT_SEC_DRAG : KIT_SEC_OWN, .h = o.bots > 0 ? o.bots : ui_bots_height(BOTS_ROWS_A), .grip_id = "bots-grip",
                       .grip_foot = foot, .grip_plain = true, .drag = &M.bots_height, .min = o.bots_least, .most = o.bots_most,
                       .shown_id = "a-bots-shown", .hidden = !ui_bots_on() };   /* (12-10: bots off, no section) */
}
void ui_aside_bots_list(cui_ctx *ui) { ui_bots_list(ui); }

static void groups_tools(cui_ctx *ui, void *user) {
    (void)user;
    if (ui_icon_button(ui, "new-group", ICON_PLUS, KIT_BUTTON_SMALL, TR(group_new_title))) ui_group_new_open(0);
}

/* the project groups under the Bots, the same way (plan 27, docs/design/group/group.md PG1): there while there is one */
void ui_aside_groups(cui_ctx *ui, kit_stack_section *s) {
    side_heights o = heights(ui);
    int waiting, running, review;
    ui_groups_sum(&waiting, &running, &review);
    *s = (kit_stack_section){ .title = TR(threads_groups), .head_id = "groups-head", .fold_id = "groups-panel-fold", .closed = &M.groups_panel_closed,
                       .waiting = waiting, .review = review, .running = running, .tools = groups_tools,
                       .height = KIT_SEC_DRAG, .h = o.groups > 0 ? o.groups : ui_groups_height(BOTS_ROWS_A), .grip_id = "groups-grip",
                       .grip_foot = ui_lay()->threads_flat, .grip_plain = true, .drag = &M.groups_height, .min = o.groups_least, .most = o.groups_most,
                       .shown_id = "a-groups-shown", .hidden = !ui_groups_count() };
}

/* the view the sidebar shows (files, search, Git) */
void ui_aside_view(cui_ctx *ui) {
    switch (M.sidebar_view) {
    case VIEW_SEARCH: ui_search_view(ui); break;
    case VIEW_GIT: ui_git_view(ui); break;
    default: ui_files_tree(ui); break;
    }
}
