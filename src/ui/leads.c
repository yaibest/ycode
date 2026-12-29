/* leads.h */
#include "ui/ui_internal.h"
#include "ui/leads.h"
#include "proto/link.h"
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

/* ---- each in short ---- */

static ui_lead *leads;   /* one for each project that has a list: no more than there are projects */
static int nleads, room;

ui_lead *ui_lead_of(int64_t project) {
    for (int i = 0; i < nleads; i++) if (leads[i].project == project) return &leads[i];
    return NULL;
}
ui_lead *ui_lead_kept_by(int64_t thread) {
    for (int i = 0; thread > 0 && i < nleads; i++) if (leads[i].keeper == thread) return &leads[i];
    return NULL;
}
ui_lead *ui_lead_at(int i) { return i >= 0 && i < nleads ? &leads[i] : NULL; }
bool ui_lead_by_hand(const ui_lead *l) { return !l || !l->keeper || l->mode == YC_LEAD_HAND || l->pause; }

int ui_lead_waiting(const ui_lead *l) { return l && l->yours > l->asked ? l->yours - l->asked : 0; }
int ui_leads_waiting(void) {
    int n = 0;
    for (int i = 0; i < nleads; i++) n += ui_lead_waiting(&leads[i]);
    return n;
}

static const char *called(int why) {
    switch (why) {
    case YC_WAIT_GONE: return TR(lead_w_gone);
    case YC_WAIT_JUDGE: return TR(lead_w_judge);
    case YC_WAIT_STUCK: return TR(lead_w_stuck);
    case YC_WAIT_COMMAND: return TR(lead_w_command);
    case YC_WAIT_HELD: return TR(lead_w_held);
    case YC_WAIT_YES: return TR(lead_w_yes);
    case YC_WAIT_LOOK: return TR(lead_w_look);
    case YC_WAIT_MERGE: return TR(lead_w_merge);
    case YC_WAIT_UNMERGED: return TR(lead_w_unmerged);
    case YC_WAIT_PAUSE: return TR(lead_broken);
    default: return "";
    }
}

bool ui_lead_calls(const ui_lead *l, char *out, size_t cap) {
    out[0] = 0;
    if (!ui_lead_waiting(l)) return false;
    if (!l->since || !*called(l->why)) TRF(out, cap, lead_waits_in, TN("n", l->yours));   /* (only what they did themselves: taken over, halted) */
    else if (!l->title[0]) yb_snprintf(out, cap, "%s", called(l->why));
    else TRF(out, cap, lead_l_says, TS("what", called(l->why)), TS("more", l->title));
    return true;
}

void ui_lead_take(const yc_msg *m) {
    ui_lead *l = ui_lead_of(m->project);
    if (!l) {
        if (nleads == room) {
            room = room ? room * 2 : 8;
            leads = realloc(leads, (size_t)room * sizeof *leads);
            if (!leads) abort();
        }
        l = &leads[nleads++];
        memset(l, 0, sizeof *l);
        l->project = m->project;
    }
    l->keeper = m->thread;
    l->mode = m->i1;
    l->pause = (int)(m->base & YC_LEADF_PAUSE);
    l->rests = (m->base & YC_LEADF_RESTS) != 0;
    l->doing = m->i2;
    l->yours = m->i3;
    l->asked = (int)(m->base >> YC_LEADF_ASKED);
    l->look = (int)m->ver;
    l->left = m->seq;
    l->since = l->call = 0;
    l->why = 0;
    l->title[0] = 0;
    char *e = NULL;
    if (m->s1) l->since = strtoll(m->s1, &e, 10);
    if (e && *e == '\t') l->call = strtoll(e + 1, &e, 10);
    if (e && *e == '\t') l->why = (int)strtol(e + 1, &e, 10);
    if (e && *e == '\t') yb_snprintf(l->title, sizeof l->title, "%s", e + 1);
}

void ui_lead_gone(int64_t project) {
    ui_lead *l = ui_lead_of(project);
    if (!l) return;
    memmove(l, l + 1, (size_t)(&leads[nleads] - (l + 1)) * sizeof *l);
    nleads--;
}

/* ---- as the views read them ---- */

static const char *str(yyjson_val *o, const char *key) { const char *s = yyjson_get_str(yyjson_obj_get(o, key)); return s ? s : ""; }
static int64_t num(yyjson_val *o, const char *key) { return yyjson_get_sint(yyjson_obj_get(o, key)); }
static int small(yyjson_val *o, const char *key) { const int64_t n = num(o, key); return n < 0 ? 0 : n > INT32_MAX ? INT32_MAX : (int)n; }

