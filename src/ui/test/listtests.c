/* The self test of where things are in the lists and what stays put in them (tests/run.sh runs it), YCODE_SELFTEST_LISTS, in a data folder tests/seed_lists.py has
 * filled; the layout from YCODE_LISTS_LAYOUT (A, B, C). A conversation a project group sent into a member is in the group's list, with the project it works in, once, and
 * its files and Git are that project's; the member's list has its own ones; one whose sender is gone is where it works; one that is over is in no list and is found. The
 * group's name goes to its main conversation with the list beside it. A row of the list of work under the pointer keeps its words where they were; the edge between it
 * and the conversation is dragged, and so are a bot's panel and a file's preview; =again, after a start: they are as wide as they were. "+" and a new file leave the
 * sidebar and the panel open. With YCODE_RECORD: a tab dragged past others, a space of the Dock folded and unfolded, frame by frame. */
#include "ui/ui_internal.h"
#include "ui/test/selftest.h"
#include "ui/views/threadlist_internal.h"
#include "ui/views/dock_internal.h"
#include "proto/link.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct {
    int64_t group, web, api, docs, bot;
    int64_t sent, sent_api, chat, over, orphan, own, next;   /* conversations; next: an item not begun */
    int at, sub, at_plus;
    bool over_it;   /* the list covers its conversation: no edge between them */
    double since;
    float w0, x0;
    cui_rect rest;
    int listed, where, member, orphaned, ended, main_one, stays, lead_wide, bot_wide, preview_wide, plus, file, folds;
} T;

static int64_t named(const char *en, const char *zh) {
    for (int i = 0; i < M.nprojects; i++) if (M.projects[i].name && (!strcmp(M.projects[i].name, en) || !strcmp(M.projects[i].name, zh))) return M.projects[i].id;
    return 0;
}
static int64_t titled(const char *a, const char *b) {
    for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->title && (!strncmp(M.threads[i]->title, a, strlen(a)) || !strncmp(M.threads[i]->title, b, strlen(b)))) return M.threads[i]->id;
    return 0;
}

static cui_rect row_of(int64_t thread) { return ui_thread_list_test_row(thread, UI_ROW_LIST); }
static bool listed(int64_t thread) { return row_of(thread).h > 0; }

static bool drag_x(cui_ctx *ui, float x, float y, float by) {   /* there, down, ten steps, up: a frame each; true: done */
    if (T.sub == 0) cui_input_mouse_move(ui, x, y);
    else if (T.sub == 2) cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
    else if (T.sub > 2 && T.sub <= 12) cui_input_mouse_move(ui, x + by * (float)(T.sub - 2) / 10, y);
    else if (T.sub == 14) cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
    return ++T.sub > 16;
}
static bool click(cui_ctx *ui, float x, float y) {
    if (T.sub == 0) cui_input_mouse_move(ui, x, y);
    else if (T.sub == 2) cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
    else if (T.sub == 4) cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
    return ++T.sub > 6;
}
static void away(cui_ctx *ui) { cui_input_mouse_move(ui, cui_viewport_size(ui).x / 2, 3); }

typedef struct { const char *shot; void (*go)(cui_ctx *ui); bool (*done)(cui_ctx *ui); } step;

static void files_view(int view) { M.sidebar_shown = true; if (ui_lay()->thread_page) ui_panel_show_view(view); else M.sidebar_view = view; }

/* the group's list: what it sent is in it */
static void s_group(cui_ctx *ui) {
    away(ui);
    M.sidebar_shown = M.threads_open = true;
    for (int i = 0; i < M.nprojects; i++) M.projects[i].collapsed = M.projects[i].id != T.group && M.projects[i].id != T.web;
    ui_select_thread(T.sent);
}
static bool i_group(cui_ctx *ui) {
    (void)ui;
    if (yb_now() - T.since < 0.8) return false;
    T.listed = listed(T.sent) && listed(T.sent_api) && listed(T.chat);
#ifndef LISTS_OLD
    const ui_thread *over = model_thread(T.over), *orphan = model_thread(T.orphan);
    T.ended = over && !over->home && !listed(T.over);
    T.orphaned = orphan && orphan->home == T.web;
#endif
    if (ui_lay()->scope_all) T.member = listed(T.own);   /* (the tree has the member's list too, and each conversation one row) */
    const ui_thread *t = model_thread(T.sent);
    T.where = t && t->project == T.web && model_current_project() && model_current_project()->id == T.web;
    return true;
}
static void s_member(cui_ctx *ui) { (void)ui; ui_select_thread(T.own); }
static bool i_member(cui_ctx *ui) {
    (void)ui;
    if (yb_now() - T.since < 0.8) return false;
    if (!ui_lay()->scope_all) T.member = listed(T.own) && !listed(T.sent);
    return true;
}

