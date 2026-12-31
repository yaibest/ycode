/* The self test of the list of work as the person sees it (plan 30, docs/design/lead/lead.md LD8; ui/views/leadpanel.c and the files beside it):
 * YCODE_SELFTEST_LEADPANEL, in a data folder tests/seed_lead.py has put a list in: a hundred items that are not over in every state there is, five hundred that
 * are, the record of eight weeks. Each view is come to and a picture of it taken; an item with a conversation is that conversation: how it is under its header, what it
 * asks over its message box; with the panel away, the turns the list woke the main one for are rows; the project's name in the sidebar is the way to that, the list is come to
 * from its menu; the rows built stay those in view; the pointer opens an item, puts one in another place. selftest.c calls it. Mock agents. =look: the pictures
 * alone, in the layout YCODE_LEAD_LAYOUT says (A, B, C); YCODE_LEAD_FROM: once the list is there, on from the first picture whose name begins so.
 * The other lists of seed_lead.py: =few, what waits holds up what comes after it: each card, and what its buttons do; =bare, no conversation keeps it: the
 * list as a page of its own, by hand, with the field that adds to it (started with --open-list=<its project>, as the menu bar starts it: there by itself); =stood, it stopped by
 * itself: what it says of that, one held up in a small window, and once it goes on a turn it is woken for, while that runs; =empty, none yet: the first item, the first main
 * conversation, then a project group's. */
#include "ui/ui_internal.h"
#include "ui/test/selftest.h"
#include "ui/views/threadlist_internal.h"
#include "client/owntool.h"
#include "base/util.h"
#include "os/fs.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { V_LIST = 0, V_LOG, V_ITEM, V_SET };   /* (lead_internal.h's) */

static struct {
    int64_t project;
    int at, sub;             /* the step; how far a press of the pointer is */
    double since;
    bool gone_to, shot;
    int most;                /* rows built in a frame, at most so far */
    double slowest;
    int64_t item;            /* the one a step is about */
    int came, few, opened, moved, dropped, added, logged, folded, drawn, stopped, talks, told, named, folds, put, menus, lost, forgot, lit, sought;
    char why[300];           /* what the step that is waited for sees: said when it is given up */
} T;

/* the other lists' (below) */
static struct { int64_t item[8], group, member; int number[4], shown, went, freed, begun, passed, again, page, none, first, keeper, chosen, grouped, small, now, active; char *dir; } F;

static const ui_lead_list *works(void) { return ui_lead_list_use(T.project, NULL); }

static const ui_work *one(int state, int why) {   /* the first that is so; why -1: whatever */
    const ui_lead_list *l = works();
    for (int i = 0; l && i < l->n; i++) if (l->works[i].state == state && (why < 0 || l->works[i].why == why)) return &l->works[i];
    return NULL;
}

/* among those next, from 1: where that one is (0 it is not), or which one is there (at 0) */
static const ui_work *it(int64_t item) { const ui_lead_list *l = works(); return l ? ui_work_in(l, item) : NULL; }
static int64_t next_one(int64_t item, int at) {
    const ui_lead_list *l = works();
    int n = 0;
    for (int i = 0; l && i < l->n; i++) {
        if (l->works[i].state != YC_WORK_QUEUED || (l->works[i].flags & YC_WORKF_LATER) || l->works[i].asked) continue;
        n++;
        if (l->works[i].id == item) return n;
        if (n == at) return l->works[i].id;
    }
    return 0;
}
static int place_of(int64_t item) { return (int)next_one(item, 0); }

static bool pressed_with(cui_ctx *ui, cui_rect r, int button) {   /* there, down, up: a frame each; true: done */
    if (r.h <= 0) return false;
    if (T.sub == 0) cui_input_mouse_move(ui, r.x + r.w / 3, r.y + r.h / 2);
    else if (T.sub == 2) cui_input_mouse_button(ui, button, true);
    else if (T.sub == 4) cui_input_mouse_button(ui, button, false);
    return ++T.sub > 6;
}
static bool pressed(cui_ctx *ui, cui_rect r) { return pressed_with(ui, r, CUI_MOUSE_LEFT); }

/* ---- the steps: what is done once, and whether it is so (a picture of that name is taken then) ---- */
typedef struct { const char *shot; void (*go)(cui_ctx *ui); bool (*is)(cui_ctx *ui); } step;

static void s_open(cui_ctx *ui) {
    (void)ui;
    const char *lay = getenv("YCODE_LEAD_LAYOUT");
    ui_pref_set(PREF_LAYOUT, !lay || *lay == 'C' ? LAYOUT_THREAD : *lay == 'A' ? LAYOUT_IDE : LAYOUT_BENCH);
    ui_lead_open(T.project);
}
static bool i_open(cui_ctx *ui) {   /* two at it, and one that asks */
    (void)ui;
    const ui_lead *l = ui_lead_of(T.project);
    const bool so = l && l->doing >= 2 && one(YC_WORK_DOING, YC_WAIT_PERMIT) && ui_lead_test_drew() != 'n';
    if (so) T.came = l->yours == 5 && l->look == 2 && l->left == 100;
    return so;
}
static void s_cards(cui_ctx *ui) { (void)ui; ui_lead_test_list(NULL, -1, -1, 250); }
static void s_next(cui_ctx *ui) { (void)ui; ui_lead_test_list(NULL, -1, -1, 1100); }
static void s_over(cui_ctx *ui) { (void)ui; ui_lead_test_list(NULL, 1, 1, 1e6f); }
static bool i_over(cui_ctx *ui) { (void)ui; const ui_lead_over *o = ui_lead_over_use(T.project, NULL, 0, NULL); T.folded = o && o->total == 500; return o != NULL; }
static void s_find(cui_ctx *ui) { (void)ui; ui_lead_test_list("csv", 0, 0, 0); }
static void s_found(cui_ctx *ui) { (void)ui; ui_lead_test_list("", -1, -1, 0); }

