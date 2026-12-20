/* Lanes on libuv's thread pool (sched.h). Small lists, scanned: a lane holds a few
 * tasks, YC_SCHED_QUEUE_MAX at the very most. */
#include "os/sched.h"
#include "base/util.h"
#include "os/proc.h"
#include <stdlib.h>
#include <string.h>

#define POOL_SPARE 2         /* the pool's threads past the lanes' caps together (yc_sched_init) */
#define KEEP_PER_SERIAL 64   /* B12: tasks that must not be dropped, waiting for one serial key (a repository, a file); past it the next is refused */   /* more than the lanes take together */

typedef struct task {
    uv_work_t w;               /* first: the pool hands it back */
    struct task *next;         /* in its lane's queue, or in the running list */
    unsigned long seq;         /* the order tasks came in */
    int lane, prio;
    unsigned flags;
    char *key, *serial, *tag;
    double seconds, queued_at, started_at;
    yc_cancel *cancel;
    void (*work)(void *u);
    void (*after)(void *u, bool ran);
    void *u;
    uint32_t ctx;              /* yc_sched_ctx when it was queued: its work and its after run with it */
} task;

uint32_t yc_sched_ctx;
static uv_key_t work_ctx;   /* a pool thread's: the context of the task it runs (thread local) */
static uv_thread_t loop_thread;
static bool keyed;

uint32_t yc_sched_ctx_now(void) {
    uv_thread_t self = uv_thread_self();
    if (!keyed || uv_thread_equal(&self, &loop_thread)) return yc_sched_ctx;
    return (uint32_t)(uintptr_t)uv_key_get(&work_ctx);
}

bool yc_on_loop_thread(void) {
    uv_thread_t self = uv_thread_self();
    return !keyed || uv_thread_equal(&self, &loop_thread);
}

/* t's after, with the context it was queued in */
static void run_after(task *t, bool ran) {
    if (!t->after) return;
    uint32_t was = yc_sched_ctx;
    yc_sched_ctx = t->ctx;
    t->after(t->u, ran);
    yc_sched_ctx = was;
}

static struct {
    uv_loop_t *loop;
    const yc_lane *lane;       /* the app's (yc_sched_init) */
    int lanes;
    task *queue[YC_SCHED_LANES_MAX];   /* waiting, oldest first */
    task *running;
    int nqueued[YC_SCHED_LANES_MAX], nrunning[YC_SCHED_LANES_MAX];
    unsigned long seq;
    bool quitting;
    yc_sched_stats st;
} Q;

static bool same(const char *a, const char *b) { return a && b && !strcmp(a, b); }

const char *yc_sched_lane_name(int lane) { return lane >= 0 && lane < Q.lanes && Q.lane[lane].name ? Q.lane[lane].name : "?"; }

/* V3: a task that waited or ran long, said with YCODE_TRACE_RES (the loop's: its own count) */
#define TRACE_WAIT 0.1
#define TRACE_RUN 0.5
static int trace = -1, trace_left = YC_TRACE_LINES;

static void trace_task(const task *t, const char *what, double waited, double ran) {
    if (trace < 0) trace = yc_trace_on();
    if (!trace || (waited < TRACE_WAIT && ran < TRACE_RUN)) return;
    int queued = 0, running = 0;
    for (const task *q = Q.queue[t->lane]; q; q = q->next) queued++;
    for (const task *r = Q.running; r; r = r->next) running += r->lane == t->lane;
    yc_trace_line(&trace_left, "task %s lane %s prio %d waited %.0f ms ran %.0f ms (lane now %d running, %d waiting) %s%s%s",
                  what, yc_sched_lane_name(t->lane), t->prio, waited * 1000, ran * 1000, running, queued,
                  t->key ? t->key : t->tag ? t->tag : t->serial ? t->serial : "-", t->serial && t->key ? " serial " : "", t->serial && t->key ? t->serial : "");
}

static void task_free(task *t) {
    yc_cancel_free(t->cancel);
    free(t->key);
    free(t->serial);
    free(t->tag);
    free(t);
}

/* a task that will not run: its owner frees what it holds */
void yc_sched_set_loop_thread(void) { loop_thread = uv_thread_self(); }

static void drop(task *t) {
    trace_task(t, "dropped", yc_now() - t->queued_at, 0);
    run_after(t, false);
    task_free(t);
}

static void unlink_queued(task *t) {
    for (task **pp = &Q.queue[t->lane]; *pp; pp = &(*pp)->next)
        if (*pp == t) { *pp = t->next; Q.nqueued[t->lane]--; t->next = NULL; return; }
}

/* the waiting tasks that match, dropped: all taken out of the queues first, then their afters run. An after may queue
 * or cancel tasks (yc_sched): a list walk that ran it in the middle could go on to a task it freed */
