/* The project groups where they are listed (plan 27 step 4, docs/design/group/group.md PG1, PG5): their section of the
 * sidebar beside the Bots (a row each, a click goes there); in the files and the Git view, the members one under another, the
 * one open with the view under its row; on a group's blank page, its members, their branches and what is not committed. */
#include "ui/ui_internal.h"
#include "ui/views/threadlist_internal.h"
#include "ui/desk/desk.h"
#include "client/res.h"
#include <math.h>
#include <string.h>

#define GROUP_ROW_H (KIT_TREE_ROW + 4)   /* as a bot's */
#define IDLE_ROW_H 30.0f
#define IDLE_WIDTH 440.0f

/* ---- the sidebar's section ---- */

static int rows_drawn;   /* self test */
int ui_groups_test_rows(void) { int n = rows_drawn; rows_drawn = 0; return n; }

int ui_groups_count(void) {
    int n = 0;
    for (int i = 0; i < M.nprojects; i++) n += M.projects[i].group;
    return n;
}

float ui_groups_height(int most_rows) {   /* its rows, at most most_rows of them (then the list scrolls) */
    int n = ui_groups_count();
    return (float)(n < most_rows ? n : most_rows) * GROUP_ROW_H + 4;
}

void ui_groups_sum(int *waiting, int *running, int *review) {   /* across them (a folded section's header says it) */
    *waiting = *running = *review = 0;
    for (int i = 0; i < M.nprojects; i++) {
        const ui_project *p = &M.projects[i];
        if (!p->group) continue;
        *waiting += p->sum_waiting; *running += p->sum_running; *review += p->sum_review;
    }
}

typedef struct { char name[160], initials[8], note[48]; int color; bool selected, hovered; ui_space_sum sum; } group_paint;

static void paint_group(cui_ctx *ui, cui_rect row, void *user) {
    const group_paint *g = user;
    const kit_palette *p = kit_pal();
    kit_row_band(ui, row, g->selected, false, g->hovered);
    kit_color under = g->selected || g->hovered ? kit_item_color(g->selected, false, g->hovered) : p->sidebar_bg;
    ui_small_badge(ui, row.x + 22, row.y + row.h / 2 + 1, g->color, g->initials, true);
    float right = ui_paint_counts(ui, row, row.x + row.w - 14, &g->sum, 1), x = row.x + 46;
    if (right > row.x + row.w - 15) {   /* nothing going on: how many are in it, when its name leaves room */
        float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, g->note, -1).width;
        if (x + cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, g->name, -1).width + 10 < right - w) {
            cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ right - w, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, row.y, row.h) }, kit_c(p->text_dim), g->note, -1);
            right -= w + 8;
        }
    }
    ui_faded_text(ui, x, right, row, KIT_FONT, p->text, under, g->name);
}

static int64_t test_open;
void ui_groups_test_open(int64_t group) { test_open = group; }   /* as its row clicked */

static void group_row(cui_ctx *ui, const ui_project *g, bool selected) {
    int64_t id = g->id;
    rows_drawn++;
    group_paint gp;
    memset(&gp, 0, sizeof gp);
    yb_snprintf(gp.name, sizeof gp.name, "%s", g->name ? g->name : "");
    ui_initials_of(g->name, gp.initials);
    gp.color = ui_badge_color(g);
    gp.selected = selected;
    gp.sum = (ui_space_sum){ g->sum_running, g->sum_waiting, g->sum_review, g->sum_error, 1 };
    TRF(gp.note, sizeof gp.note, space_projects, TN("n", g->nmembers));
    cui_push_id_int(ui, (int)id);
    gp.hovered = kit_hovering(ui, "group-row") || cui_popover_is_open(ui, "group-menu");
    cui_canvas_result r = kit_painted(ui, "group-row", CUI_FILL, CUI_PX(GROUP_ROW_H), paint_group, &gp, sizeof gp);
    ui_counts_wake(ui, &gp.sum);
    if (r.hovered && gp.sum.running + gp.sum.waiting + gp.sum.review + gp.sum.errors) {
        char tip[160];
        ui_space_sum_text(&gp.sum, tip, sizeof tip);
        kit_tooltip(ui, tip, UI_K_NONE);
    }
    bool go = r.clicked || test_open == id;
    kit_context_menu(ui, "group-menu") {
        if (kit_menu_item(ui, TR(cmd_new_thread), .icon = CUI_ICON_SQUARE_PEN)) ui_new_thread(id, false);
        ui_group_project_menu(ui, g);
        kit_menu_separator(ui);
        if (kit_menu_item(ui, ui_remove_text(g), .icon = CUI_ICON_TRASH_2, .danger = true)) ui_confirm_remove_project(id);
    }
    cui_pop_id(ui);
    if (!go) return;
    test_open = 0;
    ui_open_project(id);
    if (ui_lay()->scope_all) ui_thread_list_locate(id);   /* (its threads come in over the others: scrolled there) */
}

