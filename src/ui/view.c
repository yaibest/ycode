/* The window, laid out like T3 Code: projects and threads on the left, the
 * conversation in the middle with the composer and terminal under it, and the
 * changes panel on the right. See ui_internal.h for the parts. */
#include "ui/view.h"
#include "os/wake.h"
#include "os/notify.h"
#include "ui/term/term.h"
#include "ui/ui_internal.h"
#include "ui/servers.h"
#include "ui/desk/desk.h"
#include <string.h>
#include "proto/link.h"
#include <stdlib.h>
#include <stdio.h>
#include <math.h>

static void shortcuts(cui_ctx *ui) {
    int64_t troot = ui_term_root();
    ui_thread *t = model_thread(M.selected);
    /* the bindings in force (keys.c: the person's, else the defaults; F4) */
    if (troot && ui_key(ui, UI_K_TERMINAL)) ui_toggle_terminal(troot);   /* also from inside the terminal */
    if (ui_key(ui, UI_K_DESK)) ui_desk_toggle();   /* plan 19: the remote desktop's page and back */
    if (ui_key(ui, UI_K_COMMANDS)) ui_palette_open(ui);   /* the command palette */
    else if (ui_key(ui, UI_K_GO_TO_FILE)) ui_picker_open(ui);   /* also from the editor */
    if (ui_key(ui, UI_K_SETTINGS)) ui_settings_open(-1);
    /* the interface's size, from the editor and the terminal too; ⇧⌘= (⌘+) as ⌘= while that is the binding */
    if (ui_key(ui, UI_K_ZOOM_IN) || (!ui_key_is_own(UI_K_ZOOM_IN) && cui_shortcut(ui, CUI_MOD_PRIMARY | CUI_MOD_SHIFT, CUI_KEY_EQUAL))) ui_zoom_step(1);
    else if (ui_key(ui, UI_K_ZOOM_OUT)) ui_zoom_step(-1);
    else if (ui_key(ui, UI_K_ZOOM_RESET)) ui_zoom_step(0);
    if (ui_key(ui, UI_K_FIND_IN_FILES)) { M.sidebar_view = VIEW_SEARCH; M.sidebar_shown = true; ui_search_focus(); }
    if (ui_key(ui, UI_K_FORWARD)) ui_nav_forward();   /* back and forward (session.c), from the editor too */
    else if (ui_key(ui, UI_K_BACK)) ui_nav_back();
    if (!kit_editor_focused() && ui_key(ui, UI_K_LAST_PROJECT)) ui_project_go_back();   /* (from the message box too) */
    if (cui_wants_keyboard(ui)) return;
    static const int views[3] = { UI_K_VIEW_FILES, UI_K_VIEW_SEARCH, UI_K_VIEW_GIT };
    for (int i = 0; i < 3; i++)
        if (ui_key(ui, views[i])) { if (ui_lay()->views_in_panel) ui_panel_show_view(i); else ui_set_view(ui, i); }
    if (ui_dock_mode(ui) != UI_DOCK_NONE) {   /* batch 14: the project Dock's keys, where there is a Dock */
        if (ui_key(ui, UI_K_DOCK)) ui_dock_key_open(ui);
        if (ui_key(ui, UI_K_NEXT_WAITING)) ui_dock_next_waiting();
        for (int k = 0; k < 9; k++) if (ui_key(ui, UI_K_PROJECT_1 + k)) ui_dock_project(k + 1);
    }
    if (ui_key(ui, UI_K_THREADS)) { if (ui_lay()->threads_key_sidebar) M.sidebar_shown = !M.sidebar_shown; else ui_toggle_threads(); }
    if (ui_key(ui, UI_K_NEW_THREAD)) {
        int64_t p = t ? t->project : (M.nprojects ? M.projects[0].id : 0);
        if (p) ui_new_thread(p, false);
    }
    if (t && ui_key(ui, UI_K_CHANGES)) ui_toggle_changes(t);
    if (ui_key(ui, UI_K_CLOSE_TAB) && M.active_tab >= 0) ui_tab_close(M.active_tab);
    if (ui_key(ui, UI_K_SPLIT)) ui_split_active();
    if (t && ui_key(ui, UI_K_FILES_BESIDE)) { if (M.diff_open && M.panel == PANEL_FILES) M.diff_open = false; else ui_show_files(t->root); }
}

/* Plan 30: what comes of its turn the list of work says, when it is the person's to know: one that does an item of it, one its main conversation
 * sent out, and that one itself for what the list woke it (a turn of the person's own is not seen until they look at it). An error of it is told */
static bool list_says(const ui_thread *t) {
    return t->listed || ui_lead_kept_by(t->driven) || (!t->unseen && t->status != TH_ERROR && ui_lead_kept_by(t->id));
}

