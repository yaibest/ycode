/* The rows of ycode's own tools in a conversation (plan 25, docs/design/agent/own-tools.md OT4, OT6, OT7): what was done and
 * to which conversation, not the tool's name. A row that is about a conversation goes to it, in the panel beside this one,
 * when clicked; its chevron opens what went in and what came out, as any tool's. A thread sent out is a card, how it does now
 * read from the thread itself; more than UI_SENT_APART in a row are one card. A list opens as rows to click.
 *
 * What a row is about: client/owntool.h, from what the core wrote when the call came, or an older row's words. A thing that
 * is gone has the name it had then, dim, and the row only opens. */
#include "ui/views/chat_internal.h"
#include "client/res.h"
#include <string.h>
#include <stdlib.h>

#define KEPT 64          /* rows read, kept for their item's version: more than a screen of them; the least used goes */
#define LIST_SHOWN 8     /* a list's rows in view, the rest scroll */
#define SENT_SHOWN 6
#define NAME_SHOWN 96    /* bytes of a title inside a row's words; longer is cut (the tooltip has it whole) */

typedef struct { int64_t thread; int seq; uint64_t ver; unsigned used; bool ok; int lines; yc_own o; } slot;
static slot kept[KEPT];
static unsigned clock_;

static const slot *read_of(const ui_thread *t, const ui_item *it) {   /* NULL: not one of them, or its content is not here */
    static slot loose;
    if (!it->own || !it->loaded) return NULL;
    slot *s = &kept[0];
    for (int i = 0; t && i < KEPT; i++) {
        if (kept[i].thread == t->id && kept[i].seq == it->seq && kept[i].used) {
            s = &kept[i];
            if (s->ver == it->ver) { s->used = ++clock_; return s->ok ? s : NULL; }
            break;
        }
        if (kept[i].used < s->used) s = &kept[i];
    }
    if (!t) s = &loose;   /* (a test's: no thread to keep it by) */
    s->thread = t ? t->id : 0;
    s->seq = it->seq;
    s->ver = it->ver;
    s->used = ++clock_;
    s->ok = yc_own_read(it->title, it->input, it->output, it->detail, &s->o);
    s->lines = s->ok && (s->o.tool == YC_OWN_ROLES || s->o.tool == YC_OWN_PROJECTS) ? yc_own_lines(it->output) : 0;
    return s->ok ? s : NULL;
}

/* a title in a row's words */
static void name_of(char *out, size_t cap, const yc_own *o, const ui_thread *x) {
    const char *s = x && x->title && *x->title ? x->title : o->name;
    if (!*s) {
        if (o->thread > 0) TRF(out, cap, chat_own_nth, TN("n", (int)o->thread));
        else out[0] = 0;
        return;
    }
    size_t n = strcspn(s, "\n"), k = n > NAME_SHOWN ? yb_utf8_cut(s, n, NAME_SHOWN) : n;
    yb_snprintf(out, cap, "%.*s%s", (int)k, s, k < strlen(s) ? "\xe2\x80\xa6" : "");
}

static void first_line(char *out, size_t cap, const char *s) {
    if (!s) s = "";
    s += strspn(s, " \n\r\t");
    size_t n = strcspn(s, "\r\n");
    if (n >= cap) n = yb_utf8_cut(s, n, cap - 1);
    memcpy(out, s, n);
    out[n] = 0;
}

static const char *end_word(const char *end) {
    return !strcmp(end, "done") ? TR(chat_card_end_done) : !strcmp(end, "error") ? TR(chat_card_end_error) : !strcmp(end, "stopped") ? TR(chat_card_end_stopped)
         : !strcmp(end, "waiting") ? TR(chat_card_end_waiting) : !strcmp(end, "late") ? TR(chat_own_end_late) : "";
}

