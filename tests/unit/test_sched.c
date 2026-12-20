/* The scheduler (os/sched.h) with lanes like ycode's core's, on a loop of its own: caps, a stuck lane not holding up
 * the others, priority, a key replacing what it queued, serial keys in order, cancelling,
 * shutting down, a full lane. */
#include "unit.h"
#include "base/util.h"
#include "base/hist.h"
#include "os/sched.h"
#include "os/proc.h"
#include <stdlib.h>
#include <string.h>
#include <uv.h>

static uv_mutex_t lock;
static int now_running, most_running;
static char order[64];   /* the tasks' letters, in the order they started */
static int ndone, ndropped;

/* the lanes of the test: ycode's core's (core/lanes.c), so the caps below are its */
enum { YC_LANE_IO, YC_LANE_GIT, YC_LANE_BULK, YC_LANE_NET, YC_LANE_DB, YC_LANE_GITW, YC_LANES };
static const yc_lane LANES[YC_LANES] = {
    { "io", 2, -1 }, { "git", 2, YC_LANE_GITW }, { "bulk", 1, -1 }, { "net", 3, -1 }, { "db", 2, -1 }, { "gitw", 2, -1 },
};

typedef struct { char name; int ms; double ended; int status; bool run_sleep; } job;

static void work(void *u) {
    job *j = u;
    uv_mutex_lock(&lock);
    size_t n = strlen(order);
    if (n + 1 < sizeof order) { order[n] = j->name; order[n + 1] = 0; }
    if (++now_running > most_running) most_running = now_running;
    uv_mutex_unlock(&lock);
    if (j->run_sleep) {   /* a command that would run for 30 s */
        char *argv[] = { "/bin/sleep", "30", NULL };
        j->status = yc_run(NULL, argv, NULL, NULL, 0);
    } else if (j->ms) uv_sleep((unsigned)j->ms);
    uv_mutex_lock(&lock);
    now_running--;
    uv_mutex_unlock(&lock);
}

static void after(void *u, bool ran) {
    job *j = u;
    j->ended = yc_now();
    if (ran) ndone++; else { ndropped++; j->status = 99; }
}

static uv_loop_t loop;

static void reset(void) { order[0] = 0; now_running = most_running = ndone = ndropped = 0; }

static void add(job *j, int lane, int prio, unsigned flags, const char *key, const char *serial) {
    yc_sched(&(yc_task_opts){ .lane = lane, .prio = prio, .flags = flags, .key = key, .serial = serial }, work, after, j);
}

static void add_late(uv_timer_t *t) {   /* a visible GIT task, from the loop a while later */
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_GIT, .prio = YC_TASK_VISIBLE }, work, after, t->data);
    uv_close((uv_handle_t *)t, NULL);
}

static void cancel_k(uv_timer_t *t) { (void)t; yc_sched_cancel_key("k"); }

static void after_cancels_b(void *u, bool ran) { after(u, ran); yc_sched_cancel_key("b"); }   /* re-enters while A is dropped */

static uint32_t seen_req[2];
static void after_seen0(void *u, bool ran) { after(u, ran); seen_req[0] = yc_sched_ctx; }
static void after_seen1(void *u, bool ran) { after(u, ran); seen_req[1] = yc_sched_ctx; }