/* the group's name: to its main conversation, the list beside it */
static void s_main(cui_ctx *ui) { (void)ui; }
static bool i_main(cui_ctx *ui) {
    const cui_rect r = row_of(-T.group);
    if (r.h > 0) { if (T.sub <= 6 && !click(ui, r.x + r.w / 2, r.y + r.h / 2)) return false; }
    else if (!T.sub++) ui_open_project(T.group);
    const ui_lead *l = ui_lead_of(T.group);
    T.main_one = l && M.selected == l->keeper && (ui_lead_test_drew() == 'p' || ui_lead_test_drew() == 'c');   /* beside it, or over it where there is no room for both */
    T.over_it = ui_lead_test_drew() == 'c';
    return T.main_one && yb_now() - T.since > 0.8;
}

static void s_over(cui_ctx *ui) { away(ui); ui_lead_test_list(NULL, 1, 1, 0); }
static bool i_over(cui_ctx *ui) { (void)ui; T.rest = ui_lead_test_row(T.next); return T.rest.h > 0 && yb_now() - T.since > 0.8; }
static void s_hover(cui_ctx *ui) { cui_input_mouse_move(ui, T.rest.x + 60, T.rest.y + T.rest.h / 2); }
static bool i_hover(cui_ctx *ui) {
    (void)ui;
    const cui_rect r = ui_lead_test_row(T.next);
    T.stays = r.x == T.rest.x && r.w == T.rest.w && r.y == T.rest.y;
    return yb_now() - T.since > 0.5;
}

/* the edge between the conversation and the list */
static void s_edge(cui_ctx *ui) { away(ui); T.w0 = T.rest.w; }
static bool i_edge(cui_ctx *ui) {
    if (!T.over_it && T.sub <= 16 && !drag_x(ui, T.rest.x - 3, T.rest.y + 60, -90)) return false;
    T.lead_wide = T.over_it || fabsf(ui_lead_test_row(T.next).w - T.w0 - 90) < 3;
    return yb_now() - T.since > 0.8;
}

/* a member's files and Git under the group: folders in folders */
static void s_files(cui_ctx *ui) {
    away(ui);
    files_view(VIEW_FILES);
}
static bool i_files(cui_ctx *ui) {
    (void)ui;
    if (yb_now() - T.since < 0.7) return false;
    if (!T.sub++) {
        static const char *const FOLDERS[] = { "src", "src/ui", "src/ui/panel" };
        for (int i = 0; i < 3; i++) ui_files_test_toggle(model_view_root(), FOLDERS[i]);
        T.since = yb_now();
        return false;
    }
    return yb_now() - T.since > 1.2;
}
static void s_git(cui_ctx *ui) { (void)ui; files_view(VIEW_GIT); }
static bool i_git(cui_ctx *ui) { (void)ui; return yb_now() - T.since > 1.6; }

/* a file with its preview beside it: the edge between them */
static void s_preview(cui_ctx *ui) { (void)ui; ui_select_thread(T.own); }
static bool to_file(const char *path) {   /* once its conversation is the one in front (its folder's tabs are there the frame after) */
    const ui_thread *t = model_thread(T.own);
    if (T.sub || yb_now() - T.since < 0.4) return T.sub > 0;
    T.sub = 1;
    ui_tab_open_file(t ? t->root : 0, path, false);
    return true;
}
static cui_rect tab_pane(void) { return ui_pane_rect(M.ntabs && M.active_tab >= 0 ? M.tabs[M.active_tab].pane : 0); }
static bool i_preview(cui_ctx *ui) {
    (void)ui;
    if (!to_file("README.md")) return false;
    ui_tab *tab = ui_tab_active();
    if (tab && tab->kind == TAB_FILE) tab->mode = FILE_MODE_SPLIT;
    return tab_pane().w > 0 && yb_now() - T.since > 1.8;
}
static void s_preview_drag(cui_ctx *ui) { (void)ui; T.rest = tab_pane(); }
static bool i_preview_drag(cui_ctx *ui) {
    if (T.sub <= 16 && !drag_x(ui, T.rest.x + T.rest.w / 2 + 2, T.rest.y + T.rest.h / 2, -T.rest.w / 6)) return false;
#ifndef LISTS_OLD
    T.preview_wide = M.preview_share > 0.55f;
#endif
    return yb_now() - T.since > 0.9;
}

/* a bot's page */
static void s_bot(cui_ctx *ui) { (void)ui; if (T.bot) ui_bot_page_show(T.bot, BOT_VIEW_HOME); }
static bool i_bot(cui_ctx *ui) { (void)ui; return yb_now() - T.since > 1.2; }
static void s_bot_drag(cui_ctx *ui) { (void)ui; }
static bool i_bot_drag(cui_ctx *ui) {
    const float right = cui_viewport_size(ui).x - KIT_MARGIN;
    if (!T.over_it && T.sub <= 16 && !drag_x(ui, right - 343, 400, -80)) return false;
#ifndef LISTS_OLD
    T.bot_wide = T.over_it || M.bot_width > 400;
#endif
    return yb_now() - T.since > 0.9;
}

