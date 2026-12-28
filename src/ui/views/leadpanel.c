/* A project's list of work, as a panel beside its main conversation or a page of its own (lead_internal.h has who draws what;
 * docs/design/lead/lead.md LD8). Where the panel is and how it opens: sidepage.c, as the bot page's. A project without a main
 * conversation has the list alone, on the page its draft would have: nothing of it goes on by itself, and the way to one is at
 * its top. The lists are the core's (EV_LEAD, RK_LEAD). */
#include "ui/views/lead_internal.h"
#include "ui/views/sidepage.h"
#include "ui/trees.h"
#include "proto/link.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

static struct {
    ui_side side;            /* the panel's place (side.of: the project) */
    int64_t project;         /* whose it is at: another's begins at its list */
    int view, from;          /* LEAD_*; where "back" goes from an item, from the settings */
    int64_t item;            /* LEAD_ITEM's */
} LP;

static int64_t drawing;      /* the project whose main conversation is drawn in its page now, 0 none (chat.c's header, its width) */
static const lead_view *page_v;   /* ... its list */
int64_t ui_lead_page_drawing(void) { return drawing; }
const lead_view *lead_page_view(void) { return page_v; }
float ui_lead_page_room(void) { return drawing ? LP.side.conv_w : 0; }
bool ui_lead_panel_open(void) { return ui_side_open(&LP.side); }
void ui_lead_panel_toggle(void) { ui_side_toggle(&LP.side); }

int64_t ui_lead_page_of(const ui_thread *t) {
    if (!t) return 0;
    const ui_project *p = model_project(t->project);
    if (!p || p->bot) return 0;   /* (a bot's folder has none) */
    if (t->is_draft) return t->draft_keeps || t->draft_list ? p->id : 0;
    const ui_lead *l = ui_lead_of(p->id);
    return l && l->keeper == t->id ? p->id : 0;
}

/* ---- opened from elsewhere ---- */

static void at_project(int64_t project) {
    if (LP.project == project) return;
    LP.project = project;
    LP.view = LP.from = LEAD_LIST;
    LP.item = 0;
}

void lead_show(int view) {
    if (drawing) ui_side_show(&LP.side);   /* (from the conversation) */
    if (view == LEAD_SET || view == LEAD_ITEM) { if (LP.view < LEAD_ITEM) LP.from = LP.view; }
    LP.view = view;
}

void lead_show_item(int64_t item) {
    if (item <= 0) return;
    LP.item = item;
    lead_show(LEAD_ITEM);
}

static void open_at(int64_t project, int view, int64_t item) {   /* its page come to, the panel at that view */
    const ui_project *p = model_project(project);
    if (!p || p->bot) return;
    const ui_lead *l = ui_lead_of(project);
    ui_thread *k = l && l->keeper ? model_thread(l->keeper) : NULL;
    at_project(project);
    if (k) {
        if (M.selected != k->id || LP.side.of != project) { ui_select_thread(k->id); LP.side.fresh = LP.side.want = true; LP.side.shut = false; }
        else ui_side_show(&LP.side);
        if (ui_lay()->thread_page) M.panel_open = false;   /* (the workbench in its place) */
    } else {
        ui_thread *d = model_draft(project, false);
        if (!d || !d->draft_keeps) {   /* (one that will be the main one is there already, with what was written in it: its page has the list too) */
            if (!d) ui_new_thread(project, false);
            d = model_draft(project, true);
            if (!d) return;
            d->draft_list = true;
        }
        ui_show_draft(project);
        LP.side.fresh = LP.side.want = true;
    }
    LP.view = LP.from = LEAD_LIST;
    if (item) lead_show_item(item);
    else lead_show(view);
}
void ui_lead_open(int64_t project) { open_at(project, LEAD_LIST, 0); }
void ui_lead_open_item(int64_t project, int64_t item) { open_at(project, LEAD_LIST, item); }

/* A conversation that will be the main one: a draft; its first message makes it, and it is told so from the start (CMD_NEW_THREAD's keeps). The one there is
 * goes on until then */
