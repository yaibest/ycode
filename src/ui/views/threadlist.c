/* The thread list (research/ycode-界面形态.html 4.1): what every project's agents are doing, in one
 * list. On top, pinned while there are any, the threads waiting for you: each shows the request it
 * waits on, and on hover the agent's own options to answer it right there (CMD_PERMISSION, from
 * EV_SUMMARY's copy of the oldest request: no switch to its thread or its folder). Under it a group
 * per project, newest first (by when it last worked: a running one stays on top), THREADS_SHOWN of them
 * (the selected one always), the rest in a popover behind "N more…" with a search over them (the list
 * never grows past THREADS_SHOWN a project, however many it has). A row: a 16 wide status mark (a turning arc while running, a warning dot while
 * waiting, an error mark, a branch for a worktree), the title faded out over its last 20 px
 * (Winc's NAME_FADE), and at the right "Approval" while it waits, "Review" and the +/- while its
 * last turn's changes were not looked at (research 4.6; a click opens them), else the time since it
 * worked.
 * A's sidebar shows it in the threads panel at its foot (sidebar.c), the current project's only (the
 * others' come with their project); C's left column has every project's.
 * Whose list a conversation is in is the core's to say (ui_thread.home, 12-30): the project it was started from; one that a project group or
 * another project sent out has the name of the project it works in at its right.
 * With spaces made (batch 23 SP7, ui_layout.list_spaces): a row to choose which space's projects it has, or all of them in
 * sections; 5 rows for the current project, 2 for the others, those with something to see first; and in the waiting group's
 * place the activity at the foot (activity.c), always every space's. */
#include "ui/ui_internal.h"
#include "ui/desk/desk.h"
#include "ui/spaces.h"
#include "ui/trees.h"
#include "proto/trees.h"
#include "ui/views/threadlist_internal.h"
#include "base/util.h"   /* (strncasecmp under MSVC) */
#include "client/res.h"
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <ctype.h>
#include <time.h>

#define THREADS_SHOWN 5         /* a project's rows before "N more…" where the list is one project's (the IDE's); every project's: PREF_THREADS_SHOWN */
#define TO_SEE_MOST 8           /* rows besides those, for threads with something to see; past it they are among the "N more" */
#define FLAT_ROWS_MOST 60       /* threads_flat: rows shown at most however high the list is dragged, then "N more" */
#define NAME_FADE 20.0f
#define SPIN_SPEED 1.25f
#define ASK_BUTTON_H 20.0f
#define MORE_ROWS 12            /* the "N more…" popover's list, in rows; past it, it scrolls */
#define MORE_WIDTH 320.0f
#define MORE_LISTED 4096        /* the popover's rows at most (a project with more: the newest; the search finds the rest from the list's own search) */

/* the list-level groups folded (kept across runs: session.c "folds"): waiting, pinned, snoozed, archived */
static bool list_closed[4] = { false, false, true, true };
#define waiting_closed list_closed[0]
int ui_thread_list_folds(bool **out, int cap) {
    int n = 0;
    for (int i = 0; i < 4 && n < cap; i++) out[n++] = &list_closed[i];
    return n;
}
static int64_t test_answer;     /* self test: the row of this thread answers as a click on its allow would */
static int64_t test_hover;      /* self test: this thread's row as hovered */
static int answered;            /* self test: requests answered from a row */
static int64_t test_open;       /* self test: this thread's row as clicked */
static int64_t test_open_project;   /* self test: this project's header as clicked (not on its chevron) */
void ui_thread_list_test_open_project(int64_t project) { test_open_project = project; }
static int64_t test_running;   /* self test: this thread's row drawn as running (its shimmer in a shot) */
void ui_thread_list_test_running(int64_t thread) { test_running = thread; }
void ui_thread_list_test_open(int64_t thread) { test_open = thread; }

void ui_thread_list_test_answer(int64_t thread) { test_answer = thread; }
void ui_thread_list_test_hover(int64_t thread) { test_hover = thread; }
int ui_thread_list_test_answered(void) { return answered; }

/* batch 23: the list has spaces to choose from. The space it shows: UI_SPACES_ALL, 0 the projects in none, an id */
static bool spaced(void) { return ui_lay()->list_spaces && ui_spaces_on(); }
static int64_t list_space = UI_SPACES_ALL;   /* this frame's */
static bool space_lists(const ui_project *p) {   /* (a project group is in no space: with one shown its threads are there while it is the current project) */
    return list_space == UI_SPACES_ALL || (p && p->group ? p == ui_list_project() : ui_project_plain(p) && ui_space_of(p) == list_space);
}

/* in the list: C every project's (of the space shown); A the current project's. Whose list it is in is the core's to say (t->home):
 * where it was started, so what a project group sent into a member is in the group's; 0 no row (J19: its driver's counts it) */
static bool listed(const ui_thread *t) {
    if (!t->home) return false;
    if (ui_lay()->scope_all) return list_space == UI_SPACES_ALL || space_lists(model_project(t->home));
    const ui_project *cur = ui_list_project();
    return !cur || t->home == cur->id;
}

/* the project it works in, when that is not the one whose list it is in: said on its row. NULL: it is */
static const ui_project *works_in(const ui_thread *t) { return t->home && t->home != t->project ? model_project(t->project) : NULL; }

/* out of its project's group: pinned (the pinned group shows it), archived, snoozed (their groups at the foot) */
static bool set_apart(const ui_thread *t) { return t->pinned || t->archived || t->snooze_until > 0; }

/* the last pin, archive, snooze or unread mark, undone from the line over the list for UNDO_SECONDS */
#define UNDO_SECONDS 5.0
static struct { int64_t thread; int what; int64_t was; char label[200]; double at; } undo;

static void mark(ui_thread *t, int what, int64_t value, int label_id) {
    undo.thread = t->id;
    undo.what = what;
    undo.was = what == YC_MARK_PIN ? t->pinned : what == YC_MARK_ARCHIVE ? t->archived : what == YC_MARK_UNREAD ? t->unseen : t->snooze_until;
    yc_tr_fmt(undo.label, sizeof undo.label, label_id, 1, (const yc_targ[]){ TS("title", t->title ? t->title : TR(common_thread)) });
    undo.at = yb_now();
    ui_cmd(CMD_THREAD_MARK, 0, t->id, NULL, NULL, what, (int)value);
}

void ui_thread_list_test_mark(int64_t thread, int what, int64_t value) {   /* self test: as the menu would */
    ui_thread *t = model_thread(thread);
    if (t) mark(t, what, value, what == YC_MARK_PIN ? TR_threads_pinned_note : what == YC_MARK_ARCHIVE ? TR_threads_archived_note : what == YC_MARK_UNREAD ? TR_threads_unread_note : TR_threads_snoozed_note);
}
void ui_thread_list_test_undo(void) { if (undo.thread) ui_cmd(CMD_THREAD_MARK, 0, undo.thread, NULL, NULL, undo.what, (int)undo.was); undo.thread = 0; }

/* tomorrow at 9 (local) */
static int64_t tomorrow_morning(void) {
    time_t now = time(NULL);
    struct tm lt;
#ifdef _WIN32
    localtime_s(&lt, &now);
#else
    localtime_r(&now, &lt);
#endif
    lt.tm_mday += 1;
    lt.tm_hour = 9;
    lt.tm_min = lt.tm_sec = 0;
    return (int64_t)mktime(&lt);
}

/* it may be marked unread: a turn ended, nothing of it asking for the person otherwise (those states show before it) */
static bool may_unread(const ui_thread *t) {
    return t->turn_count > 0 && !t->unseen && !t->parent && !t->archived && t->status != TH_ERROR && !ui_thread_waits(t) && !ui_thread_busy(t);
}

/* the row's menu (right click, and its ... button): unread, pin, snooze, archive, rename, delete */
static void thread_menu(cui_ctx *ui, ui_thread *t) {
    if (ui_thread_to_review(t)) {
        if (kit_menu_item(ui, TR(threads_mark_read), .icon = CUI_ICON_CHECK_CHECK)) mark(t, YC_MARK_UNREAD, 0, TR_threads_read_note);
    } else if (may_unread(t) && kit_menu_item(ui, TR(threads_mark_unread), .icon = CUI_ICON_CIRCLE_DOT))
        mark(t, YC_MARK_UNREAD, 1, TR_threads_unread_note);
    if (kit_menu_item(ui, t->pinned ? TR(threads_unpin) : TR(threads_pin), .icon = CUI_ICON_BOOKMARK))
        mark(t, YC_MARK_PIN, !t->pinned, t->pinned ? TR_threads_unpinned_note : TR_threads_pinned_note);
    if (t->snooze_until) {
        if (kit_menu_item(ui, TR(threads_unsnooze), .icon = CUI_ICON_CLOCK)) mark(t, YC_MARK_SNOOZE, 0, TR_threads_unsnoozed_note);
    } else {
        if (kit_menu_item(ui, TR(threads_snooze_hour), .icon = CUI_ICON_CLOCK)) mark(t, YC_MARK_SNOOZE, (int64_t)time(NULL) + 3600, TR_threads_snoozed_note);
        if (kit_menu_item(ui, TR(threads_snooze_tomorrow), .icon = CUI_ICON_CLOCK)) mark(t, YC_MARK_SNOOZE, tomorrow_morning(), TR_threads_snoozed_note);
    }
    if (kit_menu_item(ui, t->archived ? TR(threads_unarchive) : TR(threads_archive), .icon = CUI_ICON_ARCHIVE))
        mark(t, YC_MARK_ARCHIVE, !t->archived, t->archived ? TR_threads_unarchived_note : TR_threads_archived_note);
    ui_lead_thread_menu(ui, t);
    kit_menu_separator(ui);
    if (kit_menu_item(ui, TR(common_rename), .icon = CUI_ICON_SQUARE_PEN)) ui_start_rename(t);
    if (kit_menu_item(ui, TR(sidebar_delete_thread), .icon = CUI_ICON_TRASH_2, .danger = true)) ui_delete_thread(t);
}

/* a project header's menu (right click, and its ... button): what the sidebar's project menu does for
 * the current project, here where every project is (C has no project menu at all) */
static void project_menu(cui_ctx *ui, ui_project *pr) {
    ui_group_project_menu(ui, pr);
    if (ui_lay()->list_spaces) ui_space_project_menu(ui, pr);   /* (a line over it: it is not the first) */
    if (!pr->bot) kit_menu_separator(ui);   /* (a bot's folder has none of those) */
    if (kit_menu_item(ui, ui_remove_text(pr), .icon = CUI_ICON_TRASH_2, .danger = true)) ui_confirm_remove_project(pr->id);
}

/* ---- deleting a thread with a worktree of its own: what it takes, and whether the worktree goes too ---- */

static struct { int64_t id; bool with, with_branch; } DEL_TREES[YC_TREES_MAX];   /* plan 25: the attached ones asked about, how each was answered */
static int ndel_trees;
static struct { bool open, with_wt, with_branch, stop_kids; int64_t thread; } DEL;   /* with_branch: its branch too, its own commits with it */   /* stop_kids: G44, the threads it started that work stopped too */
static int64_t test_delete_answer = -1;   /* self test: the dialog answered (1 with the worktree, 0 without) */

void ui_delete_thread(ui_thread *t) {
    bool wt = t->worktree && t->wt_state != YC_WT_PREPARING;
    if (!wt && !t->nbg && !model_trees_there(t)) { ui_cmd(CMD_DELETE_THREAD, 0, t->id, NULL, NULL, 0, 0); return; }   /* (background tasks: asked, they stop) */
    ndel_trees = 0;
    DEL.open = true;
    DEL.thread = t->id;
    DEL.with_wt = true;
    DEL.with_branch = false;
    DEL.stop_kids = true;
}

void ui_delete_test_answer(bool with_worktree) { test_delete_answer = with_worktree; }
void ui_delete_test_answer_branch(void) { test_delete_answer = 2; }   /* self test: its worktree and its branch */
bool ui_delete_test_open(void) { return DEL.open; }

/* the answer for an attached one (gone into since the dialog opened: ticked as the others) */
static int del_tree(int64_t id) {
    int i = 0;
    while (i < ndel_trees && DEL_TREES[i].id != id) i++;
    if (i == YC_TREES_MAX) return i - 1;   /* (no more than that are attached: one of before is gone) */
    if (i == ndel_trees) { DEL_TREES[i].id = id; DEL_TREES[i].with = true; DEL_TREES[i].with_branch = false; ndel_trees++; }
    return i;
}