/* Badge = approvals waiting anywhere; bounce when one appears or a turn ends
 * while the window is in the background. */
static void attention(cui_ctx *ui) {
    static int last_pending = -1, last_busy = 0;
    int pending = 0, busy = 0;
    for (int i = 0; i < M.nthreads; i++) {
        ui_thread *t = M.threads[i];
        busy += ui_thread_busy(t) && !list_says(t);
        pending += t->pending;   /* the core's count: a thread's items may not be here */
    }
    pending += ui_leads_waiting();   /* plan 30: and what of the lists of work waits */
    bool away = !cui_window_focused(ui);
    if (pending != last_pending || busy < last_busy)
        yb_attention(pending, away && (pending > last_pending || busy < last_busy));
    last_pending = pending;
    last_busy = busy;
}

/* System notifications (os/notify.h; PREF_NOTIFY): a turn done, a turn failed, a request waiting, for a thread the
 * person is not looking at (the window in the background, or another thread shown). A request alone in its
 * thread, with an allow and a reject, gets those as the notification's buttons; answered there, it is answered
 * here as the card would. Ids: "ask-<thread>-<seq>", "end-<thread>"; a remote environment's with "@<environment>" after it: the
 * numbers are other conversations' elsewhere, so one that is of another environment than the window is in does nothing, and
 * those shown go as the window is switched (ui_notify_leave).
 * A project's list of work (plan 30, docs/design/lead/lead.md LD8) has one, "lead-<project>", the last thing it had to say: that
 * something of it waits for the person, or that nothing of it goes on without them any more. What it has done one after another is
 * no news: the ends of its conversations' turns are not told, nor those of the main one that its reports began. */
static void (*notify_sink)(const char *id, const char *title, const char *body, bool ask);   /* self test: posts go here */
static struct { char id[128]; int action; } test_answer;

void ui_notify_test(void (*sink)(const char *id, const char *title, const char *body, bool ask)) { notify_sink = sink; }
static int looking_test = -1;   /* self test: 1 the window counts as in front for "seen" (CMD_THREAD_SEEN), 0 as not; -1 as it is */
void ui_seen_test(int looking) { looking_test = looking; }
void ui_notify_test_answer(const char *id, int action) { yb_snprintf(test_answer.id, sizeof test_answer.id, "%s", id); test_answer.action = action; }

#define NOTE_ID 96     /* an id of ours (64) and its environment's (M.env) */
#define NOTES_KEPT 64   /* past it the first one is forgotten: it stays in the system's list as the window is switched, and does nothing there */
static char noted[NOTES_KEPT][NOTE_ID];   /* posted and not taken back, the last one last (what the system did with it is not known) */
static int nnoted;

static const char *of_env(const char *id, char out[NOTE_ID]) {
    yb_snprintf(out, NOTE_ID, "%s%s%s", id, M.env[0] ? "@" : "", M.env);
    return out;
}

static void forget(const char *full) {
    for (int i = 0; i < nnoted; i++) {
        if (strcmp(noted[i], full)) continue;
        memmove(noted[i], noted[i + 1], sizeof noted[0] * (size_t)(--nnoted - i));
        return;
    }
}

static void post(const char *id, const char *title, const char *body, bool ask) {
    if (M.core.remote && !M.core.notify_here) return;   /* batch 9: another remote client of that core posts them (EV_NOTIFIER) */
    char full[NOTE_ID];
    of_env(id, full);
    forget(full);   /* (the same again: in place of the one before) */
    if (nnoted == NOTES_KEPT) forget(noted[0]);
    memcpy(noted[nnoted++], full, sizeof full);
    if (notify_sink) notify_sink(full, title, body, ask);
    else yb_notify_post(full, title, body, ask);
}

static void take_back(const char *id) {
    char full[NOTE_ID];
    forget(of_env(id, full));
    if (!notify_sink) yb_notify_remove(full);
}

void ui_notify_leave(void) {
    for (int i = 0; i < nnoted && !notify_sink; i++) yb_notify_remove(noted[i]);
    nnoted = 0;
}
int ui_notify_test_shown(void) { return nnoted; }

/* a program in a terminal asked for one (OSC 9 / 777; term.c, which checks nobody looks at it): opened, the terminal shown */
bool ui_notify_away_test(void) { return notify_sink != NULL; }   /* self test: as if looking elsewhere (as below) */

void ui_notify_terminal(int64_t root, int slot, const char *title, const char *body) {
    char id[64];
    yb_snprintf(id, sizeof id, "term-%lld-%d", (long long)root, slot);
    post(id, title, body, false);
}