/* the rows, scrolled in the section's height; the header is the caller's */
void ui_groups_list(cui_ctx *ui) {
    const ui_project *cur = ui_desk_shown() ? NULL : ui_list_project();
    cui_scroll(ui, .id = "groups-list", .width = CUI_FILL, .height = CUI_FILL)
        for (int i = 0; i < M.nprojects; i++) if (M.projects[i].group) group_row(ui, &M.projects[i], cur == &M.projects[i]);
}

/* ---- the files and the Git view of a group: a row a member, the one open with the view under it ---- */

#define ROOTS_SHOWN 4          /* rows the views' least height leaves room for, when there is any (ui_group_roots_least) */

static bool folded;            /* the open one's view folded away (this run's: it opens again with another member) */
static cui_rect test_rects[YC_GROUP_MEMBERS + 1];   /* self test: its rows, last frame */
static int test_n;
void ui_group_roots_unfold(void) { folded = false; }
int ui_group_test_roots(cui_rect *first, bool *shut) { if (first) *first = test_rects[0]; if (shut) *shut = folded; return test_n; }
static float taken;   /* the rows' height, last frame */
float ui_group_roots_taken(void) { return taken; }
cui_rect ui_group_test_root(int i) { return i >= 0 && i <= YC_GROUP_MEMBERS ? test_rects[i] : (cui_rect){ 0 }; }

/* what the rows take of a sidebar that has `spare` left over once every section has its least */
float ui_group_roots_least(float spare) {
    const ui_project *g = ui_group_in_front();
    if (!g || !g->nmembers) return 0;
    int n = g->nmembers + 1 < ROOTS_SHOWN ? g->nmembers + 1 : ROOTS_SHOWN;
    return fmaxf(KIT_TREE_ROW, fminf(spare, (float)n * KIT_TREE_ROW));
}

typedef struct { char name[160], branch[120], count[16]; float turn; bool open, gone, hovered, last; } root_paint;

static void paint_root(cui_ctx *ui, cui_rect r, void *user) {
    const root_paint *d = user;
    const kit_palette *p = kit_pal();
    kit_row_band(ui, r, false, false, d->hovered);
    const float x = d->gone ? kit_level_x(kit_band_of(r), 0) : kit_level_chevron(ui, kit_band_of(r), 0, d->turn);
    float right = r.x + r.w - 16;
    if (d->count[0]) {
        float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, d->count, -1).width;
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ right - w, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) },
                      kit_c(d->gone ? p->text_dim : p->git[KIT_GIT_MODIFIED]), d->count, -1);
        right -= w + 8;
    }
    char fit[164];
    if (d->branch[0]) {
        kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, d->branch, (right - r.x) * 0.4f, false, fit, sizeof fit);
        float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, fit, -1).width;
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ right - w, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) }, kit_c(p->text_muted), fit, -1);
        kit_icon_branch(ui, right - w - 10, r.y + r.h / 2, kit_c(p->text_dim));
        right -= w + 24;
    }
    int font = d->last ? CUI_FONT_BODY : CUI_FONT_MEDIUM;   /* the group's own folder: not one of its members */
    kit_fit_text(ui, font, KIT_FONT, d->name, right - x, false, fit, sizeof fit);
    cui_draw_text(ui, font, KIT_FONT, (cui_vec2){ x, kit_text_top(ui, font, KIT_FONT, r.y, r.h) }, kit_c(d->gone ? p->text_dim : d->last ? p->text_muted : p->text), fit, -1);
}

static const ui_project *root_at(const ui_project *g, int i) { return i < g->nmembers ? model_project(g->members[i].id) : g; }

