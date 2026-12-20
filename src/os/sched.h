/* Work on libuv's thread pool, admitted by lanes the app names (yb_sched_init): 不阻塞、能取消、有截止时间.
 *
 * Every task names a lane; a lane runs at most its cap at once, so a lane stuck (a git fetch
 * waiting on the network, a search over a huge folder) cannot hold up the others: the pool gets
 * more threads than the lanes take together. A task's priority is one of YB_TASK_VISIBLE ..
 * YB_TASK_BACKGROUND (0 the best). Within a lane the task with the best priority runs
 * first, a waiting task gaining a level each second so none starves.
 *
 * A task with a key replaces a queued task with the same key (the newer request has the newer
 * answer: a second read of a file, git status asked again): the one replaced never runs, its
 * after() gets ran = false. A key running while another comes in: the new one queues behind it.
 * A task with a serial key waits while another with the same serial key runs: one at a time, in
 * the order they came (writes to one file, git commands that change one repository).
 * YB_TASK_KEEP: never dropped for room or at shutdown (saves, commits, checkpoints); still replaced
 * by a newer task with its key, when it has one.
 *
 * work runs on a pool thread with yb_run_limit set to the task's seconds and cancel flag; it may
 * call only thread-safe things (yc_emit, gitops, the file system). after runs on the loop.
 * Not thread-safe: the loop's thread only. */
#ifndef YB_SCHED_H
#define YB_SCHED_H

#include "base/hist.h"
#include <stdbool.h>
#include <uv.h>

/* A lane: its name (the trace, the stats), how many of its tasks run at once, and the lane its KEEP tasks go to instead
 * (-1 none: their own), so what must not be dropped (writes) is not queued in front of the reads a view waits for. */
typedef struct {
    const char *name;
    int cap;
    int keep_lane;
} yb_lane;
#define YB_SCHED_LANES_MAX 12   /* lanes an app may name; yb_sched_init takes the first this many */

enum { YB_TASK_VISIBLE = 0, YB_TASK_PREFETCH, YB_TASK_BACKGROUND };   /* priorities: what is on screen, what may be soon, the rest */
enum { YB_TASK_KEEP = 1 };

#define YB_SCHED_QUEUE_MAX 256   /* tasks waiting in one lane; past it, the oldest droppable background one goes */

typedef struct {
    int lane, prio;
    unsigned flags;            /* YC_TASK_* */
    const char *key;           /* NULL, or replaces a queued task with this key (copied) */
    const char *serial;        /* NULL, or one at a time with the others of this serial key (copied) */
    const char *tag;           /* NULL, or what yb_sched_cancel_tag stops it by (copied; unlike key, never replaces) */
    double seconds;            /* each command's deadline (proc.h); 0: the default */
} yb_task_opts;

/* The context the loop is working for (an id the app gives meaning to: ycode's core sets it to the client whose command
 * it handles, 0 none), set by the app around what it handles; a task queued then keeps it, its work sees it
 * (yb_sched_ctx_now) and its after runs with it set again, so a result goes back to whoever asked without every task
 * carrying it. */
extern uint32_t yb_sched_ctx;
uint32_t yb_sched_ctx_now(void);   /* yb_sched_ctx on the loop; on a pool thread, the context of the task it runs */
bool yb_on_loop_thread(void);
void yb_sched_set_loop_thread(void);   /* the loop runs on this thread (its init was made on another) */

/* lanes: n of them (at most YB_SCHED_LANES_MAX), kept by pointer (static data); the pool gets their caps' sum + 2 threads
 * unless UV_THREADPOOL_SIZE says otherwise. A task's lane out of range runs on lane 0. */
void yb_sched_init(uv_loop_t *loop, const yb_lane *lanes, int n);
/* Queues work(u), then after(u, ran) on the loop (ran false: dropped before it started). */
void yb_sched(const yb_task_opts *o, void (*work)(void *u), void (*after)(void *u, bool ran), void *u);
/* The queued tasks with this key go at prio, when it is better than theirs (someone looks now at what was a refresh). */
void yb_sched_raise(const char *key, int prio);
/* Stops the tasks with this key: queued ones are dropped, a running one's commands are stopped. */
void yb_sched_cancel_key(const char *key);
void yb_sched_cancel_tag(const char *tag);   /* the same, by tag (C5: a root's network git, CMD_GIT_CANCEL) */
/* Quitting: drops what is queued but YB_TASK_KEEP, stops the commands of what runs (but KEEP). */
void yb_sched_shutdown(void);
void yb_sched_stop_all(void);   /* quitting past its 2 s (C4): KEEP tasks stopped and dropped too */

typedef struct {
    int lanes;                 /* how many of the arrays below are in use */
    int queued[YB_SCHED_LANES_MAX], running[YB_SCHED_LANES_MAX];
    unsigned long done, dropped, replaced, refused;   /* refused: KEEP tasks past KEEP_PER_SERIAL (B12) */
    double longest_wait;       /* seconds a task waited to start, the most so far */
    yb_hist wait[YB_SCHED_LANES_MAX], run[YB_SCHED_LANES_MAX];   /* V3: each lane's tasks, queued to started, started to done */
} yb_sched_stats;
const char *yb_sched_lane_name(int lane);   /* its name ("?" out of range) */
void yb_sched_get_stats(yb_sched_stats *out);

#endif