void ui_lead_make_keeper(int64_t project) {
    ui_new_thread(project, false);
    ui_thread *d = model_draft(project, false);
    if (!d) return;
    d->draft_keeps = true;
    d->draft_list = false;
    at_project(project);
    LP.view = LP.from = LEAD_LIST;
    LP.side.fresh = true;
    LP.side.want = false;   /* (what is to be said first is said in the conversation: in a narrow window it is that which shows) */
}

/* ---- a conversation's menu ---- */

#define HAND_LISTS 6         /* lists it can be handed over to, of those its project is in; past them, from the project's own page */

static void keep(const ui_thread *t) {   /* it keeps the list from now on; its page is come to with that, as soon as the core says so */
    if (!ui_pref(PREF_AGENT_TOOLS)) { yb_replace(&M.toast_text, TR(lead_tools_off)); M.toast_tone = 2; return; }
    ui_lead_send(t->project, YC_LEADCMD_KEEPER, t->id, 0, NULL);
    at_project(t->project);
    LP.view = LP.from = LEAD_LIST;
    ui_select_thread(t->id);
    LP.side.of = 0;
    LP.side.want = true;
}

static cui_rect test_menu_item;
cui_rect ui_lead_test_menu_item(void) { const cui_rect r = test_menu_item; test_menu_item = (cui_rect){ 0 }; return r; }
bool ui_lead_menu_item(cui_ctx *ui) {
    const bool picked = kit_menu_item(ui, TR(lead_open), .icon = CUI_ICON_LIST_CHECKS);
    test_menu_item = cui_get_rect(ui, cui_make_id(ui, TR(lead_open)));
    return picked;
}

void ui_lead_thread_menu(cui_ctx *ui, const ui_thread *t) {
    const ui_project *p = model_project(t->project);
    if (!p || p->bot || t->id <= 0 || t->parent || t->driven || t->taken_from) return;   /* (sent out by another, or taken over from one: that one's) */
    const ui_lead *kept = ui_lead_kept_by(t->id);
    if (kept) {
        kit_menu_separator(ui);
        if (ui_lead_menu_item(ui)) ui_lead_open(kept->project);
        return;
    }
    int64_t to[HAND_LISTS];
    int n = 0;
    for (int i = 0; !p->group && n < HAND_LISTS && ui_lead_at(i); i++) {   /* (a project group's own: what it changed is in the members) */
        const ui_lead *l = ui_lead_at(i);
        if (l->keeper && (l->project == p->id || ui_group_has(model_project(l->project), p->id))) to[n++] = l->project;
    }
    const ui_agent *a = model_agent(t->agent_next ? t->agent_next : t->agent);
    const bool can = !t->origin && !(a && a->driver && !strcmp(a->driver, "pi"));   /* (what else keeps it from that the core says) */
    if (!can && !n) return;
    kit_menu_separator(ui);
    if (can && kit_menu_item(ui, TR(lead_keep_item), .icon = CUI_ICON_LIST_CHECKS)) keep(t);
    for (int i = 0; i < n; i++) {
        const ui_project *g = to[i] == p->id ? NULL : model_project(to[i]);
        char s[200];
        if (g) TRF(s, sizeof s, lead_hand_item_in, TS("name", g->name ? g->name : ""));
        cui_push_id_int(ui, i);
        if (kit_menu_item(ui, g ? s : TR(lead_hand_item), .icon = CUI_ICON_ARROW_RIGHT)) ui_lead_hand(t->id, to[i]);
        cui_pop_id(ui);
    }
}

/* ---- what the views ask ---- */

int64_t lead_now(void) { return (int64_t)(yb_now() + M.core.clock_skew); }

void lead_join(char *out, size_t cap, const char *a, const char *b) {
    yb_snprintf(out, cap, "%s%s%s", a ? a : "", a && *a && b && *b ? " \xc2\xb7 " : "", b ? b : "");
}

const char *lead_repo(const lead_view *v, int64_t project) {
    if (!v->group || !project || project == v->project) return "";
    for (int i = 0; i < v->p->nmembers; i++) if (v->p->members[i].id == project) return v->p->members[i].name ? v->p->members[i].name : "";
    const ui_project *p = model_project(project);
    return p && p->name ? p->name : "";
}