static void notify_answer(const char *full, int action) {
    long long th = 0, bot = 0;
    int seq = 0;
    char id[NOTE_ID];
    forget(full);   /* (the system took it away as it was clicked) */
    const char *at = strchr(full, '@');
    if (strcmp(at ? at + 1 : "", M.env)) return;   /* another environment's */
    yb_snprintf(id, sizeof id, "%.*s", at ? (int)(at - full) : (int)strlen(full), full);
    if (sscanf(id, "ask-%lld-%d", &th, &seq) == 2) {
        ui_thread *t = model_thread(th);
        if (!t) return;
        if (action == YB_NOTIFY_OPEN || t->ask_seq != seq) { ui_go_to_thread(t->id); return; }   /* opened, or answered meanwhile: its project, it */
        ui_ask_option o[UI_ASK_OPTIONS];
        int n = ui_ask_options(t, o, UI_ASK_OPTIONS);
        for (int k = 0; k < n; k++)
            if (o[k].role == (action == YB_NOTIFY_ALLOW ? UI_ASK_ALLOW : UI_ASK_REJECT)) { ui_ask_answer(t, o[k].id); return; }
    } else if (sscanf(id, "end-%lld", &th) == 1 && model_thread(th)) ui_go_to_thread(th);   /* 12-10: its project switched to */
    else if (sscanf(id, "lead-%lld", &th) == 1 && model_project(th)) {
        const ui_lead *l = ui_lead_of(th);
        if (l && l->keeper) ui_go_to_thread(l->keeper);   /* (its project first) */
        if (!ui_lead_go_waiting(th)) ui_lead_open(th);
        M.front = true;
    }
    else if (sscanf(id, "bot-%lld-%lld", &bot, &th) == 2) { if (th && model_thread(th)) ui_go_to_thread(th); else if (model_bot(bot)) ui_bot_page_open(bot); }
    else if (sscanf(id, "term-%lld-%d", &th, &seq) == 2) { ui_go_to_root(th); ui_term_show(true); term_focus(th, seq); }   /* its folder's project first */
}

/* what a list of work has to say while the person looks elsewhere: the one that came to wait for them last; else that it rests */
static void lead_notes(bool away, const ui_thread *shown, bool on_wait, bool on_done) {
    ui_lead *l;
    for (int i = 0; (l = ui_lead_at(i)) != NULL; i++) {
        const bool first = !l->told.any, looking = !away && ui_lead_page_of(shown) == l->project;
        const bool waits = l->since > l->told.since || (l->since && l->since == l->told.since && l->call != l->told.call), rests = l->rests && !l->told.rests;
        const int n = ui_lead_waiting(l);
        char id[64], title[300], body[600];
        yb_snprintf(id, sizeof id, "lead-%lld", (long long)l->project);
        const ui_project *p = model_project(l->project);
        const char *name = p && p->name ? p->name : "";
        if (!first && waits && !looking && on_wait && ui_lead_calls(l, body, sizeof body)) {
            TRF(title, sizeof title, notify_ask, TS("title", name));
            if (n > 1) {
                char more[80];
                TRF(more, sizeof more, lead_note_more, TN("n", n));
                yb_snprintf(body + strlen(body), sizeof body - strlen(body), "\n%s", more);
            }
            post(id, title, body, false);
            l->told.posted = true;
        } else if (!first && !waits && rests && away && on_done && !n) {   /* (the window in front: its row says it) */
            TRF(title, sizeof title, lead_note_rests, TS("project", name));
            if (l->left) TRF(body, sizeof body, lead_note_left, TN("n", l->left));
            else yb_snprintf(body, sizeof body, "%s", TR(lead_note_over));
            post(id, title, body, false);
            l->told.posted = true;
        } else if (l->told.posted && ((looking && !waits) || (!n && !l->rests))) {   /* looked at; or answered, and it goes on */
            l->told.posted = false;
            take_back(id);
        }
        l->told.any = true;
        l->told.rests = l->rests;
        if (l->since) { l->told.since = l->since; l->told.call = l->call; }
    }
}