static int ids(yyjson_val *o, const char *key, int64_t *id, int most) {
    size_t i, n;
    yyjson_val *x;
    int k = 0;
    yyjson_arr_foreach(yyjson_obj_get(o, key), i, n, x) if (k < most) id[k++] = yyjson_get_sint(x);
    return k;
}

static ui_work_who who_of(yyjson_val *v) {
    return (ui_work_who){ yyjson_is_obj(v), str(v, "role"), str(v, "agent"), str(v, "model"), str(v, "thought_level"), str(v, "mode") };
}

static void work_of(yyjson_val *o, ui_work *w) {
    *w = (ui_work){ .id = num(o, "id"), .project = num(o, "project"), .thread = num(o, "thread"), .was = num(o, "was"), .tokens = num(o, "tokens"), .created = num(o, "created"),
                    .started = num(o, "started"), .ended = num(o, "ended"), .asked = num(o, "asked"), .gone = num(o, "gone"), .item = num(o, "item"), .state = small(o, "state"),
                    .source = small(o, "source"), .flags = small(o, "flags"), .fails = small(o, "fails"), .backs = small(o, "backs"), .whom = small(o, "whom"), .why = small(o, "why"),
                    .title = str(o, "title"), .gone_title = str(o, "gone_title"), .command = str(o, "command"), .report = str(o, "report"), .who = who_of(yyjson_obj_get(o, "who")) };
    w->nafter = ids(o, "after", w->after, UI_WORK_AFTER);
    w->land = small(o, "land");
    w->unmerged = str(o, "unmerged");
    w->steps = small(o, "steps");
    w->at = small(o, "at");
    w->step = str(o, "step");
}

static ui_work *works_of(yyjson_val *arr, int *n) {
    const size_t all = yyjson_arr_size(arr);
    ui_work *w = yb_calloc(all ? all : 1, sizeof *w);
    size_t i, k;
    yyjson_val *x;
    *n = 0;
    yyjson_arr_foreach(arr, i, k, x) work_of(x, &w[(*n)++]);
    return w;
}

static ui_lead_note *notes_of(yyjson_val *arr, int *n) {
    const size_t all = yyjson_arr_size(arr);
    ui_lead_note *r = yb_calloc(all ? all : 1, sizeof *r);
    size_t i, k;
    yyjson_val *x;
    *n = 0;
    yyjson_arr_foreach(arr, i, k, x) {
        yyjson_val *d = yyjson_obj_get(x, "decided");
        r[(*n)++] = (ui_lead_note){ num(x, "id"), num(x, "at"), num(x, "n"), num(x, "work"), small(x, "kind"), small(x, "whose"), str(x, "text"), str(x, "title"), str(d, "what"), str(d, "why"), str(d, "undo") };
    }
    return r;
}

static yyjson_doc *doc_of(const ui_res *r) {   /* an object, or NULL */
    yyjson_doc *d = r->blob ? yyjson_read(r->blob, r->n, 0) : NULL;
    if (d && yyjson_is_obj(yyjson_doc_get_root(d))) return d;
    yyjson_doc_free(d);
    return NULL;
}

static void *list_decode(const ui_res *r) {
    yyjson_doc *d = doc_of(r);
    if (!d) return NULL;
    yyjson_val *o = yyjson_doc_get_root(d), *today = yyjson_obj_get(o, "today");
    ui_lead_list *l = yb_calloc(1, sizeof *l);
    l->doc = d;
    l->made = yyjson_obj_size(o) > 0;
    l->keeper = num(o, "thread");
    l->mode = small(o, "mode");
    l->pause = small(o, "pause");
    l->lands = yyjson_is_true(yyjson_obj_get(o, "lands"));
    l->together = small(o, "together") > 1 ? small(o, "together") : 1;
    l->done = small(today, "done");
    l->tokens = num(today, "tokens");
    l->more = small(o, "more");
    l->who = who_of(yyjson_obj_get(o, "who"));
    l->works = works_of(yyjson_obj_get(o, "works"), &l->n);
    if (l->n > UI_WORKS_MAX) { l->more += l->n - UI_WORKS_MAX; l->n = UI_WORKS_MAX; }   /* (a core on another computer may allow more) */
    return l;
}
static void list_free(void *p) { ui_lead_list *l = p; if (!l) return; free(l->works); yyjson_doc_free(l->doc); free(l); }