/* one of it: its conversation, with the panel as it was; one without: the panel */
static void at_item(int64_t item) { T.item = item; ui_lead_open_item(T.project, item); }
static bool talks(void) {   /* its conversation is what is shown, and it is that item's */
    const ui_thread *t = ui_shown_thread();
    return t && T.item > 0 && t->work == T.item && ui_lead_page_of(t) == T.project;
}
static bool asked(void) { float shown, whole; const int64_t of = ui_lead_test_card(&shown, &whole); return of == T.item && shown > 60 && shown <= whole + 1; }   /* what it asks, over the message box */
static void s_doing(cui_ctx *ui) { (void)ui; const ui_work *w = one(YC_WORK_DOING, YC_WAIT_WORK); if (w) at_item(w->id); }
static bool i_doing(cui_ctx *ui) {   /* how far it is: what its agent said its steps are */
    (void)ui;
    float a, b;
    const ui_work *w = works() ? ui_work_in(works(), T.item) : NULL;
    T.talks = talks() && !ui_lead_test_card(&a, &b);
    T.told = w && w->steps == 5 && w->at == 1 && !strcmp(w->step, "Write it");
    return T.talks && T.told;
}
static void s_about(cui_ctx *ui) { (void)ui; ui_lead_test_unfold(true); }
static bool i_about(cui_ctx *ui) { (void)ui; return ui_lead_test_unfolded(); }
static void s_permit(cui_ctx *ui) { (void)ui; const ui_work *w = one(YC_WORK_DOING, YC_WAIT_PERMIT); if (w) at_item(w->id); }
static bool i_permit(cui_ctx *ui) { (void)ui; float a, b; return talks() && ui_shown_thread()->pending && !ui_lead_test_card(&a, &b); }   /* (its own card asks it, once) */
static void s_stuck(cui_ctx *ui) { (void)ui; const ui_work *w = one(YC_WORK_STUCK, -1); if (w) at_item(w->id); }
static bool i_stuck(cui_ctx *ui) { (void)ui; return talks() && asked(); }
static void s_done(cui_ctx *ui) { (void)ui; const ui_work *w = one(YC_WORK_DONE, YC_WAIT_MERGE); if (w) at_item(w->id); }
static bool i_talks(cui_ctx *ui) { (void)ui; return talks(); }
static void s_was(cui_ctx *ui) { (void)ui; const ui_lead_over *o = ui_lead_over_use(T.project, NULL, 0, NULL); if (o && o->n) at_item(o->works[0].id); }
static bool i_page(cui_ctx *ui) { (void)ui; int64_t at; return ui_lead_test_view(&at) == V_ITEM && at == T.item && ui_shown_thread() && !ui_shown_thread()->work; }   /* (none did it that is there still) */
static void s_log(cui_ctx *ui) { (void)ui; ui_lead_test_show(V_LOG, 0); ui_lead_test_log(0); }
static void s_decided(cui_ctx *ui) { (void)ui; ui_lead_test_log(1); }
static bool i_log(cui_ctx *ui) { (void)ui; const int n = ui_lead_test_log(-1); T.logged = n > 3 && n < 60; return n > 3; }
static void s_set(cui_ctx *ui) { (void)ui; ui_lead_test_log(0); ui_lead_test_show(V_SET, 0); }
static void s_list(cui_ctx *ui) { (void)ui; ui_lead_test_show(V_LIST, 0); ui_lead_test_list("", 0, 0, 0); }

/* the pointer on the row of the one that is looked for: its page */
static void s_click(cui_ctx *ui) { (void)ui; ui_lead_open(T.project); ui_lead_test_list(NULL, -1, -1, 1100); T.sub = 0; T.item = 0; }
static bool i_click(cui_ctx *ui) {
    if (yb_now() - T.since < 0.5) return false;
    if (!T.item) {   /* one of those next that is in the middle of what is seen */
        const ui_lead_list *l = works();
        for (int i = 0; l && i < l->n && !T.item; i++) if (place_of(l->works[i].id) > 4 && ui_lead_test_row(l->works[i].id).h > 0 && ui_lead_test_row(l->works[i].id).y > 250) T.item = l->works[i].id;
    }
    if (T.sub <= 6 && !pressed(ui, ui_lead_test_row(T.item))) return false;
    int64_t at = 0;
    T.opened = ui_lead_test_view(&at) == V_ITEM && at == T.item;
    return T.opened;
}

/* taken by the pointer three rows up: the core's list says so */
static void s_drag(cui_ctx *ui) { (void)ui; ui_lead_test_show(V_LIST, 0); T.sub = 0; }
static bool i_drag(cui_ctx *ui) {
    static int from;
    static cui_rect r;
    static float by;       /* from its middle to over the middle of the third one before it: rows are of two heights */
    if (yb_now() - T.since < 0.6) return false;
    if (T.sub == 0) {
        from = place_of(T.item);
        r = ui_lead_test_row(T.item);
        const cui_rect to = ui_lead_test_row(next_one(0, from - 3));
        if (r.h <= 0 || to.h <= 0) return false;
        by = r.y + r.h / 2 - (to.y + to.h / 4);
        cui_input_mouse_move(ui, r.x + 60, r.y + r.h / 2);
    } else if (T.sub == 2) cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
    else if (T.sub > 3 && T.sub < 14) cui_input_mouse_move(ui, r.x + 60, r.y + r.h / 2 - (float)(T.sub - 3) * 0.1f * by);
    else if (T.sub == 18) selftest_shot("lead-drag");   /* (the step waits while it is taken: selftest_leadpanel) */
    else if (T.sub == 20) cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
    if (T.sub < 24) { T.sub++; cui_request_wakeup(ui, 0); return false; }
    T.moved = from > 4 && place_of(T.item) == from - 3;
    if (!T.moved && T.sub == 24 && yb_now() - T.since > 6) { T.sub++; fprintf(stderr, "selftest: leadpanel: from %d to %d\n", from, place_of(T.item)); }
    return T.moved;
}

/* the one that was put off goes */
static void s_drop(cui_ctx *ui) {
    (void)ui;
    const ui_lead_list *l = works();
    for (int i = 0; l && i < l->n; i++) if (l->works[i].why == YC_WAIT_LATER) { ui_work_drop(T.project, T.item = l->works[i].id); break; }
}
static bool i_drop(cui_ctx *ui) { (void)ui; T.dropped = ui_lead_of(T.project)->left == 99 && !ui_work_in(works(), T.item); return T.dropped; }