static void notifications(cui_ctx *ui) {
    static bool inited;
    if (!inited) { inited = true; if (!ui_off_screen()) yb_notify_init(TR(notify_allow), TR(notify_reject)); }
    char aid[128];
    int action;
    while (yb_notify_take(aid, sizeof aid, &action)) notify_answer(aid, action);
    if (test_answer.id[0]) { notify_answer(test_answer.id, test_answer.action); test_answer.id[0] = 0; }
    /* F11: three switches: a turn finished, one failed, a request waiting */
    bool on_done = ui_pref(PREF_NOTIFY), on_failed = ui_pref(PREF_NOTIFY_FAILED), on_wait = ui_pref(PREF_NOTIFY_WAITING);
    bool away = !cui_window_focused(ui) || notify_sink;   /* self test: as if looking elsewhere */
    ui_thread *shown = ui_shown_thread();
    /* batch 21: a bot's word for its owner: a system notification when they look elsewhere, else a toast (not on the thread
     * that shows it) */
    for (int i = 0; i < M.nbot_notes; i++) {
        char id[64], title[300], body[600];
        yb_snprintf(id, sizeof id, "bot-%lld-%lld", (long long)M.bot_notes[i].bot, (long long)M.bot_notes[i].thread);
        yb_snprintf(title, sizeof title, "%s", yc_tr_core_rot(M.bot_notes[i].title));
        yb_snprintf(body, sizeof body, "%s", yc_tr_core_rot(M.bot_notes[i].body));
        if (away) { if (M.bot_notes[i].asks ? on_wait : on_failed) post(id, title, body, false); }
        else if (!shown || shown->id != M.bot_notes[i].thread) { yb_replace(&M.toast_text, title); M.toast_tone = M.bot_notes[i].tone; }
    }
    M.nbot_notes = 0;
    lead_notes(away, shown, on_wait, on_done);
    /* batch 14 D1: a turn's end looked at (the window in front, on its thread): no longer "done, not seen" in its project's
     * summary (the core keeps it: another window, and the next start, know it too) */
    static int64_t seen_on;   /* the thread looked at: come to again, its end is said seen again (it may have been marked unread since;
                               * marked while it is shown, it stays so until the person leaves it and comes back) */
    bool looked = looking_test >= 0 ? looking_test == 1 : !away;
    if (!shown || shown->id != seen_on) {
        seen_on = shown && looked ? shown->id : 0;
        if (seen_on) shown->seen_sent = 0;
    }
    if (shown && !shown->is_draft && looked && !ui_thread_busy(shown) && shown->turn_count > shown->seen_sent) {
        shown->seen_sent = shown->turn_count;
        ui_cmd(CMD_THREAD_SEEN, 0, shown->id, NULL, NULL, shown->turn_count, 0);
    }
    /* changes are accepted by default: a turn waiting for review is accepted once its thread is looked at (the window in front,
     * on it; the review may come after the turn's end, from the checkpoint job, so it is checked apart from "seen") */
    if (shown && !shown->is_draft && (looking_test >= 0 ? looking_test == 1 : !away) && shown->review.turn &&
        shown->review.turn != shown->reviewed_sent) {
        shown->reviewed_sent = shown->review.turn;
        ui_cmd(CMD_REVIEWED, 0, shown->id, NULL, NULL, shown->review.turn, 0);
    }
    for (int i = 0; i < M.nthreads; i++) {
        ui_thread *t = M.threads[i];
        if (!t->note_seen) {   /* first seen: what it is doing now is not news (B4: kept on the thread, no table) */
            t->note_seen = true;
            t->note_status = t->status;
            t->note_ask = t->ask_seq;
            continue;
        }
        bool looking = !away && t == shown;
        char id[64], title[256];
        const char *name = t->title ? t->title : TR(common_thread);
        if (t->ask_seq && t->ask_seq != t->note_ask && on_wait && !looking) {   /* a request waiting */
            ui_ask_option o[UI_ASK_OPTIONS];
            int n = ui_ask_options(t, o, UI_ASK_OPTIONS), allow = 0, reject = 0;
            for (int j = 0; j < n; j++) { allow += o[j].role == UI_ASK_ALLOW; reject += o[j].role == UI_ASK_REJECT; }
            char body[512], what[300];
            char *detail = ui_ask_words(t);
            ui_ask_title(t, what, sizeof what);
            yb_snprintf(body, sizeof body, "%s%s%s", what, detail ? "\n" : "", detail ? detail : "");
            free(detail);
            yb_snprintf(id, sizeof id, "ask-%lld-%d", (long long)t->id, t->ask_seq);
            TRF(title, sizeof title, notify_ask, TS("title", name));
            post(id, title, body, t->pending == 1 && allow && reject && ui_ask_whole(t));   /* the buttons only when it is the one request */
        }
        if (t->note_ask && t->note_ask != t->ask_seq) {   /* answered (here or there): its notification goes */
            yb_snprintf(id, sizeof id, "ask-%lld-%d", (long long)t->id, t->note_ask);
            take_back(id);
        }
        bool was = t->note_status == TH_RUNNING || t->note_status == TH_STARTING, now = t->status == TH_RUNNING || t->status == TH_STARTING;
        if (was && !now && !looking && !list_says(t) && ((t->status == TH_IDLE && on_done) || (t->status == TH_ERROR && on_failed))) {   /* a turn's end */
            const ui_project *p = model_project(t->project);
            yb_snprintf(id, sizeof id, "end-%lld", (long long)t->id);
            if (t->status == TH_ERROR) TRF(title, sizeof title, notify_failed, TS("title", name));
            else TRF(title, sizeof title, notify_done, TS("title", name));
            post(id, title, p && p->name ? p->name : "", false);
        }
        t->note_status = t->status;
        t->note_ask = t->ask_seq;
    }
}