static void name_add(yb_buf *b, const ui_tree *w) {
    char name[96];
    ui_tree_name(w, name, sizeof name);
    if (b->len) yb_buf_puts(b, ", ");
    yb_buf_puts(b, name);
}

static void names_line(cui_ctx *ui, yb_buf *names, int id) {
    char line[600];
    if (names->len) { yc_tr_fmt(line, sizeof line, id, 1, (const yc_targ[]){ TS("names", names->p) }); kit_text(ui, line, .small = true, .tone = KIT_TONE_MUTED, .fill = true); }
    yb_buf_free(names);
}

/* AW6: the worktrees its agent made: each of ycode's with what it takes, the rest said to stay. *ids: those that go too, as
 * CMD_DELETE_THREAD has them; false: one is not known yet */
static bool del_trees(cui_ctx *ui, ui_thread *t, yb_buf *ids) {
    yb_buf shared = { 0 }, found = { 0 };
    bool known = true;
    for (int i = 0; i < t->ntrees; i++) {
        const ui_tree *w = &t->trees[i];
        if (w->state == YC_WT_DELETED || w->state == YC_WT_DELETING) continue;
        if (!w->managed) { name_add(&found, w); continue; }
        const ui_res *r = ui_res_use((yc_rkey){ RK_WTSUMMARY, w->id, YC_TURN_TREE, NULL }, YC_PRIO_VISIBLE);
        ui_wt_takes k;
        bool have = ui_wt_takes_read(r->blob, &k);
        cui_push_id_int(ui, (int)w->id);
        if (!have && r->state != RS_ERROR) { known = false; kit_skeleton(ui, "del-tree-loading", 2, 18, 0, r->loading_since); }
        else if (!have || !k.deletable) name_add(&shared, w);
        else {
            int a = del_tree(w->id);
            char name[96], line[200];
            ui_tree_name(w, name, sizeof name);
            TRF(line, sizeof line, threads_delete_tree, TS("name", name));
            if (test_delete_answer >= 0) { DEL_TREES[a].with = test_delete_answer >= 1; DEL_TREES[a].with_branch = test_delete_answer == 2; }
            kit_checkbox(ui, "del-tree", line, &DEL_TREES[a].with);
            if (DEL_TREES[a].with) {
                ui_wt_takes_list(ui, &k, w->branch, &DEL_TREES[a].with_branch);
                char one[32];
                yb_snprintf(one, sizeof one, "%s%lld%s", ids->len ? " " : "", (long long)w->id, DEL_TREES[a].with_branch && k.ahead ? "!" : "");
                yb_buf_puts(ids, one);
            }
        }
        cui_pop_id(ui);
    }
    names_line(ui, &shared, TR_threads_delete_trees_shared);
    names_line(ui, &found, TR_threads_delete_trees_found);
    return known;
}

void ui_delete_dialog(cui_ctx *ui) {
    if (!DEL.open) return;
    ui_thread *t = model_thread(DEL.thread);
    if (!t) { DEL.open = false; return; }
    bool wt = t->worktree && t->wt_state != YC_WT_PREPARING;   /* else asked for its background tasks only */
    static const ui_res none;
    const ui_res *r = wt ? ui_res_use((yc_rkey){ RK_WTSUMMARY, t->id, 0, NULL }, YC_PRIO_VISIBLE) : &none;
    ui_wt_takes k;
    ui_wt_takes_read(r->blob, &k);
    kit_dialog(ui, TR(threads_delete_title), &DEL.open, .width = 460, .description = TR(threads_delete_desc)) {
        if (!wt) {}
        else if (!r->blob && r->state != RS_ERROR) kit_skeleton(ui, "del-loading", 3, 18, 0, r->loading_since);
        else if (r->state == RS_ERROR && !r->blob) kit_text(ui, r->error ? r->error : "", .small = true, .tone = KIT_TONE_ERROR, .fill = true);
        else if (!k.deletable) kit_text(ui, TR(threads_delete_wt_shared), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
        else {
            kit_checkbox(ui, "del-wt", TR(threads_delete_wt), &DEL.with_wt);
            if (DEL.with_wt) ui_wt_takes_list(ui, &k, t->branch, &DEL.with_branch);
        }
        yb_buf ids = { 0 };
        bool trees_known = del_trees(ui, t, &ids);
        if (t->nbg) {   /* its agent's background tasks end with it */
            char line[160];
            TRF(line, sizeof line, threads_delete_background, TN("n", t->nbg));
            kit_text(ui, line, .small = true, .tone = KIT_TONE_WARNING, .fill = true);
        }
        if (ui_started_running(t, NULL, 0)) {   /* G44: the threads it started still working, stopped with it (ticked) */
            ui_started_list(ui, t);
            kit_checkbox(ui, "del-kids", TR(dialog_stop_children), &DEL.stop_kids);
        }
        kit_dialog_footer(ui) {
            if (kit_button(ui, "del-cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) DEL.open = false;
            bool go = kit_button(ui, "del-ok", TR(threads_delete_ok), KIT_BUTTON_DANGER, trees_known && (!wt || r->blob || r->state == RS_ERROR));
            if (test_delete_answer >= 0 && trees_known && (r->blob || !wt)) { go = true; DEL.with_wt = test_delete_answer >= 1; DEL.with_branch = test_delete_answer == 2; test_delete_answer = -1; }
            if (go) {
                if (DEL.stop_kids) ui_stop_children(t);
                ui_cmd(CMD_DELETE_THREAD, 0, t->id, ids.len ? ids.p : NULL, NULL, k.deletable && DEL.with_wt ? (DEL.with_branch && k.ahead ? 2 : 1) : 0, 0);
                DEL.open = false;
            }
        }
        yb_buf_free(&ids);
    }
}

/* its row shimmers: working, its background tasks or sub-agents still running (not while it waits for you) */
static bool row_running(const ui_thread *t) {
    return !ui_thread_waits(t) && (ui_thread_busy(t) || t->nbg || t->agents_running || (test_running && t->id == test_running));
}

static bool to_review(const ui_thread *t) { return ui_thread_to_review(t); }   /* 12-11: a turn ended, not looked at (EV_SUMMARY) */

void ui_thread_list_counts(int *wait, int *running, int *review) {
    *wait = *running = *review = 0;
    for (int i = 0; i < M.nthreads; i++) {
        if (!listed(M.threads[i])) continue;
        *wait += ui_thread_waits(M.threads[i]);
        *running += !ui_thread_waits(M.threads[i]) && ui_thread_busy(M.threads[i]);
        *review += to_review(M.threads[i]);
    }
}

int64_t ui_midnight(int64_t at) {
    struct tm tm;
    yb_localtime(at, &tm);
    tm.tm_hour = tm.tm_min = tm.tm_sec = 0;
    tm.tm_isdst = -1;   /* (the clocks may have been changed that day: it has 23 or 25 hours) */
    return (int64_t)mktime(&tm);
}

void ui_ago(int64_t then, int64_t now, char *out, size_t cap) {   /* "now", "5m", "2h"... (shared: ui_internal.h) */
    long d = (long)(now - then);
    if (then <= 0) out[0] = 0;
    else if (d < 60) yb_snprintf(out, cap, "%s", TR(sidebar_ago_now));
    else if (d < 3600) TRF(out, cap, sidebar_ago_minutes, TN("n", d / 60));
    else if (d < 86400) TRF(out, cap, sidebar_ago_hours, TN("n", d / 3600));
    else if (d < 7 * 86400) TRF(out, cap, sidebar_ago_days, TN("n", d / 86400));
    else TRF(out, cap, sidebar_ago_weeks, TN("n", d / (7 * 86400)));
}

void ui_initials_of(const char *name, char out[8]) {
    int n = 0;
    for (const char *s = name ? name : ""; *s && n < 2; s++)
        if (isalnum((unsigned char)*s)) out[n++] = (char)toupper((unsigned char)*s);
    if (!n) out[n++] = '#';
    out[n] = 0;
}

void ui_small_badge(cui_ctx *ui, float x, float cy, int color, const char *initials, bool group) {   /* group: another one's edge behind it (a project group's) */
    const kit_badge_colors *c = &kit_pal()->badges[color % KIT_BADGE_COLORS];
    cui_rect badge = { x, cy - 7, 14, 14 };
    if (group) {
        cui_color back = kit_c(c->bg);
        back.a *= 0.5f;
        cui_draw_rect(ui, (cui_rect){ x + 3, cy - 10, 14, 14 }, CUI_CORNERS(4), back);
    }
    cui_draw_rect(ui, badge, CUI_CORNERS(4), kit_c(c->bg));
    cui_text_metrics m = cui_measure_text(ui, CUI_FONT_BODY, 8, initials, -1);
    cui_draw_text(ui, CUI_FONT_BODY, 8, (cui_vec2){ badge.x + (badge.w - m.width) / 2, cy - m.height / 2 }, kit_c(c->fg), initials, -1);
}

/* text from x to right, faded into `under` over its last 20 px when it does not fit */
void ui_faded_text(cui_ctx *ui, float x, float right, cui_rect line, float size, kit_color color, kit_color under, const char *s) {
    float room = right - x;
    if (room <= 0 || !s) return;
    float tw = cui_measure_text(ui, CUI_FONT_BODY, size, s, -1).width;
    cui_push_clip(ui, (cui_rect){ x, line.y, room, line.h });
    cui_draw_text(ui, CUI_FONT_BODY, size, (cui_vec2){ x, kit_text_top(ui, CUI_FONT_BODY, size, line.y, line.h) }, kit_c(color), s, -1);
    cui_pop_clip(ui);
    if (tw > room) kit_paint_fade_edge(ui, line, right, NAME_FADE, under);
}

/* the title of a running thread: muted, a lighter band sweeping across it (kit_paint_sweep, as the chat's tool rows),
 * faded at its end as ui_faded_text when it does not fit */
typedef struct { float x, ty, size; const char *s; } title_paint;
static void draw_title(cui_ctx *ui, cui_color c, void *u) {
    const title_paint *t = u;
    cui_draw_text(ui, CUI_FONT_BODY, t->size, (cui_vec2){ t->x, t->ty }, c, t->s, -1);
}

static void shimmer_text(cui_ctx *ui, float x, float right, cui_rect line, float size, double now, kit_color under, const char *s) {
    float room = right - x;
    if (room <= 0 || !s) return;
    float tw = cui_measure_text(ui, CUI_FONT_BODY, size, s, -1).width;
    title_paint t = { x, kit_text_top(ui, CUI_FONT_BODY, size, line.y, line.h), size, s };
    cui_push_clip(ui, (cui_rect){ x, line.y, room, line.h });
    kit_paint_sweep(ui, line, x, tw < room ? tw : room, size, now, draw_title, &t);
    cui_pop_clip(ui);
    if (tw > room) kit_paint_fade_edge(ui, line, right, NAME_FADE, under);
}

/* ---- rows ---- */

typedef struct { char yours[48], doing[48], look[12]; } kept_paint;   /* plan 30: how a list of work stands, "" nothing to say: what waits for the person, what is being done (or that it is stopped), what there is to look at */

typedef struct {
    char title[256], when[48], ask[256], initials[8], plus[16], minus[16];
    char place[80];          /* batch 23: said before the title: its project (the activity), its space (a search); "" not */
    bool flat;               /* the activity's: no group to be a level in from */
    int mark;                /* 0 none, 2 waiting, 3 error, 4 worktree, 5 it keeps the project's list of work */
    kept_paint kept;         /* plan 30: ... in the time's place how that stands */
    bool running;            /* its title shimmers (its mark stays the agent's) */
    double now;
    char agent[48];          /* its agent's id: mark 0 is its mark (look/brandicons.h), else the thread icon */
    ui_role role;            /* J1: its role's avatar in the mark's place (id "" none) */
    int color;               /* the project's badge (a waiting row) */
    bool selected, hovered, chip, review, two_lines, dim;
    float in;                /* so much further in: its project under a space's title */
    bool popup;              /* in the "N more…" popover: no group to be a level in from, the popover's color under it */
    bool plain;              /* no heading over it (the workbench's list, a search): at the list's own level */
    char where[64];          /* the project it works in, when another one's list has it: a tag at the right */
    bool review_problems;   /* lint step 3: the turn brought problems: the pill in the warning color */
    float turn;
    float ask_right;         /* hovered: where the answers start (last frame's), the request fading before it */
    bool group;   /* its project a group */
} row_paint;

#define MARK_HALF 7.0f   /* a row's mark: its middle from where the level's content starts */
#define MORE_SLOT 24.0f  /* the room at a row's right the "more" button takes over what is said there: kept for it, so that the title stays as it is */

static float head_icon_x, child_icon_x;   /* self test (T8): the last painted heading's first icon and a thread row's, x */
void ui_threadlist_test_indent(float *head, float *child) { *head = head_icon_x; *child = child_icon_x; }

static void paint_mark(cui_ctx *ui, int mark, const char *agent, const ui_role *role, float mx, cui_rect line, float turn) {
    const kit_palette *p = kit_pal();
    float cy = line.y + line.h / 2;
    switch (mark) {
    case 2: cui_draw_circle(ui, (cui_vec2){ mx, cy }, 3.5f, kit_c(p->warning)); break;
    case 3: {
        cui_text_metrics m = cui_measure_text(ui, CUI_FONT_MEDIUM, KIT_FONT, "!", 1);
        cui_draw_text(ui, CUI_FONT_MEDIUM, KIT_FONT, (cui_vec2){ mx - m.width / 2, kit_text_top(ui, CUI_FONT_MEDIUM, KIT_FONT, line.y, line.h) }, kit_c(p->error), "!", 1);
        break;
    }
    case 4: kit_icon_git(ui, mx, cy, 0.86f, kit_c(p->text_muted)); break;
    case 5: cui_draw_icon(ui, CUI_ICON_LIST_CHECKS, (cui_rect){ mx - 7, cy - 7, 14, 14 }, 14, kit_c(p->text_dim)); break;
    default:   /* its role's avatar, else the thread's agent's mark, else a thread's */
        if (role && role->id[0]) { ui_role_avatar(ui, role, mx, cy, 14); break; }
        if (!ui_icon_brand(ui, model_agent_brand(agent), mx - 6.5f, cy - 6.5f, 13, kit_c(p->text_dim))) kit_icon_sessions(ui, mx, cy, 0.86f, kit_c(p->text_dim));
        break;
    }
}

#define KEPT_TITLE 64.0f      /* the main conversation's title has so much room at least: what is said of its list gives way, what waits for the person last */
#define KEPT_EYE 17.0f        /* the eye before how many there are to look at */

/* the project a conversation works in, in a pill: a third of the row at most; where the title ends, for it */
static float paint_where(cui_ctx *ui, const char *name, cui_rect line, float left, float right) {
    const kit_palette *p = kit_pal();
    char fit[64];
    const float most = (right - left) * 0.36f;
    if (most < 30) return right;
    kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, name, most - 10, false, fit, sizeof fit);
    const float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, fit, -1).width + 10;
    cui_rect pill = { right - w, line.y + line.h / 2 - 8, w, 16 };
    cui_draw_rect(ui, pill, CUI_CORNERS(4), kit_c(p->hover));
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ pill.x + 5, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, pill.y, pill.h) }, kit_c(p->text_muted), fit, -1);
    return right - w - 8;
}