static void *over_decode(const ui_res *r) {
    yyjson_doc *d = doc_of(r);
    if (!d) return NULL;
    ui_lead_over *v = yb_calloc(1, sizeof *v);
    v->doc = d;
    v->total = small(yyjson_doc_get_root(d), "total");
    v->works = works_of(yyjson_obj_get(yyjson_doc_get_root(d), "works"), &v->n);
    return v;
}
static void over_free(void *p) { ui_lead_over *v = p; if (!v) return; free(v->works); yyjson_doc_free(v->doc); free(v); }

static void *log_decode(const ui_res *r) {
    yyjson_doc *d = doc_of(r);
    if (!d) return NULL;
    yyjson_val *o = yyjson_doc_get_root(d), *x;
    size_t i, n;
    ui_lead_log *g = yb_calloc(1, sizeof *g);
    g->doc = d;
    g->total = small(o, "total");
    g->decided = small(o, "decided");
    g->rows = notes_of(yyjson_obj_get(o, "rows"), &g->n);
    yyjson_arr_foreach(yyjson_obj_get(o, "weeks"), i, n, x) {
        if (g->nweeks == UI_LEAD_WEEKS) break;
        g->weeks[g->nweeks++] = (ui_lead_week){ num(x, "from"), num(x, "tokens"), num(x, "lead_tokens"), num(x, "waited"), small(x, "done"), small(x, "said"), small(x, "returned") };
    }
    return g;
}
static void log_free(void *p) { ui_lead_log *g = p; if (!g) return; free(g->rows); yyjson_doc_free(g->doc); free(g); }

static void *whole_decode(const ui_res *r) {
    yyjson_doc *d = doc_of(r);
    if (!d) return NULL;
    yyjson_val *o = yyjson_doc_get_root(d), *x;
    size_t i, n;
    ui_work_whole *w = yb_calloc(1, sizeof *w);
    w->doc = d;
    work_of(o, &w->w);
    w->done = str(o, "done");
    w->list = num(o, "list");
    w->steps = str(o, "steps");
    for (const char *s = w->steps; *s;) {   /* (as RK_LEAD says it) */
        const size_t k = strcspn(s, "\n");
        w->w.steps++;
        w->w.at += *s == '+';
        s += k + (s[k] != 0);
    }
    w->brief = str(o, "brief");
    w->touches = str(o, "touches");
    w->watch = str(o, "watch");
    w->files = str(o, "files");
    w->branch = str(o, "branch");
    w->tree = str(o, "tree");
    w->base = str(o, "base");
    w->non = ids(o, "on", w->on, UI_WORK_AFTER);
    yyjson_arr_foreach(yyjson_obj_get(o, "said"), i, n, x) {
        if (w->nsaid == UI_WORK_SAIDS) break;
        w->said[w->nsaid].text = str(x, "text");
        w->said[w->nsaid].thread = num(x, "thread");
        w->said[w->nsaid++].seq = small(x, "seq");
    }
    w->log = notes_of(yyjson_obj_get(o, "log"), &w->nlog);
    return w;
}
static void whole_free(void *p) { ui_work_whole *w = p; if (!w) return; free(w->log); yyjson_doc_free(w->doc); free(w); }

void ui_lead_kinds(void) {
    ui_res_kind_set(RK_LEAD, &(ui_res_kind){ .decode = list_decode, .free_data = list_free });
    ui_res_kind_set(RK_LEADDONE, &(ui_res_kind){ .decode = over_decode, .free_data = over_free });
    ui_res_kind_set(RK_LEADLOG, &(ui_res_kind){ .decode = log_decode, .free_data = log_free });
    ui_res_kind_set(RK_WORK, &(ui_res_kind){ .decode = whole_decode, .free_data = whole_free });
}

static const void *used(yc_rkey key, const ui_res **r) {
    const ui_res *x = ui_res_use(key, YC_PRIO_VISIBLE);
    if (r) *r = x;
    return x->data;
}

/* ---- the commands ---- */

#define ANSWERS 16   /* the last ones asked for; past them the oldest is forgotten (its answer's words are still shown) */
static struct { int seq, why; int64_t project, item, got; double at; uint64_t seen; bool came, told; } A[ANSWERS];   /* seen: the list's version then; told: a later one came after the answer */
static int seq, next_answer;
#define ANSWER_WAIT 2.0   /* seconds what was pressed stays so without a word from the core */
#define ANSWER_LOST 10.0  /* ... and after so many there will be none: the link was down, or its core went (what is sent then goes nowhere) */

