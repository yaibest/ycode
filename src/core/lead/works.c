/* The lists of work in memory and in the database, and what the clients see of them (leads.h; docs/design/lead/worklist.md WL1,
 * WL12). What changed is written in one piece with the record of it, before anything is done about it: a start after the app was
 * killed finds what was decided and goes on from there. What could not be written (a full disk) is kept and tried again. */
#include "core/lead/leads.h"
#include "core/core_internal.h"
#include "core/res.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

yc_leads_stats yc_leads_count;
static yc_lead *all;
static int64_t last;   /* the highest number an item was given */

yc_lead *yc_leads_all(void) { return all; }
int64_t *yc_works_last(void) { return &last; }

yc_lead *yc_lead_of(int64_t project) {
    for (yc_lead *l = all; l; l = l->next) if (l->project == project) return l;
    return NULL;
}

yc_lead *yc_lead_by_id(int64_t id) {
    for (yc_lead *l = all; l; l = l->next) if (l->id == id) return l;
    return NULL;
}

yc_lead *yc_lead_kept_by(const yc_thread *t) {
    for (yc_lead *l = all; l; l = l->next) if (l->thread == t->id) return l;
    return NULL;
}

yc_work *yc_lead_work_of(const yc_thread *t, yc_lead **of) {
    for (yc_lead *l = all; l; l = l->next)
        for (int i = 0; i < l->nworks; i++)
            if (l->works[i]->thread == t->id) { if (of) *of = l; return l->works[i]; }
    return NULL;
}

int64_t yc_lead_undone(int64_t item) {
    for (const yc_lead *l = all; l; l = l->next) if (yc_lead_work(l, item)) return l->project;
    return 0;
}

bool yc_lead_tells(const yc_thread *t) {
    const yc_work *w = all ? yc_lead_work_of(t, NULL) : NULL;
    return w && !(w->flags & YC_WORKF_TAKEN);
}

/* ---- written ---- */

static int write_out(yc_lead *l) {   /* 1 written, 0 nothing to write, -1 not one of it: all kept for the next time */
    struct yc_lead_now *x = l->now;
    bool any = l->changed || x->nnotes;
    for (int i = 0; i < l->nworks && !any; i++) any = l->works[i]->changed;
    if (!any) return 0;
    yc_store_begin();
    if (l->changed) yc_store_lead_put(l);
    for (int i = 0; i < l->nworks; i++) if (l->works[i]->changed) yc_store_work_put(l->id, l->works[i]);
    for (int i = 0; i < x->nnotes; i++) yc_store_lead_note(l->id, &x->notes[i]);
    if (!yc_store_commit()) { yc_leads_count.unwritten++; return -1; }
    l->changed = false;
    for (int i = 0; i < l->nworks; i++) l->works[i]->changed = false;
    while (x->nnotes) free(x->notes[--x->nnotes].text);
    return 1;
}

static void today(yc_lead *l) {   /* another day: counted from nothing */
    struct tm tm;
    yb_localtime((int64_t)time(NULL), &tm);
    tm.tm_hour = tm.tm_min = tm.tm_sec = 0;
    tm.tm_isdst = -1;
    const int64_t day = (int64_t)mktime(&tm);
    if (l->now->day == day) return;
    l->now->day = day;
    l->now->done = 0;
    l->now->tokens = 0;
}

void yc_lead_log(yc_lead *l, const yc_work *w, int kind, int whose, int64_t n, const char *text) {
    struct yc_lead_now *x = l->now;
    if (x->nnotes == YC_LEAD_NOTES) write_out(l);   /* (frees no item: those who call this hold one) */
    if (x->nnotes == YC_LEAD_NOTES) {
        free(x->notes[0].text);
        memmove(&x->notes[0], &x->notes[1], (YC_LEAD_NOTES - 1) * sizeof x->notes[0]);
        x->nnotes--;
        yc_leads_count.notes_lost++;
    }
    yc_lead_note *r = &x->notes[x->nnotes++];
    memset(r, 0, sizeof *r);
    r->work = w ? w->id : 0;
    r->at = (int64_t)time(NULL);
    r->n = n;
    r->kind = kind;
    r->whose = whose;
    r->text = text && *text ? yb_strdup(text) : NULL;
    today(l);
    if (kind == YC_WL_MERGED) x->done++;
    if (yc_wl_spent(kind)) x->tokens += n;
}