/* now, done, failed; those with a name in them are filled by TS("name") */
typedef struct { int now, done, fail; } words;
static const words WORDS[YC_OWN_COUNT] = {
    [YC_OWN_READ] = { TR_chat_own_read_now, TR_chat_own_read_done, TR_chat_own_read_fail },
    [YC_OWN_START] = { TR_chat_own_start_now, TR_chat_own_start_done, TR_chat_own_start_fail },
    [YC_OWN_SEND] = { TR_chat_own_send_now, TR_chat_own_send_done, TR_chat_own_send_fail },
    [YC_OWN_WAIT] = { TR_chat_own_wait_now, TR_chat_own_wait_done, TR_chat_own_wait_fail },
    [YC_OWN_STOP] = { TR_chat_own_stop_now, TR_chat_own_stop_done, TR_chat_own_stop_fail },
    [YC_OWN_TELL] = { TR_chat_own_tell_now, TR_chat_own_tell_done, TR_chat_own_tell_fail },
    [YC_OWN_THREADS] = { TR_chat_own_threads_now, TR_chat_own_threads_done, TR_chat_own_threads_fail },
    [YC_OWN_ROLES] = { TR_chat_own_roles_now, TR_chat_own_roles_done, TR_chat_own_roles_fail },
    [YC_OWN_PROJECTS] = { TR_chat_own_projects_now, TR_chat_own_projects_done, TR_chat_own_projects_fail },
    [YC_OWN_WORKTREE] = { TR_chat_own_worktree_now, TR_chat_own_worktree_done, TR_chat_own_worktree_fail },
};

static bool failed(const ui_item *it, const yc_own *o) {
    if (o->tool == YC_OWN_WAIT && o->thread) return false;   /* (its error is how that thread's turn ended) */
    return it->status == CUI_TASK_FAILED || !strcmp(o->end, "error");
}

bool ui_own_phrase(const ui_thread *t, const ui_item *it, kit_tool_row *rp) {
    const slot *s = read_of(t, it);
    if (!s || (!WORDS[s->o.tool].now && !ui_ownsrv_is(s->o.tool) && !ui_ownbot_is(s->o.tool))) return false;
    const yc_own *o = &s->o;
    const words *w = &WORDS[o->tool];
    const ui_thread *x = o->thread ? model_thread(o->thread) : NULL;
    bool running = it->status == CUI_TASK_RUNNING || it->status == CUI_TASK_PENDING, bad = !running && failed(it, o);
    if (ui_ownsrv_is(o->tool) || ui_ownbot_is(o->tool)) {
        rp->shimmer = it->status == CUI_TASK_RUNNING;
        if (ui_ownsrv_is(o->tool)) ui_ownsrv_phrase(it, o, running, bad, rp);
        else ui_ownbot_phrase(it, o, running, bad, rp);
        return true;
    }
    bool list = o->tool == YC_OWN_THREADS || o->tool == YC_OWN_ROLES || o->tool == YC_OWN_PROJECTS;
    char name[NAME_SHOWN + 32];
    name_of(name, sizeof name, o, x);
    rp->icon = list ? KIT_TK_LIST : o->tool == YC_OWN_WORKTREE ? KIT_TK_OTHER : KIT_TK_AGENT;
    rp->shimmer = it->status == CUI_TASK_RUNNING;
    rp->mark = running ? 1 : bad || (o->tool == YC_OWN_WAIT && !strcmp(o->end, "error")) ? 3 : o->thread && !x ? 4 : 2;   /* (4: dim, the thread is gone) */
    rp->verb[0] = rp->arg[0] = rp->meta[0] = 0;
    const int id = running ? w->now : bad ? w->fail : w->done;
    int n = o->tool == YC_OWN_THREADS ? o->nthreads + o->more : s->lines;
    yc_tr_fmt(rp->verb, sizeof rp->verb, id, 2, (const yc_targ[]){ TS("name", name), TN("n", n) });
    if (bad) {   /* why, without what the verb says already */
        static const char again[] = "The worktree could not be made: ";   /* (core/mcp/treetool.c) */
        const char *why = it->output ? it->output : "";
        first_line(rp->arg, sizeof rp->arg, strncmp(why, again, sizeof again - 1) ? why : why + sizeof again - 1);
    }
    else if (o->tool == YC_OWN_SEND || o->tool == YC_OWN_TELL) first_line(rp->arg, sizeof rp->arg, o->line);
    else if (o->tool == YC_OWN_START) first_line(rp->arg, sizeof rp->arg, name[0] ? name : o->line);
    else if (!list) first_line(rp->arg, sizeof rp->arg, name[0] || o->tool != YC_OWN_WORKTREE ? name : o->line);   /* (one being asked about: as it is to be named) */
    if (!running && !bad && (o->tool == YC_OWN_WAIT || o->tool == YC_OWN_TELL)) {
        char took[32] = "";
        if (o->ms >= 1000) kit_duration_text(took, sizeof took, (int)(o->ms / 1000));
        const char *end = o->tool == YC_OWN_WAIT ? end_word(o->end) : "";
        yb_snprintf(rp->meta, sizeof rp->meta, "%s%s%s", took, took[0] && *end ? " \xc2\xb7 " : "", end);
    }
    return true;
}