/* one is added at the foot of the page, where there is no conversation to say it to */
static int had;
static void s_add(cui_ctx *ui) { (void)ui; ui_lead_open(T.project); had = ui_lead_of(T.project)->left; T.sub = 0; }
static bool i_add(cui_ctx *ui) {
    const ui_lead *l = ui_lead_of(T.project);
    if (T.sub == 0) ui_lead_test_type(TR(lead_title));
    if (T.sub == 4) cui_input_key(ui, CUI_KEY_ENTER, true, 0);
    if (T.sub == 5) cui_input_key(ui, CUI_KEY_ENTER, false, 0);
    if (T.sub < 6) { T.sub++; cui_request_wakeup(ui, 0); return false; }
    const ui_lead_list *w = works();
    const ui_work *last = NULL;
    for (int i = 0; w && i < w->n; i++) if (!last || w->works[i].id > last->id) last = &w->works[i];
    T.added = l->left == had + 1 && last && !strcmp(last->title, TR(lead_title)) && last->source == YC_WORK_SAID && ui_lead_test_row(last->id).h > 0;
    return T.added;
}

static void s_stop(cui_ctx *ui) { (void)ui; ui_lead_test_list(NULL, -1, -1, 0); ui_lead_send(T.project, YC_LEADCMD_PAUSE, 0, 1, NULL); }
static bool i_stop(cui_ctx *ui) { (void)ui; const ui_lead *l = ui_lead_of(T.project); T.stopped = l->pause == YC_LEAD_PAUSED && one(YC_WORK_QUEUED, YC_WAIT_PAUSE); return T.stopped; }
static void s_go(cui_ctx *ui) { (void)ui; ui_lead_send(T.project, YC_LEADCMD_PAUSE, 0, 0, NULL); }
static bool i_go(cui_ctx *ui) { (void)ui; return !ui_lead_of(T.project)->pause; }

/* what was sent and never got an answer is in the field again */
#define WORDS "Say so when it did not get there"
static void s_lost(cui_ctx *ui) { (void)ui; ui_lead_test_lost(WORDS); }
static bool i_lost(cui_ctx *ui) { (void)ui; T.lost = !strcmp(ui_lead_test_typed(), WORDS); return T.lost; }
/* as if another computer's core were come to, whose projects and items may have these numbers: nothing of the lists is left, nor of what was open or half typed in them */
static void s_forget(cui_ctx *ui) { (void)ui; const ui_work *w = one(YC_WORK_IDEA, -1); if (w) at_item(w->id); T.sub = 0; }
static bool i_forget(cui_ctx *ui) {
    (void)ui;
    int64_t item = 0;
    if (T.sub++) return true;
    const bool was = ui_lead_at(0) && ui_lead_test_view(NULL) == V_ITEM && *ui_lead_test_typed();
    model_forget_all();
    T.forgot = was && !ui_lead_at(0) && ui_lead_test_view(&item) == V_LIST && !item && !*ui_lead_test_typed();
    return true;
}

static void s_swap(cui_ctx *ui) { (void)ui; const ui_work *w = one(YC_WORK_STUCK, -1); if (w) ui_lead_test_ask(1, w->id); }
static void s_change(cui_ctx *ui) { (void)ui; ui_lead_test_ask(2, 0); }
static void s_closed(cui_ctx *ui) { (void)ui; ui_lead_test_ask(0, 0); }

static void s_draft(cui_ctx *ui) { (void)ui; ui_lead_make_keeper(T.project); }
static bool i_draft(cui_ctx *ui) {   /* its page, the list as far as the window's edge */
    const ui_thread *d = model_draft(T.project, false);
    const cui_rect r = F.item[0] ? ui_lead_test_row(F.item[0]) : (cui_rect){ 0 };
    const float off = cui_viewport_size(ui).x - KIT_MARGIN - r.x - r.w;
    T.drawn = d && d->draft_keeps && ui_lead_page_of(d) == T.project && ui_lead_test_drew() != 'c' && (!F.item[0] || !r.h || (off > -1.5f && off < 1.5f));   /* (never over the message box) */
    return T.drawn;
}
static void s_back(cui_ctx *ui) { (void)ui; ui_lead_open(T.project); }

/* ---- in the conversation, the panel put away: the cards over the message box, the turns the list woke it for in a row, what it put on the list ---- */
static ui_thread *keeper(void) { const ui_lead *l = ui_lead_of(T.project); return l ? model_thread(l->keeper) : NULL; }
static int item_of(int own, int from) {   /* its first row of that tool of ycode's from there on, that it shows as a card; -1 none */
    const ui_thread *k = keeper();
    for (int i = from; k && i < k->nitems; i++) if (k->items[i].own == own && k->items[i].handed) return i;
    return -1;
}
static void s_away(cui_ctx *ui) { (void)ui; ui_select_thread(keeper()->id); if (ui_lead_panel_open()) ui_lead_panel_toggle(); keeper()->at_bottom = true; }
static bool i_away(cui_ctx *ui) {   /* the last row of turns: eleven looked at, one of them returned; nothing over its message box */
    (void)ui;
    int rows;
    float a, b;
    const char *s = ui_woke_test_last(&rows);
    char want[200];
    TRF(want, sizeof want, chat_woke_n, TN("n", 11), TS("what", ""));
    yb_snprintf(T.why, sizeof T.why, "%d by the core; panel %d, behind %d; \"%s\"", ui_lead_of(T.project)->yours, ui_lead_panel_open(), ui_chat_test_behind(), s);
    return ui_lead_of(T.project)->yours == 5 && !ui_lead_panel_open() && !ui_lead_test_card(&a, &b) && !ui_chat_test_behind() && !strncmp(s, want, strcspn(want, ":\xef")) && strstr(s, "|shut");
}
static int row_head(void) {   /* where the last row of those turns begins: the first after what was said last by the person */
    const ui_thread *k = keeper();
    int at = -1;
    for (int i = k ? k->nitems - 1 : -1; i >= 0 && (k->items[i].kind != IT_USER || yc_woke_get(k->items[i].resolved).woke); i--) if (k->items[i].kind == IT_USER) at = i;
    return at;
}
static void s_woke(cui_ctx *ui) { (void)ui; if (keeper()) { ui_woke_test_toggle(keeper()->id); if (row_head() >= 0) ui_chat_reveal(keeper(), keeper()->items[row_head()].seq); } }
static bool i_woke(cui_ctx *ui) { (void)ui; int rows; T.folds = strstr(ui_woke_test_last(&rows), "|open") != NULL; return T.folds; }
static void s_put(cui_ctx *ui) {   /* up to what it put on the list */
    s_woke(ui);
    const int i = item_of(YC_OWN_SET_WORK, 0);
    if (i >= 0) ui_chat_reveal(keeper(), keeper()->items[i].seq);
}
static bool i_put(cui_ctx *ui) {   /* a card of three; a click on it: the list */
    (void)ui;
    int rows;
    ui_ownwork_test_last(&rows);
    if (rows != 3) { const int i = item_of(YC_OWN_SET_WORK, 0); if (i >= 0 && !keeper()->reveal_frames) ui_chat_reveal(keeper(), keeper()->items[i].seq); }
    return rows == 3;
}
static void s_put_click(cui_ctx *ui) { (void)ui; ui_ownwork_test_went(); const int i = item_of(YC_OWN_SET_WORK, 0); if (i >= 0) ui_own_test_click(keeper()->id, keeper()->items[i].seq, false); }
static bool i_put_click(cui_ctx *ui) { (void)ui; int64_t at; static bool went; went |= ui_ownwork_test_went() == 0; T.put = went && ui_lead_panel_open() && ui_lead_test_view(&at) == V_LIST; return T.put; }