void lead_cut(const char *text, size_t most, char *out, size_t cap) {
    const char *s = text ? text : "";
    while (*s == ' ' || *s == '\n' || *s == '\t' || *s == '\r') s++;
    const size_t n = strlen(s);
    if (most > cap - 4) most = cap - 4;
    const size_t k = n > most ? yb_utf8_cut(s, n, most) : n;
    yb_snprintf(out, cap, "%.*s%s", (int)k, s, k < n ? "\xe2\x80\xa6" : "");
    for (char *c = out; *c; c++) if (*c == '\n' || *c == '\t' || *c == '\r') *c = ' ';
}

int64_t lead_midnight(int64_t at) {
    struct tm tm;
    yb_localtime(at, &tm);
    tm.tm_hour = tm.tm_min = tm.tm_sec = 0;
    tm.tm_isdst = -1;   /* (the clocks may have been changed that day) */
    return (int64_t)mktime(&tm);
}

void lead_day(int64_t at, char *out, size_t cap) {
    const int64_t day = lead_midnight(at), today = lead_midnight(lead_now());
    struct tm tm, now;
    if (day >= today) { yb_snprintf(out, cap, "%s", TR(bothome_today)); return; }
    if (day >= today - 25 * 3600) { yb_snprintf(out, cap, "%s", TR(bothome_yesterday)); return; }   /* (a day has 25 hours at most) */
    yb_localtime(day, &tm);
    yb_localtime(today, &now);
    strftime(out, cap, tm.tm_year == now.tm_year ? "%m-%d" : "%Y-%m-%d", &tm);
}

void lead_time(int64_t at, char *out, size_t cap) {
    struct tm tm;
    yb_localtime(at, &tm);
    strftime(out, cap, "%H:%M", &tm);
}

static const char *title_of(const lead_view *v, int64_t item) {
    const ui_work *w = ui_work_in(v->list, item);
    return w ? w->title : "";
}

void lead_waits(const lead_view *v, const ui_work *w, char *out, size_t cap) {
    char t[100];
    lead_cut(title_of(v, w->item), 60, t, sizeof t);
    const bool lead = w->whom == YC_FOR_LEAD, fixing = w->fails || w->backs;
    const char *s = "";
    out[0] = 0;
    if (w->state == YC_WORK_MERGED) s = TR(lead_s_merged);
    else if (w->state == YC_WORK_DROPPED) s = TR(lead_s_dropped);
    else if (w->state == YC_WORK_UNDONE) s = TR(lead_s_undone);
    else switch (w->why) {
    case YC_WAIT_TAKEN: s = TR(lead_w_taken); break;
    case YC_WAIT_PERMIT: s = TR(lead_w_permit); break;
    case YC_WAIT_STOPPED: s = TR(lead_w_stopped); break;
    case YC_WAIT_YES: s = TR(lead_w_yes); break;
    case YC_WAIT_LATER: s = TR(lead_w_later); break;
    case YC_WAIT_GONE: s = TR(lead_w_gone); break;
    case YC_WAIT_AFTER: TRF(out, cap, lead_w_after, TS("title", t)); return;
    case YC_WAIT_COMMAND: s = TR(lead_w_command); break;
    case YC_WAIT_START: s = TR(lead_w_start); break;
    case YC_WAIT_PILE: {
        int n = 0;
        for (int i = 0; v->list && i < v->list->n; i++) n += v->list->works[i].state == YC_WORK_BACK;
        TRF(out, cap, lead_w_pile, TN("n", n));
        return;
    }
    case YC_WAIT_ROOM: s = TR(lead_w_room); break;
    case YC_WAIT_CLASH: TRF(out, cap, lead_w_clash, TS("title", t)); return;
    case YC_WAIT_NOW: s = TR(lead_w_now); break;
    case YC_WAIT_TREE: s = TR(lead_w_tree); break;
    case YC_WAIT_LIMIT: s = TR(lead_w_limit); break;
    case YC_WAIT_WORK: s = fixing ? TR(lead_w_fixing) : TR(lead_w_work); break;
    case YC_WAIT_JUDGE: s = lead ? TR(lead_w_judge_lead) : TR(lead_w_judge); break;
    case YC_WAIT_STUCK: s = lead ? TR(lead_w_stuck_lead) : TR(lead_w_stuck); break;
    case YC_WAIT_LOOK: s = TR(lead_w_look); break;
    case YC_WAIT_MERGE: s = TR(lead_w_merge); break;
    case YC_WAIT_HELD: s = TR(lead_w_held); break;
    case YC_WAIT_PAUSE: s = TR(lead_w_pause); break;
    default: break;
    }
    yb_snprintf(out, cap, "%s", s);
}