void yc_lead_log_pause(yc_lead *l, int whose) {
    const int pause = yc_lead_paused(l);
    if (pause == l->now->pause) return;
    l->now->pause = pause;
    l->now->broke = pause == YC_LEAD_BROKEN ? (int64_t)time(NULL) : 0;
    yc_lead_log(l, NULL, YC_WL_PAUSE, whose, pause, NULL);
}

/* since when each goes no further without the person; how long that was, once it does again */
static void ask_times(yc_lead *l) {
    const int64_t now = (int64_t)time(NULL);
    for (int i = 0; i < l->nworks; i++) {
        yc_work *w = l->works[i];
        const bool asks = yc_work_asks(l, w);
        if (asks == (w->asked != 0)) continue;
        if (!asks) yc_lead_log(l, w, YC_WL_WAITED, YC_BY_PERSON, now > w->asked ? now - w->asked : 0, NULL);
        w->asked = asks ? now : 0;
        w->changed = true;
    }
}

/* ---- told ---- */

static bool count(yc_lead *l) {   /* what EV_LEAD says, as it is now; whether that is something else than the clients have */
    const struct yc_lead_now *x = l->now;
    const int running = yc_lead_running(l), asks = yc_lead_for_person(l), asked = yc_lead_asked(l), pause = yc_lead_paused(l);
    const bool rests = yc_lead_rests(l);
    int left = 0, look = 0, held = 0, why = YC_WAIT_NOTHING;
    int64_t since = 0, call = 0;   /* the one that came last to wait for them. What they did themselves is no news to them; what its conversation asks, that says */
    for (int i = 0; i < l->nworks; i++) {
        const yc_work *w = l->works[i];
        const int q = yc_work_waits(l, w).why;
        const bool waits = yc_work_asks(l, w);
        left += !yc_work_over(w->state);
        look += q == YC_WAIT_LOOK && !waits;   /* (each is in one of the numbers) */
        held += q == YC_WAIT_PAUSE;
        if (waits && q != YC_WAIT_TAKEN && q != YC_WAIT_STOPPED && q != YC_WAIT_PERMIT && w->asked >= since) { since = w->asked; call = w->id; why = q; }
    }
    if (held && pause == YC_LEAD_BROKEN && x->broke >= since) { since = x->broke; call = 0; why = YC_WAIT_PAUSE; }
    if (x->sent.any && x->sent.thread == l->thread && x->sent.mode == l->mode && x->sent.running == running && x->sent.asks == asks && x->sent.asked == asked && x->sent.left == left &&
        x->sent.look == look && x->sent.pause == pause && x->sent.rests == rests && x->sent.since == since && x->sent.call == call && x->sent.why == why) return false;
    l->now->sent.any = true;
    l->now->sent.thread = l->thread;
    l->now->sent.mode = l->mode;
    l->now->sent.running = running;
    l->now->sent.asks = asks;
    l->now->sent.asked = asked;
    l->now->sent.left = left;
    l->now->sent.look = look;
    l->now->sent.pause = pause;
    l->now->sent.rests = rests;
    l->now->sent.since = since;
    l->now->sent.call = call;
    l->now->sent.why = why;
    return true;
}

int yc_lead_waiting(int64_t project, int64_t *keeper) {
    const yc_lead *l = yc_lead_of(project);
    *keeper = l ? l->thread : 0;
    return l ? l->now->sent.asks - l->now->sent.asked : 0;
}