/* ---- the menus: of its row in the list of conversations; of its project (its heading there; the sidebar's own where that has one) ---- */
static cui_rect in_menu;     /* where "Open the list" is in the one that is open */
static bool picked(cui_ctx *ui, int of) {   /* a click on that: the list, at its page */
    int64_t at;
    if (T.sub <= 6 && !pressed(ui, in_menu)) return false;
    const bool so = ui_lead_panel_open() && ui_lead_test_view(&at) == V_LIST && ui_lead_page_of(ui_shown_thread()) == T.project;
    if (so) T.menus |= of;
    return so;
}
static void s_menu(cui_ctx *ui) { (void)ui; if (ui_lead_panel_open()) ui_lead_panel_toggle(); M.sidebar_shown = true; T.sub = 0; in_menu = (cui_rect){ 0 }; ui_lead_test_menu_item(); }
static bool i_menu_at(cui_ctx *ui, int64_t row) {
    if (yb_now() - T.since < 0.5) return false;
    cui_rect r = ui_thread_list_test_row(row, UI_ROW_LIST);
    if (r.h <= 0) r = ui_thread_list_test_row(row, UI_ROW_WAIT);
    if (T.sub <= 6 && !pressed_with(ui, r, CUI_MOUSE_RIGHT)) return false;
    const cui_rect m = ui_lead_test_menu_item();
    if (m.h > 0) in_menu = m;
    return in_menu.h > 0 && yb_now() - T.since > 1;
}
static cui_rect head_row(void) { return ui_thread_list_test_row(-T.project, UI_ROW_LIST); }   /* the project's name in the sidebar, where that has one: its main conversation's row too */
static bool i_menu(cui_ctx *ui) { return i_menu_at(ui, head_row().h > 0 ? -T.project : ui_lead_of(T.project)->keeper); }
static bool i_menu_picked(cui_ctx *ui) { return picked(ui, 1); }
static void s_menu_project(cui_ctx *ui) { s_menu(ui); if (ui_pref(PREF_LAYOUT) == LAYOUT_IDE) { ui_sidebar_test_project_menu(); T.sub = 7; } }
static bool in_dock(void) { return ui_pref(PREF_LAYOUT) == LAYOUT_BENCH; }   /* the workbench: projects are in the Dock, not in the sidebar */
static bool i_menu_project(cui_ctx *ui) { return in_dock() || i_menu_at(ui, -T.project); }
static bool i_project_picked(cui_ctx *ui) { return in_dock() || picked(ui, 2); }
static void s_pick(cui_ctx *ui) { (void)ui; T.sub = 0; }
/* an item's conversation come to from elsewhere (a notification, the sidebar): the list goes to its row, however far down it was */
static void s_far(cui_ctx *ui) { s_over(ui); T.sub = 0; const ui_work *w = one(YC_WORK_DOING, YC_WAIT_WORK); T.item = w ? w->id : 0; ui_select_thread(ui_lead_of(T.project)->keeper); }
static bool i_far(cui_ctx *ui) {
    (void)ui;
    const ui_work *w = it(T.item);
    if (!w || yb_now() - T.since < 1.2) return false;   /* (its end is come to) */
    if (!T.sub) { if (ui_lead_test_in_view(T.item)) return false; T.sub = 1; ui_select_thread(w->thread); }
    T.sought = talks() && ui_lead_test_in_view(T.item);
    return T.sought;
}
/* from an item's conversation to the main one, by the project's name; where the sidebar has none of it, as the Dock does */
static void s_named(cui_ctx *ui) { s_done(ui); M.sidebar_shown = true; T.sub = 0; }
static bool i_named(cui_ctx *ui) {
    if (yb_now() - T.since < 0.8) return false;
    if (!T.sub) T.lit = ui_thread_list_test_lit(in_dock() ? ui_lead_of(T.project)->keeper : -T.project);   /* (an item's conversation is shown: its project's name is lit) */
    if (head_row().h > 0) { if (T.sub <= 6 && !pressed(ui, head_row())) return false; }
    else if (!T.sub++) ui_select_thread(ui_project_focus(T.project));
    T.named = M.selected == ui_lead_of(T.project)->keeper;
    return T.named;
}

static const step LOOKS[] = {
    { "lead-panel", s_open, i_open }, { "lead-cards", s_cards, NULL }, { "lead-next", s_next, NULL }, { "lead-over", s_over, i_over }, { "lead-sought", s_far, i_far }, { "lead-find", s_find, NULL }, { NULL, s_found, NULL },
    { "lead-item-doing", s_doing, i_doing }, { "lead-item-about", s_about, i_about }, { "lead-item-permit", s_permit, i_permit }, { "lead-item-stuck", s_stuck, i_stuck },
    { "lead-item-done", s_done, i_talks }, { "lead-item-done-about", s_about, i_about }, { "lead-item-over", s_was, i_page },
    { "lead-log", s_log, i_log }, { "lead-decided", s_decided, i_log }, { "lead-settings", s_set, NULL }, { NULL, s_list, NULL },
    { "lead-swap", s_swap, NULL }, { "lead-change", s_change, NULL }, { NULL, s_closed, NULL }, { "lead-draft", s_draft, i_draft }, { "lead-named", s_named, i_named }, { NULL, s_back, i_open },
    { "lead-talk", s_away, i_away }, { "lead-talk-woke", s_woke, i_woke }, { "lead-talk-put", s_put, i_put }, { NULL, s_put_click, i_put_click },
    { "lead-menu", s_menu, i_menu }, { NULL, s_pick, i_menu_picked }, { "lead-menu-project", s_menu_project, i_menu_project }, { NULL, s_pick, i_project_picked },
};
static const step DOES[] = {
    { "lead-clicked", s_click, i_click }, { NULL, s_drag, i_drag }, { "lead-dropped", s_drop, i_drop }, { "lead-stopped", s_stop, i_stop }, { NULL, s_go, i_go },
};
#define N(a) ((int)(sizeof(a) / sizeof *(a)))