static float paint_kept(cui_ctx *ui, const kept_paint *r, cui_rect line, float left, float right, bool unsaid) {   /* where the title ends, for it; unsaid: that alone (the buttons are there) */
    const kit_palette *p = kit_pal();
    const char *dot = " \xc2\xb7 ", *says[3] = { r->yours, r->doing, r->look };
    const kit_color colors[3] = { p->warning, p->text_dim, p->text_dim };
    const float gap = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, dot, -1).width, ty = kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, line.y, line.h);
    float w[3], used = 0;
    for (int i = 0; i < 3; i++) {   /* (what matters most is first) */
        w[i] = says[i][0] ? cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, says[i], -1).width + (i == 2 ? KEPT_EYE : 0) : 0;
        const float more = w[i] + (used > 0 ? gap : 0);
        if (w[i] > 0 && used > 0 && right - used - more - 8 < left + KEPT_TITLE) w[i] = 0;
        if (w[i] > 0) used += more;
    }
    if (used <= 0) return right;
    if (unsaid) return right - used - 8;
    float x = right - used;
    for (int i = 0, before = 0; i < 3; i++) {
        if (w[i] <= 0) continue;
        if (before++) { cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ x, ty }, kit_c(p->text_dim), dot, -1); x += gap; }
        if (i == 2) cui_draw_icon(ui, CUI_ICON_EYE, (cui_rect){ x, line.y + line.h / 2 - 6.5f, 13, 13 }, 13, kit_c(p->text_dim));
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ x + (i == 2 ? KEPT_EYE : 0), ty }, kit_c(colors[i]), says[i], -1);
        x += w[i];
    }
    return right - used - 8;
}

static void paint_row(cui_ctx *ui, cui_rect row, void *user) {
    const row_paint *r = user;
    const kit_palette *p = kit_pal();
    kit_row_band(ui, row, r->selected, false, r->hovered);   /* the list never has the keys */
    kit_color under = r->selected || r->hovered ? kit_item_color(r->selected, false, r->hovered) : r->popup ? p->popup_bg : p->sidebar_bg;
    cui_rect line = { row.x, row.y + (r->two_lines ? 2 : 0), row.w, KIT_TREE_ROW - (r->two_lines ? 2 : 0) };
    const int level = r->popup || r->flat || r->plain ? 0 : 1;   /* a level in from its group's header */
    float mx = r->popup ? row.x + 14 : r->flat || r->plain ? row.x + 22 : kit_level_x(kit_band_of(row), level) + r->in + MARK_HALF;
    paint_mark(ui, r->mark, r->agent, &r->role, mx, line, r->turn);
    if (!r->two_lines && level) child_icon_x = mx - MARK_HALF;
    float lx = mx + (level ? KIT_LEVEL_ICON - MARK_HALF : 16), right = row.x + row.w - (r->popup ? 10 : 16);
    if (r->two_lines && r->flat) {}   /* (its project is said) */
    else if (r->two_lines) {   /* the project's badge at the right; the request under the title */
        ui_small_badge(ui, right - 14, line.y + line.h / 2, r->color, r->initials, r->group);
        right -= 14 + 8;
    } else if (r->chip) {   /* "Approval", in the warning color on a tint of it */
        const char *s = TR(threads_chip_approval);
        float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, s, -1).width + 10;
        cui_rect pill = { right - w, line.y + line.h / 2 - 8, w, 16 };
        cui_draw_rect(ui, pill, CUI_CORNERS(4), kit_c(kit_alpha(p->warning, 0.16f)));
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ pill.x + 5, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, pill.y, pill.h) }, kit_c(p->warning), s, -1);
        right -= w + 8;
    } else if (r->review) {   /* "Review" in the added color on a tint of it, the turn's +/- before it */
        const char *s = TR(threads_chip_review);
        kit_color g = r->review_problems ? p->warning : p->git[KIT_GIT_ADDED];
        float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, s, -1).width + 10;
        cui_rect pill = { right - w, line.y + line.h / 2 - 8, w, 16 };
        cui_draw_rect(ui, pill, CUI_CORNERS(4), kit_c(kit_alpha(g, 0.16f)));
        float ty = kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, pill.y, pill.h);
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ pill.x + 5, ty }, kit_c(g), s, -1);
        right -= w + 6;
        float mw = cui_measure_text(ui, CUI_FONT_MONO, KIT_FONT_SMALL, r->minus, -1).width;
        float pw = cui_measure_text(ui, CUI_FONT_MONO, KIT_FONT_SMALL, r->plus, -1).width;
        if (r->plus[0] && right - mw - pw - 6 > lx + 40) {   /* the counts while there is room for the title */
            cui_draw_text(ui, CUI_FONT_MONO, KIT_FONT_SMALL, (cui_vec2){ right - mw, ty }, kit_c(p->git[KIT_GIT_DELETED]), r->minus, -1);
            cui_draw_text(ui, CUI_FONT_MONO, KIT_FONT_SMALL, (cui_vec2){ right - mw - 4 - pw, ty }, kit_c(g), r->plus, -1);
            right -= mw + pw + 4 + 8;
        }
    } else {   /* hovered, the "more" button is where it says how it stands: what is there goes, its room does not */
        const float end = right;
        if (r->kept.doing[0] || r->kept.yours[0] || r->kept.look[0]) right = paint_kept(ui, &r->kept, line, lx, right, r->hovered);
        else if (r->when[0]) {
            float ww = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r->when, -1).width;
            if (!r->hovered) cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ right - ww, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, line.y, line.h) },
                                           kit_c(p->text_dim), r->when, -1);
            right -= ww + 8;
        }
        right = fminf(right, end - MORE_SLOT);
    }
    if (r->where[0]) right = paint_where(ui, r->where, line, lx, right);
    float under_x = lx;
    if (r->place[0]) {   /* "place › title": the place dim, two fifths of the room at most */
        float most = (right - lx) * 0.4f, w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r->place, -1).width;
        w = w > most ? most : w + 1;   /* (as wide as it: not taken as cut) */
        ui_faded_text(ui, lx, lx + w, line, KIT_FONT_SMALL, p->text_dim, under, r->place);
        kit_icon_chevron(ui, lx + w + 8, line.y + line.h / 2, 5, 0, kit_c(p->text_dim));
        lx += w + 16;
    }
    if (r->running) shimmer_text(ui, lx, right, line, KIT_FONT, r->now, under, r->title);
    else ui_faded_text(ui, lx, right, line, KIT_FONT, r->dim ? p->text_muted : p->text, under, r->title);
    if (r->two_lines) {   /* the request; the answers take its right while hovered (laid over it) */
        cui_rect l2 = { row.x, line.y + line.h - 4, row.w, row.h - line.h - 2 };
        lx = under_x;
        float r2 = r->hovered ? (r->ask_right > lx ? r->ask_right - 6 : row.x + row.w * 0.45f) : row.x + row.w - 16;
        ui_faded_text(ui, lx, r2, l2, KIT_FONT_SMALL, p->text_muted, under, r->ask);
    }
}

/* a small answer button of a waiting row: the primary on accent_fill, the others on selected_inactive */
typedef struct { char label[64]; bool primary, hovered; } ask_button_paint;

static void paint_ask_button(cui_ctx *ui, cui_rect r, void *user) {
    const ask_button_paint *b = user;
    const kit_palette *p = kit_pal();
    cui_draw_rect(ui, r, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(b->primary ? p->accent_fill : p->selected_inactive));
    if (b->hovered) cui_draw_rect(ui, r, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(p->hover));
    float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, b->label, -1).width;
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ r.x + (r.w - w) / 2, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) },
                  kit_c(b->primary ? p->text_on_accent : p->text), b->label, -1);
}

static bool ask_button(cui_ctx *ui, const char *id, const char *label, bool primary, float *left) {
    ask_button_paint b;
    memset(&b, 0, sizeof b);
    yb_snprintf(b.label, sizeof b.label, "%s", label);
    b.primary = primary;
    b.hovered = kit_hovering(ui, id);
    float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, b.label, -1).width + 16;
    cui_canvas_result r = kit_painted(ui, id, CUI_PX(w), CUI_PX(ASK_BUTTON_H), paint_ask_button, &b, sizeof b);
    bool clicked = r.clicked;
    *left = r.rect.x;
    if (b.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
    return clicked;
}

static struct { int64_t thread; float left; } ask_at, ask_next;   /* the answers' left edge, last frame */

static void answer(ui_thread *t, const char *option) {
    ui_ask_answer(t, option);
    answered++;
}

/* the agent's options for the request (as the card in the composer's place has them): allow once
 * first, a reject beside it, the rest in a menu */
static void ask_buttons(cui_ctx *ui, ui_thread *t) {
    ui_ask_option o[UI_ASK_OPTIONS];
    int n = ui_ask_options(t, o, UI_ASK_OPTIONS), shown = n < 2 ? n : o[1].role == UI_ASK_REJECT ? 2 : 1;
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(UI_WAIT_ROW - KIT_TREE_ROW + 2), .justify = CUI_JUSTIFY_END, .align = CUI_ALIGN_CENTER, .pad_right = 14, .gap = 4) {
        for (int k = 0; k < shown; k++) {
            float left;
            if (ask_button(ui, k ? "ask-reject" : "ask-allow", o[k].name, o[k].role == UI_ASK_ALLOW, &left)) answer(t, o[k].id);
            if (!ask_next.thread && left > 0) { ask_next.thread = t->id; ask_next.left = left; }
        }
        if (n > shown)
            kit_dropdown(ui, "ask-more", .icon = CUI_ICON_CHEVRON_DOWN, .tip = TR(threads_more_options), .placement = CUI_PLACE_BOTTOM_END, .width = 200) {
                for (int k = shown; k < n; k++) if (kit_menu_item(ui, o[k].name)) answer(t, o[k].id);
                kit_menu_separator(ui);
                if (kit_menu_item(ui, TR(threads_open))) ui_select_thread(t->id);
            }
    }
    if (test_answer == t->id && n && o[0].role == UI_ASK_ALLOW) { answer(t, o[0].id); test_answer = 0; }
}