enum { DROP_KEY, DROP_TAG, DROP_UNKEPT, DROP_ALL };
static void drop_where(int how, const char *s) {
    task *gone = NULL, **tail = &gone;
    for (int l = 0; l < Q.lanes; l++)
        for (task *q = Q.queue[l], *n; q; q = n) {
            n = q->next;
            bool hit = how == DROP_KEY ? same(q->key, s) : how == DROP_TAG ? same(q->tag, s) : how == DROP_UNKEPT ? !(q->flags & YC_TASK_KEEP) : true;
            if (!hit) continue;
            unlink_queued(q);   /* (q->next NULL now) */
            *tail = q;
            tail = &q->next;
        }
    while (gone) {
        task *q = gone;
        gone = q->next;
        q->next = NULL;
        Q.st.dropped++;
        drop(q);
    }
}

/* may it start? not while one with its serial key runs, or an older one with it waits */
static bool startable(const task *t) {
    if (!t->serial) return true;
    for (const task *r = Q.running; r; r = r->next) if (same(r->serial, t->serial)) return false;
    for (int l = 0; l < Q.lanes; l++)
        for (const task *q = Q.queue[l]; q; q = q->next)
            if (q->seq < t->seq && same(q->serial, t->serial)) return false;
    return true;
}

static void on_work(uv_work_t *w) {
    task *t = (task *)w;
    yc_run_limits before = yc_run_limit(t->seconds, t->cancel);
    if (keyed) uv_key_set(&work_ctx, (void *)(uintptr_t)t->ctx);   /* what the work emits goes where its asker is */
    t->work(t->u);
    if (keyed) uv_key_set(&work_ctx, NULL);
    yc_run_limit_restore(before);
}

static void pump(void);

static void on_after(uv_work_t *w, int status) {
    task *t = (task *)w;
    for (task **pp = &Q.running; *pp; pp = &(*pp)->next)
        if (*pp == t) { *pp = t->next; break; }
    Q.nrunning[t->lane]--;
    Q.st.done++;
    double now = yc_now();
    yc_hist_add(&Q.st.run[t->lane], now - t->started_at);
    trace_task(t, "done", t->started_at - t->queued_at, now - t->started_at);
    run_after(t, status != UV_ECANCELED);
    task_free(t);
    pump();
}

static void start(task *t) {
    unlink_queued(t);
    t->started_at = yc_now();
    double waited = t->started_at - t->queued_at;
    if (waited > Q.st.longest_wait) Q.st.longest_wait = waited;
    yc_hist_add(&Q.st.wait[t->lane], waited);
    t->next = Q.running;
    Q.running = t;
    Q.nrunning[t->lane]++;
    uv_queue_work(Q.loop, &t->w, on_work, on_after);
}

/* each lane with room: its best startable task (priority, a level better each second waited, then age). V4: the last
 * place of a lane with more than one is a visible task's: what is not looked at (a refresh, a background count) takes
 * at most CAP - 1, so a view that waits with nothing to show is never queued behind them; once it has waited its
 * priority's seconds it ranks as a visible one and may take it too (else two visible tasks overlapping without end, an
 * agent working, would starve it: the Git view's worktree list, 2026-12-04) */
static void pump(void) {
    double now = yc_now();
    for (int l = 0; l < Q.lanes; l++) {
        int cap = Q.lane[l].cap > 0 ? Q.lane[l].cap : 1;
        while (Q.nrunning[l] < cap) {
            task *best = NULL;
            double best_rank = 0;
            bool last = cap > 1 && Q.nrunning[l] == cap - 1;
            for (task *t = Q.queue[l]; t; t = t->next) {
                double rank = t->prio - (now - t->queued_at);
                if (!startable(t) || (last && rank > YC_TASK_VISIBLE)) continue;
                if (!best || rank < best_rank || (rank == best_rank && t->seq < best->seq)) { best = t; best_rank = rank; }
            }
            if (!best) break;
            start(best);
        }
    }
}

void yc_sched_init(uv_loop_t *loop, const yc_lane *lanes, int n) {
    static const yc_lane one = { "work", 2, -1 };
    Q.loop = loop;
    Q.lane = lanes && n > 0 ? lanes : &one;
    Q.lanes = lanes && n > 0 ? (n < YC_SCHED_LANES_MAX ? n : YC_SCHED_LANES_MAX) : 1;
    if (!keyed && uv_key_create(&work_ctx) == 0) keyed = true;
    loop_thread = uv_thread_self();   /* called on the thread that runs the loop (or before it starts: yc_sched_set_loop_thread) */
    /* libuv reads it when the pool first starts; the user's own setting stays */
    char have[16];
    size_t hn = sizeof have;
    int threads = POOL_SPARE;
    for (int l = 0; l < Q.lanes; l++) threads += Q.lane[l].cap > 0 ? Q.lane[l].cap : 1;
    if (uv_os_getenv("UV_THREADPOOL_SIZE", have, &hn) == UV_ENOENT) {
        char v[16];
        yc_snprintf(v, sizeof v, "%d", threads);
        uv_os_setenv("UV_THREADPOOL_SIZE", v);
    }
}