static void toasts(cui_ctx *ui) {
    if (!M.toast_text) return;
    kit_toast(ui, yc_tr_core_rot(M.toast_text), M.toast_tone);   /* the core's ids in this language */

    free(M.toast_text);
    M.toast_text = NULL;
}

/* The main card under its top bar: the conversation, and beside it the
 * changes or a file (until they become tabs of their own). */
static void main_content(cui_ctx *ui);

/* ⌘\: the active tab moves into a new pane on the right of its own (when its pane has others) */
void ui_split_active(void) {
    int a = M.active_tab;
    if (a < 0) return;
    int others = 0;
    for (int i = 0; i < M.ntabs; i++) others += i != a && M.tabs[i].pane == M.tabs[a].pane;
    if (!others) return;
    int leaf = ui_pane_split(M.tabs[a].pane, 0, a);
    if (leaf >= 0) ui_tab_activate(a);
}

/* one pane: its own row of tabs unless they are in the top bar, then its tab; the focused
 * pane's as it always was, the others' as they were last drawn */
static void pane_leaf(cui_ctx *ui, int leaf) {
    bool focused = leaf == ui_pane_focused() || ui_panes_count() == 1;
    if (!ui_pane_in_top_row(leaf)) {
        kit_separator(ui);
        char rid[24];
        yb_snprintf(rid, sizeof rid, "pane-tabs-%d", leaf);
        cui_rect last = cui_get_rect(ui, cui_make_id(ui, rid));
        cui_row(ui, .id = rid, .width = CUI_FILL, .height = CUI_PX(KIT_TOP_BAR), .align = CUI_ALIGN_CENTER, .pad_left = KIT_TAB_INSET, .gap = KIT_TAB_GAP, .clip = true) {
            ui_tabs_strip(ui, leaf, last.w > 0 ? last.w - 2 * KIT_TAB_INSET : 0);
        }
    }
    int ti = ui_pane_tab(leaf);
    ui_tab *tab = ti >= 0 ? &M.tabs[ti] : NULL;
    kit_editor_use(leaf);
    if (focused) main_content(ui);
    else if (tab && tab->kind == TAB_FILE) ui_editor_view_idle(ui, tab);
    else if (tab && tab->kind == TAB_THREAD) ui_conversation_of(ui, model_thread(tab->thread), false);
    else if (tab && tab->kind == TAB_DRAFT) {
        ui_project *p = model_root_project(tab->root);
        ui_thread *d = p ? model_draft(p->id, true) : NULL;
        if (d && d->draft_list) cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER) { kit_text(ui, TR(lead_title), .tone = KIT_TONE_DIM); }
        else ui_conversation_of(ui, d, false);
    }
    else if (tab)
        cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER) {
            kit_text(ui, TR(common_changes), .tone = KIT_TONE_DIM);
        }
    kit_editor_use(ui_pane_focused());
}

/* the panes and their tabs' content: A's main card, C's panel (threadpage.c) */
void ui_main_panes(cui_ctx *ui) { ui_panes_draw(ui, pane_leaf); }

/* the main card under its top bar: the active tab, and quick open over it */
void ui_ide_main(cui_ctx *ui) {
    float vw = cui_viewport_size(ui).x;
    float side = M.sidebar_shown ? (M.sidebar_width > 0 ? M.sidebar_width : KIT_PANEL_WIDTH) : 0;
    cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_FILL) {
        cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) { ui_panes_draw(ui, pane_leaf); }
        ui_picker(ui, vw - side - KIT_MARGIN - KIT_GAP / 2);
    }
}

/* ---- the start page: no tab open ----
 * Winc's empty editor (crates/winc-app/src/view/editor/placeholder.rs, draw_welcome, and
 * view.rs, draw_keycap; Apache-2.0): rows of 36 in a column of 280 in the middle, the icon
 * centered 10 in, the label 32 in, muted; the shortcut in a 20 high chip at the right end. */
enum { START_ADD_PROJECT, START_NEW_THREAD, START_GO_TO_FILE, START_FIND, START_SIDEBAR, START_ITEMS };
static const int start_labels[START_ITEMS] = { TR_start_add_project, TR_cmd_new_thread, TR_cmd_go_to_file, TR_cmd_find_in_files, TR_cmd_sidebar };
static const int start_keys[START_ITEMS] = { UI_K_NONE, UI_K_NEW_THREAD, UI_K_GO_TO_FILE, UI_K_FIND_IN_FILES, UI_K_NONE };   /* (SC16: keys.c's binding in force) */

typedef struct { int item; bool hovered; } start_paint;