bool lead_can_open(int64_t thread) { return thread > 0 && model_thread(thread) != NULL; }

void lead_show_thread(int64_t thread) {
    if (!lead_can_open(thread)) return;
    ui_select_thread(thread);
    ui_side_picked(&LP.side);
}

void lead_show_said(int64_t thread, int seq) {
    ui_thread *t = model_thread(thread);
    if (!t) return;
    lead_show_thread(thread);
    if (seq > 0) ui_chat_reveal(t, seq);
}

void lead_show_changes(int64_t thread) {
    ui_thread *t = model_thread(thread);
    if (!t) return;
    lead_show_thread(thread);
    const ui_tree *own = model_tree_own(t);   /* all it changed there since it began; one that goes on in another's: its last turn */
    if (own) { ui_tree_changes(t, own); return; }
    const int turn = t->review.turn > 0 ? t->review.turn : t->turns;
    if (ui_lay()->thread_page) ui_panel_show_changes(t, turn);
    else { ui_show_changes(t, turn); ui_tab_open_diff(t->id, t->root); }
}

void lead_tell_keeper(const lead_view *v, const char *text) {
    if (v->l && v->l->keeper) ui_cmd(CMD_PROMPT, 0, v->l->keeper, text, NULL, 0, 0);
}

void lead_ask_merge(const lead_view *v, const int64_t *item, int n) {
    yb_buf b = { 0 };
    for (int i = 0; i < n; i++) {
        char one[32];
        yb_snprintf(one, sizeof one, "%s%lld", i ? ", #" : "", (long long)item[i]);
        yb_buf_puts(&b, one);
    }
    const size_t cap = b.len + 200;
    char *ids = yb_buf_take(&b), *text = yb_calloc(1, cap);
    TRF(text, cap, lead_merge_words, TS("ids", ids));
    lead_tell_keeper(v, text);
    free(text);
    free(ids);
}

void lead_head(cui_ctx *ui, const char *text, int n, int tone) {
    char s[96];
    if (n > 0) yb_snprintf(s, sizeof s, "%s %d", text, n);
    kit_text(ui, n > 0 ? s : text, .small = true, .medium = true, .tone = tone, .nowrap = true);
}

typedef struct { char s[300]; bool hovered; } link_paint;
static void paint_link(cui_ctx *ui, cui_rect r, void *user) {
    const link_paint *l = user;
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ r.x, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) }, kit_c(l->hovered ? kit_pal()->text : kit_pal()->text_muted), l->s, -1);
}

bool lead_link(cui_ctx *ui, const char *id, const char *text) {
    link_paint l;
    memset(&l, 0, sizeof l);
    yb_snprintf(l.s, sizeof l.s, "%s", text);
    l.hovered = kit_hovering(ui, id);
    if (l.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
    return kit_painted(ui, id, CUI_PX(cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, l.s, -1).width + 2), CUI_PX(20), paint_link, &l, sizeof l).clicked;
}

/* ---- how the list goes ---- */