/* The row under the pointer: hovered by last frame's place, so it stays hovered while the pointer is
 * on the buttons laid over it (they take the hover from the row's canvas). */
static struct { int64_t thread; int group; cui_rect r; } hot, hot_next;

static bool row_hovered(cui_ctx *ui, int64_t thread, int group) {
    if (test_hover == thread) return true;
    if (kit_hovering(ui, "row")) return true;
    cui_vec2 m = cui_mouse_pos(ui);
    return hot.thread == thread && hot.group == group && m.x >= hot.r.x && m.x < hot.r.x + hot.r.w && m.y >= hot.r.y && m.y < hot.r.y + hot.r.h;
}

/* the rows built this frame and the last, where they were (self test) */
#define TEST_ROWS 96
typedef struct { int64_t thread; int group; cui_rect r; bool lit; } test_row;   /* (a project's heading: its number below 0) */
static test_row rows_now[TEST_ROWS], rows_was[TEST_ROWS];
static int nrows_now, nrows_was;
bool ui_thread_list_test_lit(int64_t thread) {   /* in whichever part of the list it is */
    for (int i = 0; i < nrows_was; i++) if (rows_was[i].thread == thread && rows_was[i].lit) return true;
    return false;
}
cui_rect ui_thread_list_test_row(int64_t thread, int group) {
    for (int i = 0; i < nrows_was; i++) if (rows_was[i].thread == thread && rows_was[i].group == group) return rows_was[i].r;
    return (cui_rect){ 0 };
}

static bool anchor_now;   /* batch 23: this frame the selected row stays where it is on screen */
static bool under_head;   /* what is built now has a heading of the list's own over it (pinned, archived): a level in where the rows are not */
static float list_in;     /* what is built now is so much further in: the projects under a space's title */

static void stands(const ui_lead *l, int more, kept_paint *k) {   /* more: that wait besides, for the person */
    if (l->yours + more) TRF(k->yours, sizeof k->yours, lead_waits_n, TN("n", l->yours + more));
    if (l->doing) TRF(k->doing, sizeof k->doing, lead_row_doing, TN("n", l->doing));
    else if (l->pause) yb_snprintf(k->doing, sizeof k->doing, "%s", TR(lead_row_stopped));
    if (l->look) yb_snprintf(k->look, sizeof k->look, "%d", l->look);
}

bool ui_thread_row(cui_ctx *ui, ui_thread *t, int group, const char *place, time_t now) {
    bool opened = false;
    cui_push_id_int(ui, (int)t->id);
    cui_push_id_int(ui, group);
    bool two = group == UI_ROW_WAIT || group == UI_ROW_ACT_WAIT, act = group == UI_ROW_ACT || group == UI_ROW_ACT_WAIT;
    row_paint rp;
    memset(&rp, 0, sizeof rp);
    yb_snprintf(rp.title, sizeof rp.title, "%s", t->title ? t->title : TR(common_thread));
    ui_ago(t->updated, now, rp.when, sizeof rp.when);
    const ui_lead *kept = ui_lead_kept_by(t->id);
    if (!kept && t->sent_running) TRF(rp.when, sizeof rp.when, chat_sent_running, TN("n", t->sent_running));   /* J19: what it sent out (one that keeps a list: how that stands, below) */
    else if (!kept && t->sent_all) TRF(rp.when, sizeof rp.when, chat_sent_out, TN("n", t->sent_all));
    yb_snprintf(rp.agent, sizeof rp.agent, "%s", t->agent ? t->agent : "");
    const ui_role *role = t->role ? ui_role_find(t->role) : NULL;
    if (role) rp.role = *role;
    rp.running = row_running(t);
    rp.mark = ui_thread_waits(t) ? 2 : rp.running ? 0 : t->status == TH_ERROR ? 3 : t->worktree ? 4 : 0;
    if (kept) {
        if (!t->pending && (rp.running || t->status != TH_ERROR)) rp.mark = 5;
        stands(kept, 0, &rp.kept);
    }
    rp.now = kit_anim_time(ui);
    const ui_thread *shown = kept && ui_lay()->threads_flat && M.selected != t->id ? model_thread(M.selected) : NULL;   /* (one it sent out to do an item has no row, and no project's name is here to be lit for it: project_head) */
    rp.selected = (M.selected == t->id || (shown && shown->driven && shown->home != kept->project && ui_lead_page_of(shown) == kept->project)) && !ui_desk_shown();   /* (the remote desktop in front: its row has the mark; this one's click comes back) */
    rp.chip = !two && (kept ? t->pending > 0 : ui_thread_waits(t));   /* (a list's: said by how it stands) */
    rp.review = !two && to_review(t);
    rp.review_problems = rp.review && t->review.problems > 0;
    if (rp.review && t->review.turn > 0) {   /* (a turn that changed nothing: the mark alone) */
        yb_snprintf(rp.plus, sizeof rp.plus, "+%d", t->review.added);
        yb_snprintf(rp.minus, sizeof rp.minus, "\xe2\x88\x92%d", t->review.removed);
    }
    rp.two_lines = two;
    rp.popup = group == UI_ROW_MORE;
    rp.flat = act;
    rp.plain = group == UI_ROW_FOUND || (group == UI_ROW_LIST && ui_lay()->threads_flat && !under_head);
    if (group == UI_ROW_LIST) rp.in = list_in;
    const ui_project *in = works_in(t);
    if (in && !act) yb_snprintf(rp.where, sizeof rp.where, "%s", in->name ? in->name : "");   /* (the activity's rows begin with it) */
    if (place) yb_snprintf(rp.place, sizeof rp.place, "%s", place);
    bool menu_open = cui_popover_is_open(ui, "ask-more-menu") || cui_popover_is_open(ui, "More-menu");
    rp.hovered = row_hovered(ui, t->id, group) || menu_open;
    rp.turn = (float)kit_anim_time(ui) * SPIN_SPEED;
    if (two) {
        ui_project *pr = model_project(t->project);
        rp.color = pr ? ui_badge_color(pr) : 0;
        ui_initials_of(pr ? pr->name : "", rp.initials);
        rp.group = pr && pr->group;
        ui_ask_title(t, rp.ask, sizeof rp.ask);
        if (!t->ask_title && !ui_lead_calls(kept, rp.ask, sizeof rp.ask) && t->sent_waiting) yb_snprintf(rp.ask, sizeof rp.ask, "%s", TR(activity_sent_waits));   /* (one it drives: opened, its card has it) */
        if (ask_at.thread == t->id) rp.ask_right = ask_at.left;
        for (char *c = rp.ask; *c; c++) if (*c == '\n') *c = ' ';
    }
    if (rp.running) kit_wake_anim(ui, 0);
    float h = two ? UI_WAIT_ROW : KIT_TREE_ROW;
    cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_PX(h)) {
        cui_canvas_result r = kit_painted(ui, "row", CUI_FILL, CUI_PX(h), paint_row, &rp, sizeof rp);
        if (nrows_now < TEST_ROWS) rows_now[nrows_now++] = (test_row){ t->id, group, r.rect, rp.selected };
        if (group == UI_ROW_LIST && M.selected == t->id) { if (anchor_now) cui_scroll_anchor(ui, cui_make_id(ui, "row")); }
        if (rp.hovered && !menu_open) { hot_next.thread = t->id; hot_next.group = group; hot_next.r = r.rect; }
        if (r.clicked || test_open == t->id) {
            test_open = 0;
            opened = true;
            if (!(kept && two && !t->pending && ui_lead_go_waiting(kept->project))) ui_select_thread(t->id);   /* (what waits is in another conversation) */
            t->seen_sent = 0;   /* (the one shown already, marked unread: clicked, it is looked at) */
            if (rp.review && t->review.turn > 0) {   /* its turn's changes: they are what it waits on */
                int turn = t->review.turn;
                if (ui_lay()->thread_page) ui_panel_show_changes(t, turn);
                else { ui_show_changes(t, turn); ui_tab_open_diff(t->id, t->root); }
            }
        }
        if (r.hovered && two && (t->ask_title || t->ask_detail)) {   /* the whole request */
            char tip[YC_ASK_DETAIL + 300], what[300];
            char *detail = ui_ask_words(t);
            ui_ask_title(t, what, sizeof what);
            char said[512];   /* its first paragraph the core's words (agy's review, batch 15): in the interface's language */
            if (detail && detail[0] == '\x01') {
                const char *gap = strstr(detail, "\n\n");
                yb_snprintf(said, sizeof said, "%.*s", (int)(gap ? (size_t)(gap - detail) : strlen(detail)), detail);
                yb_snprintf(said, sizeof said, "%s", yc_tr_core_rot(said));
                yb_snprintf(tip, sizeof tip, "%s\n%s%s", what, said, gap ? gap : "");
            } else
                yb_snprintf(tip, sizeof tip, "%s%s%s", what, detail ? "\n" : "", detail ? detail : "");
            free(detail);
            kit_tooltip(ui, tip, UI_K_NONE);
        } else if (r.hovered && !menu_open && model_trees_there(t)) {   /* plan 25: the worktrees its agent made */
            char names[300], tip[420];
            ui_tree_names(t, names, sizeof names);
            TRF(tip, sizeof tip, tree_list, TS("names", names));
            kit_tooltip(ui, tip, UI_K_NONE);
        }
        else if (r.hovered && !menu_open && in) {   /* where it works, in full */
            char tip[300];
            TRF(tip, sizeof tip, threads_works_in, TS("project", in->name ? in->name : ""));
            kit_tooltip(ui, tip, UI_K_NONE);
        }
        kit_context_menu(ui, "thread-menu") { thread_menu(ui, t); }
        if (two && t->ask_seq && ui_ask_whole(t) && (rp.hovered || test_answer == t->id))
            cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .justify = CUI_JUSTIFY_END) { ask_buttons(ui, t); }
        else if (rp.hovered && !rp.chip && !rp.review && !two)
            cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .justify = CUI_JUSTIFY_END, .align = CUI_ALIGN_CENTER, .pad_right = 12) {
                kit_dropdown(ui, "More", .icon = CUI_ICON_ELLIPSIS, .tip = TR(common_more), .placement = CUI_PLACE_BOTTOM_END, .width = 220) { thread_menu(ui, t); }
            }
    }
    cui_pop_id(ui);
    cui_pop_id(ui);
    return opened;
}

/* the "N more…" popover (more_popover, further on) */
static struct { int64_t project; char query[128]; bool focus; } MORE;
static int more_built;               /* self test: the popover's rows built last frame */
static int64_t test_more_open;       /* self test: this project's "N more…" as clicked */
static void more_popover(cui_ctx *ui, ui_project *pr, cui_rect row, time_t now);

/* batch 23: a project asked for (the name under the page's title; one just added): its header scrolled into view once the
 * list has settled on its space */
#define LOCATE_FRAMES 60       /* asked and not built by then: let go (its project is not listed) */
static struct { int64_t project; int frames; double at; bool go; float to; } locate;
static cui_rect list_view;            /* the list's rows' part of the window, last frame */
static cui_scroll_info list_scroll;
static void located(cui_ctx *ui, cui_rect head) {
    if (yb_now() - locate.at < 0.25) { cui_request_wakeup(ui, 0.05f); return; }   /* (a section unfolding) */
    cui_rect v = list_view;
    if (head.y < v.y || head.y + 3 * KIT_TREE_ROW > v.y + v.h) {
        float y = list_scroll.y + head.y - v.y - KIT_TREE_ROW;
        locate.to = y > 0 ? y : 0;
        locate.go = true;
    }
    locate.project = 0;
}

/* ---- a project's header: its badge and name, the count, and on hover a new thread there ---- */

typedef struct { char name[128], initials[8], count[16]; int color; bool hovered, selected, running, group; float turn; double now; float tools, in; kept_paint kept; } project_head_paint;   /* tools: what stands at its right while hovered; kept: in the count's place */
static int heads_running;   /* self test: the headers drawn running by the last build of the list (counted as they build) */
int ui_threadlist_test_heads_running(void) { return heads_running; }