static int sent(yc_msg *m) {
    int k = next_answer++ % ANSWERS;
    memset(&A[k], 0, sizeof A[k]);
    A[k].seq = m->seq = ++seq;
    A[k].project = m->project;
    A[k].item = m->kind == CMD_WORK ? (int64_t)m->ver : 0;
    A[k].at = yb_now();
    const ui_res *r = ui_res_peek((yc_rkey){ RK_LEAD, m->project, 0, NULL });
    A[k].seen = r ? r->ver : 0;
    yc_core_send(m);
    return seq;
}

static int about(int s, int64_t item) {   /* SET's: whose buttons wait */
    for (int i = 0; i < ANSWERS; i++) if (A[i].seq == s) A[i].item = item;
    return s;
}

const ui_lead_list *ui_lead_list_use(int64_t project, const ui_res **r) {
    const ui_res *x;
    const ui_lead_list *l = used((yc_rkey){ RK_LEAD, project, 0, NULL }, &x);
    if (r) *r = x;
    for (int i = 0; i < ANSWERS; i++) A[i].told |= A[i].project == project && A[i].came && A[i].seen != x->ver;
    return l;
}
const ui_lead_over *ui_lead_over_use(int64_t project, const char *find, int page, const ui_res **r) {
    return used((yc_rkey){ RK_LEADDONE, project, page, find && *find ? find : NULL }, r);
}
const ui_lead_log *ui_lead_log_use(int64_t project, bool decided, int page, const ui_res **r) {
    return used((yc_rkey){ RK_LEADLOG, project, page, decided ? "decided" : NULL }, r);
}
const ui_work_whole *ui_work_use(int64_t item, const ui_res **r) { return used((yc_rkey){ RK_WORK, item, 0, NULL }, r); }

const ui_work *ui_work_in(const ui_lead_list *l, int64_t item) {
    for (int i = 0; l && item > 0 && i < l->n; i++) if (l->works[i].id == item) return &l->works[i];
    return NULL;
}

double ui_work_sent(int64_t project, int64_t item) {
    const double now = yb_now();
    double left = 0;
    for (int i = 0; i < ANSWERS; i++) {
        if (!A[i].seq || A[i].told || A[i].project != project || A[i].item != item || (A[i].came && A[i].why)) continue;
        if (A[i].at + ANSWER_WAIT - now > left) left = A[i].at + ANSWER_WAIT - now;
    }
    return left;
}

bool ui_lead_answered(int asked, int *why, int64_t *item) {
    int i = 0;
    while (i < ANSWERS && A[i].seq != asked) i++;
    const bool lost = i == ANSWERS || (!A[i].came && yb_now() > A[i].at + ANSWER_LOST);
    if (!asked || (!lost && !A[i].came)) return false;
    if (lost) { yb_replace(&M.toast_text, TR(lead_no_word)); M.toast_tone = 2; }
    *why = lost ? YC_LEADNO_NOW : A[i].why;
    if (item) *item = lost ? 0 : A[i].got;
    return true;
}

static const char *refused(int why) {   /* in the person's words */
    switch (why) {
    case YC_LEADNO_NOW: return TR(lead_no_now);
    case YC_LEADNO_GONE: return TR(lead_no_gone);
    case YC_LEADNO_FULL: return TR(lead_no_full);
    case YC_LEADNO_WHO: return TR(lead_no_who);
    case YC_LEADNO_KEEPER: return TR(lead_no_keeper);
    default: return TR(lead_no_bad);
    }
}

void ui_lead_done(const yc_msg *m) {
    for (int i = 0; i < ANSWERS; i++) {
        if (A[i].seq != m->seq) continue;
        A[i].came = true;
        A[i].why = m->i1;
        A[i].got = (int64_t)m->ver;
    }
    if (m->i1 == YC_LEADNO_OK || ui_lead_hand_answer(m)) return;
    yb_replace(&M.toast_text, refused(m->i1));
    M.toast_tone = 2;
}

int ui_lead_send(int64_t project, int what, int64_t thread, int n, const char *json) {
    yc_msg *m = yc_msg_new(CMD_LEAD);
    m->project = project;
    m->thread = thread;
    m->i1 = what;
    m->i2 = n;
    m->s1 = yb_strdup(json);
    return sent(m);
}