static void head(cui_ctx *ui, const lead_view *v) {
    const bool inner = LP.view >= LEAD_ITEM, asked = lead_sent(ui, v, 0);   /* asked: something of the list itself, not answered yet */
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(KIT_TOP_BAR), .pad_left = inner ? 8 : 12, .pad_right = 8, .gap = 6, .align = CUI_ALIGN_CENTER) {
        if (inner) {
            if (ui_icon_button(ui, "ld-back", ICON_BACK, KIT_BUTTON, TR(lead_back))) LP.view = LP.from;
            kit_text(ui, LP.view == LEAD_SET ? TR(lead_settings) : TR(lead_title), .medium = true, .nowrap = true);
        } else {
            if (v->whole) cui_box(ui, .max_width = 220, .pad_right = 6) { kit_text(ui, v->p->name ? v->p->name : "", .medium = true, .nowrap = true); }
            const char *tabs[] = { TR(lead_tab_list), TR(lead_tab_log) };
            int at = LP.view;
            if (kit_segmented(ui, "ld-tabs", tabs, 2, &at)) lead_show(at);
        }
        if (ui_lay()->own_bars) ui_drag_area(ui, "drag-lead", CUI_FILL);
        else cui_box(ui, .width = CUI_FILL) {}
        if (!inner && v->l && v->l->keeper) {
            if (v->l->pause == YC_LEAD_PAUSED) { if (kit_button(ui, "ld-go", TR(lead_go_on), KIT_BUTTON_PRIMARY, !asked)) ui_lead_send(v->project, YC_LEADCMD_PAUSE, 0, 0, NULL); }
            else if (v->l->mode != YC_LEAD_HAND && !v->l->pause && kit_button_ex(ui, "ld-stop", TR(lead_stop), KIT_BUTTON_GHOST, !asked, TR(lead_stop_tip)))
                ui_lead_send(v->project, YC_LEADCMD_PAUSE, 0, 1, NULL);
        }
        const ui_work *w = LP.view == LEAD_ITEM ? ui_work_in(v->list, LP.item) : NULL;   /* (one that is over: what there is to do with it is at its foot) */
        if (w) kit_dropdown(ui, "ld-more", .icon = CUI_ICON_ELLIPSIS, .tip = TR(common_more), .placement = CUI_PLACE_BOTTOM_END, .width = 200) { lead_menu(ui, v, w); }
        if (!inner && ui_icon_button(ui, "ld-set", ICON_GEAR, KIT_BUTTON, TR(lead_settings))) lead_show(LEAD_SET);
        if (!v->whole && ui_icon_button(ui, "ld-close", ICON_CLOSE, KIT_BUTTON, TR(lead_close))) LP.side.shut = true;
    }
    kit_separator(ui);
}

static void no_keeper(cui_ctx *ui, const lead_view *v) {   /* at the top of a list that has none */
    LEAD_CARD(ui) {
        kit_text(ui, TR(lead_no_keeper_title), .medium = true, .fill = true);
        kit_text(ui, TR(lead_no_keeper_says), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
        cui_row(ui, .width = CUI_FILL) { if (kit_button(ui, "ld-make", TR(lead_make_keeper), KIT_BUTTON_PRIMARY, true)) ui_lead_make_keeper(v->project); }
    }
}

static void strip(cui_ctx *ui, const lead_view *v) {   /* by hand or automatic; today's; in a line what that means now */
    const bool keeper = v->l && v->l->keeper;
    if (v->whole && !keeper) cui_box(ui, .width = CUI_FILL, .pad_x = LEAD_PAD, .pad_top = 14, .pad_bottom = 4) { no_keeper(ui, v); }
    cui_column(ui, .width = CUI_FILL, .pad_x = LEAD_PAD, .pad_top = 10, .gap = 6) {
        cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
            const char *modes[] = { TR(lead_mode_hand), TR(lead_mode_auto) };
            int at = keeper && v->l->mode != YC_LEAD_HAND;
            cui_box(ui, .id = "ld-modes", .opacity = keeper ? 1.0f : 0.5f) {
                cui_push_disabled(ui, !keeper || lead_sent(ui, v, 0));
                if (kit_segmented(ui, "ld-mode", modes, 2, &at)) ui_lead_send(v->project, YC_LEADCMD_MODE, 0, at ? YC_LEAD_AUTO : YC_LEAD_HAND, NULL);
                cui_pop_disabled(ui);
            }
            cui_box(ui, .width = CUI_FILL) {}
            char s[80], n[40], k[24];
            TRF(n, sizeof n, lead_today, TN("n", v->list ? v->list->done : 0));
            kit_count_text(k, sizeof k, v->list ? (long long)v->list->tokens : 0);
            lead_join(s, sizeof s, n, v->list && v->list->tokens ? k : "");
            if (v->list && (v->list->done || v->list->tokens)) {
                if (kit_link(ui, "ld-today", s)) lead_show(LEAD_LOG);
                kit_tooltip(ui, TR(lead_see_log), UI_K_NONE);
            }
        }
        const char *says = !keeper ? v->whole ? NULL : v->l && v->l->mode == YC_LEAD_HAND ? TR(lead_by_hand_says) : TR(lead_first_message) : v->l->pause == YC_LEAD_PAUSED ? TR(lead_stopped_by_you) : v->l->mode == YC_LEAD_HAND ? TR(lead_by_hand_says) : NULL;
        if (says) kit_text(ui, says, .small = true, .tone = KIT_TONE_MUTED, .fill = true);
    }
}