/* "+" and a new file: what is open stays open */
static bool side_open, panel_open;
static void s_plus(cui_ctx *ui) {
    away(ui);
    ui_select_thread(T.own);
    M.sidebar_shown = true;
    if (!ui_lay()->thread_page) M.sidebar_view = VIEW_FILES;
    else M.panel_open = true;
}
static bool i_plus(cui_ctx *ui) {
    if (!to_file("src/main.c") || yb_now() - T.since < 1.2) return false;
    if (T.sub == 1) { side_open = M.sidebar_shown; panel_open = M.panel_open; }
    if (T.sub == 1) T.at_plus = 0;
    T.sub = 2;
    if (ui_lay()->thread_page && T.at_plus <= 6) {
        const cui_rect r = ui_threadpage_test_plus();
        T.sub = T.at_plus;
        if (r.w > 0) click(ui, r.x + r.w / 2, r.y + r.h / 2);
        T.at_plus = T.sub;
        T.sub = 2;
        return false;
    }
    bool launcher = false;
    ui_threadpage_test_drew(&launcher);
    T.plus = M.sidebar_shown == side_open && (!ui_lay()->thread_page || (M.panel_open == panel_open && launcher));
    return yb_now() - T.since > 2.2;
}
static void s_file(cui_ctx *ui) { (void)ui; const ui_thread *t = model_thread(T.own); ui_tab_open_file(t ? t->root : 0, "docs/notes.md", false); }
static bool i_file(cui_ctx *ui) {
    (void)ui;
    T.file = M.sidebar_shown == side_open && M.panel_open == panel_open;
    return yb_now() - T.since > 0.8;
}

static const step LOOKS[] = {
    { "lists-group", s_group, i_group }, { "lists-member", s_member, i_member }, { "lists-main", s_main, i_main }, { "lists-over", s_over, i_over }, { "lists-hover", s_hover, i_hover },
    { "lists-edge", s_edge, i_edge }, { "lists-files", s_files, i_files }, { "lists-git", s_git, i_git }, { "lists-preview", s_preview, i_preview }, { "lists-preview-edge", s_preview_drag, i_preview_drag },
    { "lists-bot", s_bot, i_bot }, { "lists-bot-edge", s_bot_drag, i_bot_drag }, { "lists-plus", s_plus, i_plus }, { "lists-file", s_file, i_file },
};

/* ---- frame by frame (YCODE_RECORD): the clock goes a frame at a time ---- */

static int frames = -40;   /* (until the window has settled) */
static bool film_tabs(cui_ctx *ui) {   /* the first of five dragged slowly past the next three, and back over one */
    static const char *const FILES[] = { "README.md", "src/main.c", "src/ui/list.c", "docs/notes.md", "tests/unit.c" };
    static float x, y, to;
    const ui_thread *t = model_thread(T.own);
    if (frames == 0) ui_select_thread(T.own);
    if (frames == 30) {   /* (its folder's tabs are there) */
        for (int i = M.ntabs - 1; i >= 0; i--) if (M.tabs[i].kind == TAB_FILE) ui_tab_close(i);
        for (int i = 0; i < 5; i++) ui_tab_open_file(t ? t->root : 0, FILES[i], false);
    }
    if (++frames < 60) return false;
    if (frames == 60) {
        int first = -1, last = -1;
        for (int i = 0; i < M.ntabs; i++) if (M.tabs[i].kind == TAB_FILE) { if (first < 0) first = i; last = i; }
        cui_rect a = ui_tabs_rect(first), b = ui_tabs_rect(last - 1);
        x = a.x + a.w / 2; y = a.y + a.h / 2; to = b.x + b.w * 0.6f;
        cui_input_mouse_move(ui, x, y);
        ui_record_set(true);
        return false;
    }
    if (frames == 62) cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
    if (frames > 64 && frames <= 124) cui_input_mouse_move(ui, x + (to - x) * (float)(frames - 64) / 60, y);
    if (frames > 134 && frames <= 154) cui_input_mouse_move(ui, to - (to - x) * 0.4f * (float)(frames - 134) / 20, y);
    if (frames == 164) cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
    if (frames < 184) return false;
    ui_record_set(false);
    return true;
}
static bool film_dock(cui_ctx *ui) {   /* the space's name pressed, and again */
    int64_t space = M.nspaces ? M.spaces[0].id : 0;
    if (frames == 0) { ui_pref_set(PREF_DOCK_IDE, 2); ui_pref_set(PREF_DOCK_SPACES, 1); ui_dock_fold(space, false); }
    if (frames == 20) ui_dock_key_open(ui);
    if (++frames < 80) return false;
    if (frames == 80) ui_record_set(true);
    if (frames == 86) ui_dock_fold(space, true);
    if (frames == 110) ui_dock_fold(space, false);
    if (frames < 134) return false;
    ui_record_set(false);
    T.folds = 1;
    return true;
}