/* ---- self test ---- */
const char *ui_own_test_meta(const ui_item *it, char *out, size_t cap) {
    kit_tool_row rp;
    memset(&rp, 0, sizeof rp);
    ui_own_phrase(NULL, it, &rp);
    yb_snprintf(out, cap, "%s", rp.meta);
    return out;
}
static struct { int cards, many, rows, listed, buttons; char last[300]; } T;
int ui_chat_test_sent_cards(void) { return T.cards; }
static bool sent_meta;
bool ui_chat_test_sent_card_meta(void) { return sent_meta; }   /* a card showed its time or tokens */
void ui_own_test_counts(int *many, int *rows, int *listed) { *many = T.many; *rows = T.rows; *listed = T.listed; T.many = T.rows = T.listed = 0; }
const char *ui_own_test_last(void) { return T.last; }
static struct { int64_t thread; int seq; bool chevron; } test_click;
void ui_own_test_click(int64_t thread, int seq, bool chevron) { test_click.thread = thread; test_click.seq = seq; test_click.chevron = chevron; }
static struct { int64_t thread; int seq; } test_hover;   /* that row as if the pointer were on it, its buttons shown */
void ui_own_test_hover(int64_t thread, int seq) { test_hover.thread = thread; test_hover.seq = seq; T.buttons = 0; }
int ui_own_test_buttons(void) { return T.buttons; }
static bool tested(const ui_thread *t, const ui_item *it, bool chevron) {
    if (test_click.thread != t->id || test_click.seq != it->seq || test_click.chevron != chevron || !it->seq) return false;
    test_click.thread = 0;
    return true;
}

/* ---- the lists ---- */

typedef void (*row_fn)(cui_ctx *ui, ui_thread *t, const slot *s, const ui_item *it, int k);

/* rows of KIT_TREE_ROW, only those in view built */
static void rows(cui_ctx *ui, const char *id, ui_thread *t, const slot *s, const ui_item *it, int n, int shown, row_fn row) {
    cui_scroll_info si = cui_scroll_get(ui, id);
    float h = (float)(n < shown ? n : shown) * KIT_TREE_ROW;
    int first = (int)(si.y / KIT_TREE_ROW) - 1, last = (int)((si.y + h) / KIT_TREE_ROW) + 2;
    if (first < 0) first = 0;
    if (first > n) first = n;
    if (last > n) last = n;
    cui_scroll(ui, .id = id, .width = CUI_FILL, .height = CUI_PX(h)) {
        if (first) cui_box(ui, .width = CUI_FILL, .height = CUI_PX((float)first * KIT_TREE_ROW)) {}
        for (int k = first; k < last; k++) {
            cui_push_id_int(ui, k);
            row(ui, t, s, it, k);
            cui_pop_id(ui);
            T.listed++;
        }
        if (last < n) cui_box(ui, .width = CUI_FILL, .height = CUI_PX((float)(n - last) * KIT_TREE_ROW)) {}
    }
}