static void emit(const yc_lead *l) {
    yc_msg *m = yc_msg_new(EV_LEAD);
    m->project = l->project;
    m->thread = l->now->sent.thread;
    m->i1 = l->now->sent.mode;
    m->i2 = l->now->sent.running;
    m->i3 = l->now->sent.asks;
    m->seq = l->now->sent.left;
    m->ver = (uint64_t)l->now->sent.look;
    m->base = (uint64_t)l->now->sent.pause | (l->now->sent.rests ? YC_LEADF_RESTS : 0) | (uint64_t)l->now->sent.asked << YC_LEADF_ASKED;
    if (l->now->sent.why) {
        const char *title = "";
        for (int i = 0; i < l->nworks; i++) if (l->works[i]->id == l->now->sent.call && l->works[i]->title) title = l->works[i]->title;
        m->s1 = yb_printf("%lld\t%lld\t%d\t%s", (long long)l->now->sent.since, (long long)l->now->sent.call, l->now->sent.why, title);
    }
    yc_emit(m);
}

void yc_leads_emit(void) { for (yc_lead *l = all; l; l = l->next) emit(l); }   /* (as the other clients have it) */

void yc_lead_tell_again(int64_t project) {
    yc_lead *l = yc_lead_of(project);
    if (!l) return;
    count(l);
    emit(l);
}

/* a number for all that RK_LEAD says and no row has: what each waits for, and today's */
static uint64_t shown(const yc_lead *l) {
    uint64_t h = 14695981039346656037u;   /* (FNV-1a, a number at a time) */
#define MIX(v) (h = (h ^ (uint64_t)(v)) * 1099511628211u)
    MIX(l->now->done); MIX(l->now->tokens);
    for (int i = 0; i < l->nworks; i++) {
        const yc_wait q = yc_work_waits(l, l->works[i]);
        MIX(l->works[i]->id); MIX(q.whom); MIX(q.why); MIX(q.item); MIX(l->works[i]->land);
    }
#undef MIX
    return h;
}

static void announce(yc_lead *l, bool written) {   /* (Windows has a tell of its own, in io.h) */
    today(l);
    if (count(l)) emit(l);
    const uint64_t h = shown(l);
    if (!written && h == l->now->shown) return;
    l->now->shown = h;
    yc_res_invalidate((yc_rkey){ RK_LEAD, l->project, 0, NULL });
    yc_res_invalidate_kind(RK_WORK);
    if (written) yc_res_invalidate_kind(RK_LEADLOG);
}

/* What the person had handed over (handover.c) and nothing is left to be done of, merged or put away, is theirs again: only its item's conversations are kept
 * out of their list, and there is none. (As it is read, too: the app went right then, or it was over before 2026-12-28, when it stayed out of sight) */
static void back_to_them(void) {
    for (yc_thread *t = CORE.threads; t; t = t->next) {
        if (t->work <= 0 || t->origin > 0 || (t->driven <= 0 && !t->taken)) continue;   /* (one the list began: not one of theirs) */
        if (!yc_lead_undone(t->work)) yc_thread_theirs(t);
    }
}

void yc_lead_save(yc_lead *l) {
    ask_times(l);
    yc_lead_log_pause(l, YC_BY_APP);
    bool over = false;
    for (int i = 0; i < l->nworks; i++) over |= yc_work_over(l->works[i]->state);
    const int wrote = write_out(l);
    if (over && wrote >= 0) {
        yc_lead_sweep(l);
        back_to_them();
        yc_store_works_trim(l->id);
        yc_res_invalidate_kind(RK_LEADDONE);
    }
    announce(l, wrote > 0);
}

/* ---- read ---- */

/* An item as it was when the app went. Its conversation gone: it was deleted with the database written and the item not. Being done
 * with no conversation: it was being started and nothing came of it. Its conversation there, its worktree's not in the item yet:
 * it is still being made as far as the item is concerned, and the next look at it (push.c) goes on from there. A conversation of the
 * person's that goes on with it (handover.c) was there before, and may work in a worktree besides its own */