/* ---- the other lists ---- */

static const ui_work *asks(int why) {   /* the first that asks that of the person */
    const ui_lead_list *l = works();
    for (int i = 0; l && i < l->n; i++) if (l->works[i].asked && l->works[i].why == why) return &l->works[i];
    return NULL;
}
static const ui_work *behind(int64_t item) {   /* the one that comes after it */
    const ui_lead_list *l = works();
    for (int i = 0; l && i < l->n; i++) if (l->works[i].nafter && l->works[i].after[0] == item) return &l->works[i];
    return NULL;
}

/* few: five cards, nothing being done since all wait for them */
enum { F_YES = 0, F_LOOK, F_MERGE, F_COMMAND, F_UNMERGED, F_ASK };
static bool i_few(cui_ctx *ui) {
    (void)ui;
    static const int WHY[] = { YC_WAIT_YES, YC_WAIT_LOOK, YC_WAIT_MERGE, YC_WAIT_COMMAND, YC_WAIT_UNMERGED };
    const ui_lead *l = ui_lead_of(T.project);
    for (int i = 0; i < F_ASK; i++) { const ui_work *w = asks(WHY[i]); if (!w) return false; F.item[i] = w->id; }
    F.shown = l->yours == F_ASK && !l->doing && !l->look && !strncmp(it(F.item[F_COMMAND])->command, "[ -f package.json ]", 19);
    return F.shown;
}
static void s_few_end(cui_ctx *ui) { (void)ui; ui_lead_test_list(NULL, 1, 1, 1e6f); }
static void s_few_yes(cui_ctx *ui) { (void)ui; at_item(F.item[F_YES]); }
static void s_few_look(cui_ctx *ui) { (void)ui; at_item(F.item[F_LOOK]); }
static void s_few_merge(cui_ctx *ui) { (void)ui; at_item(F.item[F_MERGE]); }
static void s_few_unmerged(cui_ctx *ui) { (void)ui; at_item(F.item[F_UNMERGED]); }
static void s_few_command(cui_ctx *ui) { (void)ui; at_item(F.item[F_COMMAND]); }
/* the workbench: its conversations' list has the main one's row lit for an item's, which has none there */
static void s_few_lit(cui_ctx *ui) { s_few_look(ui); M.sidebar_shown = true; }
static bool i_few_lit(cui_ctx *ui) { (void)ui; const int64_t k = ui_lead_of(T.project)->keeper; T.lit = talks() && M.selected != k && ui_thread_list_test_lit(in_dock() ? k : -T.project); return T.lit; }
static void s_allow(cui_ctx *ui) { s_few_command(ui); ui_lead_test_press(F.item[F_COMMAND], "allow"); }
static bool i_allow(cui_ctx *ui) { (void)ui; const ui_work *w = it(F.item[F_COMMAND]); F.went = ui_lead_test_pressed() && w && w->state == YC_WORK_DOING && w->why == YC_WAIT_WORK; return F.went; }
static void s_fine(cui_ctx *ui) { s_few_look(ui); ui_lead_test_press(F.item[F_LOOK], "fine"); }
static bool i_fine(cui_ctx *ui) {   /* looked at: it still is in the way of the next one, until it is in the main branch */
    (void)ui;
    const ui_work *w = it(F.item[F_LOOK]);
    return ui_lead_test_pressed() && w && w->asked && w->why == YC_WAIT_MERGE;
}
static void s_merged(cui_ctx *ui) { s_few_merge(ui); const ui_work *w = behind(F.item[F_MERGE]); T.item = w ? w->id : 0; ui_lead_test_press(F.item[F_MERGE], "merged"); }
static bool i_merged(cui_ctx *ui) {   /* the one after it waits for it no more */
    (void)ui;
    const ui_work *w = T.item ? it(T.item) : NULL;
    F.freed = ui_lead_test_pressed() && !it(F.item[F_MERGE]) && w && w->why != YC_WAIT_AFTER;
    return F.freed;
}
static void s_yes(cui_ctx *ui) { s_few_yes(ui); ui_lead_test_press(F.item[F_YES], "yes"); }
static bool i_yes(cui_ctx *ui) { (void)ui; const ui_work *w = it(F.item[F_YES]); F.begun = ui_lead_test_pressed() && w && w->state != YC_WORK_IDEA && !w->asked; return F.begun; }

/* bare: a page of its own; what comes back is for the person to look at, what is next begins when they say so */
enum { B_JUDGE = 0, B_STUCK, B_NEXT };
static bool i_bare(cui_ctx *ui) {
    (void)ui;
    const ui_lead *l = ui_lead_of(T.project);
    const ui_work *j = asks(YC_WAIT_JUDGE), *s = asks(YC_WAIT_STUCK), *n = one(YC_WORK_QUEUED, YC_WAIT_START);
    if (!j || !s || !n) return false;
    F.item[B_JUDGE] = j->id; F.item[B_STUCK] = s->id; F.item[B_NEXT] = n->id;
    const ui_thread *d = model_draft(T.project, false);
    F.page = l->yours == 2 && !l->keeper && ui_lead_by_hand(l) && d && ui_lead_page_of(d) == T.project && M.draft_project == T.project && !cui_get_rect(ui, cui_make_id(ui, "composer")).h;
    return F.page;
}
static bool i_there(cui_ctx *ui) { (void)ui; const ui_thread *d = model_draft(T.project, false); return d && d->draft_list && M.draft_project == T.project; }   /* by what the program was started with */
static void s_bare_item(cui_ctx *ui) { (void)ui; at_item(F.item[B_JUDGE]); }
static void s_pass(cui_ctx *ui) { s_bare_item(ui); ui_lead_test_press(F.item[B_JUDGE], "fine"); }
static bool i_pass(cui_ctx *ui) { (void)ui; const ui_work *w = it(F.item[B_JUDGE]); F.passed = ui_lead_test_pressed() && w && w->state == YC_WORK_DONE && !w->asked; return F.passed; }
static void s_start(cui_ctx *ui) { (void)ui; ui_lead_open(T.project); ui_lead_test_list(NULL, 0, 0, 1e6f); T.sub = 0; }
static bool i_start(cui_ctx *ui) {   /* the button at the row's end, by the pointer */
    if (yb_now() - T.since < 0.6) return false;
    const cui_rect r = ui_lead_test_row(F.item[B_NEXT]);
    if (T.sub <= 6 && !pressed(ui, (cui_rect){ r.x + r.w - 60, r.y, 60, r.h })) return false;
    const ui_work *w = it(F.item[B_NEXT]);
    F.begun = w && w->state == YC_WORK_DOING && w->why == YC_WAIT_WORK;
    return F.begun;
}
static void s_again(cui_ctx *ui) { (void)ui; at_item(F.item[B_STUCK]); ui_lead_test_press(F.item[B_STUCK], "again"); }
static bool i_again(cui_ctx *ui) { (void)ui; const ui_work *w = it(F.item[B_STUCK]); F.again = ui_lead_test_pressed() && w && w->state != YC_WORK_STUCK; return F.again; }