/* the project whose new thread (its draft) is the page shown: its header is the selected row */
static int64_t draft_shown_project(void) {
    if (model_thread(M.selected)) return 0;
    ui_project *cur = model_current_project();
    return M.draft_project ? M.draft_project : ui_lay()->thread_page && cur ? cur->id : 0;
}

static void paint_project_head(cui_ctx *ui, cui_rect row, void *user) {
    const project_head_paint *g = user;
    const kit_palette *p = kit_pal();
    kit_row_band(ui, row, g->selected, false, g->hovered);
    float cy = row.y + row.h / 2;
    float x = row.x + g->in;
    cui_rect band = kit_band_of(row);
    band.x += g->in;
    x = kit_level_chevron(ui, band, 0, g->turn);
    head_icon_x = x;
    ui_small_badge(ui, x, cy, g->color, g->initials, g->group);
    x += KIT_LEVEL_ICON;
    float right = row.x + row.w - 16;
    const float end = right;
    if (g->kept.yours[0] || g->kept.doing[0] || g->kept.look[0]) right = paint_kept(ui, &g->kept, row, x, right, g->hovered);
    else if (g->count[0]) {
        float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, g->count, -1).width;
        if (!g->hovered) cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ right - w, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, row.y, row.h) }, kit_c(p->text_dim), g->count, -1);
        right -= w + 8;
    }
    if (g->hovered) right = fminf(right, end - g->tools);   /* (only a name too long for them gives way, fading; one that is not stays as it is) */
    kit_color under = g->selected || g->hovered ? kit_item_color(g->selected, false, g->hovered) : p->sidebar_bg;
    if (g->running) shimmer_text(ui, x, right, row, KIT_FONT_SMALL, g->now, under, g->name);   /* folded over a running thread */
    else ui_faded_text(ui, x, right, row, KIT_FONT_SMALL, g->selected ? p->text : p->text_muted, under, g->name);
}

static struct { int64_t project; cui_rect r; } hot_head, next_head;   /* a header hovered while on its buttons, as the rows */

/* its main conversation, when the project's name stands for it: it has no row of its own. NULL: none; a list without names; pinned and the like, it is listed there */
static const ui_thread *head_keeps(const ui_project *pr) {
    const ui_lead *l = ui_lay()->threads_flat ? NULL : ui_lead_of(pr->id);
    const ui_thread *k = l && l->keeper ? model_thread(l->keeper) : NULL;
    return k && k->project == pr->id && !set_apart(k) ? k : NULL;
}

/* running: one of its threads' rows would shimmer; shown on the header while the group is folded, so a folded
 * project still says it is working */
static float project_head(cui_ctx *ui, ui_project *pr, int count, bool running, time_t now) {
    project_head_paint gp;
    memset(&gp, 0, sizeof gp);
    yb_snprintf(gp.name, sizeof gp.name, "%s", pr->name ? pr->name : "");
    ui_initials_of(pr->name, gp.initials);
    gp.group = pr->group;
    gp.color = ui_badge_color(pr);
    const ui_thread *k = head_keeps(pr);   /* plan 30 (OC5): its name is its main conversation's row, and how its list stands is said here */
    const ui_thread *sel = k && !ui_desk_shown() ? model_thread(M.selected) : NULL;
    gp.selected = draft_shown_project() == pr->id || (sel && ui_lead_page_of(sel) == pr->id && (sel == k || sel->home != pr->id || set_apart(sel)));   /* (one with a row here is lit there) */
    if (k) {
        stands(ui_lead_of(pr->id), k->pending > 0, &gp.kept);
        if (k->status == TH_ERROR && !gp.kept.yours[0] && !row_running(k)) yb_snprintf(gp.kept.yours, sizeof gp.kept.yours, "%s", TR(lead_row_error));
    }
    if (count) yb_snprintf(gp.count, sizeof gp.count, "%d", count);
    gp.tools = 3 * KIT_BUTTON_SMALL;
    gp.in = list_in;
    float fold = kit_fold_progress(ui, "fold", !pr->collapsed);
    gp.turn = fold;
    gp.running = (running && pr->collapsed) || (k && row_running(k));
    gp.now = kit_anim_time(ui);
    if (gp.running) { heads_running++; kit_wake_anim(ui, 0); }
    cui_vec2 m = cui_mouse_pos(ui);
    bool menu_open = cui_popover_is_open(ui, "More-menu");   /* its ... menu open: the buttons stay under it */
    gp.hovered = menu_open || kit_hovering(ui, "head") || (hot_head.project == pr->id && m.x >= hot_head.r.x && m.x < hot_head.r.x + hot_head.r.w &&
                                                         m.y >= hot_head.r.y && m.y < hot_head.r.y + hot_head.r.h);
    cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_PX(KIT_TREE_ROW)) {
        cui_canvas_result r = kit_painted(ui, "head", CUI_FILL, CUI_PX(KIT_TREE_ROW), paint_project_head, &gp, sizeof gp);
        bool on_chevron = r.mouse.x < kit_level_x(kit_band_of(r.rect), 0) + list_in;   /* the chevron folds the group; the rest goes to the project */
        if (r.clicked && on_chevron) pr->collapsed = !pr->collapsed;
        else if (r.clicked || test_open_project == pr->id) { test_open_project = 0; ui_open_project(pr->id); }
        kit_context_menu(ui, "project-menu") { project_menu(ui, pr); }
        if (nrows_now < TEST_ROWS) rows_now[nrows_now++] = (test_row){ -pr->id, UI_ROW_LIST, r.rect, gp.selected };
        if (locate.project == pr->id && locate.frames > 0 && r.rect.w > 0) located(ui, r.rect);
        if (gp.hovered) {
            next_head.project = pr->id;
            next_head.r = r.rect;
            cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .justify = CUI_JUSTIFY_END, .align = CUI_ALIGN_CENTER, .pad_right = 10) {
                if (ui_icon_button(ui, "new-thread", ICON_NEW_THREAD, KIT_BUTTON_SMALL, ui_tip(TR(cmd_new_thread), UI_K_NEW_THREAD))) ui_new_thread(pr->id, false);
                if (ui_icon_button(ui, "new-worktree", ICON_WORKTREE, KIT_BUTTON_SMALL, TR(sidebar_new_worktree))) ui_new_thread(pr->id, true);
                kit_dropdown(ui, "More", .icon = CUI_ICON_ELLIPSIS, .tip = TR(common_more), .placement = CUI_PLACE_BOTTOM_END, .width = 220) { project_menu(ui, pr); }
            }
        }
    }
    return fold;
}

/* "Show N more" / "Show less" */
typedef struct { char label[200]; bool hovered, plain; float x, in; } more_paint;   /* in: so much further in; plain: the rows are at the list's own level; x > 0: there instead */

static void paint_more(cui_ctx *ui, cui_rect row, void *user) {
    const more_paint *mp = user;
    const kit_palette *p = kit_pal();
    kit_row_band(ui, row, false, false, mp->hovered);
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ row.x + (mp->x > 0 ? mp->x : mp->plain ? 38 : KIT_ROW_INSET + KIT_LEVEL_PAD(1) + KIT_LEVEL_ICON + mp->in), kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, row.y, row.h) },
                  kit_c(mp->hovered ? p->text_muted : p->text_dim), mp->label, -1);
}

bool ui_line_row(cui_ctx *ui, const char *id, const char *text, float x) {
    more_paint mp;
    memset(&mp, 0, sizeof mp);
    yb_snprintf(mp.label, sizeof mp.label, "%s", text);
    mp.x = x;
    mp.hovered = kit_hovering(ui, id);
    return kit_painted(ui, id, CUI_FILL, CUI_PX(KIT_TREE_ROW), paint_more, &mp, sizeof mp).clicked;
}

/* a bot's row (docs/design/bot/page.md P2): its avatar, its name, what waits for the owner; it opens the bot page */
typedef struct { kit_avatar av; char name[80], badge[16], note[48]; bool selected, hovered, running, paused; } bot_paint;

static void paint_bot(cui_ctx *ui, cui_rect row, void *user) {
    const bot_paint *r = user;
    const kit_palette *p = kit_pal();
    kit_row_band(ui, row, r->selected, false, r->hovered);
    kit_color under = r->selected || r->hovered ? kit_item_color(r->selected, false, r->hovered) : p->sidebar_bg;
    cui_rect line = { row.x, row.y, row.w, row.h };
    float cx = row.x + 30, cy = row.y + row.h / 2;
    kit_paint_avatar(ui, &r->av, cx, cy, 18);
    if (r->running) cui_draw_circle(ui, (cui_vec2){ cx + 7, cy + 7 }, 3, kit_c(p->accent));
    float right = row.x + row.w - 14;
    if (r->badge[0]) {   /* waiting for the owner: a pill at the right */
        cui_text_metrics m = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r->badge, -1);
        cui_rect pill = { right - m.width - 10, cy - 8, m.width + 10, 16 };
        cui_draw_rect(ui, pill, CUI_CORNERS(8), kit_c(p->warning));
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ pill.x + 5, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, pill.y, pill.h) }, kit_c(p->editor_bg), r->badge, -1);
        right = pill.x - 6;
    } else if (r->note[0]) {   /* (no home yet: "Not started") */
        float nw = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r->note, -1).width;
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ right - nw, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, row.y, row.h) }, kit_c(p->text_dim), r->note, -1);
        right -= nw + 8;
    }
    ui_faded_text(ui, row.x + 46, right, line, KIT_FONT, r->paused ? p->text_dim : p->text, under, r->name);
}

#define BOT_ROW_H (KIT_TREE_ROW + 4)   /* a bot's row */
#define BOTS_CARD_H 120.0f            /* the card with no bot yet */
static int bot_rows_drawn, bot_card_drawn;   /* self test */
int ui_thread_list_test_bot_card(void) { int n = bot_card_drawn; bot_card_drawn = 0; return n; }
int ui_thread_list_test_bot_rows(void) { int n = bot_rows_drawn; bot_rows_drawn = 0; return n; }

static void bot_row(cui_ctx *ui, const ui_bot *b) {
    bot_rows_drawn++;
    cui_push_id_int(ui, (int)b->id);
    bot_paint bp;
    memset(&bp, 0, sizeof bp);
    const ui_role *r = b->role ? ui_role_find(b->role) : NULL;
    if (r) ui_role_kit_avatar(r, &bp.av);
    else { ui_role tmp; memset(&tmp, 0, sizeof tmp); yb_snprintf(tmp.id, sizeof tmp.id, "%lld", (long long)b->id); yb_snprintf(tmp.name, sizeof tmp.name, "%s", b->name ? b->name : "?"); ui_role_kit_avatar(&tmp, &bp.av); }
    yb_snprintf(bp.name, sizeof bp.name, "%s", b->name ? b->name : "");
    int wait = b->waiting + b->mem_pending;
    if (wait) yb_snprintf(bp.badge, sizeof bp.badge, "%d", wait);
    ui_thread *shown = ui_shown_thread();
    bp.selected = shown && shown->project == b->project;
    for (int i = 0; i < M.nthreads && !bp.running; i++) bp.running = M.threads[i]->project == b->project && ui_thread_busy(M.threads[i]);
    bp.paused = b->paused;
    if (!bp.note[0] && ui_bot_auto(b)) yb_snprintf(bp.note, sizeof bp.note, "%s", TR(bot_auto_badge));   /* J51: its auto mode on */
    bp.hovered = kit_hovering(ui, "bot-row");
    if (kit_painted(ui, "bot-row", CUI_FILL, CUI_PX(BOT_ROW_H), paint_bot, &bp, sizeof bp).clicked) ui_bot_page_open(b->id);
    cui_pop_id(ui);
}

/* docs/design/bot/page.md: a Bots section always there, its + making one; a row per bot; with none, a card saying what a bot
 * is and a button */
static bool bot_here(const ui_bot *b) { return b->project > 0 && model_project(b->project) && ui_bot_shown(b); }   /* (made: its folder, its project) */

int ui_bots_count(void) {   /* the bots the section lists */
    int n = 0;
    for (int bi = 0; bi < M.nbots; bi++) n += bot_here(&M.bots[bi]);
    return n;
}

int ui_bots_waiting(void) {   /* what waits for the owner across them (a closed panel's header says it) */
    int n = 0;
    for (int bi = 0; bi < M.nbots; bi++) if (ui_bot_shown(&M.bots[bi])) n += M.bots[bi].waiting + M.bots[bi].mem_pending;
    return n;
}

static float bots_card_h;   /* the card's height last frame, 0 not laid out yet */