static void found(yc_lead *l, yc_work *w) {
    w->counted = w->tokens;
    w->told = w->nsaid;
    yc_thread *t = w->thread ? yc_thread_get(w->thread) : NULL;
    const bool doing = w->state == YC_WORK_DOING || w->state == YC_WORK_CHECK;
    if (w->thread && !t) {
        if (!yc_work_on(l, w, YC_WE_LOST) || !doing || w->state != YC_WORK_STUCK) return;
        yb_replace(&w->report, YC_T("core-work-lost"));
        yc_lead_log(l, w, YC_WL_STUCK, YC_BY_APP, 0, w->report);
        yc_leads_count.lost++;
        return;
    }
    if (t) {
        t->report_quiet = true;   /* (its turns' ends are the item's to tell of) */
        if (t->work != w->id) yc_store_set_work(t->id, t->work = w->id);
        if (!(w->flags & YC_WORKF_TAKEN) && t->driven != l->thread) { t->driven = l->thread; yc_store_set_driven(t->id, t->driven); }   /* (handed over, and the app went before that was written) */
    }
    if (!doing) return;
    if (!t) { yc_work_on(l, w, YC_WE_REDO); return; }
    const bool theirs = w->source == YC_WORK_HANDED && !w->was;
    w->plain = !w->tree && !t->worktree;
    w->making = t->wt_state == YC_WT_PREPARING || (!theirs && (!w->started || (t->wt_id && (!w->tree || strcmp(w->tree, t->worktree ? t->worktree : "")))));
}

void yc_leads_load(int64_t project) {
    const int64_t given = yc_store_work_last();
    if (given > last) last = given;   /* (one given out may not be written yet) */
    for (yc_lead *l = yc_store_leads(project), *next; l; l = next) {
        next = l->next;
        l->next = NULL;
        if (yc_lead_of(l->project)) { yc_lead_free(l); continue; }   /* (it is here already) */
        l->now = yb_calloc(1, sizeof *l->now);
        l->now->since = yb_now();
        today(l);
        yc_store_lead_since(l->id, l->now->day, &l->now->done, &l->now->tokens);
        l->now->pause = yc_lead_paused(l);
        l->now->broke = l->now->pause == YC_LEAD_BROKEN ? (int64_t)time(NULL) : 0;
        if (l->thread && !yc_thread_get(l->thread)) { l->thread = 0; l->changed = true; }
        for (int i = 0; i < l->nworks; i++) found(l, l->works[i]);
        yc_lead_places(l);
        write_out(l);
        count(l);
        l->now->shown = shown(l);
        yc_lead **p = &all;
        while (*p) p = &(*p)->next;
        *p = l;
    }
    back_to_them();
}

yc_lead *yc_lead_made(int64_t project) {
    yc_lead *l = yc_lead_of(project);
    if (l || !yc_project_get(project) || yc_bot_of_project(project)) return l;
    yc_store_lead_add(project);
    yc_leads_load(project);   /* (a new list is as one that is read: by itself) */
    l = yc_lead_of(project);
    if (l) { l->together = YC_LEAD_TOGETHER_NEW; l->changed = true; }   /* (one of before that nobody set stays as it was: one item at a time) */
    return l;
}

static void drop(yc_lead *l) {
    while (l->now->nnotes) free(l->now->notes[--l->now->nnotes].text);
    free(l->now);
    yc_lead_free(l);
}

void yc_leads_project_gone(int64_t project) {
    for (yc_lead **p = &all; *p; p = &(*p)->next) {
        yc_lead *l = *p;
        if (l->project != project) continue;
        write_out(l);   /* (it may be taken back) */
        *p = l->next;
        drop(l);
        return;
    }
}

void yc_leads_free(void) {
    while (all) { yc_lead *l = all; all = l->next; write_out(l); drop(l); }
    last = 0;
}

void yc_leads_get_stats(yc_leads_stats *out) {
    *out = yc_leads_count;
    out->lists = out->works = 0;
    for (const yc_lead *l = all; l; l = l->next) { out->lists++; out->works += l->nworks; }
}

/* ---- the resources ---- */