static void paint_start_row(cui_ctx *ui, cui_rect row, void *user) {
    const start_paint *s = user;
    const kit_palette *p = kit_pal();
    if (s->hovered) cui_draw_rect(ui, row, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(p->hover));
    float cx = row.x + 10, cy = kit_icon_center_y(ui, KIT_FONT, row.y, row.h);
    cui_color c = kit_c(p->text_muted);
    switch (s->item) {
    case START_ADD_PROJECT: ui_icon_folder(ui, cx - 7.5f, cy - 6, true, c); break;
    case START_NEW_THREAD: kit_icon_sessions(ui, cx, cy, 0.86f, c); break;
    case START_GO_TO_FILE: kit_icon_files(ui, cx, cy, 1, c); break;
    case START_FIND: kit_icon_search(ui, cx, cy, 1, c); break;
    default: kit_icon_sidebar(ui, cx, cy, true, c); break;
    }
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ row.x + 32, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, row.y, row.h) }, c, yc_tr(start_labels[s->item]), -1);

    const char *key = ui_keys(start_keys[s->item]);
    if (key && *key) {
        float kw = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, key, -1).width;
        cui_rect chip = { row.x + row.w - kw - 14, roundf(row.y + (row.h - 20) / 2), kw + 14, 20 };
        cui_draw_rect(ui, chip, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(p->selected_inactive));
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ chip.x + 7, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, chip.y, chip.h) }, c, key, -1);
    }
}

static void paint_start_logo(cui_ctx *ui, cui_rect r, void *user) { (void)user; ui_icon_logo(ui, r.x + (r.w - 56) / 2, r.y, 56); }

static void start_page(cui_ctx *ui) {
    cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER) {
        cui_column(ui, .width = CUI_PX(280), .gap = 0) {
            cui_canvas(ui, "start-logo", CUI_FILL, CUI_PX(56 + 28), paint_start_logo, NULL, 0);   /* the app's icon over the rows */
            for (int i = 0; i < START_ITEMS; i++) {
                ui_thread *t = model_thread(M.selected);
                int64_t project = t ? t->project : (M.nprojects ? M.projects[0].id : 0);
                if (i == START_NEW_THREAD && !project) continue;   /* nothing to start it in yet */
                char id[16];
                yb_snprintf(id, sizeof id, "start-%d", i);
                start_paint sp = { i, kit_hovering(ui, id) };
                if (!kit_painted(ui, id, CUI_FILL, CUI_PX(36), paint_start_row, &sp, sizeof sp).clicked) continue;
                switch (i) {
                case START_ADD_PROJECT: ui_add_project(); break;
                case START_NEW_THREAD: ui_new_thread(project, false); break;
                case START_GO_TO_FILE: ui_picker_open(ui); break;
                case START_FIND: M.sidebar_view = VIEW_SEARCH; M.sidebar_shown = true; ui_search_focus(); break;
                default: M.sidebar_shown = !M.sidebar_shown; break;
                }
            }
        }
    }
}

static void main_content(cui_ctx *ui) {
    float vw = cui_viewport_size(ui).x;
    ui_tab *tab = ui_tab_active();
    if (!M.ntabs) { start_page(ui); return; }
    if (tab && tab->kind == TAB_FILE) { ui_file_view(ui); return; }
    if (tab && tab->kind == TAB_DIFF) { ui_diff_tab(ui); return; }
    cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_STRETCH) {
        ui_conversation(ui);
        float side = M.sidebar_shown ? (M.sidebar_width > 0 ? M.sidebar_width : KIT_PANEL_WIDTH) : 0;
        if (M.diff_open && M.panel == PANEL_FILES && model_thread(M.selected) && vw - side >= 700) {
            kit_separator(ui);
            float pw = (vw - side) * 0.45f;
            ui_files_panel(ui, pw > 640 ? 640 : pw);
        }
    }
}

/* The link to a core process down or stuck (research/ycode-core拆分设计.html 11, 14): a strip at the top of the window,
 * over the page and taking no input; what is shown stays (it is not emptied, no skeletons): the data is old meanwhile.
 * Ending a core that does not answer is in the command palette. */
typedef struct { char text[200]; bool error; } banner_paint;

static void paint_banner(cui_ctx *ui, cui_rect r, void *user) {
    const banner_paint *b = user;
    const kit_palette *p = kit_pal();
    float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, b->text, -1).width + 28;
    cui_rect band = { r.x + (r.w - w) / 2, r.y + 8, w, 26 };
    cui_draw_rect(ui, band, CUI_CORNERS(13), kit_c(b->error ? p->error : p->text));
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ band.x + 14, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, band.y, band.h) }, kit_c(p->frame_bg),
                  b->text, -1);
}

/* the SSH host's build on its way (ui_env_install_card): a card in the strip's place, three steps with a line between,
 * the current one's bar and its bytes below. Painted over the page, taking no input, as the strip */