float ui_bots_height(int most_rows) {   /* what the list asks for: its rows (at most most_rows, then it scrolls), or the card */
    int n = ui_bots_count();
    if (!n) return bots_card_h > 0 ? bots_card_h : BOTS_CARD_H;   /* the card as high as it was laid out (its text wraps with the width) */
    return (float)(n < most_rows ? n : most_rows) * BOT_ROW_H + 4;
}

void ui_bots_new(void) { ui_new_bot(); }

/* a row per bot, or the card. Its header is the caller's (C: above the threads; A: a panel), and
 * so is its height, which it fills: past it, it scrolls */
void ui_bots_list(cui_ctx *ui) {
    cui_scroll(ui, .id = "bots-list", .width = CUI_FILL, .height = CUI_FILL) {
        for (int bi = 0; bi < M.nbots; bi++)
            if (bot_here(&M.bots[bi])) bot_row(ui, &M.bots[bi]);
        if (ui_bots_count()) continue;
        /* none yet: what a bot is, and the way to make one */
        bot_card_drawn++;
        cui_rect cr = cui_get_rect(ui, cui_make_id(ui, "bots-card"));
        if (cr.h > 0 && cr.h != bots_card_h) { bots_card_h = cr.h; cui_request_wakeup(ui, 0); }   /* (its section takes the new height next frame) */
        cui_box(ui, .id = "bots-card", .width = CUI_FILL, .pad_x = 12, .pad_y = 4) {
            cui_column(ui, .width = CUI_FILL, .pad = 12, .gap = 8, .radius = 10, .bg = kit_c(kit_pal()->group_bg), .border = 1, .border_color = kit_c(kit_pal()->separator)) {
                kit_text(ui, TR(threads_bots_card_title), .medium = true, .fill = true);
                kit_text(ui, TR(threads_bots_card_desc), .small = true, .tone = KIT_TONE_DIM, .fill = true);
                if (kit_button(ui, "bot-card-new", TR(bot_new_title), KIT_BUTTON_PRIMARY, true)) ui_new_bot();
            }
        }
    }
}

static bool icontains(const char *s, const char *q) {
    size_t n = strlen(q);
    for (; s && *s; s++) if (!strncasecmp(s, q, n)) return true;
    return false;
}

/* the rows of a project's group: its newest group_rows, and the selected one */
static int group_rows = THREADS_SHOWN;   /* this frame's: THREADS_SHOWN, the setting's, or as many as fit (ui_layout.threads_flat) */
static bool shown_in_group(int rank, const ui_thread *t) { return rank < group_rows || M.selected == t->id; }

static bool in_group(const ui_project *pr, const ui_thread *t) { return t->home == pr->id && !set_apart(t) && !(ui_lead_kept_by(t->id) && !ui_lay()->threads_flat); }   /* (the main conversation: the project's name is its row, head_keeps) */

/* which of its threads have a row: the newest group_rows of those with nothing to see, and every one that has (waiting,
 * running, stopped, to review: TO_SEE_MOST of them), the selected one; in the list's order. The flat list: the newest
 * that fit, whatever they are at */
static bool to_see(const ui_thread *t) { return ui_thread_waits(t) || row_running(t) || t->status == TH_ERROR || to_review(t); }
static void pick_rows(const ui_project *pr, bool *has) {
    bool flat = ui_lay()->threads_flat;
    const ui_lead *l = ui_lead_of(pr->id);
    int n = 0, see = 0;
    memset(has, 0, (size_t)M.nthreads * sizeof *has);
    for (int i = 0; flat && l && i < M.nthreads; i++) n += M.threads[i]->id == l->keeper && in_group(pr, M.threads[i]);   /* (its row is one of those that fit) */
    for (int i = 0; i < M.nthreads; i++) {
        const ui_thread *t = M.threads[i];
        if (!in_group(pr, t)) continue;
        if (l && t->id == l->keeper) has[i] = true;   /* the main conversation, in a list without the projects' names: always, before the others (project_group) */
        else if (!flat && see < TO_SEE_MOST && to_see(t)) { see++; has[i] = true; }
        else has[i] = shown_in_group(n++, t);
    }
}

/* "N more…": a popover over the rest of a project's threads, a search over them on top (the list's
 * own search is every project's); the rows as the list's, only those in view built (cui_virtual_list:
 * a project may have hundreds), MORE_ROWS high at most, less when there are fewer or no room */
static int more_listed;              /* self test: the rows the popover lists (after the search) */
void ui_thread_list_test_more(int64_t project, const char *q) { test_more_open = project; if (q) yb_snprintf(MORE.query, sizeof MORE.query, "%s", q); }
int ui_thread_list_test_more_listed(void) { return MORE.project ? more_listed : -1; }
int ui_thread_list_test_more_built(void) { return more_built; }

#define MORE_FIELD_H 34.0f   /* the search field and the gap under it */
#define MORE_PAD 6.0f

/* row: the "N more…" row it opens from. It stands at the row's right, its top at the row's; where that leaves too
 * little room under it (the A layout's threads panel is at the window's foot), its bottom at the row's instead */
static void more_popover(cui_ctx *ui, ui_project *pr, cui_rect row, time_t now) {
    static int rows[MORE_LISTED];
    more_built = 0;
    bool *has = cui_frame_alloc(ui, (size_t)M.nthreads + 1);
    pick_rows(pr, has);
    /* no search: the ones the group does not show; a search: every one of the group's that matches */
    int n = 0;
    for (int i = 0; i < M.nthreads && n < MORE_LISTED; i++) {
        ui_thread *t = M.threads[i];
        if (!in_group(pr, t)) continue;
        const ui_project *in = works_in(t);
        if (MORE.query[0] ? !icontains(t->title ? t->title : TR(common_thread), MORE.query) && !(in && icontains(in->name, MORE.query)) : has[i]) continue;
        rows[n++] = i;
    }
    more_listed = n;
    int nshown = n < MORE_ROWS ? n : MORE_ROWS;
    float h = 2 * MORE_PAD + MORE_FIELD_H + (n ? (float)nshown * KIT_TREE_ROW : 36), vh = cui_viewport_size(ui).y;
    cui_rect anchor = row;
    if (row.y + h > vh - 8) {
        anchor.y = row.y + row.h - h;
        if (anchor.y < 8) anchor.y = 8;
        anchor.h = h;
    }
    kit_popover(ui, "more-threads", .placement = CUI_PLACE_RIGHT_START, .anchor = anchor, .width = MORE_WIDTH, .pad = MORE_PAD,
                .max_height = MORE_ROWS * KIT_TREE_ROW + MORE_FIELD_H + 2 * MORE_PAD) {
        cui_box(ui, .width = CUI_FILL, .pad_bottom = 4) {
            static char ph[160];   /* (CUI draws the placeholder after this returns: not on the stack) */
            TRF(ph, sizeof ph, threads_more_search, TS("project", pr->name ? pr->name : ""));
            kit_search_field(ui, "more-search", MORE.query, sizeof MORE.query, ph, MORE.focus, NULL);
        }
        MORE.focus = false;
        if (!n) {
            cui_box(ui, .width = CUI_FILL, .pad = 10) { kit_text(ui, TR(threads_none_found), .small = true, .tone = KIT_TONE_DIM); }
        } else {
            int first = 0, last = 0;
            cui_virtual_list(ui, "more-list", n, KIT_TREE_ROW, CUI_PX((float)nshown * KIT_TREE_ROW), &first, &last) {
                for (int k = first; k < last; k++) {
                    more_built++;
                    if (ui_thread_row(ui, M.threads[rows[k]], UI_ROW_MORE, NULL, now)) { cui_popover_close(ui, "more-threads"); MORE.project = 0; }
                }
            }
        }
    }
    if (MORE.project == pr->id && !cui_popover_is_open(ui, "more-threads")) MORE.project = 0;
}

/* "N more…" (or "no threads yet": hidden 0, no click): the rest of the project's list */
static void more_row(cui_ctx *ui, ui_project *pr, int hidden, time_t now) {
    more_paint mp;
    memset(&mp, 0, sizeof mp);
    mp.in = list_in;
    mp.plain = ui_lay()->threads_flat;
    if (!hidden) TRF(mp.label, sizeof mp.label, sidebar_no_threads, TS("keys", ui_keys(UI_K_NEW_THREAD)));
    else TRF(mp.label, sizeof mp.label, threads_show_more, TN("n", hidden));
    bool open = MORE.project == pr->id, by_test = test_more_open == pr->id;
    mp.hovered = hidden && (kit_hovering(ui, "more") || open);
    cui_canvas_result mr = kit_painted(ui, "more", CUI_FILL, CUI_PX(KIT_TREE_ROW), paint_more, &mp, sizeof mp);
    if (hidden && (mr.clicked || by_test)) {
        if (by_test) test_more_open = 0;
        if (open && !by_test) { cui_popover_close(ui, "more-threads"); MORE.project = 0; }
        else {
            if (!by_test) MORE.query[0] = 0;
            MORE.project = pr->id;
            MORE.focus = true;
            cui_popover_open(ui, "more-threads");
        }
    }
    bool mine = MORE.project == pr->id;
    if (test_more_open < 0 && mine) { test_more_open = 0; cui_popover_close(ui, "more-threads"); MORE.project = 0; mine = false; }
    if (hidden && mine) more_popover(ui, pr, mr.rect, now);
}

static char query[128];   /* the search over the list: titles and project names, archived ones too */
static void query_clear(void) { query[0] = 0; }

/* another project come to: for a moment the selected row stays where it is on screen (the rows the last one had for its
 * selected thread go from above it) */
static void anchor_selected(cui_ctx *ui) {
    static int64_t was;
    static double at;
    const ui_project *cur = ui_list_project();
    int64_t c = cur ? cur->id : 0;
    if (c != was) { if (was) at = yb_now(); was = c; cui_request_wakeup(ui, 0); }   /* (the first of all: the list opens at its top) */
    anchor_now = at > 0 && yb_now() - at < 0.5;
}
cui_rect ui_thread_list_test_view(float *scrolled) { if (scrolled) *scrolled = list_scroll.y; return list_view; }

static void project_group(cui_ctx *ui, ui_project *pr, time_t now) {
    bool *has = cui_frame_alloc(ui, (size_t)M.nthreads + 1);   /* which of its threads have a row */
    pick_rows(pr, has);
    const ui_thread *keeps = head_keeps(pr);
    int count = 0, rows = 0, apart = 0;
    bool running = false;   /* any of the rows under its header (those set apart are listed elsewhere) */
    for (int i = 0; i < M.nthreads; i++) {
        const ui_thread *t = M.threads[i];
        if (t->home != pr->id || t == keeps) continue;
        if (set_apart(t)) apart++;
        else {
            count++;
            rows += has[i];
            running |= row_running(t);
        }
    }
    cui_push_id_int(ui, (int)pr->id);
    bool flat = ui_lay()->threads_flat;
    float fold = flat ? 1 : project_head(ui, pr, count, running, now);   /* flat: no header, always open */
    bool more = count > rows;
    bool empty = !count && !apart && !keeps && (!spaced() || pr == ui_list_project());   /* "No threads yet": not when its threads are pinned, snoozed or archived */
    float full = (float)(rows + more + empty) * KIT_TREE_ROW;
    if (kit_fold_begin(ui, fold, flat || !pr->collapsed, full)) {
        const ui_lead *l = ui_lead_of(pr->id);   /* the main conversation, then the newest first */
        const int64_t first = l ? l->keeper : 0;
        for (int i = 0; first && i < M.nthreads; i++) if (has[i] && M.threads[i]->id == first) ui_thread_row(ui, M.threads[i], UI_ROW_LIST, NULL, now);
        for (int i = 0; i < M.nthreads; i++) if (has[i] && M.threads[i]->id != first) ui_thread_row(ui, M.threads[i], UI_ROW_LIST, NULL, now);
        if (more || empty) more_row(ui, pr, count - rows, now);
        kit_fold_end(ui);
    }
    cui_pop_id(ui);
}

/* ---- batch 23: a space's section ---- */

typedef struct { char title[YCS_NAME_CAP + 40], count[16]; bool hovered, folded, tools; float turn; ui_space_sum sum; } space_paint;   /* tools: a button comes at its end with the pointer; its room always */