/* empty: a list that is made by its first item; a main conversation, from the draft on; a group's, where an item is in one of the members */
static bool i_empty(cui_ctx *ui) { (void)ui; const ui_lead_list *l = works(); F.none = !ui_lead_of(T.project) && l && !l->n && M.draft_project == T.project; return F.none; }
static void s_first(cui_ctx *ui) { (void)ui; ui_lead_test_type("Room in the header: hang the search field on the right"); }
static bool i_first(cui_ctx *ui) {
    (void)ui;
    const ui_lead *l = ui_lead_of(T.project);
    const ui_lead_list *w = works();
    F.first = l && !l->keeper && l->left == 1 && w && w->n == 1 && w->works[0].why == YC_WAIT_START && w->together == YC_LEAD_TOGETHER_NEW;
    if (F.first) F.item[0] = w->works[0].id;
    return F.first;
}
static void s_say(cui_ctx *ui) {   /* the draft's first message: from then on it keeps the list, and what is on it is begun */
    (void)ui;
    ui_thread *d = model_draft(T.project, false);
    yb_snprintf(ui_draft(d), UI_DRAFT_CAP, "Keep an eye on what is on the list, please.");
    M.select_next_new = T.project;
    ui_send_draft(d, NULL);
}
static bool i_say(cui_ctx *ui) {
    (void)ui;
    const ui_lead *l = ui_lead_of(T.project);
    const ui_thread *k = l && l->keeper ? model_thread(l->keeper) : NULL;
    const ui_work *w = it(F.item[0]);
    F.keeper = k && M.selected == k->id && ui_lead_page_of(k) == T.project && !ui_lead_by_hand(l) && w && w->state == YC_WORK_DOING && w->why == YC_WAIT_WORK;
    return F.keeper;
}
static void s_group(cui_ctx *ui) {   /* two members: this one, and a folder beside it */
    (void)ui;
    F.dir = yb_printf("%s-web", model_project(T.project)->path);
    yb_fs_mkdirs(F.dir, YB_FS_SHARED, NULL);
    yc_msg *m = yc_msg_new(CMD_ADD_PROJECT);
    m->s1 = yb_strdup(F.dir);
    yc_core_send(m);
}
static bool i_group(cui_ctx *ui) {
    (void)ui;
    static int asked;
    for (int i = 0; !F.member && i < M.nprojects; i++) if (M.projects[i].path && !strcmp(M.projects[i].path, F.dir)) F.member = M.projects[i].id;
    if (!F.member) return false;
    if (!asked) { const int64_t of[] = { T.project, F.member }; asked = ui_group_send(YC_GROUP_NEW, 0, "The shop", of, 2, 0); }
    int result;
    const char *why;
    if (!F.group && !(ui_group_answer(asked, &result, &F.group, &why) && F.group)) return false;
    const ui_project *g = model_project(F.group);
    if (!g || g->nmembers != 2) return false;
    if (M.draft_project != F.group) ui_lead_open(F.group);
    T.project = F.group;
    return works() != NULL;
}
static void s_member(cui_ctx *ui) { if (ui_sidebar_floats(ui, ui_dock_rail_width(ui))) M.sidebar_shown = false; T.sub = 0; }   /* (the workbench's lies over what is to be clicked) */
static bool i_member(cui_ctx *ui) {   /* the second member, from the menu at the foot; an item in it */
    static cui_rect menu;
    if (yb_now() - T.since < 0.6) return false;
    if (T.sub <= 6) { pressed(ui, ui_lead_test_member(-1)); return false; }
    if (T.sub == 7) { if (ui_lead_test_member(1).h <= 0 || yb_now() - T.since < 1.5) return false; menu = ui_lead_test_member(1); T.sub = 8; }
    if (T.sub >= 8 && T.sub < 16) {
        if (T.sub == 8) cui_input_mouse_move(ui, menu.x + menu.w / 2, menu.y + menu.h / 2);
        else if (T.sub == 10) cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
        else if (T.sub == 12) cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
        else if (T.sub == 15) ui_lead_test_type("The basket says how long an offer lasts");
        T.sub++;
        cui_request_wakeup(ui, 0);
        return false;
    }
    const ui_lead_list *w = works();
    F.chosen = w && w->n == 1 && w->works[0].project == F.member;
    return F.chosen;
}
static void s_group_keeper(cui_ctx *ui) { (void)ui; ui_lead_make_keeper(F.group); }
static bool i_group_keeper(cui_ctx *ui) { (void)ui; const ui_thread *d = model_draft(F.group, false); F.grouped = d && d->draft_keeps && ui_lead_page_of(d) == F.group && ui_lead_test_drew() != 'n'; return F.grouped; }