/* one row; how far open it is */
static float root_row(cui_ctx *ui, ui_project *g, int i, int at) {
    const ui_project *p = root_at(g, i);
    bool own = i == g->nmembers, open = i == at && !folded;
    root_paint d;
    memset(&d, 0, sizeof d);
    yb_snprintf(d.name, sizeof d.name, "%s", own ? TR(group_own_folder) : p ? (p->name ? p->name : "") : g->members[i].name);
    int k = p && p->root && !own ? model_git_status(p->root, YC_PRIO_VISIBLE)->n : 0;
    if (k) yb_snprintf(d.count, sizeof d.count, "%d", k);
    if (p && p->root && M.sidebar_view == VIEW_GIT) {
        const char *b = model_root_branch(p->root);
        ui_res_use(ui_rkey(RK_BRANCHES, p->root), YC_PRIO_VISIBLE);   /* (kept up while it is shown: switched elsewhere, it says so) */
        yb_snprintf(d.branch, sizeof d.branch, "%s", b ? b : "");
    }
    d.gone = !p;
    d.last = own;
    d.open = open;
    cui_push_id_int(ui, own ? -1 : (int)g->members[i].id);
    float fold = kit_fold_progress(ui, "root-fold", open);
    d.turn = fold;
    d.hovered = p && kit_hovering(ui, "group-root");
    cui_canvas_result r = kit_painted(ui, "group-root", CUI_FILL, CUI_PX(KIT_TREE_ROW), paint_root, &d, sizeof d);
    test_rects[i] = r.rect;
    if (r.hovered && d.gone) kit_tooltip(ui, TR(group_member_gone), UI_K_NONE);
    else if (r.hovered && k) {
        char tip[300];
        TRF(tip, sizeof tip, group_root_changed, TN("n", k));
        kit_tooltip(ui, tip, UI_K_NONE);
    }
    cui_pop_id(ui);
    if (r.clicked && p) {
        if (i == at) folded = !folded;
        else { g->view_member = own ? UI_GROUP_OWN : p->id; folded = false; }
        cui_request_wakeup(ui, 0);
    }
    return fold;
}

static int under;   /* the view is being drawn under its member's row */
int ui_group_roots_level(void) { return under; }
static void under_row(cui_ctx *ui, void (*body)(cui_ctx *ui)) { under = 1; body(ui); under = 0; }

/* The view (body) under the open member's row, the other members' rows under and over it. Where the rows would not leave it
 * its least height (many members, a low window) they are a list of their own over it, which scrolls. */
void ui_group_roots(cui_ctx *ui, void (*body)(cui_ctx *ui), float least) {
    ui_project *g = ui_group_in_front();
    test_n = 0;
    taken = 0;
    if (!g || !g->nmembers) { body(ui); return; }
    int n = g->nmembers + 1, at = g->nmembers;
    const ui_project *m = ui_group_view_member(g);
    for (int i = 0; m && i < g->nmembers; i++) if (g->members[i].id == m->id) at = i;
    float h = cui_get_rect(ui, cui_make_id(ui, "group-roots")).h, rows = (float)n * KIT_TREE_ROW;
    if (h <= 0) { h = ui_aside_view_height(ui); cui_request_wakeup(ui, 0); }   /* (the first frame of it) */
    float room = h - rows;
    static int64_t was;   /* the list by itself: the one come to, in view (asked for a few frames: a new list is not laid out yet) */
    static int asks;
    int64_t now = at < g->nmembers ? g->members[at].id : -g->id;
    test_n = n;
    taken = rows;
    cui_column(ui, .id = "group-roots", .width = CUI_FILL, .height = CUI_FILL) {
        if (h > 0 && room < least) {
            float list = fmaxf(KIT_TREE_ROW, fminf(rows, folded ? h : h - least));
            if (now != was) { was = now; asks = 3; }
            if (asks > 0) { asks--; cui_scroll_to(ui, "group-roots-list", fmaxf(0, fminf((float)at * KIT_TREE_ROW, rows - list))); cui_request_wakeup(ui, 0); }
            cui_scroll(ui, .id = "group-roots-list", .width = CUI_FILL, .height = CUI_PX(list))
                for (int i = 0; i < n; i++) root_row(ui, g, i, at);
            kit_separator(ui);
            taken = list + 1;
            if (!folded) cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) { body(ui); }
            continue;
        }
        was = 0;
        for (int i = 0; i < n; i++) {
            float fold = root_row(ui, g, i, at);
            if (i == at && !folded && fold > 0.998f) cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) { under_row(ui, body); }
            else if (i == at && kit_fold_begin(ui, fold, !folded, fmaxf(room, 0))) {   /* laid out at its full height, more of it shown */
                cui_column(ui, .width = CUI_FILL, .height = CUI_PX(fmaxf(room, 0))) { under_row(ui, body); }
                kit_fold_end(ui);
            } else if (i != at && fold > 0.002f) cui_box(ui, .width = CUI_FILL, .height = CUI_PX(roundf(fold * fmaxf(room, 0)))) {}   /* (the one closing: its room given back) */
        }
    }
}

