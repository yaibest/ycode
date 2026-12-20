/* The sidebar: the project button and the view's tools, the view (files, search, Git), and at its
 * foot the threads panel: every project's threads (threadlist.c). */
#include "ui/ui_internal.h"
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

static void project_items(cui_ctx *ui, ui_project *cur) {
    /* the projects to switch to */
    for (int i = 0; i < M.nprojects; i++) {
        ui_project *pr = &M.projects[i];
        int busy = 0;
        for (int k = 0; k < M.nthreads; k++) busy += M.threads[k]->project == pr->id && ui_thread_busy(M.threads[k]);
        char n[24] = "";
        if (busy) TRF(n, sizeof n, sidebar_running, TN("n", busy));
        if (kit_menu_item(ui, pr->name, .checked = cur == pr, .shortcut = n)) {
            /* the project's own folder: its tabs as they were left (session.c), else its newest thread there */
            bool any = false;
            for (int k = 0; k < M.nthreads && !any; k++) any = M.threads[k]->project == pr->id;
            M.current_project = pr->id;
            M.selected = 0;
            if (!any) M.select_next_new = pr->id;   /* its folder still browses (model_browse_thread) */
            int64_t focus = ui_project_focus(pr->id);   /* 12-10: its first thread to accept, else running, in front */
            if (focus) ui_select_thread(focus);
            cui_popover_close(ui, "project-menu");
        }
    }
    if (M.nprojects) kit_menu_separator(ui);
    if (kit_menu_item(ui, TR(sidebar_add_project), .icon = CUI_ICON_FOLDER_OPEN)) { cui_popover_close(ui, "project-menu"); ui_add_project(); }
    if (ui_bots_on() && kit_menu_item(ui, TR(sidebar_new_bot), .icon = CUI_ICON_SPARKLES)) { cui_popover_close(ui, "project-menu"); ui_new_bot(); }
    if (cur && cur->bot && ui_bot_shown(model_bot(cur->bot)) && kit_menu_item(ui, TR(sidebar_bot_automations), .icon = CUI_ICON_CLOCK)) { cui_popover_close(ui, "project-menu"); ui_bot_automations(cur->bot); }
    if (cur && kit_menu_item(ui, TR(sidebar_remove_project), .icon = CUI_ICON_TRASH_2, .danger = true)) { cui_popover_close(ui, "project-menu"); ui_confirm_remove_project(cur->id); }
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
    kit_menu(ui, "project-menu", .placement = CUI_PLACE_BOTTOM_START, .width = 260) { project_items(ui, cur); }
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
        int64_t t = model_current_root();   /* the views' folder: the selected thread's, else the project's */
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
#define BOTS_ROWS_A 5   /* the bots' panel above (A): rows shown, then its list scrolls */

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

/* A's sections (ui/layout/presets.c): the threads at the foot, their height dragged by their top edge */
void ui_aside_threads(cui_ctx *ui, kit_stack_section *s) {
    /* what the sidebar's column has under its bars: the panel leaves the view 120 */
    float avail = cui_viewport_size(ui).y - KIT_MARGIN - KIT_STATUS - KIT_TOP_BAR - KIT_SIDEBAR_HEADER - THREADS_HEADER
                - THREADS_HEADER - (M.bots_panel_closed ? 0 : ui_bots_height(BOTS_ROWS_A));   /* (the bots' panel above it) */
    float most = avail - 120, h = M.threads_height > 0 ? M.threads_height : 10 * KIT_TREE_ROW + 4;
    if (M.threads_height <= 0 && h > avail / 2) h = avail / 2;   /* first: half, with the view (and its outline) above */
    if (h > most) h = most;
    if (h < THREADS_MIN) h = THREADS_MIN;
    int waiting, running, review;
    ui_thread_list_counts(&waiting, &running, &review);
    threads_shown_h = M.threads_open ? h : 0;
    *s = (kit_stack_section){ .title = TR(threads_title), .head_id = "threads-head", .fold_id = "threads-fold", .open = &M.threads_open,
                       .waiting = waiting, .review = review, .running = running, .tools = threads_tools,
                       .height = KIT_SEC_DRAG, .h = h, .grip_id = "threads-grip", .drag = &M.threads_height,
                       .min = THREADS_MIN, .most = most };
}

/* the workbench's threads (docs/design/product/layout-bench.md): under the Bots, over the project's row and the files;
 * they do not fold, and the edge between them and the files drags their height (the files take the rest) */
#define BENCH_FILES_MIN 160.0f   /* the files' view keeps this much; the threads give first, down to THREADS_MIN */
void ui_bench_threads(cui_ctx *ui, kit_stack_section *s) {
    float avail = cui_viewport_size(ui).y - KIT_MARGIN - KIT_STATUS - KIT_TOP_BAR - THREADS_HEADER - KIT_SIDEBAR_HEADER
                - THREADS_HEADER - (M.bots_panel_closed ? 0 : ui_bots_height(BOTS_ROWS_A));
    float most = avail - BENCH_FILES_MIN, h = M.bench_threads_height > 0 ? M.bench_threads_height : roundf(avail * 0.45f);
    if (h > most) h = most;
    if (h < THREADS_MIN) h = THREADS_MIN;
    int waiting, running, review;
    ui_thread_list_counts(&waiting, &running, &review);
    threads_shown_h = h;
    *s = (kit_stack_section){ .title = TR(threads_title), .head_id = "threads-head", .waiting = waiting, .review = review, .running = running,
                       .tools = threads_tools, .height = KIT_SEC_DRAG, .h = h, .grip_id = "bench-threads-grip", .grip_foot = true,
                       .drag = &M.bench_threads_height, .min = THREADS_MIN, .most = most };
}

static void bots_tools(cui_ctx *ui, void *user) {
    (void)user;
    if (ui_icon_button(ui, "new-bot", ICON_PLUS, KIT_BUTTON_SMALL, TR(bot_new_title))) { M.bots_panel_closed = false; ui_bots_new(); }
}

/* the bots' panel above the threads' (docs/design/bot/page.md; A): folds as that one does; its header says what waits */
void ui_aside_bots(cui_ctx *ui, kit_stack_section *s) {
    (void)ui;
    *s = (kit_stack_section){ .title = TR(threads_bots), .head_id = "bots-head", .fold_id = "bots-panel-fold", .closed = &M.bots_panel_closed,
                       .waiting = ui_bots_waiting(), .tools = bots_tools, .h = ui_bots_height(BOTS_ROWS_A),
                       .shown_id = "a-bots-shown", .hidden = !ui_bots_on() };   /* (12-10: bots off, no section) */
}
void ui_aside_bots_list(cui_ctx *ui) { ui_bots_list(ui, ui_bots_height(BOTS_ROWS_A)); }

/* the view the sidebar shows (files, search, Git) */
void ui_aside_view(cui_ctx *ui) {
    switch (M.sidebar_view) {
    case VIEW_SEARCH: ui_search_view(ui); break;
    case VIEW_GIT: ui_git_view(ui); break;
    default: ui_files_tree(ui); break;
    }
}