typedef struct { ui_env_card c; float t; } card_paint;

/* the bytes of text that fit in width (whole characters; a short card's words are cut, not wrapped) */
static int fit_len(cui_ctx *ui, cui_font f, float size, const char *t, float width) {
    size_t n = strlen(t);
    while (n > 0 && cui_measure_text(ui, f, size, t, (int)n).width > width) n = yb_utf8_cut(t, n, n - 1);
    return (int)n;
}

#define CARD_W 440.0f
#define CARD_H 136.0f

static void paint_install_card(cui_ctx *ui, cui_rect r, void *user) {
    const card_paint *cp = user;
    const ui_env_card *c = &cp->c;
    const kit_palette *p = kit_pal();
    float w = r.w - 32 < CARD_W ? r.w - 32 : CARD_W;
    cui_rect card = { r.x + (r.w - w) / 2, r.y + 8, w, CARD_H };
    cui_draw_shadow(ui, card, CUI_CORNERS(10), 16, 0, (cui_vec2){ 0, 4 }, kit_c(p->shadow));
    cui_draw_rect_border(ui, card, CUI_CORNERS(10), kit_c(p->popup_bg), kit_c(p->popup_border), 1);
    float x0 = card.x + 18, x1 = card.x + card.w - 18;
    /* the title, cut to fit */
    cui_draw_text(ui, CUI_FONT_MEDIUM, KIT_FONT, (cui_vec2){ x0, kit_text_top(ui, CUI_FONT_MEDIUM, KIT_FONT, card.y + 12, 20) }, kit_c(p->text),
                  c->title, fit_len(ui, CUI_FONT_MEDIUM, KIT_FONT, c->title, x1 - x0));
    /* the steps: a circle each, numbered (done: filled, a check), a line between */
    float cy = card.y + 52, rad = 10;
    float xs[3] = { x0 + 40, (x0 + x1) / 2, x1 - 40 };
    for (int i = 0; i < 2; i++)
        cui_draw_line(ui, (cui_vec2){ xs[i] + rad + 4, cy }, (cui_vec2){ xs[i + 1] - rad - 4, cy }, 2, kit_c(i < c->step ? p->accent_fill : p->border));
    for (int i = 0; i < 3; i++) {
        bool done = i < c->step, now = i == c->step;
        if (done) {
            cui_draw_circle(ui, (cui_vec2){ xs[i], cy }, rad, kit_c(p->accent_fill));
            cui_vec2 tick[3] = { { xs[i] - 4.5f, cy + 0.5f }, { xs[i] - 1.5f, cy + 3.5f }, { xs[i] + 4.5f, cy - 3.5f } };
            cui_draw_polyline(ui, tick, 3, 1.8f, kit_c(p->text_on_accent), false);
        } else {
            cui_draw_circle(ui, (cui_vec2){ xs[i], cy }, rad, kit_c(now ? p->accent_fill : p->border));
            cui_draw_circle(ui, (cui_vec2){ xs[i], cy }, rad - 2, kit_c(p->popup_bg));
            char num[4];
            yb_snprintf(num, sizeof num, "%d", i + 1);
            float nw = cui_measure_text(ui, CUI_FONT_MEDIUM, KIT_FONT_SMALL, num, -1).width;
            cui_draw_text(ui, CUI_FONT_MEDIUM, KIT_FONT_SMALL, (cui_vec2){ xs[i] - nw / 2, kit_text_top(ui, CUI_FONT_MEDIUM, KIT_FONT_SMALL, cy - rad, rad * 2) },
                          kit_c(now ? p->accent : p->text_dim), num, -1);
        }
        float lw = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, c->labels[i], -1).width;
        float room = (x1 - x0) / 3;
        int len = fit_len(ui, CUI_FONT_BODY, KIT_FONT_SMALL, c->labels[i], room);
        if (lw > room) lw = room;
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ xs[i] - lw / 2, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, cy + rad + 6, 16) },
                      kit_c(now ? p->text : p->text_muted), c->labels[i], len);
    }
    /* the bar: the bytes so far, or (none to count) a piece moving along */
    cui_rect bar = { x0, card.y + 98, x1 - x0, 4 };
    cui_draw_rect(ui, bar, CUI_CORNERS(2), kit_c(p->border));
    if (c->frac >= 0) {
        if (c->frac > 0) cui_draw_rect(ui, (cui_rect){ bar.x, bar.y, bar.w * c->frac, bar.h }, CUI_CORNERS(2), kit_c(p->accent_fill));
    } else {
        float seg = bar.w * 0.25f, ph = cp->t - (float)(int)cp->t;   /* once a second across */
        float sx = bar.x - seg + (bar.w + seg) * ph, ex = sx + seg;
        if (sx < bar.x) sx = bar.x;
        if (ex > bar.x + bar.w) ex = bar.x + bar.w;
        if (ex > sx) cui_draw_rect(ui, (cui_rect){ sx, bar.y, ex - sx, bar.h }, CUI_CORNERS(2), kit_c(p->accent_fill));
    }
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ x0, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, card.y + 108, 18) }, kit_c(p->text_muted),
                  c->detail, fit_len(ui, CUI_FONT_BODY, KIT_FONT_SMALL, c->detail, x1 - x0));
}