/* stood: the list's own word is at its top */
static bool i_stood(cui_ctx *ui) {
    (void)ui;
    const ui_lead *l = ui_lead_of(T.project);
    F.shown = l->pause == YC_LEAD_BROKEN && l->yours == 4 && !l->doing && !l->call && asks(YC_WAIT_STUCK) && one(YC_WORK_QUEUED, YC_WAIT_PAUSE);
    return F.shown;
}
static void s_small(cui_ctx *ui) { (void)ui; const ui_work *w = asks(YC_WAIT_STUCK); if (w) at_item(w->id); if (ui_lead_panel_open()) ui_lead_panel_toggle(); }
static bool i_small(cui_ctx *ui) {   /* what it asks has a part of the pane at most, the rest is come to by scrolling; the conversation keeps its room */
    (void)ui;
    const ui_thread *t = ui_shown_thread();
    float shown, whole;
    ui_lead_test_card(&shown, &whole);
    F.small = talks() && asked() && t->view_h > 150 && shown < 0.46f * t->pane_h && !ui_lead_panel_open();
    yb_snprintf(T.why, sizeof T.why, "card %.0f of %.0f, view %.0f of %.0f", shown, whole, t->view_h, t->pane_h);
    return F.small;
}
static void s_small_about(cui_ctx *ui) { s_about(ui); }
static void s_go_on(cui_ctx *ui) { s_open(ui); ui_lead_test_list(NULL, -1, -1, 0); ui_lead_test_press(0, "go-on"); }
static bool i_go_on(cui_ctx *ui) {   /* the button at the list's top: the next one begins */
    (void)ui;
    F.went |= ui_lead_test_pressed();
    return F.went && !ui_lead_of(T.project)->pause;
}
static void s_now(cui_ctx *ui) { s_away(ui); }
static bool i_now(cui_ctx *ui) {   /* it is back, and the main conversation at it: a row says which */
    (void)ui;
    int rows;
    char want[200];
    const ui_work *w = NULL;
    const ui_lead_list *l = works();
    for (int i = 0; l && i < l->n; i++) if (l->works[i].state == YC_WORK_BACK) w = &l->works[i];
    if (!w) return false;
    TRF(want, sizeof want, chat_woke_now_one, TS("title", w->title));
    const char *s = ui_woke_test_last(&rows);
    F.now = rows == 1 && !strncmp(s, want, strlen(want)) && strstr(s, "|shut") && ui_thread_busy(keeper());
    return F.now;
}
static void s_active(cui_ctx *ui) { (void)ui; M.sidebar_shown = true; ui_space_new("Pictures", &T.project, 1, 0, 0); }
static bool i_active(cui_ctx *ui) {   /* spaces made: it is in the activity over them, with what waits in it */
    (void)ui;
    F.active = ui_thread_list_test_row(keeper()->id, UI_ROW_ACT_WAIT).h > 0 || ui_pref(PREF_LAYOUT) != LAYOUT_THREAD;
    return F.active;
}

static void s_bare_log(cui_ctx *ui) { (void)ui; ui_lead_test_show(V_LOG, 0); }
static void s_bare_set(cui_ctx *ui) { (void)ui; ui_lead_test_show(V_SET, 0); }

/* how many at once, written in its field: more than all projects may have raises that; no number leaves it; one too large is the most; and all projects' lowered since: said */
static const char *types;
static void s_number(cui_ctx *ui) { (void)ui; types = "8"; T.sub = 0; }
static void s_number_bad(cui_ctx *ui) { (void)ui; types = "two"; T.sub = 0; }
static void s_number_most(cui_ctx *ui) { (void)ui; types = "99"; T.sub = 0; }
static bool typed(cui_ctx *ui, int is, int all, int says) {
    int note;
    const cui_rect r = ui_lead_test_number(&note);
    if (T.sub <= 6) { pressed(ui, r); return false; }
    if (T.sub == 7) cui_input_key(ui, CUI_KEY_A, true, CUI_MOD_PRIMARY);
    if (T.sub == 8) { cui_input_key(ui, CUI_KEY_A, false, 0); cui_input_key(ui, CUI_KEY_NONE, false, 0); }   /* (Command let go too: a letter's release does not say that) */
    if (T.sub == 9) cui_input_text(ui, types);
    if (T.sub == 11) cui_input_key(ui, CUI_KEY_ENTER, true, 0);
    if (T.sub == 12) cui_input_key(ui, CUI_KEY_ENTER, false, 0);
    if (T.sub++ < 15) return false;
    const ui_lead_list *l = works();
    yb_snprintf(T.why, sizeof T.why, "%s: %d at once, all projects %d, says %d", types, l ? l->together : -1, ui_pref(PREF_STARTED_AT_ONCE), note);
    const bool so = l && l->together == is && ui_pref(PREF_STARTED_AT_ONCE) == all && note == says;
    return so;
}
static bool i_number(cui_ctx *ui) { const bool so = typed(ui, 8, 8, 3); F.number[0] |= so; return so; }
static bool i_number_bad(cui_ctx *ui) { const bool so = typed(ui, 8, 8, 1); F.number[1] |= so; return so; }
static bool i_number_most(cui_ctx *ui) { const bool so = typed(ui, 32, 32, 2); F.number[2] |= so; return so; }
static void s_number_short(cui_ctx *ui) { (void)ui; ui_pref_set(PREF_STARTED_AT_ONCE, 6); }
static bool i_number_short(cui_ctx *ui) { (void)ui; int note; ui_lead_test_number(&note); F.number[3] |= note == 4; return note == 4; }
static void s_number_back(cui_ctx *ui) { (void)ui; ui_lead_send(T.project, YC_LEADCMD_SET, 0, 0, "{\"together\":2}"); }
static bool i_number_back(cui_ctx *ui) { (void)ui; return works() && works()->together == 2; }