void test_sched(void) {
#ifndef _WIN32
    uv_mutex_init(&lock);
    uv_loop_init(&loop);
    yc_sched_init(&loop, LANES, YC_LANES);

    /* a task's after runs as the client whose command queued it, and the one before is back after it */
    reset();
    static uint32_t seen[2];
    job q[2] = { { 'q', 5 }, { 'r', 5 } };
    yc_sched_ctx = 7;
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO }, work, after_seen0, &q[0]);
    yc_sched_ctx = 0;
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO }, work, after_seen1, &q[1]);
    yc_sched_ctx = 3;
    uv_run(&loop, UV_RUN_DEFAULT);
    seen[0] = seen_req[0]; seen[1] = seen_req[1];
    CHECK(seen[0] == 7 && seen[1] == 0 && yc_sched_ctx == 3);
    yc_sched_ctx = 0;

    /* a lane runs its cap at once (GIT: 2) */
    reset();
    job g[5];
    for (int i = 0; i < 5; i++) { g[i] = (job){ (char)('a' + i), 60 }; add(&g[i], YC_LANE_GIT, YC_TASK_VISIBLE, 0, NULL, NULL); }
    uv_run(&loop, UV_RUN_DEFAULT);
    CHECK(ndone == 5 && most_running == 2);

    /* a stuck lane (NET) does not hold up the others: IO's tasks end long before it */
    reset();
    job slow = { 'n', 600 }, io[4];
    add(&slow, YC_LANE_NET, YC_TASK_VISIBLE, 0, NULL, NULL);
    for (int i = 0; i < 4; i++) { io[i] = (job){ (char)('a' + i), 20 }; add(&io[i], YC_LANE_IO, YC_TASK_VISIBLE, 0, NULL, NULL); }
    uv_run(&loop, UV_RUN_DEFAULT);
    CHECK(io[3].ended < slow.ended - 0.3);

    /* C8: IO stuck on both its places (a folder on a dead network disk) does not hold up the conversation's reads (DB) */
    reset();
    job stuck[2] = { { 's', 600 }, { 't', 600 } }, db[3];
    for (int i = 0; i < 2; i++) add(&stuck[i], YC_LANE_IO, YC_TASK_VISIBLE, 0, NULL, NULL);
    for (int i = 0; i < 3; i++) { db[i] = (job){ (char)('a' + i), 20 }; add(&db[i], YC_LANE_DB, YC_TASK_VISIBLE, 0, NULL, NULL); }
    uv_run(&loop, UV_RUN_DEFAULT);
    CHECK(db[2].ended < stuck[0].ended - 0.3 && db[2].ended < stuck[1].ended - 0.3);

    /* priority: behind a running task, a visible one goes before the background one queued earlier */
    reset();
    job block = { 'x', 100 }, back = { 'b', 1 }, vis = { 'v', 1 };
    add(&block, YC_LANE_BULK, YC_TASK_VISIBLE, 0, NULL, NULL);
    add(&back, YC_LANE_BULK, YC_TASK_BACKGROUND, 0, NULL, NULL);
    add(&vis, YC_LANE_BULK, YC_TASK_VISIBLE, 0, NULL, NULL);
    uv_run(&loop, UV_RUN_DEFAULT);
    CHECK(!strcmp(order, "xvb"));

    /* a key replaces what it queued (the newer request wins); one running stays */
    reset();
    yc_sched_stats st0, st1;
    yc_sched_get_stats(&st0);
    job k0 = { '0', 100 }, k1 = { '1', 1 }, k2 = { '2', 1 };
    add(&k0, YC_LANE_BULK, YC_TASK_VISIBLE, 0, "same", NULL);   /* starts at once */
    add(&k1, YC_LANE_BULK, YC_TASK_VISIBLE, 0, "same", NULL);   /* waits... */
    add(&k2, YC_LANE_BULK, YC_TASK_VISIBLE, 0, "same", NULL);   /* ...and is replaced by this one */
    uv_run(&loop, UV_RUN_DEFAULT);
    yc_sched_get_stats(&st1);
    CHECK(!strcmp(order, "02") && k1.status == 99 && ndropped == 1 && st1.replaced == st0.replaced + 1);

    /* serial keys: one at a time, in order, across lanes (a commit, then a push of the repository) */
    reset();
    job s1 = { 'c', 80 }, s2 = { 'p', 10 }, s3 = { 'o', 10 };
    add(&s1, YC_LANE_GIT, YC_TASK_BACKGROUND, YC_TASK_KEEP, NULL, "/repo");
    add(&s2, YC_LANE_NET, YC_TASK_VISIBLE, YC_TASK_KEEP, NULL, "/repo");
    add(&s3, YC_LANE_GIT, YC_TASK_VISIBLE, 0, NULL, "/other");   /* another repository: not held up */
    uv_run(&loop, UV_RUN_DEFAULT);
    CHECK(most_running == 2 && s2.ended > s1.ended && strchr(order, 'c') < strchr(order, 'p'));

    /* cancelling a key: the running task's command stops, a queued one is dropped */
    reset();
    job c0 = { 'r', 0, 0, 0, true }, c1 = { 'q', 1 };
    add(&c0, YC_LANE_BULK, YC_TASK_VISIBLE, 0, "k", NULL);
    add(&c1, YC_LANE_BULK, YC_TASK_VISIBLE, 0, "k2", NULL);
    uv_timer_t tm;
    uv_timer_init(&loop, &tm);
    uv_timer_start(&tm, cancel_k, 200, 0);
    double t0 = yc_now();
    uv_run(&loop, UV_RUN_DEFAULT);
    CHECK(c0.status == YC_RUN_CANCELLED && c0.ended - t0 < 1.5 && ndone == 2);
    uv_close((uv_handle_t *)&tm, NULL);
    uv_run(&loop, UV_RUN_DEFAULT);

    /* a full lane: background tasks that may be dropped make room; kept ones never go */
    reset();
    job hold = { 'h', 50 };
    add(&hold, YC_LANE_BULK, YC_TASK_VISIBLE, 0, NULL, NULL);
    static job many[YC_SCHED_QUEUE_MAX + 20];
    for (int i = 0; i < YC_SCHED_QUEUE_MAX + 20; i++) {
        many[i] = (job){ 'm', 0 };
        add(&many[i], YC_LANE_BULK, YC_TASK_BACKGROUND, i % 2 ? YC_TASK_KEEP : 0, NULL, NULL);
    }
    yc_sched_stats st;
    yc_sched_get_stats(&st);
    CHECK(st.queued[YC_LANE_BULK] <= YC_SCHED_QUEUE_MAX && ndropped == 20);
    uv_run(&loop, UV_RUN_DEFAULT);
    bool kept = true;
    for (int i = 1; i < YC_SCHED_QUEUE_MAX + 20; i += 2) kept = kept && many[i].status != 99;
    CHECK(kept && ndone + ndropped == YC_SCHED_QUEUE_MAX + 21);

    /* an after run while a cancel walks the queue cancels the task next to it: both dropped, the walk not led onto the
     * freed one (it was: the walk kept a pointer to the next task, freed by that after) */
    reset();
    job sh = { 's', 50 }, ja = { 'a', 1 }, jb = { 'b', 1 };
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_BULK, .prio = YC_TASK_VISIBLE, .serial = "ser" }, work, after, &sh);
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_BULK, .prio = YC_TASK_VISIBLE, .serial = "ser", .tag = "t" }, work, after_cancels_b, &ja);
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_BULK, .prio = YC_TASK_VISIBLE, .serial = "ser", .key = "b" }, work, after, &jb);
    yc_sched_cancel_tag("t");
    uv_run(&loop, UV_RUN_DEFAULT);
    CHECK(ja.status == 99 && jb.status == 99 && sh.status != 99 && ndropped == 2);

    /* V3: durations by powers of two of a millisecond; a quantile is its bucket's top, never above the longest */
    yc_hist h = { { 0 } };
    CHECK(yc_hist_ms(&h, 0.95) == 0);
    for (int i = 0; i < 90; i++) yc_hist_add(&h, 0.0005);   /* under 1 ms */
    for (int i = 0; i < 10; i++) yc_hist_add(&h, 0.300);    /* 256..512 ms */
    CHECK(h.count == 100 && h.n[0] == 90 && h.n[9] == 10);
    CHECK(yc_hist_ms(&h, 0.5) == 1 && yc_hist_ms(&h, 0.95) > 299 && yc_hist_ms(&h, 0.95) < 301);   /* (300, the longest: not 512) */
    yc_hist_add(&h, 100.0);   /* past the last edge: the last bucket */
    CHECK(h.n[YC_HIST_BUCKETS - 1] == 1 && yc_hist_ms(&h, 1.0) == 100000);
    /* each lane counts its tasks' waits and runs: BULK runs one at a time, so the second of two 60 ms tasks waits */
    reset();
    yc_sched_stats before, after_st;
    yc_sched_get_stats(&before);
    job w1 = { 'w', 60 }, w2 = { 'x', 60 };
    add(&w1, YC_LANE_BULK, YC_TASK_VISIBLE, 0, NULL, NULL);
    add(&w2, YC_LANE_BULK, YC_TASK_VISIBLE, 0, NULL, NULL);
    uv_run(&loop, UV_RUN_DEFAULT);
    yc_sched_get_stats(&after_st);
    CHECK(after_st.wait[YC_LANE_BULK].count == before.wait[YC_LANE_BULK].count + 2 && after_st.run[YC_LANE_BULK].count == before.run[YC_LANE_BULK].count + 2);
    CHECK(after_st.wait[YC_LANE_BULK].max >= 0.05 && after_st.run[YC_LANE_BULK].max >= 0.05);
    CHECK(after_st.wait[YC_LANE_GIT].count == before.wait[YC_LANE_GIT].count && !strcmp(yc_sched_lane_name(YC_LANE_BULK), "bulk"));

    /* V4: git that changes a repository (KEEP) runs on GITW, not on the GIT lane the views' reads wait on */
    reset();
    yc_sched_get_stats(&before);
    job kw = { 'k', 1 }, rd = { 'r', 1 };
    add(&kw, YC_LANE_GIT, YC_TASK_VISIBLE, YC_TASK_KEEP, NULL, "repo");
    add(&rd, YC_LANE_GIT, YC_TASK_VISIBLE, 0, NULL, NULL);
    uv_run(&loop, UV_RUN_DEFAULT);
    yc_sched_get_stats(&after_st);
    CHECK(after_st.run[YC_LANE_GITW].count == before.run[YC_LANE_GITW].count + 1 && after_st.run[YC_LANE_GIT].count == before.run[YC_LANE_GIT].count + 1);
    /* V4: what is not looked at takes at most CAP - 1 of a lane's places: three background reads on GIT (2) run one at a
     * time, and a visible one asked after them starts at once, beside the first */
    reset();
    job b1 = { '1', 80 }, b2 = { '2', 80 }, b3 = { '3', 80 }, vjob = { 'v', 10 };
    add(&b1, YC_LANE_GIT, YC_TASK_BACKGROUND, 0, NULL, NULL);
    add(&b2, YC_LANE_GIT, YC_TASK_BACKGROUND, 0, NULL, NULL);
    add(&b3, YC_LANE_GIT, YC_TASK_BACKGROUND, 0, NULL, NULL);
    add(&vjob, YC_LANE_GIT, YC_TASK_VISIBLE, 0, NULL, NULL);
    uv_run(&loop, UV_RUN_DEFAULT);
    CHECK((!strcmp(order, "1v23") || !strcmp(order, "v123")) && most_running == 2);   /* (1 and v start together: either first) */
    /* ... but not for ever: a background task that has waited its priority's seconds takes the last place too. A visible
     * task runs 2.6 s; a background one waits beside it; at 2.2 s another visible one comes: the background one, aged
     * past it, starts first (the old rule kept it out while anything ran: starved under an agent's endless reads) */
    reset();
    job longv = { 'a', 2600 }, bg = { 'b', 10 }, comes = { 'c', 10 };
    add(&longv, YC_LANE_GIT, YC_TASK_VISIBLE, 0, NULL, NULL);
    uv_sleep(50);
    add(&bg, YC_LANE_GIT, YC_TASK_BACKGROUND, 0, NULL, NULL);
    uv_timer_t later;
    uv_timer_init(&loop, &later);
    later.data = &comes;
    uv_timer_start(&later, add_late, 2200, 0);
    uv_run(&loop, UV_RUN_DEFAULT);
    CHECK(!strcmp(order, "abc"));
    /* a queued refresh raised to visible when someone looks (yc_sched_raise): it takes the last place at once */
    reset();
    job holder = { 'h', 300 }, refresh = { 'r', 10 };
    add(&holder, YC_LANE_GIT, YC_TASK_VISIBLE, 0, NULL, NULL);
    add(&refresh, YC_LANE_GIT, YC_TASK_PREFETCH, 0, "res:k", NULL);
    uv_sleep(20);
    CHECK(!strchr(order, 'r'));   /* kept out of the last place */
    yc_sched_raise("res:k", YC_TASK_VISIBLE);
    uv_sleep(100);
    CHECK(strchr(order, 'r') != NULL);   /* started beside the long one */
    uv_run(&loop, UV_RUN_DEFAULT);

    /* shutting down: queued tasks go but the kept ones; a running one's command stops */
    reset();
    job r0 = { 'r', 0, 0, 0, true }, d0 = { 'd', 1 }, s0 = { 's', 1 };
    add(&r0, YC_LANE_BULK, YC_TASK_VISIBLE, 0, NULL, NULL);
    add(&d0, YC_LANE_BULK, YC_TASK_VISIBLE, 0, NULL, NULL);
    add(&s0, YC_LANE_BULK, YC_TASK_VISIBLE, YC_TASK_KEEP, NULL, NULL);
    uv_sleep(100);   /* r0 started */
    yc_sched_shutdown();
    t0 = yc_now();
    uv_run(&loop, UV_RUN_DEFAULT);
    CHECK(r0.status == YC_RUN_CANCELLED && d0.status == 99 && s0.status != 99 && yc_now() - t0 < 1.5);
    job late = { 'l', 1 };
    add(&late, YC_LANE_IO, YC_TASK_VISIBLE, 0, NULL, NULL);   /* after shutdown: dropped at once */
    CHECK(late.status == 99);
    uv_loop_close(&loop);
#endif
}