/* seconds the core stays silent after the link calls it stuck (15 s, ui/link_socket.c) before the banner suggests ending
 * it: a core the system throttles or a busy machine starves answers again by itself (2026-12-09), and ending it would
 * stop the agents that run in it; until then the banner only says it waits */
#define LINK_STUCK_LONG 45.0

static void link_banner(cui_ctx *ui) {
    static double stuck_since;   /* cui_time when the link was first seen stuck, 0 not stuck */
    int s = yc_link_state();
    if (s != YC_LINK_STUCK) stuck_since = 0;
    else if (!stuck_since) stuck_since = cui_time(ui);
    if (M.env[0] && s != YC_LINK_UP) {   /* batch 9: a remote environment on its way (its failure is envview.c's dialog) */
        card_paint cp;
        memset(&cp, 0, sizeof cp);
        if (ui_env_install_card(&cp.c)) {   /* its host's build on the way: the steps */
            cp.t = (float)cui_time(ui);
            cui_paint_overlay(ui, paint_install_card, &cp, sizeof cp);
            cui_request_wakeup(ui, cp.c.frac < 0 ? 0.03f : 0.15f);
            return;
        }
        banner_paint b;
        memset(&b, 0, sizeof b);
        ui_env_banner_text(b.text, sizeof b.text);
        cui_paint_overlay(ui, paint_banner, &b, sizeof b);
        cui_request_wakeup(ui, 0.25f);
        return;
    }
    if (s == YC_LINK_UP || s == YC_LINK_LOCAL || (s == YC_LINK_CONNECTING && !M.link_back_at && !M.link_state)) return;   /* starting: not yet */
    if (s == YC_LINK_CONNECTING && !M.link_state) return;
    bool long_stuck = s == YC_LINK_STUCK && cui_time(ui) - stuck_since >= LINK_STUCK_LONG;
    banner_paint b;
    memset(&b, 0, sizeof b);
    yb_snprintf(b.text, sizeof b.text, "%s", s != YC_LINK_STUCK ? TR(app_link_down) : long_stuck ? TR(app_link_stuck) : TR(app_link_slow));
    b.error = long_stuck;
    cui_paint_overlay(ui, paint_banner, &b, sizeof b);
    cui_request_wakeup(ui, 0.25f);   /* the link's state changes without an event to the UI thread (it is read here) */
}

void view_frame(cui_ctx *ui) {
    ui_tabs_sync();
    shortcuts(ui);
    ui_window(ui);
    ui_reveal_frame(ui);
    ui_links_frame(ui);   /* a followed link waiting for the folder's file index */
    ui_dialogs(ui);
    ui_seltr_frame(ui);   /* a selection's translation (translation-select.md) */
    ui_bot_dialog(ui);
    ui_bot_move_dialogs(ui);
    ui_role_dialog(ui);   /* batch 8 */
    ui_bot_settings_dialogs(ui);
    ui_bot_skill_dialogs(ui);
    ui_skill_dialogs(ui);   /* J31 */
    ui_mcp_dialog(ui);      /* step 5 */
    ui_paste_drain(ui);     /* U19: pastes made PNG on their thread (whether or not a composer is on screen) */
    ui_menubar_frame(ui);   /* L7: the macOS menus kept up with the language and the shortcuts; a pick run */
    ui_bot_page_dialogs(ui);
    ui_lead_dialogs(ui);    /* plan 30: the list of work's */
    ui_conflicts_dialog(ui);
    ui_setup_dialog(ui);
    ui_auto_dialog(ui);
    ui_history_dialog(ui);
    ui_import_dialog(ui);
    ui_env_dialogs(ui);   /* batch 9 */
    ui_own_frame();
    ui_srvfiles_frame(ui);   /* plan 22: a server's files */
    ui_pick_frame(ui);    /* YCode's file picker */
    ui_delete_dialog(ui);
    ui_tree_delete_dialog(ui);
    ui_settings_window(ui);
    ui_server_dialogs(ui);   /* plan 22: over the settings; a server's questions come at any time */
    ui_update_frame(ui);   /* a new version found, or downloaded: asked once */
    ui_whatsnew_frame(ui);   /* the first start after an update: told once; the panel */
    toasts(ui);
    link_banner(ui);
    attention(ui);
    notifications(ui);
}
