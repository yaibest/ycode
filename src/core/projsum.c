/* EV_PROJECT_SUMMARY (batch 14 D1, docs/design/product/project-dock.md): what a project's threads are at, counted by the
 * core so the window never walks the threads to show it (the Dock, the thread list's project rows). A thread's change
 * marks its project; at the end of the loop's turn (a uv_check) each marked project is counted again, its threads walked
 * once, and sent only when something it says changed. */
#include "core/core_internal.h"
#include "core/agent/tasks.h"
#include "core/lead/leads.h"
#include <stdlib.h>
#include <string.h>

static uv_check_t check;
static bool any_dirty;

static bool running(const yc_thread *t) { return t->status == TH_RUNNING || t->status == TH_STARTING || (t->bg && *t->bg) || yc_tasks_on(t); }

/* a thread of the person's own list: not a sub-agent's conversation, not one another thread drives */
static bool counted(const yc_thread *t) { return !t->parent && !t->driven; }

/* 12-11: "to review" (待验收) is a turn ended that the person has not looked at yet, with or without changes: looking at
 * it is accepting it (changes are accepted by default, a turn can be reverted). It took the place of "done, not seen". */
static bool to_review(const yc_thread *t) {   /* (the ones it drives waiting: count's) */
    return t->turn > 0 && t->turn > t->seen_turn && !running(t) && t->status != TH_ERROR && t->pending == 0;
}

/* when a listed thread's line says: a running one's turn started (12-16: the card counts the time since), else when it was
 * last updated (a turn ended: the card says how long ago). Unix seconds */
static int64_t line_time(const yc_thread *t, char kind) {
    if (kind == 'u' && t->turn_started_ms > 0) return t->turn_started_ms / 1000;
    return t->updated;
}

/* batch 23: the threads driven by one of this project's, themselves waiting for the person: they have no row of their own,
 * so their driver waits (its row, the "waiting" lines; as the window's list has it, EV_SUMMARY's sent_waiting) */
#define SENT_WAITING 64   /* drivers with one waiting, in a project; past them a driver's is counted, its line not listed */
typedef struct { const yc_thread *driver; int n; } sent_wait;

static int sent_waiting(const yc_project *p, sent_wait *out, int *all) {
    int n = 0;
    *all = 0;
    for (const yc_thread *x = CORE.threads; x; x = x->next) {
        if (!x->driven || x->pending <= 0) continue;
        const yc_thread *d = yc_thread_get(x->driven);
        if (!d || d->project != p->id || !counted(d)) continue;
        ++*all;
        int k = 0;
        while (k < n && out[k].driver != d) k++;
        if (k == n) { if (n == SENT_WAITING) continue; out[n++] = (sent_wait){ d, 0 }; }
        out[k].n++;
    }
    return n;
}

static bool drives_waiting(const sent_wait *s, int n, const yc_thread *t) {
    for (int k = 0; k < n; k++) if (s[k].driver == t) return true;
    return false;
}