/* ---- one added at the panel's foot ---- */

static struct { char text[LEAD_SAY_CAP], sent[LEAD_SAY_CAP]; int64_t project, in; int seq; } ADD;   /* in: a group's member chosen, 0 not; sent: kept until the core has it */

static bool test_go;         /* self test: as if Enter was pressed in it */
void ui_lead_test_type(const char *text) { yb_snprintf(ADD.text, sizeof ADD.text, "%s", text); test_go = true; }
void ui_lead_test_lost(const char *text) { yb_snprintf(ADD.sent, sizeof ADD.sent, "%s", text); ADD.text[0] = 0; ADD.seq = -1; }
const char *ui_lead_test_typed(void) { return ADD.text; }
static cui_rect test_members[3];   /* the button; the first two in its menu */
cui_rect ui_lead_test_member(int at) { return test_members[at < 2 ? at + 1 : 0]; }

static void adder(cui_ctx *ui, const lead_view *v) {
    if (ADD.project != v->project) { ADD.project = v->project; ADD.in = 0; ADD.text[0] = 0; ADD.seq = 0; }
    int why = 0;
    int64_t item = 0;
    if (ADD.seq && ui_lead_answered(ADD.seq, &why, &item)) {
        ADD.seq = 0;
        if (why && !ADD.text[0]) memcpy(ADD.text, ADD.sent, sizeof ADD.text);   /* (not taken: given back) */
        if (!why) lead_list_seek(item);
    }
    if (ADD.seq) cui_request_wakeup(ui, 1);
    kit_separator(ui);
    cui_row(ui, .width = CUI_FILL, .pad_x = LEAD_PAD, .pad_y = 9, .gap = 6, .align = CUI_ALIGN_CENTER) {
        if (v->group && v->p->nmembers) {
            const char *in = "";
            for (int i = 0; i < v->p->nmembers; i++) if (v->p->members[i].id == ADD.in || (!ADD.in && !i)) in = v->p->members[i].name;
            if (!ADD.in) ADD.in = v->p->members[0].id;
            cui_box(ui, .id = "ld-in-box")
            kit_dropdown(ui, "ld-in", .label = in, .tip = TR(lead_add_in), .placement = CUI_PLACE_TOP_START, .width = 220) {
                for (int i = 0; i < v->p->nmembers; i++) {
                    cui_push_id_int(ui, i);
                    cui_box(ui, .id = "in", .width = CUI_FILL) { if (kit_menu_item(ui, v->p->members[i].name ? v->p->members[i].name : "", .checked = v->p->members[i].id == ADD.in)) ADD.in = v->p->members[i].id; }
                    if (i < 2) test_members[i + 1] = cui_get_rect(ui, cui_make_id(ui, "in"));
                    cui_pop_id(ui);
                }
            }
            test_members[0] = cui_get_rect(ui, cui_make_id(ui, "ld-in-box"));
        }
        bool go = test_go;
        test_go = false;
        cui_box(ui, .width = CUI_FILL) { go |= (kit_input(ui, "ld-add", ADD.text, sizeof ADD.text, .framed = true, .placeholder = TR(lead_add), .height = 28) & CUI_SUBMITTED) != 0; }
        if (ADD.text[0]) go |= kit_button(ui, "ld-add-go", TR(lead_send), KIT_BUTTON_PRIMARY, !ADD.seq);
        if (go && !ADD.seq && ADD.text[strspn(ADD.text, " \t")]) {
            memcpy(ADD.sent, ADD.text, sizeof ADD.sent);
            ADD.seq = ui_work_add(v->project, v->group ? ADD.in : 0, ADD.text, NULL, 0, false);
            ADD.text[0] = 0;
        }
    }
}