int ui_work_send(int64_t project, int what, int64_t item, const char *text) {
    yc_msg *m = yc_msg_new(CMD_WORK);
    m->project = project;
    m->i1 = what;
    m->ver = (uint64_t)item;
    m->s1 = yb_strdup(text);
    return sent(m);
}

int ui_work_merge(int64_t project, int64_t item, bool anyway) {
    yc_msg *m = yc_msg_new(CMD_WORK);
    m->project = project;
    m->i1 = YC_WORKCMD_LAND;
    m->i2 = anyway;
    m->ver = (uint64_t)item;
    return sent(m);
}

int ui_work_hand(int64_t project, int64_t thread, int sure) {
    yc_msg *m = yc_msg_new(CMD_WORK);
    m->project = project;
    m->thread = thread;
    m->i1 = YC_WORKCMD_HAND;
    m->i2 = sure;
    return sent(m);
}

/* set_work's words: {"<what>": [one]}, one what `put` writes into it */
typedef struct { yyjson_mut_doc *d; yyjson_mut_val *all, *one; } words;
static words one_of(const char *what) {
    words w;
    w.d = yyjson_mut_doc_new(NULL);
    w.all = yyjson_mut_obj(w.d);
    yyjson_mut_doc_set_root(w.d, w.all);
    w.one = yyjson_mut_arr_add_obj(w.d, yyjson_mut_obj_add_arr(w.d, w.all, what));
    return w;
}
static int say(words *w, int64_t project, int64_t item) {
    char *json = yyjson_mut_write(w->d, 0, NULL);
    yyjson_mut_doc_free(w->d);
    const int s = about(ui_work_send(project, YC_WORKCMD_SET, 0, json), item);
    free(json);
    return s;
}

int ui_work_add(int64_t project, int64_t in, const char *text, const char *brief, int64_t after, bool first) {
    words w = one_of("add");
    yyjson_mut_obj_add_str(w.d, w.one, "title", text);
    if (brief && *brief) yyjson_mut_obj_add_str(w.d, w.one, "brief", brief);
    if (in) yyjson_mut_obj_add_int(w.d, w.one, "project", in);
    if (after) yyjson_mut_arr_add_int(w.d, yyjson_mut_obj_add_arr(w.d, w.one, "after"), after);
    if (first) {
        yyjson_mut_obj_add_str(w.d, w.one, "ref", "it");
        yyjson_mut_arr_add_str(w.d, yyjson_mut_obj_add_arr(w.d, w.all, "start"), "it");
    }
    return say(&w, project, -1);
}

int ui_work_start(int64_t project, int64_t item) {
    char s[64];
    yb_snprintf(s, sizeof s, "{\"start\":[%lld]}", (long long)item);
    return about(ui_work_send(project, YC_WORKCMD_SET, 0, s), item);
}

int ui_work_drop(int64_t project, int64_t item) {
    words w = one_of("drop");
    yyjson_mut_obj_add_int(w.d, w.one, "id", item);
    return say(&w, project, item);
}

int ui_work_place(int64_t project, int64_t item, int place) {
    words w = one_of("change");
    yyjson_mut_obj_add_int(w.d, w.one, "id", item);
    yyjson_mut_obj_add_int(w.d, w.one, "place", place < 1 ? 1 : place);
    return say(&w, project, item);
}

int ui_work_anyway(int64_t project, int64_t item) {
    words w = one_of("change");
    yyjson_mut_obj_add_int(w.d, w.one, "id", item);
    yyjson_mut_obj_add_arr(w.d, w.one, "after");
    return say(&w, project, item);
}

int ui_work_judge(int64_t project, int64_t item, bool pass, const char *wrong) {
    words w = one_of("judge");
    yyjson_mut_obj_add_int(w.d, w.one, "id", item);
    yyjson_mut_obj_add_str(w.d, w.one, "verdict", pass ? "pass" : "return");
    if (!pass) yyjson_mut_obj_add_str(w.d, w.one, "wrong", wrong);
    return say(&w, project, item);
}

int ui_work_who_set(int64_t project, int64_t item, const char *who) {
    words w = one_of("change");
    yyjson_mut_obj_add_int(w.d, w.one, "id", item);
    yyjson_mut_obj_add_str(w.d, w.one, "who", who);
    return say(&w, project, item);
}
