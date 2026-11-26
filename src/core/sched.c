/* The core's lanes on libuv's thread pool (sched.h). Small lists, scanned: a lane holds a few
 * tasks, YC_SCHED_QUEUE_MAX at the very most. */
#include "core/sched.h"
#include "base/util.h"
#include "os/proc.h"
#include <stdlib.h>
#include <string.h>

/* how many a lane runs at once; together fewer than the pool's threads (POOL_THREADS) */
static const int CAP[YC_LANES] = { 2, 2, 1, 1 };   /* IO, GIT, BULK, NET */
#define POOL_THREADS "8"

typedef struct task {
    uv_work_t w;               /* first: the pool hands it back */
    struct task *next;         /* in its lane's queue, or in the running list */
    unsigned long seq;         /* the order tasks came in */
    int lane, prio;
    unsigned flags;
    char *key, *serial;
    double seconds, queued_at;
    yc_cancel *cancel;
    void (*work)(void *u);
    void (*after)(void *u, bool ran);
    void *u;
} task;

static struct {
    uv_loop_t *loop;
    task *queue[YC_LANES];     /* waiting, oldest first */
    task *running;
    int nqueued[YC_LANES], nrunning[YC_LANES];
    unsigned long seq;
    bool quitting;
    yc_sched_stats st;
} Q;

static bool same(const char *a, const char *b) { return a && b && !strcmp(a, b); }

static void task_free(task *t) {
    yc_cancel_free(t->cancel);
    free(t->key);
    free(t->serial);
    free(t);
}

/* a task that will not run: its owner frees what it holds */
static void drop(task *t) {
    if (t->after) t->after(t->u, false);
    task_free(t);
}

static void unlink_queued(task *t) {
    for (task **pp = &Q.queue[t->lane]; *pp; pp = &(*pp)->next)
        if (*pp == t) { *pp = t->next; Q.nqueued[t->lane]--; t->next = NULL; return; }
}

/* may it start? not while one with its serial key runs, or an older one with it waits */
static bool startable(const task *t) {
    if (!t->serial) return true;
    for (const task *r = Q.running; r; r = r->next) if (same(r->serial, t->serial)) return false;
    for (int l = 0; l < YC_LANES; l++)
        for (const task *q = Q.queue[l]; q; q = q->next)
            if (q->seq < t->seq && same(q->serial, t->serial)) return false;
    return true;
}

static void on_work(uv_work_t *w) {
    task *t = (task *)w;
    yc_run_limits before = yc_run_limit(t->seconds, t->cancel);
    t->work(t->u);
    yc_run_limit_restore(before);
}

static void pump(void);

static void on_after(uv_work_t *w, int status) {
    task *t = (task *)w;
    for (task **pp = &Q.running; *pp; pp = &(*pp)->next)
        if (*pp == t) { *pp = t->next; break; }
    Q.nrunning[t->lane]--;
    Q.st.done++;
    if (t->after) t->after(t->u, status != UV_ECANCELED);
    task_free(t);
    pump();
}

static void start(task *t) {
    unlink_queued(t);
    double waited = yc_now() - t->queued_at;
    if (waited > Q.st.longest_wait) Q.st.longest_wait = waited;
    t->next = Q.running;
    Q.running = t;
    Q.nrunning[t->lane]++;
    uv_queue_work(Q.loop, &t->w, on_work, on_after);
}

/* each lane with room: its best startable task (priority, a level better each second waited, then age) */
static void pump(void) {
    double now = yc_now();
    for (int l = 0; l < YC_LANES; l++) {
        while (Q.nrunning[l] < CAP[l]) {
            task *best = NULL;
            double best_rank = 0;
            for (task *t = Q.queue[l]; t; t = t->next) {
                if (!startable(t)) continue;
                double rank = t->prio - (now - t->queued_at);
                if (!best || rank < best_rank || (rank == best_rank && t->seq < best->seq)) { best = t; best_rank = rank; }
            }
            if (!best) break;
            start(best);
        }
    }
}

void yc_sched_init(uv_loop_t *loop) {
    Q.loop = loop;
    /* libuv reads it when the pool first starts; the user's own setting stays */
    char have[16];
    size_t n = sizeof have;
    if (uv_os_getenv("UV_THREADPOOL_SIZE", have, &n) == UV_ENOENT) uv_os_setenv("UV_THREADPOOL_SIZE", POOL_THREADS);
}

void yc_sched(const yc_task_opts *o, void (*work)(void *u), void (*after)(void *u, bool ran), void *u) {
    task *t = calloc(1, sizeof *t);
    if (!t) abort();
    t->lane = o->lane >= 0 && o->lane < YC_LANES ? o->lane : YC_LANE_IO;
    t->prio = o->prio;
    t->flags = o->flags;
    t->key = yc_strdup(o->key);
    t->serial = yc_strdup(o->serial);
    t->seconds = o->seconds;
    t->cancel = yc_cancel_new();
    t->work = work;
    t->after = after;
    t->u = u;
    t->seq = ++Q.seq;
    t->queued_at = yc_now();
    if (Q.quitting && !(t->flags & YC_TASK_KEEP)) { Q.st.dropped++; drop(t); return; }
    /* the same key queued already: this one replaces it */
    task *old = NULL;
    if (t->key)
        for (int l = 0; l < YC_LANES && !old; l++)
            for (task *q = Q.queue[l]; q; q = q->next) if (same(q->key, t->key)) { old = q; break; }
    /* a lane full: its oldest background task that may be dropped goes */
    task *spill = NULL;
    if (Q.nqueued[t->lane] >= YC_SCHED_QUEUE_MAX)
        for (task *q = Q.queue[t->lane]; q; q = q->next)
            if (q != old && !(q->flags & YC_TASK_KEEP) && q->prio == YC_PRIO_BACKGROUND) { spill = q; break; }
    task **pp = &Q.queue[t->lane];
    while (*pp) pp = &(*pp)->next;
    *pp = t;
    Q.nqueued[t->lane]++;
    if (old) { unlink_queued(old); Q.st.replaced++; drop(old); }
    if (spill) { unlink_queued(spill); Q.st.dropped++; drop(spill); }
    pump();
}

void yc_sched_cancel_key(const char *key) {
    if (!key) return;
    for (task *r = Q.running; r; r = r->next) if (same(r->key, key)) yc_cancel_set(r->cancel);
    for (int l = 0; l < YC_LANES; l++)
        for (task *q = Q.queue[l], *n; q; q = n) {
            n = q->next;
            if (same(q->key, key)) { unlink_queued(q); Q.st.dropped++; drop(q); }
        }
    pump();
}

void yc_sched_shutdown(void) {
    Q.quitting = true;
    for (task *r = Q.running; r; r = r->next) if (!(r->flags & YC_TASK_KEEP)) yc_cancel_set(r->cancel);
    for (int l = 0; l < YC_LANES; l++)
        for (task *q = Q.queue[l], *n; q; q = n) {
            n = q->next;
            if (!(q->flags & YC_TASK_KEEP)) { unlink_queued(q); Q.st.dropped++; drop(q); }
        }
}

void yc_sched_get_stats(yc_sched_stats *out) {
    *out = Q.st;
    for (int l = 0; l < YC_LANES; l++) { out->queued[l] = Q.nqueued[l]; out->running[l] = Q.nrunning[l]; }
}