/* ---- the panel ---- */

static void panel(cui_ctx *ui, const lead_view *v) {
    if (LP.view == LEAD_ITEM && LP.item <= 0) LP.view = LEAD_LIST;
    head(ui, v);
    float seen = 1;   /* a view switched to fades in: each its own ease, the shown one's opacity */
    for (int i = 0; i < LEAD_VIEWS; i++) {
        cui_push_id_int(ui, i);
        const float k = kit_ease_progress(ui, "ld-view", LP.view == i);
        cui_pop_id(ui);
        if (i == LP.view) seen = k;
    }
    cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .justify = CUI_JUSTIFY_CENTER) {
        cui_column(ui, .id = "ld-body", .width = CUI_FILL, .height = CUI_FILL, .max_width = v->whole ? LEAD_WIDE : 0, .clip = true, .opacity = 0.35f + 0.65f * seen) {
            if (LP.view == LEAD_ITEM) lead_item(ui, v, LP.item);
            else if (LP.view == LEAD_LOG) lead_log(ui, v);
            else if (LP.view == LEAD_SET) lead_settings(ui, v);
            else { strip(ui, v); lead_list(ui, v); adder(ui, v); }
        }
    }
}

typedef struct { ui_thread *t; lead_view v; } shown;

static void its_conversation(cui_ctx *ui, void *user) {
    const shown *s = user;
    drawing = s->v.project;
    page_v = &s->v;
    ui_conversation_of(ui, s->t, true);
    page_v = NULL;
    drawing = 0;
}
static void its_panel(cui_ctx *ui, void *user) { panel(ui, &((const shown *)user)->v); }

void ui_lead_page(cui_ctx *ui, ui_thread *t) {
    shown s = { t, { .project = t->project, .p = model_project(t->project) } };
    s.v.l = ui_lead_of(s.v.project);
    s.v.hand = ui_lead_by_hand(s.v.l);
    s.v.group = s.v.p->group;
    s.v.whole = t->is_draft && !t->draft_keeps;
    s.v.list = ui_lead_list_use(s.v.project, NULL);
    at_project(s.v.project);
    if (s.v.whole) {
        LP.side.covering = false;
        cui_column(ui, .id = "lead-whole", .width = CUI_FILL, .height = CUI_FILL) { panel(ui, &s.v); }
        return;
    }
    ui_side_come(ui, &LP.side, s.v.project);
    ui_side_page(ui, &LP.side, "lead-page", its_conversation, its_panel, &s);
}

void ui_lead_header(cui_ctx *ui) {   /* in the conversation's header: the panel's toggle (what waits while that is away: leadbar.c) */
    if (ui_icon_toggle(ui, "h-lead", ICON_LIST, KIT_BUTTON, TR(lead_title), ui_lead_panel_open())) ui_lead_panel_toggle();
}

void ui_lead_forget(void) {
    at_project(0);
    memset(&ADD, 0, sizeof ADD);
    lead_list_forget();
    lead_cards_forget();
    lead_bar_forget();
    lead_item_forget();
    lead_log_forget();
    lead_dialogs_forget();
}

/* ---- self test ---- */
int ui_lead_test_view(int64_t *item) { if (item) *item = LP.item; return LP.view; }
void ui_lead_test_show(int view, int64_t item) { if (item) lead_show_item(item); else lead_show(view); }
char ui_lead_test_drew(void) { return LP.side.drew; }