static yyjson_mut_val *show(yyjson_mut_doc *d, yyjson_mut_val *o, const yc_lead *l, const yc_work *w, bool whole) {
    yc_work_show(d, o, w, whole);
    if (whole) yyjson_mut_obj_add_int(d, o, "list", l->project);
    const yc_wait q = yc_work_waits(l, w);
    yyjson_mut_obj_add_int(d, o, "whom", q.whom);
    yyjson_mut_obj_add_int(d, o, "why", q.why);
    if (q.item) yyjson_mut_obj_add_int(d, o, "item", q.item);
    return o;
}

static char *listed(const yc_lead *l, int shows, bool reports, size_t *n) {   /* the list, its first so many items, with what those who did them wrote or not */
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, root);
    if (l->thread) yyjson_mut_obj_add_int(d, root, "thread", l->thread);
    yyjson_mut_obj_add_int(d, root, "mode", l->mode);
    if (yc_lead_paused(l)) yyjson_mut_obj_add_int(d, root, "pause", yc_lead_paused(l));
    yyjson_mut_obj_add_int(d, root, "together", l->together);
    if (l->lands) yyjson_mut_obj_add_bool(d, root, "lands", true);
    yyjson_doc *who = l->who ? yyjson_read(l->who, strlen(l->who), 0) : NULL;
    if (who) yyjson_mut_obj_add_val(d, root, "who", yyjson_val_mut_copy(d, yyjson_doc_get_root(who)));
    yyjson_doc_free(who);
    yyjson_mut_val *t = yyjson_mut_obj_add_obj(d, root, "today");
    yyjson_mut_obj_add_int(d, t, "done", l->now->done);
    yyjson_mut_obj_add_int(d, t, "tokens", l->now->tokens);
    yyjson_mut_val *works = yyjson_mut_obj_add_arr(d, root, "works");
    int put = 0, left = 0;
    for (int i = 0; i < l->nworks; i++) {
        if (yc_work_over(l->works[i]->state)) continue;   /* (over, and that not written yet: a full disk) */
        if (++left > shows) continue;
        yyjson_mut_val *o = show(d, yyjson_mut_arr_add_obj(d, works), l, l->works[i], false);
        if (!reports) yyjson_mut_obj_remove_key(o, "report");
        put++;
    }
    if (left > put) yyjson_mut_obj_add_int(d, root, "more", left - put);
    char *json = yyjson_mut_write(d, 0, n);
    yyjson_mut_doc_free(d);
    return json;
}

char *yc_res_lead_now(yc_rkey key, size_t *n, char **err) {
    yc_lead *l = yc_lead_of(key.id);
    if (!l) { *n = 2; return yb_strdup("{}"); }
    today(l);
    bool reports = true;
    for (int shows = l->nworks;;) {   /* shorter each time, until it is short enough */
        char *json = listed(l, shows, reports, n);
        if (!json) *err = yb_strdup(YC_T("core-work-unread"));
        if (!json || *n <= YC_LEAD_MOST || (!reports && !shows)) return json;
        free(json);
        if (reports) reports = false;
        else shows = shows * 3 / 4;
    }
}

char *yc_lead_work_extra(int64_t id) {
    for (const yc_lead *l = all; l; l = l->next) {
        const yc_work *w = yc_lead_work(l, id);
        if (!w) continue;
        yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
        yyjson_mut_doc_set_root(d, show(d, yyjson_mut_obj(d), l, w, true));
        char *json = yyjson_mut_write(d, 0, NULL);
        yyjson_mut_doc_free(d);
        return json;
    }
    return NULL;
}

/* on the pool */
static char *read_or(char *json, char **err) { if (!json) *err = yb_strdup(YC_T("core-work-unread")); return json; }
YC_RES_COMPUTE(yc_res_leaddone) { (void)root; (void)extra; return read_or(yc_store_lead_done_json(key.id, key.path, key.n, n), err); }
YC_RES_COMPUTE(yc_res_leadlog) {
    (void)root; (void)extra;
    return read_or((key.path && !strcmp(key.path, "decided") ? yc_store_lead_decided_json : yc_store_lead_log_json)(key.id, key.n, n), err);
}
YC_RES_COMPUTE(yc_res_work) { (void)root; return read_or(yc_store_work_json(key.id, extra, n), err); }