static const step FEW[] = {
    { "few", s_open, i_few }, { "few-end", s_few_end, NULL }, { "few-idea", s_few_yes, i_page }, { "few-look", s_few_look, i_stuck }, { "few-merge", s_few_merge, i_stuck }, { "few-unmerged", s_few_unmerged, i_stuck }, { "few-command", s_few_command, i_page },
    { "few-allowed", s_allow, i_allow }, { NULL, s_fine, i_fine }, { NULL, s_merged, i_merged }, { "few-yes", s_yes, i_yes }, { "few-lit", s_few_lit, i_few_lit },
};
static void s_none(cui_ctx *ui) { (void)ui; }
static const step BARE[] = {
    { NULL, s_none, i_there }, { "bare", s_open, i_bare }, { "bare-end", s_few_end, NULL }, { "bare-item", s_bare_item, i_stuck }, { NULL, s_back, NULL }, { "bare-log", s_bare_log, NULL }, { "bare-settings", s_bare_set, NULL },
    { "bare-number", s_number, i_number }, { "bare-number-bad", s_number_bad, i_number_bad }, { "bare-number-most", s_number_most, i_number_most }, { "bare-number-short", s_number_short, i_number_short }, { NULL, s_number_back, i_number_back },
    { NULL, s_pass, i_pass }, { NULL, s_start, i_start }, { "bare-begun", s_again, i_again },
    { "bare-added", s_add, i_add }, { "bare-lost", s_lost, i_lost }, { NULL, s_forget, i_forget },
};
static const step STOOD[] = {
    { "stood", s_open, i_stood }, { "stood-log", s_bare_log, NULL }, { NULL, s_list, NULL }, { "stood-small", s_small, i_small }, { "stood-small-about", s_small_about, i_about }, { "stood-went", s_go_on, i_go_on },
    { "stood-now", s_now, i_now }, { "stood-active", s_active, i_active },
};
static const step EMPTY[] = {
    { "empty", s_open, i_empty }, { "empty-one", s_first, i_first }, { "empty-draft", s_draft, i_draft }, { "empty-keeper", s_say, i_say },
    { NULL, s_group, i_group }, { "group-list", s_member, i_member }, { "group-draft", s_group_keeper, i_group_keeper },
};

/* what is gone through: the pictures of the great list, then what is done to it; or one of the others */
static struct { const step *a, *b; int na, nb; } GO;
static const step *step_at(int at) { return at < GO.na ? &GO.a[at] : &GO.b[at - GO.na]; }

static int next_step(int at) {
    const char *from = getenv("YCODE_LEAD_FROM");
    if (at || !from) return at + 1;
    for (int i = 1; i < GO.na + GO.nb; i++) if (step_at(i)->shot && !strncmp(step_at(i)->shot, from, strlen(from))) return i;
    return 1;
}

bool selftest_leadpanel(cui_ctx *ui) {
    const char *how = getenv("YCODE_SELFTEST_LEADPANEL");
    if (!how) return false;
    const bool few = !strcmp(how, "few"), bare = !strcmp(how, "bare"), stood = !strcmp(how, "stood"), empty = !strcmp(how, "empty"), great = !few && !bare && !stood && !empty;
    if (!T.project) {
        const ui_lead *l = ui_lead_at(0);
        if (STILL_WAITING(empty ? !M.nprojects || !M.nthreads : !l || !(bare || model_thread(l->keeper)), T.since ? T.since : (T.since = yb_now()), 15)) return true;
        T.project = l ? l->project : M.threads[0]->project;
        M.diff_open = false;
        GO.a = few ? FEW : bare ? BARE : stood ? STOOD : empty ? EMPTY : LOOKS;
        GO.na = few ? N(FEW) : bare ? N(BARE) : stood ? N(STOOD) : empty ? N(EMPTY) : N(LOOKS);
        GO.b = DOES;
        GO.nb = great && strcmp(how, "look") ? N(DOES) : 0;
    }
    double ms = 0;
    const int built = ui_lead_test_built(&ms);
    if (built > T.most) T.most = built;
    if (ms > T.slowest && T.at > 1) T.slowest = ms;
    if (T.at >= GO.na + GO.nb) {
        if (selftest_shooting()) return true;
        T.few = T.most > 10 && T.most < 100;   /* (some 60, of 600; a part drawn for the first time builds about a screen of itself: two in one frame came to 68) */
        fprintf(stderr, "selftest: leadpanel most %d rows built, the slowest list %.2f ms, drawn %c\n", T.most, T.slowest, ui_lead_test_drew() ? ui_lead_test_drew() : '-');
        if (few) fprintf(stderr, "selftest: leadpanel few shown=%d lit=%d allowed=%d freed=%d begun=%d\n", F.shown, T.lit, F.went, F.freed, F.begun);
        else if (bare) fprintf(stderr, "selftest: leadpanel bare page=%d number=%d%d%d%d passed=%d begun=%d again=%d added=%d lost=%d forgot=%d\n", F.page, F.number[0], F.number[1], F.number[2], F.number[3], F.passed, F.begun, F.again, T.added, T.lost, T.forgot);
        else if (stood) fprintf(stderr, "selftest: leadpanel stood shown=%d small=%d went=%d now=%d active=%d\n", F.shown, F.small, F.went, F.now, F.active);
        else if (empty) fprintf(stderr, "selftest: leadpanel empty none=%d first=%d draft=%d keeper=%d member=%d group=%d\n", F.none, F.first, T.drawn, F.keeper, F.chosen, F.grouped);
        else if (GO.nb) fprintf(stderr, "selftest: leadpanel came=%d few=%d over=%d talks=%d steps=%d log=%d draft=%d named=%d folds=%d put=%d menus=%d lit=%d sought=%d opened=%d moved=%d dropped=%d stopped=%d\n", T.came, T.few, T.folded, T.talks, T.told, T.logged, T.drawn, T.named, T.folds, T.put, T.menus == 3, T.lit, T.sought, T.opened, T.moved, T.dropped, T.stopped);
        else fprintf(stderr, "selftest: leadpanel looked=%d\n", T.at);
        ui_pref_set(PREF_LAYOUT, LAYOUT_IDE);
        selftest_done("YCODE_SELFTEST_LEADPANEL");
        return true;
    }
    const step *s = step_at(T.at);
    if (selftest_shooting()) return true;
    if (T.shot) { T.shot = T.gone_to = false; T.at = next_step(T.at); return true; }   /* (its picture is taken) */
    if (!T.gone_to) { s->go(ui); T.gone_to = true; T.since = yb_now(); cui_request_wakeup(ui, 0.05f); return true; }
    cui_request_wakeup(ui, 0.05f);
    const bool is = !s->is || s->is(ui);
    if (!is && still_waiting_(T.since, 25, 1000 + T.at, s->shot ? s->shot : "a step without a picture")) return true;
    static int settled;      /* (what moves has come to rest) */
    static double at;
    if (settled != T.at + 1) {
        settled = T.at + 1; at = yb_now();
        if (!is && T.why[0]) fprintf(stderr, "selftest: leadpanel, given up at: %s\n", T.why);
        T.why[0] = 0;
    }
    if (yb_now() - at < 0.7) return true;
    if (s->shot) { selftest_shot(s->shot); T.shot = true; }
    else { T.gone_to = false; T.at++; }
    return true;
}