static void thread_row(cui_ctx *ui, ui_thread *t, ui_thread *x, const char *otherwise) {   /* x NULL: gone */
    ui_list_row r;
    memset(&r, 0, sizeof r);
    ui_thread *host = ui_chat_host(t);
    if (x) ui_list_row_of(&r, x);
    else { yb_snprintf(r.title, sizeof r.title, "%s", otherwise); r.dim = true; }
    r.selected = x && host->sub_view == x->id;
    if (ui_list_row_draw(ui, "row", &r).clicked && x && x != host && x != t) ui_chat_beside(t, x->id);
}

void ui_own_thread_row(cui_ctx *ui, ui_thread *t, int64_t id, const char *otherwise) { thread_row(ui, t, model_thread(id), otherwise); }

static void listed_thread(cui_ctx *ui, ui_thread *t, const slot *s, const ui_item *it, int k) {
    (void)it;
    char gone[64];
    TRF(gone, sizeof gone, chat_own_nth, TN("n", (int)s->o.threads[k]));
    thread_row(ui, t, model_thread(s->o.threads[k]), gone);
}

static void listed_role(cui_ctx *ui, ui_thread *t, const slot *s, const ui_item *it, int k) {
    (void)t; (void)s;
    size_t n = 0;
    const char *l = yc_own_line(it->output, k, &n);
    if (!l) return;
    yc_own_who w;
    yc_own_who_read(l, n, &w);
    ui_list_row r;
    memset(&r, 0, sizeof r);
    yb_snprintf(r.title, sizeof r.title, "%s", w.name);
    yb_snprintf(r.agent, sizeof r.agent, "%s", w.id);
    yb_snprintf(r.what, sizeof r.what, "%s", w.what);
    const ui_role *is = w.role ? ui_role_find(w.id) : NULL;
    if (is) r.role = *is;
    if (ui_list_row_draw(ui, "row", &r).clicked) ui_settings_open(w.role ? SET_PAGE_ROLES : SET_PAGE_AGENTS);
}

static void listed_project(cui_ctx *ui, ui_thread *t, const slot *s, const ui_item *it, int k) {
    (void)t; (void)s;
    size_t n = 0;
    const char *l = yc_own_line(it->output, k, &n);
    if (!l) return;
    yc_own_project p;
    yc_own_project_read(l, n, &p);
    ui_list_row r;
    memset(&r, 0, sizeof r);
    r.folder = true;
    yb_snprintf(r.title, sizeof r.title, "%s", p.name);
    yb_snprintf(r.what, sizeof r.what, "%s", p.folder);
    r.dim = !model_project(p.id);
    if (ui_list_row_draw(ui, "row", &r).clicked && !r.dim) ui_open_project(p.id);
}

static void listed_server(cui_ctx *ui, ui_thread *t, const slot *s, const ui_item *it, int k) { (void)t; (void)it; ui_ownsrv_host_row(ui, &s->o, k); }