/* ---- a group's blank page: what it has ---- */

typedef struct { char name[160], initials[8], branch[120], right[64]; int color; bool hovered, gone, changed; } idle_row;

static void paint_idle_row(cui_ctx *ui, cui_rect r, void *user) {
    const idle_row *d = user;
    const kit_palette *p = kit_pal();
    kit_item_band(ui, r, false, false, d->hovered);
    ui_small_badge(ui, r.x + 10, r.y + r.h / 2, d->color, d->initials, false);
    float x = r.x + 34, right = r.x + r.w - 12;
    char fit[164];
    if (d->branch[0]) {   /* at the right, what is changed before it */
        kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, d->branch, (right - x) * 0.3f, false, fit, sizeof fit);
        float bw = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, fit, -1).width;
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ right - bw, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) }, kit_c(p->text_muted), fit, -1);
        kit_icon_branch(ui, right - bw - 10, r.y + r.h / 2, kit_c(p->text_dim));
        right -= bw + 32;
    }
    float rw = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, d->right, -1).width;
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ right - rw, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) },
                  kit_c(d->changed ? p->git[KIT_GIT_MODIFIED] : p->text_dim), d->right, -1);
    right -= rw + 12;
    kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT, d->name, right - x, false, fit, sizeof fit);
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ x, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, r.y, r.h) }, kit_c(d->gone ? p->text_dim : p->text), fit, -1);
}

static int idle_rows;   /* self test */
static cui_rect idle_rect;
int ui_group_test_idle(cui_rect *first) { if (first) *first = idle_rect; int n = idle_rows; idle_rows = 0; return n; }

float ui_group_idle_height(const ui_project *g, float room) {
    float h = (float)g->nmembers * IDLE_ROW_H + 8;
    return fminf(h, fmaxf(room, 2 * IDLE_ROW_H + 8));
}

/* its members under the page's question: a click shows what is changed in one. Past `h` they scroll */
void ui_group_idle(cui_ctx *ui, ui_project *g, int64_t thread, float h) {
    bool changed = false;
    idle_rows = 0;
    cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_CENTER) {
        cui_column(ui, .width = CUI_FILL, .max_width = IDLE_WIDTH, .align = CUI_ALIGN_CENTER, .gap = 8) {
            cui_scroll(ui, .id = "group-idle", .width = CUI_FILL, .height = CUI_PX(h), .pad = 4)
                for (int i = 0; i < g->nmembers; i++) {
                    const ui_project *p = model_project(g->members[i].id);
                    idle_row d;
                    memset(&d, 0, sizeof d);
                    d.gone = !p;
                    yb_snprintf(d.name, sizeof d.name, "%s", p ? (p->name ? p->name : "") : g->members[i].name);
                    ui_initials_of(d.name, d.initials);
                    d.color = p ? ui_badge_color(p) : 0;
                    if (!p) yb_snprintf(d.right, sizeof d.right, "%s", TR(group_member_gone));
                    else if (p->root) {
                        int k = model_git_status(p->root, YC_PRIO_BACKGROUND)->n;
                        const char *b = model_root_branch(p->root);
                        ui_res_use(ui_rkey(RK_BRANCHES, p->root), YC_PRIO_BACKGROUND);
                        yb_snprintf(d.branch, sizeof d.branch, "%s", b ? b : "");
                        if (k) { TRF(d.right, sizeof d.right, group_root_changed, TN("n", k)); d.changed = changed = true; }
                    }
                    cui_push_id_int(ui, (int)g->members[i].id);
                    d.hovered = p && kit_hovering(ui, "group-idle-row");
                    cui_canvas_result r = kit_painted(ui, "group-idle-row", CUI_FILL, CUI_PX(IDLE_ROW_H), paint_idle_row, &d, sizeof d);
                    if (d.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
                    if (!idle_rows++) idle_rect = r.rect;
                    cui_pop_id(ui);
                    if (r.clicked && p) ui_group_show_changes(ui, g, p);
                }
            if (changed && kit_chip(ui, "group-commit", .label = TR(group_commit), .tip = TR(group_commit_tip))) ui_group_commit_open(g->id, thread);
        }
    }
}
