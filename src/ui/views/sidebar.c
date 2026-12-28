/* The sidebar: the project button and the view's tools, the view (files, search, Git), and at its
 * foot the threads panel: every project's threads (threadlist.c). */
#include "ui/ui_internal.h"
#include "ui/desk/desk.h"
#include "client/res.h"
#include "text/fuzzy.h"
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

static void project_items(cui_ctx *ui, ui_project *cur) {
    /* the projects to switch to */
    for (int i = 0; i < M.nprojects; i++) {
        ui_project *pr = &M.projects[i];
        int busy = 0;
        for (int k = 0; k < M.nthreads; k++) busy += M.threads[k]->project == pr->id && ui_thread_busy(M.threads[k]);
        char n[24] = "";
        if (busy) TRF(n, sizeof n, sidebar_running, TN("n", busy));
        if (kit_menu_item(ui, pr->name, .checked = cur == pr, .shortcut = n)) {
            project_go(pr);
            cui_popover_close(ui, "project-menu");
        }
    }
    if (M.nprojects) kit_menu_separator(ui);
    if (kit_menu_item(ui, TR(sidebar_add_project), .icon = CUI_ICON_FOLDER_OPEN)) { cui_popover_close(ui, "project-menu"); ui_add_project(); }
    if (ui_bots_on() && kit_menu_item(ui, TR(sidebar_new_bot), .icon = CUI_ICON_SPARKLES)) { cui_popover_close(ui, "project-menu"); ui_new_bot(); }
    if (cur && cur->bot && ui_bot_shown(model_bot(cur->bot)) && kit_menu_item(ui, TR(sidebar_bot_automations), .icon = CUI_ICON_CLOCK)) { cui_popover_close(ui, "project-menu"); ui_bot_automations(cur->bot); }
    if (kit_menu_item(ui, TR(group_new), .icon = CUI_ICON_PACKAGE)) { cui_popover_close(ui, "project-menu"); ui_group_new_open(0); }
    if (cur && !cur->bot && ui_lead_menu_item(ui)) { cui_popover_close(ui, "project-menu"); ui_lead_open(cur->id); }
    if (cur && !cur->bot && !cur->group && kit_menu_item(ui, TR(intro_menu), .icon = CUI_ICON_INFO)) { cui_popover_close(ui, "project-menu"); ui_intro_open(cur->id); }
    if (cur && cur->group && kit_menu_item(ui, TR(group_members_menu), .icon = CUI_ICON_FOLDER)) { cui_popover_close(ui, "project-menu"); ui_group_edit_open(cur->id); }
    if (cur && kit_menu_item(ui, ui_remove_text(cur), .icon = CUI_ICON_TRASH_2, .danger = true)) { cui_popover_close(ui, "project-menu"); ui_confirm_remove_project(cur->id); }
}

/* ---- with spaces made (batch 23 SP7): the projects by space, a search over them; what else there is to do under them,
 * always in view ---- */

#define PL_WIDTH 300.0f
#define PL_ROW 26.0f
#define PL_ROWS 14             /* the list's height at most, in rows; past it, it scrolls */
#define PL_ENTRIES (512 + YC_SPACES_MAX + 3)   /* projects and titles; past them the search finds the rest */
typedef struct { ui_project *p; const char *title; } pl_entry;   /* (this frame's) */
static struct { char query[80]; bool focus, was; } PL;
static int pl_listed, pl_built;   /* self test */
int ui_sidebar_test_projects(int *built) { *built = pl_built; return pl_listed; }
void ui_sidebar_test_project_query(const char *q) { yb_snprintf(PL.query, sizeof PL.query, "%s", q); }

typedef struct { char text[160], at[80]; const char *icon; bool title, current, hovered, first, danger; } pl_paint;
static void paint_pl(cui_ctx *ui, cui_rect r, void *user) {
    const pl_paint *l = user;
    const kit_palette *p = kit_pal();
    if (!l->title) kit_item_band(ui, r, l->current, false, l->hovered || l->first);
    int font = l->title ? CUI_FONT_MEDIUM : CUI_FONT_BODY;
    float size = l->title ? KIT_FONT_SMALL : KIT_FONT, x = r.x + 10, right = r.x + r.w - 10;
    if (l->icon) { cui_draw_icon(ui, l->icon, (cui_rect){ x, r.y + r.h / 2 - 7, 14, 14 }, 14, kit_c(l->danger ? p->error : p->text_muted)); x += 22; }
    if (l->at[0]) {
        float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, l->at, -1).width;
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ right - w, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) }, kit_c(p->text_dim), l->at, -1);
        right -= w + 8;
    }
    char fit[164];
    kit_fit_text(ui, font, size, l->text, right - x, false, fit, sizeof fit);
    cui_draw_text(ui, font, size, (cui_vec2){ x, kit_text_top(ui, font, size, r.y, r.h) }, kit_c(l->danger ? p->error : l->title ? p->text_dim : p->text), fit, -1);
}

static bool pl_row(cui_ctx *ui, const char *id, pl_paint *l) {
    l->hovered = !l->title && kit_hovering(ui, id);
    return kit_painted(ui, id, CUI_FILL, CUI_PX(PL_ROW), paint_pl, l, sizeof *l).clicked && !l->title;
}

static bool pl_action(cui_ctx *ui, const char *id, const char *text, const char *icon, bool danger) {
    pl_paint l;
    memset(&l, 0, sizeof l);
    yb_snprintf(l.text, sizeof l.text, "%s", text);
    l.icon = icon;
    l.danger = danger;
    return pl_row(ui, id, &l);
}