/* an opened row: its list, the words the agent got under it; or, of the others, those at once */
static void opened(cui_ctx *ui, ui_thread *t, ui_item *it, const slot *s) {
    const yc_own *o = &s->o;
    int n = o->tool == YC_OWN_THREADS ? o->nthreads : o->tool == YC_OWN_SSH_HOSTS ? o->nsrvs : s->lines;
    row_fn row = o->tool == YC_OWN_THREADS ? listed_thread : o->tool == YC_OWN_ROLES ? listed_role : o->tool == YC_OWN_PROJECTS ? listed_project
               : o->tool == YC_OWN_SSH_HOSTS ? listed_server : NULL;
    if (!row || !n) { ui_chat_tool_body(ui, t, it); if (ui_ownsrv_is(o->tool)) ui_ownsrv_links(ui, o); return; }
    int64_t raw = -ui_chat_item_key(t, it) - 2000000011LL;
    bool open = ui_chat_item_open(raw, false);
    cui_column(ui, .width = CUI_FILL, .pad_left = 26, .gap = 6) {
        rows(ui, "own-list", t, s, it, n, LIST_SHOWN, row);
        cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_CENTER) {
            if (o->more > 0) {
                char more[64];
                TRF(more, sizeof more, chat_own_more, TN("n", o->more));
                kit_text(ui, more, .small = true, .tone = KIT_TONE_DIM);
            }
            if (kit_link(ui, "own-raw", TR(chat_own_raw))) ui_chat_item_toggle(raw, open, cui_time(ui));
        }
    }
    if (open) ui_chat_tool_body(ui, t, it);
}

/* ---- threads sent out ---- */

static void state_of(const ui_thread *x, char *out, size_t cap) {   /* "Codex · running · 3:14 · 40k tokens" */
    const ui_agent *a = x->agent ? model_agent(x->agent) : NULL;
    bool busy = ui_thread_busy(x), making = x->wt_state == YC_WT_PREPARING;
    char turns[48] = "", more[80] = "";
    ui_chat_agent_meta(more, sizeof more, busy && !making && x->started > 0 ? (int)(yb_now() - x->started) : -1, x->used);
    if (more[0]) sent_meta = true;
    TRF(turns, sizeof turns, chat_sent_turns, TN("n", x->turn_count));
    const char *how = making ? TR(chat_own_making) : x->pending ? TR(chat_sent_waiting) : busy ? TR(chat_sub_running) : x->status == TH_ERROR ? TR(chat_card_end_error)
                    : x->turn_count > 1 ? turns : TR(chat_card_end_done);
    yb_snprintf(out, cap, "%s%s%s%s%s", a && a->name ? a->name : "", a && a->name ? " \xc2\xb7 " : "", how, more[0] ? " \xc2\xb7 " : "", more);
}

/* its card: its title, how it does; what it was given (not twice: a short task is its title); where it works, what it changed, and to that; a click on the title:
 * its conversation, beside this one */