void yc_sched(const yc_task_opts *o, void (*work)(void *u), void (*after)(void *u, bool ran), void *u) {
    task *t = calloc(1, sizeof *t);
    if (!t) abort();
    t->lane = o->lane >= 0 && o->lane < Q.lanes ? o->lane : 0;
    int kl = Q.lane[t->lane].keep_lane;
    if ((o->flags & YC_TASK_KEEP) && kl >= 0 && kl < Q.lanes) t->lane = kl;   /* V4: what changes a repository */
    t->prio = o->prio;
    t->flags = o->flags;
    t->key = yc_strdup(o->key);
    t->serial = yc_strdup(o->serial);
    t->tag = yc_strdup(o->tag);
    t->seconds = o->seconds;
    t->cancel = yc_cancel_new();
    t->work = work;
    t->after = after;
    t->u = u;
    t->ctx = yc_sched_ctx;
    t->seq = ++Q.seq;
    t->queued_at = yc_now();
    if (Q.quitting && !(t->flags & YC_TASK_KEEP)) { Q.st.dropped++; drop(t); return; }
    if ((t->flags & YC_TASK_KEEP) && t->serial) {   /* B12: one repository's changes waiting: at most KEEP_PER_SERIAL, past it refused */
        int n = 0;
        for (int l = 0; l < Q.lanes; l++) for (task *q = Q.queue[l]; q; q = q->next) n += same(q->serial, t->serial);
        if (n >= KEEP_PER_SERIAL) { Q.st.dropped++; Q.st.refused++; drop(t); return; }   /* its after (ran false) answers its asker */
    }
    /* the same key queued already: this one replaces it */
    task *old = NULL;
    if (t->key)
        for (int l = 0; l < Q.lanes && !old; l++)
            for (task *q = Q.queue[l]; q; q = q->next) if (same(q->key, t->key)) { old = q; break; }
    /* a lane full: its oldest background task that may be dropped goes */
    task *spill = NULL;
    if (Q.nqueued[t->lane] >= YC_SCHED_QUEUE_MAX)
        for (task *q = Q.queue[t->lane]; q; q = q->next)
            if (q != old && !(q->flags & YC_TASK_KEEP) && q->prio == YC_TASK_BACKGROUND) { spill = q; break; }
    task **pp = &Q.queue[t->lane];
    while (*pp) pp = &(*pp)->next;
    *pp = t;
    Q.nqueued[t->lane]++;
    /* both out of the queue before either's after runs: an after that queues may drop the other (drop_where) */
    if (old) unlink_queued(old);
    if (spill) unlink_queued(spill);
    if (old) { Q.st.replaced++; drop(old); }
    if (spill) { Q.st.dropped++; drop(spill); }
    pump();
}

void yc_sched_raise(const char *key, int prio) {
    if (!key) return;
    bool raised = false;
    for (int l = 0; l < Q.lanes; l++)
        for (task *q = Q.queue[l]; q; q = q->next)
            if (same(q->key, key) && prio < q->prio) { q->prio = prio; raised = true; }
    if (raised) pump();
}

void yc_sched_cancel_key(const char *key) {
    if (!key) return;
    for (task *r = Q.running; r; r = r->next) if (same(r->key, key)) yc_cancel_set(r->cancel);
    drop_where(DROP_KEY, key);
    pump();
}

void yc_sched_cancel_tag(const char *tag) {
    if (!tag) return;
    for (task *r = Q.running; r; r = r->next) if (same(r->tag, tag)) yc_cancel_set(r->cancel);
    drop_where(DROP_TAG, tag);
    pump();
}

void yc_sched_shutdown(void) {
    Q.quitting = true;
    for (task *r = Q.running; r; r = r->next) if (!(r->flags & YC_TASK_KEEP)) yc_cancel_set(r->cancel);
    drop_where(DROP_UNKEPT, NULL);
}

/* C4: quitting took too long: what runs is stopped (its commands' process groups killed), what waits goes, KEEP or not */
void yc_sched_stop_all(void) {
    for (task *r = Q.running; r; r = r->next) yc_cancel_set(r->cancel);
    drop_where(DROP_ALL, NULL);
}

void yc_sched_get_stats(yc_sched_stats *out) {
    *out = Q.st;
    out->lanes = Q.lanes;
    for (int l = 0; l < Q.lanes; l++) { out->queued[l] = Q.nqueued[l]; out->running[l] = Q.nrunning[l]; }
}