static int pl_entries(pl_entry *e) {   /* each space with one found, its title, then its projects; those in none; the project groups; the bots' folders */
    size_t nq = strlen(PL.query);
    char needle[sizeof PL.query];   /* (lower case: yb_fuzzy_score's) */
    for (size_t i = 0; i <= nq; i++) needle[i] = PL.query[i] >= 'A' && PL.query[i] <= 'Z' ? (char)(PL.query[i] + 32) : PL.query[i];
    int n = 0;
    for (int g = 0; g <= M.nspaces + 2; g++) {
        int at = n;
        for (int i = 0; i < M.nprojects && n < PL_ENTRIES - 1; i++) {
            ui_project *p = &M.projects[i];
            bool in = p->bot ? g == M.nspaces + 2 && ui_bots_on() : p->group ? g == M.nspaces + 1 : g == M.nspaces ? !ui_space_of(p) : g < M.nspaces && ui_space_of(p) == M.spaces[g].id;
            if (!in || (nq && yb_fuzzy_score(needle, nq, p->name ? p->name : "", NULL) < 0)) continue;
            if (n == at) e[n++] = (pl_entry){ NULL, g < M.nspaces ? M.spaces[g].name : g == M.nspaces ? TR(space_none) : g == M.nspaces + 1 ? TR(threads_groups) : TR(threads_bots) };
            e[n++] = (pl_entry){ p, NULL };
        }
    }
    return n;
}

static void project_list(cui_ctx *ui, ui_project *cur) {
    pl_entry *e = cui_frame_alloc(ui, sizeof *e * PL_ENTRIES);
    bool enter = false, done = false;
    cui_box(ui, .width = CUI_FILL, .pad_bottom = 4)
        enter = (kit_search_field(ui, "project-filter", PL.query, sizeof PL.query, TR(space_filter), PL.focus, NULL) & CUI_SUBMITTED) != 0;
    PL.focus = false;
    int n = pl_entries(e);
    pl_listed = n;
    pl_built = 0;
    if (!n) cui_box(ui, .width = CUI_FILL, .pad = 10) { kit_text(ui, TR(space_no_match), .small = true, .tone = KIT_TONE_DIM); }
    else {
        int first = 0, last = 0;
        float room = cui_viewport_size(ui).y - 90 - 34 - 7 * PL_ROW - 24;   /* under the button, less the field and the actions */
        float view = (float)(n < PL_ROWS ? n : PL_ROWS) * PL_ROW;
        if (view > room) view = room;
        if (view < 2 * PL_ROW) view = 2 * PL_ROW;
        cui_virtual_list(ui, "project-rows", n, PL_ROW, CUI_PX(view), &first, &last)
            for (int i = first; i < last; i++) {
                pl_built++;
                pl_paint l;
                memset(&l, 0, sizeof l);
                ui_project *p = e[i].p;
                yb_snprintf(l.text, sizeof l.text, "%s", p ? (p->name ? p->name : "") : e[i].title);
                l.title = !p;
                l.current = p && p == cur;
                l.first = PL.query[0] && i == 1;   /* Enter's (the row under the first title) */
                if (p) ui_space_sum_text(&(ui_space_sum){ p->sum_running, p->sum_waiting, p->sum_review, p->sum_error, 1 }, l.at, sizeof l.at);
                cui_push_id_int(ui, i);
                if (pl_row(ui, "p", &l) && p) { project_go(p); done = true; }
                cui_pop_id(ui);
            }
        if (enter && PL.query[0] && n > 1 && !done) { project_go(e[1].p); done = true; }
    }
    kit_menu_separator(ui);
    if (pl_action(ui, "pl-add", TR(sidebar_add_project), CUI_ICON_FOLDER_OPEN, false)) { done = true; ui_add_project(); }
    if (pl_action(ui, "pl-group", TR(group_new), CUI_ICON_PACKAGE, false)) { done = true; ui_group_new_open(0); }
    if (pl_action(ui, "pl-space", TR(space_new), CUI_ICON_LAYERS, false)) { done = true; ui_space_new_open(0); }
    if (ui_bots_on() && pl_action(ui, "pl-bot", TR(sidebar_new_bot), CUI_ICON_SPARKLES, false)) { done = true; ui_new_bot(); }
    if (cur && cur->bot && ui_bot_shown(model_bot(cur->bot)) && pl_action(ui, "pl-auto", TR(sidebar_bot_automations), CUI_ICON_CLOCK, false)) { done = true; ui_bot_automations(cur->bot); }
    if (cur && !cur->bot && pl_action(ui, "pl-list", TR(lead_open), CUI_ICON_LIST_CHECKS, false)) { done = true; ui_lead_open(cur->id); }
    if (cur && cur->group && pl_action(ui, "pl-members", TR(group_members_menu), CUI_ICON_FOLDER, false)) { done = true; ui_group_edit_open(cur->id); }
    if (cur && !cur->bot && !cur->group && pl_action(ui, "pl-intro", TR(intro_menu), CUI_ICON_INFO, false)) { done = true; ui_intro_open(cur->id); }
    if (cur && pl_action(ui, "pl-remove", ui_remove_text(cur), CUI_ICON_TRASH_2, true)) { done = true; ui_confirm_remove_project(cur->id); }
    if (done) cui_popover_close(ui, "project-menu");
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
    if (ui_spaces_on()) {
        if (b.open && !PL.was) { PL.query[0] = 0; PL.focus = true; }
        PL.was = b.open;
        kit_popover(ui, "project-menu", .placement = CUI_PLACE_BOTTOM_START, .width = PL_WIDTH, .pad = 6, .max_height = cui_viewport_size(ui).y - 90) { project_list(ui, cur); }
    } else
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