static void count(yc_project *p) {
    int run = 0, wait = 0, review = 0, err = 0, listed = 0, all_wait = 0;
    sent_wait sent[SENT_WAITING];
    int nsent = sent_waiting(p, sent, &all_wait);
    int64_t keeper = 0;
    const int of_list = yc_lead_waiting(p->id, &keeper);   /* what waits of its list of work is its main conversation's; with none, it is only counted */
    if (!of_list) keeper = 0;
    const yc_thread *list[4 * YC_DOCK_ASKS];
    char kinds[4 * YC_DOCK_ASKS];
    int nlist = 0;
    /* (12-11) the stopped ones first, then the waiting ones, the oldest first (least recently updated), then (12-16) the
     * running ones, the latest started first, then the ones to review, the latest first; YC_DOCK_ASKS of each at most */
    static const char pass_kind[4] = { 'e', 'w', 'u', 'r' };
    for (int pass = 0; pass < 4; pass++) {
        int from = nlist;
        for (const yc_thread *t = CORE.threads; t; t = t->next) {
            if (t->project != p->id || !counted(t)) continue;
            bool w = t->pending > 0 || t->id == keeper || drives_waiting(sent, nsent, t), e = !w && t->status == TH_ERROR, u = running(t) && !w, r = !w && to_review(t);
            if (pass == 0) {
                run += u;
                wait += t->pending > 0 ? t->pending : 0;
                review += r;
                err += e;
                listed += w || e || u || r;
            }
            if (!(pass == 0 ? e : pass == 1 ? w : pass == 2 ? u && !e : r)) continue;   /* (stopped, with a background task left: listed once) */
            /* in its pass's order: waiting, the oldest first; running and to review, the latest first. Full: one later in
             * that order is left out, an earlier one takes the last place */
            int64_t tt = line_time(t, pass_kind[pass]);
            int at = nlist;
            while (at > from) {
                const yc_thread *o = list[at - 1];
                int64_t ot = line_time(o, pass_kind[pass]);
                bool before = pass == 1 ? tt < ot : pass >= 2 ? tt > ot : false;
                if (!before) break;
                at--;
            }
            if (nlist - from == YC_DOCK_ASKS) { if (at == nlist) continue; nlist--; }
            memmove(&list[at + 1], &list[at], sizeof list[0] * (size_t)(nlist - at));
            list[at] = t;
            nlist++;
        }
        for (int k = from; k < nlist; k++) kinds[k] = pass_kind[pass];
    }
    wait += all_wait + of_list;
    int more = listed - nlist;   /* those past YC_DOCK_ASKS of their kind */
    yb_buf b = { 0 };
    for (int i = 0; i < nlist; i++) {
        const char *title = list[i]->title ? list[i]->title : "";
        size_t n = yb_utf8_cut(title, strlen(title), YC_DOCK_TITLE);
        char head[64];
        int hn = yb_snprintf(head, sizeof head, "%lld\t%c\t%lld\t", (long long)list[i]->id, kinds[i], (long long)line_time(list[i], kinds[i]));
        yb_buf_append(&b, head, (size_t)hn);
        for (size_t k = 0; k < n; k++) {   /* one line: no tab or newline of its own */
            char c = title[k] == '\t' || title[k] == '\n' || title[k] == '\r' ? ' ' : title[k];
            yb_buf_append(&b, &c, 1);
        }
        yb_buf_append(&b, "\n", 1);
    }
    char *text = b.len ? yb_buf_take(&b) : (yb_buf_free(&b), NULL);
    bool same = p->sum_sent && run == p->sum_running && wait == p->sum_waiting && review == p->sum_review && err == p->sum_error && more == p->sum_more &&
                ((!text && !p->sum_list) || (text && p->sum_list && !strcmp(text, p->sum_list)));
    if (same) { free(text); return; }
    p->sum_running = run; p->sum_waiting = wait; p->sum_review = review; p->sum_error = err; p->sum_more = more;
    free(p->sum_list);
    p->sum_list = text;
    p->sum_ver++;
    p->sum_sent = true;
    yc_msg *m = yc_msg_new(EV_PROJECT_SUMMARY);
    m->project = p->id;
    m->i1 = run; m->i2 = wait; m->i3 = review;
    m->seq = err;
    m->base = (uint64_t)more;
    m->ver = p->sum_ver;
    if (text) { m->blob = yb_strdup(text); m->nblob = strlen(text); }
    yc_emit(m);
}

static void flush(uv_check_t *h) {
    (void)h;
    if (!any_dirty) return;
    any_dirty = false;
    for (yc_project *p = CORE.projects; p; p = p->next)
        if (p->sum_dirty) { p->sum_dirty = false; count(p); }
}

void yc_projsum_init(uv_loop_t *loop) {
    uv_check_init(loop, &check);
    uv_check_start(&check, flush);
    uv_unref((uv_handle_t *)&check);
}

void yc_project_dirty(int64_t project) {
    for (yc_project *p = CORE.projects; p; p = p->next)
        if (p->id == project) { p->sum_dirty = any_dirty = true; return; }
}

void yc_projsum_all(void) {
    for (yc_project *p = CORE.projects; p; p = p->next) { p->sum_sent = false; p->sum_dirty = false; count(p); }
}

void yc_projsum_forget(yc_project *p) {
    free(p->sum_list);
    p->sum_list = NULL;
}