static void sent_card(cui_ctx *ui, ui_thread *t, ui_item *it, const yc_own *o, ui_thread *x) {
    ui_thread *host = ui_chat_host(t);
    bool busy = ui_thread_busy(x), goes = x != host && x != t;
    kit_tool_row rp;
    memset(&rp, 0, sizeof rp);
    yb_snprintf(rp.verb, sizeof rp.verb, "%s", x->title && *x->title ? x->title : TR(common_thread));
    state_of(x, rp.meta, sizeof rp.meta);
    rp.icon = KIT_TK_AGENT;
    rp.mark = x->pending ? 5 : busy ? 1 : x->status == TH_ERROR ? 3 : 2;
    const ui_role *role = x->role ? ui_role_find(x->role) : NULL;
    if (role) ui_role_kit_avatar(role, &rp.av);
    rp.shimmer = busy;
    rp.now = kit_anim_time(ui);
    rp.chevron = goes;
    rp.angle = host->sub_view == x->id ? 1.5707963f : 0;
    rp.hovered = goes && kit_hovering(ui, "row");
    if (busy) { kit_wake_anim(ui, 0); cui_request_wakeup(ui, 1); }   /* (its sweep; its time counts) */
    cui_box(ui, .width = CUI_FILL, .radius = 8, .pad_x = 6, .pad_y = 6, .gap = 2, .border = 1, .border_color = kit_c(kit_pal()->border)) {
        if ((kit_painted(ui, "row", CUI_FILL, CUI_PX(KIT_TREE_ROW), kit_tool_row_paint, &rp, sizeof rp).clicked || tested(t, it, false)) && goes) ui_chat_beside(t, x->id);
        if (rp.hovered) { cui_set_cursor(ui, CUI_CURSOR_HAND); kit_tooltip(ui, host->sub_view == x->id ? TR(chat_own_close) : TR(chat_agent_open), 0); }
        if (o->line[0] && strcmp(o->line, rp.verb)) cui_row(ui, .width = CUI_FILL, .pad_left = 40, .pad_right = 8) { kit_text(ui, o->line, .small = true, .tone = KIT_TONE_MUTED, .nowrap = true, .fill = true); }
        char files[96] = "";
        if (x->review.turn > 0 && x->review.files > 0) TRF(files, sizeof files, chat_card_files, TN("n", x->review.files));
        const char *branch = x->worktree && x->branch ? x->branch : NULL;
        bool changes = x->turns > 0 && !x->pending && x->wt_state != YC_WT_PREPARING;
        if (branch || files[0] || changes || busy)
            cui_row(ui, .width = CUI_FILL, .pad_left = 40, .pad_right = 2, .gap = 10, .align = CUI_ALIGN_CENTER) {
                if (branch) kit_text(ui, branch, .small = true, .mono = true, .tone = KIT_TONE_DIM, .nowrap = true);
                if (files[0]) kit_text(ui, files, .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
                cui_spacer(ui);
                if (changes && kit_link(ui, "changes", TR(chat_own_changes))) { ui_show_changes(x, x->turns); ui_tab_open_diff(x->id, x->root); }
                if (busy && kit_link(ui, "stop", TR(chat_own_stop))) ui_stop_thread(x);
            }
    }
    T.cards++;
    yb_snprintf(T.last, sizeof T.last, "%s|%s|%s", rp.verb, rp.meta, o->line);
}

static void sent_row(cui_ctx *ui, ui_thread *t, const slot *s, const ui_item *head, int k) {
    (void)s;
    const ui_item *it = head + k;
    const slot *is = read_of(t, it);
    char name[200] = "", line[260];
    if (is) name_of(name, sizeof name, &is->o, NULL);
    kit_tool_row rp;
    memset(&rp, 0, sizeof rp);
    if (is && ui_own_phrase(t, it, &rp)) yb_snprintf(line, sizeof line, "%s %s", rp.verb, rp.arg);
    else yb_snprintf(line, sizeof line, "%s", name);
    thread_row(ui, t, is && is->o.thread ? model_thread(is->o.thread) : NULL, line);
}

void ui_own_sent_many(cui_ctx *ui, ui_thread *t, int head, int n) {
    int running = 0;
    for (int i = head; i < head + n; i++) {
        const slot *s = read_of(t, &t->items[i]);
        const ui_thread *x = s && s->o.thread ? model_thread(s->o.thread) : NULL;
        running += x && ui_thread_busy(x);
    }
    kit_tool_row rp;
    memset(&rp, 0, sizeof rp);
    TRF(rp.verb, sizeof rp.verb, chat_own_sent_many, TN("n", n));
    if (running) TRF(rp.meta, sizeof rp.meta, chat_sent_running, TN("n", running));
    rp.icon = KIT_TK_AGENT;
    rp.mark = running ? 1 : 2;
    if (running) cui_request_wakeup(ui, 1);
    cui_box(ui, .width = CUI_FILL, .radius = 8, .pad_x = 6, .pad_y = 6, .gap = 2, .border = 1, .border_color = kit_c(kit_pal()->border)) {
        kit_painted(ui, "many", CUI_FILL, CUI_PX(KIT_TREE_ROW), kit_tool_row_paint, &rp, sizeof rp);
        cui_column(ui, .width = CUI_FILL, .pad_left = 14) {
            rows(ui, "sent-list", t, NULL, &t->items[head], n, SENT_SHOWN, sent_row);
        }
    }
    T.many++;
    T.cards++;
}

/* ---- back to where it came from (OT11) ---- */

/* To the conversation, and to the row of it that did that: "log" an entry of the servers' activity, "thread" a conversation it
 * sent out. Which row it is comes from the core (RK_OWN_AT), a moment later; none found: the conversation only. */
static struct { int64_t thread; char path[40]; double since; bool asked; } way;
static int64_t way_seq;   /* self test: the row last gone to */
int ui_own_test_way(void) { return (int)way_seq; }

void ui_own_go(int64_t thread, const char *what, int64_t id) {
    if (!model_thread(thread)) return;
    ui_select_thread(thread);
    way.thread = thread;
    yb_snprintf(way.path, sizeof way.path, "%s=%lld", what, (long long)id);
    way.since = yb_now();
    way.asked = false;
    way_seq = 0;
}

void ui_own_frame(void) {
    if (!way.thread) return;
    if (yb_now() - way.since > 10 || M.selected != way.thread) { way.thread = 0; return; }   /* (gone on to another meanwhile) */
    yc_rkey key = { RK_OWN_AT, way.thread, 0, way.path };
    const ui_res *r = ui_res_use(key, YC_PRIO_VISIBLE);
    if (!way.asked && r->blob) { ui_res_refresh(key); r = ui_res_use(key, YC_PRIO_VISIBLE); }   /* (kept from before: the row may be there by now) */
    way.asked = true;
    if (r->state == RS_ERROR && !r->retrying) { way.thread = 0; return; }
    if (!r->blob || r->refreshing) return;
    char *end = NULL;
    long long at = strtoll(r->blob, &end, 10);
    int seq = end && *end == '\t' ? atoi(end + 1) : 0;
    ui_thread *host = model_thread(way.thread), *x = at > 0 ? model_thread(at) : NULL;
    way.thread = 0;
    if (!x || !host || seq <= 0) return;
    if (x != host) host->sub_view = x->id;   /* (its sub-agent's) */
    ui_chat_reveal(x, seq);
    way_seq = seq;
}

float ui_own_height(const ui_item *it, int n) {
    if (it->own == YC_OWN_WORKTREE) return it->status == CUI_TASK_FAILED ? 0 : 14 + 3 * KIT_TREE_ROW;
    if (ui_ownbot_is(it->own)) return it->handed ? 14 + 4 * KIT_TREE_ROW : 0;
    if (it->own != YC_OWN_START) return 0;
    return n > 1 ? 14 + KIT_TREE_ROW + 2 + (float)(n < SENT_SHOWN ? n : SENT_SHOWN) * KIT_TREE_ROW : 14 + KIT_TREE_ROW + 2 * 22;
}

/* ---- a row ---- */

bool ui_own_row(cui_ctx *ui, ui_thread *t, ui_item *it) {
    const slot *s = read_of(t, it);
    if (!s) return false;
    const yc_own *o = &s->o;
    ui_thread *x = o->thread ? model_thread(o->thread) : NULL, *host = ui_chat_host(t);
    if (o->tool == YC_OWN_START && x) { sent_card(ui, t, it, o, x); return true; }
    const ui_tree *w = o->tool == YC_OWN_WORKTREE && o->wt ? model_tree(o->wt, NULL) : NULL;   /* (a sub-agent's row: it is the conversation's) */
    if (w) { ui_tree_card_draw(ui, t, w); T.cards++; return true; }
    kit_tool_row rp;
    memset(&rp, 0, sizeof rp);
    if (!ui_own_phrase(t, it, &rp)) return false;
    if (ui_ownbot_carded(t, o)) {
        T.rows++; T.cards++;
        yb_snprintf(T.last, sizeof T.last, "%s|%s|%s", rp.verb, rp.arg, rp.meta);
        ui_ownbot_card(ui, t, it, o, &rp);
        return true;
    }
    int64_t key = ui_chat_item_key(t, it);
    bool open = ui_chat_tools_open() || ui_chat_item_open(key, false);
    bool goes = x && x != host && x != t && (it->status == CUI_TASK_RUNNING || !failed(it, o));   /* (this one, or the one the panel is beside: here already) */
    bool srv = ui_ownsrv_is(o->tool), bot = ui_ownbot_is(o->tool);
    const char *tip = NULL;
    if (srv || bot) goes = it->status == CUI_TASK_DONE && !failed(it, o) && (srv ? ui_ownsrv_goes(t, o, &tip) : ui_ownbot_goes(t, o, &tip));
    int buttons = srv && !open ? ui_ownsrv_buttons(o) : 0;   /* (open: they are under it) */
    rp.now = kit_anim_time(ui);
    rp.chevron = (it->input && *it->input) || (it->output && *it->output);
    rp.angle = ui_chat_chevron(ui, key, open);
    rp.hovered = kit_hovering(ui, "row");
    if (rp.mark == 1) kit_wake_anim(ui, 0);
    static struct { int64_t key; cui_rect r; } hot;   /* the row hovered, its buttons too: they take the pointer from it */
    cui_vec2 m = cui_mouse_pos(ui);
    bool on_buttons = buttons && hot.key == key && m.x >= hot.r.x && m.x < hot.r.x + hot.r.w && m.y >= hot.r.y && m.y < hot.r.y + hot.r.h;
    if (test_hover.thread == t->id && test_hover.seq == it->seq) on_buttons = buttons > 0;
    rp.hovered |= on_buttons;
    cui_canvas_result r;
    if (buttons && rp.hovered) {
        cui_row(ui, .id = "with-buttons", .width = CUI_FILL, .height = CUI_PX(KIT_TREE_ROW), .align = CUI_ALIGN_CENTER, .gap = 2) {
            r = kit_painted(ui, "row", CUI_FILL, CUI_PX(KIT_TREE_ROW), kit_tool_row_paint, &rp, sizeof rp);
            ui_ownsrv_buttons_draw(ui, o);
        }
        hot.key = key;
        hot.r = cui_get_rect(ui, cui_make_id(ui, "with-buttons"));
        T.buttons = buttons;
    } else r = kit_painted(ui, "row", CUI_FILL, CUI_PX(KIT_TREE_ROW), kit_tool_row_paint, &rp, sizeof rp);
    bool on_chevron = r.mouse.x < r.rect.x + 20, a = tested(t, it, false), b = tested(t, it, true);
    if ((srv || bot) && goes && ((r.clicked && !on_chevron) || a)) { if (srv) ui_ownsrv_go(t, o); else ui_ownbot_go(t, o); }
    else if ((r.clicked && goes && !on_chevron) || (a && goes)) ui_chat_beside(t, x->id);
    else if ((r.clicked || a || b) && rp.chevron) ui_chat_item_toggle(key, open, cui_time(ui));
    if (r.hovered && !on_chevron) {   /* its words whole when they do not fit; else where a click goes */
        float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, rp.verb, -1).width + 6 + cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, rp.arg, -1).width;
        float room = r.rect.w - 48 - (rp.meta[0] ? cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, rp.meta, -1).width + 12 : 0);
        if (goes) cui_set_cursor(ui, CUI_CURSOR_HAND);
        if (o->thread && !x) kit_tooltip(ui, TR(chat_own_gone), 0);
        else if (w > room) kit_tooltip(ui, x && x->title && o->tool != YC_OWN_SEND && o->tool != YC_OWN_TELL ? x->title : rp.arg, 0);
        else if (srv || bot) { if (tip) kit_tooltip(ui, tip, 0); }
        else if (goes) kit_tooltip(ui, host->sub_view == x->id ? TR(chat_own_close) : TR(chat_agent_open), 0);
    }
    if (open && rp.chevron) opened(ui, t, it, s);
    T.rows++;
    yb_snprintf(T.last, sizeof T.last, "%s|%s|%s", rp.verb, rp.arg, rp.meta);
    return true;
}