static void paint_space(cui_ctx *ui, cui_rect row, void *user) {
    const space_paint *s = user;
    const kit_palette *p = kit_pal();
    kit_row_band(ui, row, false, false, s->hovered);
    const float left = kit_level_chevron(ui, kit_band_of(row), 0, s->turn);
    float right = row.x + row.w - 16;
    if (s->folded) right = ui_paint_counts(ui, row, right - (s->tools ? KIT_BUTTON_SMALL : 0), &s->sum, 1);
    else {
        float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, s->count, -1).width;
        if (!s->hovered) cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ right - w, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, row.y, row.h) }, kit_c(p->text_dim), s->count, -1);
        right = fminf(right - w - 8, row.x + row.w - 16 - KIT_BUTTON_SMALL);
    }
    kit_color under = s->hovered ? kit_item_color(false, false, true) : p->sidebar_bg;
    cui_push_clip(ui, (cui_rect){ row.x, row.y, right - row.x, row.h });
    cui_draw_text(ui, CUI_FONT_MEDIUM, KIT_FONT_SMALL, (cui_vec2){ left, kit_text_top(ui, CUI_FONT_MEDIUM, KIT_FONT_SMALL, row.y, row.h) }, kit_c(p->text), s->title, -1);
    cui_pop_clip(ui);
    if (left + cui_measure_text(ui, CUI_FONT_MEDIUM, KIT_FONT_SMALL, s->title, -1).width > right) kit_paint_fade_edge(ui, row, right, NAME_FADE, under);
}

#define SECTION_GAP 4.0f       /* over a space's title */
static float section_h[YC_SPACES_MAX + 1];   /* each one's rows' height when last built: what it unfolds to */
static cui_rect section_heads[YC_SPACES_MAX + 1];   /* self test */
static struct { int64_t space; cui_rect r; } hot_space, next_space;
cui_rect ui_thread_list_test_section(int64_t space) {
    for (int i = 0; i < M.nspaces; i++) if (M.spaces[i].id == space) return section_heads[i];
    return section_heads[M.nspaces];
}

/* the title pressed: folds, unfolds; with Alt every other one folds, this one open (again: all open) */
static void section_pressed(int64_t space, bool alone) {
    if (!alone) { ui_space_fold(space, !ui_space_folded(space)); return; }
    bool only = !ui_space_folded(space);
    for (int i = 0; i <= M.nspaces; i++) { int64_t s = i < M.nspaces ? M.spaces[i].id : 0; if (s != space && !ui_space_folded(s)) only = false; }
    for (int i = 0; i <= M.nspaces; i++) { int64_t s = i < M.nspaces ? M.spaces[i].id : 0; ui_space_fold(s, !only && s != space); }
}

static void empty_space(cui_ctx *ui, int64_t space) {   /* none in it: said, and the way to put some in */
    cui_column(ui, .width = CUI_FILL, .pad_left = KIT_ROW_INSET + KIT_LEVEL_PAD(1), .pad_right = 16, .pad_y = 4, .gap = 4, .align = CUI_ALIGN_START) {
        kit_text(ui, TR(space_empty), .small = true, .tone = KIT_TONE_DIM, .fill = true);
        if (kit_link(ui, "space-fill", TR(space_choose))) ui_space_choose_open(space);
    }
}

static void projects_of(cui_ctx *ui, int64_t space, time_t now) {
    int n = 0;
    for (int i = 0; i < M.nprojects; i++)
        if (ui_project_plain(&M.projects[i]) && ui_space_of(&M.projects[i]) == space) { project_group(ui, &M.projects[i], now); n++; }
    if (!n && space) empty_space(ui, space);
}

static void space_section(cui_ctx *ui, int at, const ui_space_sum *sum, time_t now) {
    int64_t space = at < M.nspaces ? M.spaces[at].id : 0;
    if (!space && !sum->projects) return;
    cui_push_id(ui, "space");
    cui_push_id_int(ui, (int)space);
    bool open = !ui_space_folded(space);
    float fold = kit_fold_progress(ui, "fold", open);
    space_paint sp;
    memset(&sp, 0, sizeof sp);
    yb_snprintf(sp.title, sizeof sp.title, "%s", space ? M.spaces[at].name : TR(space_none));
    yb_snprintf(sp.count, sizeof sp.count, "%d", sum->projects);
    sp.sum = *sum;
    sp.turn = fold;
    sp.folded = !open;
    sp.tools = space != 0;
    cui_vec2 m = cui_mouse_pos(ui);
    cui_rect hr = hot_space.r;
    sp.hovered = cui_popover_is_open(ui, "More-menu") || kit_hovering(ui, "head") ||
                 (hr.w > 0 && hot_space.space == space && m.x >= hr.x && m.x < hr.x + hr.w && m.y >= hr.y && m.y < hr.y + hr.h);
    cui_box(ui, .width = CUI_FILL, .height = CUI_PX(SECTION_GAP)) {}
    cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_PX(KIT_TREE_ROW)) {
        cui_canvas_result r = kit_painted(ui, "head", CUI_FILL, CUI_PX(KIT_TREE_ROW), paint_space, &sp, sizeof sp);
        section_heads[at] = r.rect;
        if (!open) ui_counts_wake(ui, sum);
        if (r.clicked) section_pressed(space, (cui_key_mods(ui) & CUI_MOD_ALT) != 0);
        if (r.hovered && !open) {
            char tip[160];
            ui_space_sum_text(sum, tip, sizeof tip);
            if (tip[0]) kit_tooltip(ui, tip, UI_K_NONE);
        }
        if (space) {
            kit_context_menu(ui, "space-menu") { ui_space_manage_menu(ui, space, false); }
            if (sp.hovered) {
                next_space.space = space;
                next_space.r = r.rect;
                cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .justify = CUI_JUSTIFY_END, .align = CUI_ALIGN_CENTER, .pad_right = 10)
                    kit_dropdown(ui, "More", .icon = CUI_ICON_ELLIPSIS, .tip = TR(common_more), .placement = CUI_PLACE_BOTTOM_END, .width = 220) { ui_space_manage_menu(ui, space, false); }
            }
        }
    }
    float full = section_h[at] > 0 ? section_h[at] : (float)(sum->projects * (2 + group_rows)) * KIT_TREE_ROW;
    if (kit_fold_begin(ui, fold, open, full)) {
        cui_rect in = cui_get_rect(ui, cui_make_id(ui, "rows"));
        if (in.h > 0) section_h[at] = in.h;
        list_in = KIT_CHILD_INDENT;   /* a level in from the space's title */
        cui_column(ui, .id = "rows", .width = CUI_FILL) { projects_of(ui, space, now); }
        list_in = 0;
        kit_fold_end(ui);
    }
    cui_pop_id(ui);
    cui_pop_id(ui);
}

/* ---- the row over the list: which space it shows, and "+" ---- */

typedef struct { char name[YCS_NAME_CAP + 40]; bool hovered; } switch_paint;
static void paint_switch(cui_ctx *ui, cui_rect r, void *user) {
    const switch_paint *s = user;
    const kit_palette *p = kit_pal();
    if (s->hovered) cui_draw_rect(ui, r, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(p->hover));
    float w = cui_measure_text(ui, CUI_FONT_MEDIUM, KIT_FONT, s->name, -1).width, right = r.x + r.w - 22;
    cui_push_clip(ui, (cui_rect){ r.x, r.y, right - r.x, r.h });
    cui_draw_text(ui, CUI_FONT_MEDIUM, KIT_FONT, (cui_vec2){ r.x + 8, kit_text_top(ui, CUI_FONT_MEDIUM, KIT_FONT, r.y, r.h) }, kit_c(p->text), s->name, -1);
    cui_pop_clip(ui);
    if (r.x + 8 + w > right) kit_paint_fade_edge(ui, r, right, NAME_FADE, s->hovered ? p->hover : p->sidebar_bg);
    kit_icon_chevron(ui, r.x + 8 + w + 12 < right + 10 ? r.x + 8 + w + 12 : right + 10, r.y + r.h / 2, 6, 1.57079633f, kit_c(p->text_dim));
}

static double shown_at;        /* the space shown changed: what is under it fades in */
static cui_rect switch_rect;   /* self test */
static bool choices_open;
cui_rect ui_thread_list_test_switch(void) { return switch_rect; }
bool ui_thread_list_test_choices(void) { return choices_open; }

static void show_space(cui_ctx *ui, int64_t space) {
    if (space == ui_list_space()) return;
    if (MORE.project) {   /* (its popover is in the project's scope: closed there before the group goes) */
        cui_push_id_int(ui, (int)MORE.project);
        cui_popover_close(ui, "more-threads");
        cui_pop_id(ui);
        MORE.project = 0;
    }
    ui_list_space_set(space);
    shown_at = yb_now();
    cui_request_wakeup(ui, 0);
}

static void space_row(cui_ctx *ui) {
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(KIT_BUTTON), .pad_left = 8, .pad_right = 10, .gap = 4, .align = CUI_ALIGN_CENTER) {
        const ui_space *s = ui_space_get(list_space);
        switch_paint sp = { "", kit_hovering(ui, "space-switch") || cui_popover_is_open(ui, "space-choices") };
        yb_snprintf(sp.name, sizeof sp.name, "%s", s ? s->name : list_space ? TR(space_all) : TR(space_none));
        cui_canvas_result r = kit_painted(ui, "space-switch", CUI_FILL, CUI_PX(KIT_BUTTON_SMALL + 2), paint_switch, &sp, sizeof sp);
        switch_rect = r.rect;
        if (r.clicked) cui_popover_toggle(ui, "space-choices");
        if (r.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
        choices_open = cui_popover_is_open(ui, "space-choices");
        int64_t to = list_space;
        int picked = UI_PICKED_NONE;
        kit_menu(ui, "space-choices", .placement = CUI_PLACE_BOTTOM_START, .anchor = r.rect, .width = 320) { picked = ui_space_choice_menu(ui, list_space, true, &to); }
        if (picked == UI_PICKED_ITEM) show_space(ui, to);
        kit_dropdown(ui, "space-add", .icon = CUI_ICON_PLUS, .tip = TR(space_add_tip), .placement = CUI_PLACE_BOTTOM_END, .width = 220) {
            if (kit_menu_item(ui, TR(sidebar_add_project), .icon = CUI_ICON_FOLDER_OPEN)) ui_add_project();
            if (kit_menu_item(ui, TR(group_new), .icon = CUI_ICON_PACKAGE)) ui_group_new_open(0);
            if (kit_menu_item(ui, TR(space_new), .icon = CUI_ICON_LAYERS)) ui_space_new_open(0);
            if (ui_space_tidy_can() && kit_menu_item(ui, TR(space_tidy), .icon = CUI_ICON_FOLDER)) ui_space_tidy_open();
        }
    }
}

/* the list to show the project: its space chosen when another one's is shown, its section and group open, scrolled to */
void ui_thread_list_locate(int64_t project) {
    ui_project *p = model_project(project);
    if (!p || p->bot) return;
    query_clear();
    p->collapsed = false;
    locate.project = project;
    locate.frames = LOCATE_FRAMES;
    locate.at = yb_now();
    if (!spaced() || p->group) return;
    int64_t s = ui_space_of(p);
    if (ui_list_space() != UI_SPACES_ALL && ui_list_space() != s) { ui_list_space_set(s); shown_at = yb_now(); }
    ui_space_fold(s, false);
}

/* C: a project group is listed in its own section (grouplist.c); its threads are here on top of the others' only while it is
 * the current project. One come to or gone from folds in or out; one after another: the new one's in its place */
static void group_in_front(cui_ctx *ui, const ui_project *cur, time_t now) {
    static int64_t last;
    static float full;
    bool in = cur && cur->group;
    if (in) last = cur->id;
    float fold = kit_fold_progress(ui, "group-in-front", in);
    ui_project *g = model_project(last);
    if (!g || !g->group || !kit_fold_begin(ui, fold, in, full > 0 ? full : 4 * KIT_TREE_ROW)) return;
    cui_rect r = cui_get_rect(ui, cui_make_id(ui, "group-in-front-rows"));
    if (r.h > 0) full = r.h;
    cui_column(ui, .id = "group-in-front-rows", .width = CUI_FILL) { project_group(ui, g, now); }
    kit_fold_end(ui);
}