static bool know(void) {   /* the seeded ones, by their names */
    T.group = named("Shop", "\xe5\x95\x86\xe5\x9f\x8e");
    T.web = named("web", "\xe5\x95\x86\xe5\x9f\x8e\xe5\x89\x8d\xe7\xab\xaf");
    T.api = named("api", "\xe5\x95\x86\xe5\x9f\x8e\xe5\x90\x8e\xe7\xab\xaf");
    T.docs = named("docs", "docs");
    T.sent = titled("The cart keeps", "\xe5\x88\xb7\xe6\x96\xb0");
    T.sent_api = titled("Paging of", "\xe8\xae\xa2\xe5\x8d\x95\xe5\x88\x86\xe9\xa1\xb5");
    T.chat = titled("How are the two", "\xe6\x97\xa5\xe5\xbf\x97\xe9\x87\x8c");
    T.over = titled("Sorting by price", "\xe5\xa5\x97\xe8\xa3\x85");
    T.orphan = titled("Look at the old", "\xe5\x86\x8d\xe7\x9c\x8b\xe7\x9c\x8b");
    T.own = titled("Dark colours", "\xe8\x8f\x9c\xe5\x8d\x95\xe7\x9a\x84");
    const ui_lead_list *l = T.group ? ui_lead_list_use(T.group, NULL) : NULL;
    for (int i = 0; l && i < l->n && !T.next; i++) if (l->works[i].state == YC_WORK_QUEUED) T.next = l->works[i].id;
    if (M.nbots) T.bot = M.bots[0].id;
    return T.group && T.web && T.api && T.sent && T.own && T.next && T.bot;
}

bool selftest_lists(cui_ctx *ui) {
    const char *how = getenv("YCODE_SELFTEST_LISTS");
    static bool begun, asked;
    if (!how) return false;
    if (!begun) {
        if (!asked) {
            const char *lay = getenv("YCODE_LISTS_LAYOUT");
            ui_pref_set(PREF_LAYOUT, lay && *lay == 'A' ? LAYOUT_IDE : lay && *lay == 'B' ? LAYOUT_BENCH : LAYOUT_THREAD);
            ui_pref_set(PREF_THEME, getenv("YCODE_LISTS_DARK") ? 1 : 0);
            if (!M.nbots && strcmp(how, "again")) ui_cmd(CMD_BOT_CREATE, 0, 0, "Bo", "mock", 0, 0);
            asked = true;
            T.since = yb_now();
        }
        if (STILL_WAITING(!know(), T.since, 20)) return true;
        begun = true;
        T.at = 0; T.sub = 0; T.since = 0;
    }
    if (!strcmp(how, "tabs") || !strcmp(how, "dock")) {
        if (!(*how == 't' ? film_tabs(ui) : film_dock(ui))) { cui_request_wakeup(ui, 0); return true; }
        fprintf(stderr, "selftest: lists filmed %s\n", how);
        selftest_done("YCODE_SELFTEST_LISTS");
        return true;
    }
    if (!strcmp(how, "again")) {   /* started again: as wide as they were dragged */
#ifndef LISTS_OLD
        fprintf(stderr, "selftest: lists again lead=%d bot=%d preview=%d\n", M.lead_width > 400, M.bot_width > 400, M.preview_share > 0.55f);
#endif
        selftest_done("YCODE_SELFTEST_LISTS");
        return true;
    }
    const int n = (int)(sizeof LOOKS / sizeof *LOOKS);
    if (T.at < n) {
        const step *s = &LOOKS[T.at];
        if (T.since <= 0) { T.since = yb_now(); T.sub = 0; s->go(ui); return true; }
        cui_request_wakeup(ui, 0.02f);
        if (STILL_WAITING(!s->done(ui), T.since, 8)) return true;
        if (s->shot) selftest_shot(s->shot);
        T.since = 0;
        T.at++;
        return true;
    }
    fprintf(stderr, "selftest: lists listed=%d where=%d member=%d orphan=%d over=%d main=%d stays=%d lead=%d preview=%d bot=%d plus=%d file=%d\n", T.listed, T.where, T.member, T.orphaned, T.ended, T.main_one, T.stays,
            T.lead_wide, T.preview_wide, T.bot_wide, T.plus, T.file);
    selftest_done("YCODE_SELFTEST_LISTS");
    return true;
}