/* a group of rows at the list's level (pinned, snoozed, archived): its head, then its threads, folding */
static void side_group(cui_ctx *ui, const char *id, const char *title, bool *closed, bool (*in)(const ui_thread *), time_t now) {
    int n = 0;
    for (int i = 0; i < M.nthreads; i++) n += in(M.threads[i]) && listed(M.threads[i]);
    if (!n) return;
    char count[16];
    yb_snprintf(count, sizeof count, "%d", n);
    float fold;
    if (kit_group(ui, id, !*closed, &fold, .title = title, .count = count, .box = KIT_NO_BOX) == KIT_HIT_ROW) *closed = !*closed;
    if (kit_fold_begin(ui, fold, !*closed, (float)n * KIT_TREE_ROW)) {
        under_head = true;
        for (int i = 0; i < M.nthreads; i++) if (in(M.threads[i]) && listed(M.threads[i])) ui_thread_row(ui, M.threads[i], UI_ROW_LIST, NULL, now);
        under_head = false;
        kit_fold_end(ui);
    }
}

static bool is_pinned(const ui_thread *t) { return t->pinned && !t->archived && !t->snooze_until; }
static bool is_snoozed(const ui_thread *t) { return t->snooze_until > 0 && !t->archived; }
static bool is_archived(const ui_thread *t) { return t->archived; }

static int found_built;   /* self test */
int ui_thread_list_test_found(void) { return found_built; }
void ui_thread_list_test_search(const char *q) { yb_snprintf(query, sizeof query, "%s", q ? q : ""); }


/* F3: the search's matches inside the conversations (RK_THREADSEARCH, FTS5; a query of 3 characters at least): under the
 * titles found, a row each (the thread's title, the text around the words); a click opens it at that item */
static int content_built;   /* self test */
int ui_thread_list_test_content(void) { return content_built; }
static int64_t test_open_hit = -1;   /* self test: the first hit opened as if clicked */
void ui_thread_list_test_open_hit(void) { test_open_hit = 0; }

typedef struct { char title[160], snip[400]; bool hovered; } hit_paint;

static void paint_hit(cui_ctx *ui, cui_rect r, void *user) {   /* the thread's title, the words' surroundings under it */
    const hit_paint *h = user;
    const kit_palette *p = kit_pal();
    kit_row_band(ui, r, false, false, h->hovered);
    cui_push_clip(ui, (cui_rect){ r.x + 16, r.y, r.w - 24, r.h });
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ r.x + 16, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, r.y + 2, 18) }, kit_c(p->text), h->title, -1);
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ r.x + 16, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y + 20, 18) }, kit_c(p->text_dim), h->snip, -1);
    cui_pop_clip(ui);
}

static int content_hits(cui_ctx *ui, time_t now) {
    (void)now;
    content_built = 0;
    if (strlen(query) < 3) return 0;
    const ui_res *r = ui_res_use((yc_rkey){ RK_THREADSEARCH, 0, 0, query }, YC_PRIO_VISIBLE);
    if (!r->blob || !*r->blob) return 0;
    cui_box(ui, .width = CUI_FILL, .pad_x = 16, .pad_top = 8, .pad_bottom = 2) { kit_text(ui, TR(threads_in_conversations), .small = true, .tone = KIT_TONE_DIM); }
    int k = 0;
    for (const char *line = r->blob; line && *line && k < 60; k++) {
        const char *nl = strchr(line, '\n');
        size_t n = nl ? (size_t)(nl - line) : strlen(line);
        char row[600];
        yb_snprintf(row, sizeof row, "%.*s", (int)(n < sizeof row - 1 ? n : sizeof row - 1), line);
        line = nl ? nl + 1 : NULL;
        char *t1 = strchr(row, '\t'), *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
        if (!t2) continue;
        *t1 = *t2 = 0;
        int64_t id = strtoll(row, NULL, 10);
        int seq = atoi(t1 + 1);
        ui_thread *t = model_thread(id);
        if (!t) continue;
        cui_push_id_int(ui, k);
        hit_paint hp;
        memset(&hp, 0, sizeof hp);
        yb_snprintf(hp.title, sizeof hp.title, "%s", t->title ? t->title : "");
        yb_snprintf(hp.snip, sizeof hp.snip, "%s", t2 + 1);
        hp.hovered = kit_hovering(ui, "hit");
        bool clicked = kit_painted(ui, "hit", CUI_FILL, CUI_PX(40), paint_hit, &hp, sizeof hp).clicked || test_open_hit == k;
        if (hp.hovered) { cui_set_cursor(ui, CUI_CURSOR_HAND); kit_tooltip(ui, t2 + 1, UI_K_NONE); }
        if (clicked) { test_open_hit = -1; ui_select_thread(id); t->reveal_seq = seq; t->reveal_frames = 4; }
        cui_pop_id(ui);
        content_built++;
    }
    return content_built;
}

#define ACTIVITY_MOST 0.34f    /* of the sidebar's height */
#define ACTIVITY_SHARE 0.42f
#define LIST_LEAST (5 * KIT_TREE_ROW + KIT_TREE_ROW + 5)   /* dragged: the list keeps five rows (and the activity's header) */
static float activity_h;       /* the activity's height last frame */

void ui_thread_list(cui_ctx *ui) {
    time_t now = time(NULL);
    heads_running = 0;
    bool flat = ui_lay()->threads_flat, sp = spaced();
    group_rows = ui_lay()->scope_all ? ui_pref(PREF_THREADS_SHOWN) : THREADS_SHOWN;
    list_space = UI_SPACES_ALL;
    nrows_now = 0;
    list_view = cui_get_rect(ui, cui_make_id(ui, "threads"));
    list_scroll = cui_scroll_get(ui, "threads");
    if (sp) {
        bool name;
        int64_t made = ui_space_open_wanted(&name);   /* one just made: shown */
        if (made) show_space(ui, made);
        list_space = ui_list_space();
    }
    if (ui_lay()->scope_all) anchor_selected(ui);
    else anchor_now = false;
    if (flat) {   /* as many as the list's height (last frame's) fits, less one for "N more"; it grows as that is dragged */
        cui_scroll_info si = cui_scroll_get(ui, "threads");
        int fit = si.view_h > 0 ? (int)(si.view_h / KIT_TREE_ROW) - 1 : THREADS_SHOWN;
        group_rows = fit < 1 ? 1 : fit > FLAT_ROWS_MOST ? FLAT_ROWS_MOST : fit;
        query[0] = 0;   /* (no field to clear it from) */
    }
    if (M.nthreads > 0 && !flat)
        cui_box(ui, .width = CUI_FILL, .pad_x = 10, .pad_bottom = 6) {
            kit_search_field(ui, "thread-search", query, sizeof query, TR(threads_search), false, NULL);
        }
    if (sp) space_row(ui);
    float shown = sp ? (float)((yb_now() - shown_at) / 0.15) : 1;
    if (shown < 1) cui_request_wakeup(ui, 0);
    cui_scroll(ui, .id = "threads", .width = CUI_FILL, .height = CUI_FILL, .gap = 0) {
        if (query[0]) {   /* found: every project's, archived and snoozed too */
            found_built = 0;
            for (int i = 0; i < M.nthreads; i++) {
                ui_thread *t = M.threads[i];
                const ui_project *pr = model_project(t->project);
                if (icontains(t->title, query) || (pr && icontains(pr->name, query))) {
                    const ui_space *in = sp ? ui_space_get(ui_space_of(pr)) : NULL;   /* (every space's: which it is in) */
                    ui_thread_row(ui, t, UI_ROW_FOUND, in ? in->name : NULL, now);
                    found_built++;
                }
            }
            int words = content_hits(ui, now);   /* F3: where the words are in the conversations */
            if (!found_built && !words) cui_box(ui, .width = CUI_FILL, .pad = 12) { kit_text(ui, TR(threads_none_found), .small = true, .tone = KIT_TONE_DIM); }
            continue;
        }
        if (undo.thread && yb_now() - undo.at < UNDO_SECONDS) {   /* the last mark: undo */
            cui_request_wakeup(ui, (float)(UNDO_SECONDS - (yb_now() - undo.at)));
            cui_row(ui, .width = CUI_FILL, .pad_x = 16, .pad_y = 4, .gap = 8, .align = CUI_ALIGN_CENTER) {
                kit_text(ui, undo.label, .small = true, .tone = KIT_TONE_MUTED, .fill = true, .nowrap = true);
                if (kit_link(ui, "undo", TR(threads_undo))) { ui_cmd(CMD_THREAD_MARK, 0, undo.thread, NULL, NULL, undo.what, (int)undo.was); undo.thread = 0; }
            }
        }
        if (!ui_res_epoch()) {   /* the core's first list not here yet (EV_HELLO comes after it): placeholder rows */
            static double since;
            if (!since) since = cui_time(ui);
            cui_box(ui, .width = CUI_FILL, .pad_top = 4) { kit_skeleton(ui, "threads-wait", 4, KIT_TREE_ROW + 4, 16, KIT_AT_ONCE(since)); }
            continue;
        }
        if (!M.nprojects) {
            cui_box(ui, .width = CUI_FILL, .pad = 12) { kit_text(ui, TR(sidebar_no_projects), .small = true, .tone = KIT_TONE_MUTED, .fill = true); }
            continue;
        }
        int nwait = 0;
        for (int i = 0; i < M.nthreads && !sp; i++) nwait += ui_thread_waits(M.threads[i]) && listed(M.threads[i]);   /* (with spaces: the activity has them) */
        if (nwait) {   /* pinned on top, every project's */
            char n[16];
            yb_snprintf(n, sizeof n, "%d", nwait);
            float fold;
            if (kit_group(ui, "waiting", !waiting_closed, &fold, .title = TR(threads_waiting), .count = n, .box = KIT_NO_BOX) == KIT_HIT_ROW)
                waiting_closed = !waiting_closed;
            if (kit_fold_begin(ui, fold, !waiting_closed, (float)nwait * UI_WAIT_ROW)) {
                for (int i = 0; i < M.nthreads; i++) if (ui_thread_waits(M.threads[i]) && listed(M.threads[i])) ui_thread_row(ui, M.threads[i], UI_ROW_WAIT, NULL, now);
                kit_fold_end(ui);
            }
        }
        side_group(ui, "pinned", TR(threads_pinned), &list_closed[1], is_pinned, now);
        const ui_project *cur = ui_list_project();
        if (ui_lay()->scope_all) group_in_front(ui, cur, now);
        if (sp) cui_column(ui, .width = CUI_FILL, .opacity = shown < 1 ? fmaxf(shown, 0.01f) : 0) {
            if (list_space != UI_SPACES_ALL) { projects_of(ui, list_space, now); continue; }
            ui_space_sum *sums = cui_frame_alloc(ui, sizeof *sums * (YC_SPACES_MAX + 1));
            ui_space_sums(sums);
            for (int i = 0; i <= M.nspaces; i++) space_section(ui, i, &sums[i], now);
        }
        for (int pi = 0; pi < M.nprojects && !sp; pi++) {
            if (M.projects[pi].bot) continue;   /* bots' homes: a section of their own over the list */
            if (M.projects[pi].group && ui_lay()->scope_all) continue;   /* (group_in_front) */
            if (ui_lay()->scope_all || !cur || &M.projects[pi] == cur) project_group(ui, &M.projects[pi], now);
        }
        side_group(ui, "snoozed", TR(threads_snoozed), &list_closed[2], is_snoozed, now);
        side_group(ui, "archived", TR(threads_archived), &list_closed[3], is_archived, now);
    }
    if (locate.go) { cui_scroll_to(ui, "threads", locate.to); locate.go = false; }
    if (locate.project && --locate.frames <= 0) locate.project = 0;
    if (sp) {   /* 34% of the sidebar at most, and never over this share of what the list and it have */
        float side = cui_viewport_size(ui).y - KIT_TOP_BAR_END - KIT_STATUS, both = list_view.h + activity_h, most = fminf(side * ACTIVITY_MOST, both * ACTIVITY_SHARE);
        cui_rect was = cui_get_rect(ui, cui_make_id(ui, "activity-part"));
        activity_h = was.h;
        cui_column(ui, .id = "activity-part", .width = CUI_FILL) { ui_activity(ui, &waiting_closed, both > 0 ? most : side * ACTIVITY_MOST, both > 0 ? both - LIST_LEAST : side * ACTIVITY_MOST, now); }
    }
    memcpy(rows_was, rows_now, sizeof rows_now[0] * (size_t)nrows_now);
    nrows_was = nrows_now;
    hot_space = next_space;
    memset(&next_space, 0, sizeof next_space);
    hot = hot_next;
    memset(&hot_next, 0, sizeof hot_next);
    ask_at = ask_next;
    memset(&ask_next, 0, sizeof ask_next);
    hot_head = next_head;   /* a frame with none hovered clears it */
    memset(&next_head, 0, sizeof next_head);
}
bool ui_thread_list_test_listed(const ui_thread *t) { return listed(t); }   /* self test (J19) */
