/* The core's work on libuv's thread pool, admitted by lanes (CLAUDE.md: 不阻塞、能取消、有截止时间).
 *
 * Every task names a lane; a lane runs at most so many tasks at once, so a lane stuck (a git fetch
 * waiting on the network, a search over a huge folder) cannot hold up the others: the pool has
 * more threads than the lanes take together. Within a lane the task with the best priority runs
 * first, a waiting task gaining a level each second so none starves.
 *
 * A task with a key replaces a queued task with the same key (the newer request has the newer
 * answer: a second read of a file, git status asked again): the one replaced never runs, its
 * after() gets ran = false. A key running while another comes in: the new one queues behind it.
 * A task with a serial key waits while another with the same serial key runs: one at a time, in
 * the order they came (writes to one file, git commands that change one repository).
 * YC_TASK_KEEP: never dropped for room or at shutdown (saves, commits, checkpoints); still replaced
 * by a newer task with its key, when it has one.
 *
 * work runs on a pool thread with yc_run_limit set to the task's seconds and cancel flag; it may
 * call only thread-safe things (yc_emit, gitops, the file system). after runs on the loop.
 * Not thread-safe: the loop's thread only. */
#ifndef YC_SCHED_H
#define YC_SCHED_H

#include "proto/msg.h"   /* YC_PRIO_* */
#include "base/hist.h"
#include <stdbool.h>
#include <uv.h>

/* DB (C8): the conversation's reads of the database (a thread's items, its index, a page, a tool's output), apart from
 * IO, so a folder on a stuck network disk does not hold the conversation up */
/* GITW (V4): git that changes a repository or works over all of it (checkpoints, a turn's counts, commits, worktrees): every
 * KEEP task asked for on GIT runs here, so the reads a view waits for are not queued behind them */
enum { YC_LANE_IO, YC_LANE_GIT, YC_LANE_BULK, YC_LANE_NET, YC_LANE_DB, YC_LANE_GITW, YC_LANES };
enum { YC_TASK_KEEP = 1 };

#define YC_SCHED_QUEUE_MAX 256   /* tasks waiting in one lane; past it, the oldest droppable background one goes */

typedef struct {
    int lane, prio;
    unsigned flags;            /* YC_TASK_* */
    const char *key;           /* NULL, or replaces a queued task with this key (copied) */
    const char *serial;        /* NULL, or one at a time with the others of this serial key (copied) */
    const char *tag;           /* NULL, or what yc_sched_cancel_tag stops it by (copied; unlike key, never replaces) */
    double seconds;            /* each command's deadline (proc.h); 0: the default */
} yc_task_opts;

/* The client whose command is being handled (its id; 0 none: a timer, a child's exit, the core's own work), set by
 * the core around each command; a task queued then keeps it and its after runs with it set again, so a result
 * goes back to the client that asked (proto/route.h YC_AUD_REQUESTER) without every task carrying it. */
extern uint32_t yc_requester;
uint32_t yc_requester_now(void);   /* yc_requester on the loop; on a pool thread, the client of the task it runs */
bool yc_on_loop_thread(void);
void yc_sched_set_loop_thread(void);   /* the loop runs on this thread (its init was made on another) */

void yc_sched_init(uv_loop_t *loop);
/* Queues work(u), then after(u, ran) on the loop (ran false: dropped before it started). */
void yc_sched(const yc_task_opts *o, void (*work)(void *u), void (*after)(void *u, bool ran), void *u);
/* The queued tasks with this key go at prio, when it is better than theirs (someone looks now at what was a refresh). */
void yc_sched_raise(const char *key, int prio);
/* Stops the tasks with this key: queued ones are dropped, a running one's commands are stopped. */
void yc_sched_cancel_key(const char *key);
void yc_sched_cancel_tag(const char *tag);   /* the same, by tag (C5: a root's network git, CMD_GIT_CANCEL) */
/* Quitting: drops what is queued but YC_TASK_KEEP, stops the commands of what runs (but KEEP). */
void yc_sched_shutdown(void);
void yc_sched_stop_all(void);   /* quitting past its 2 s (C4): KEEP tasks stopped and dropped too */

typedef struct {
    int queued[YC_LANES], running[YC_LANES];
    unsigned long done, dropped, replaced, refused;   /* refused: KEEP tasks past KEEP_PER_SERIAL (B12) */
    double longest_wait;       /* seconds a task waited to start, the most so far */
    yc_hist wait[YC_LANES], run[YC_LANES];   /* V3: each lane's tasks, queued to started, started to done */
} yc_sched_stats;
extern const char *const YC_LANE_NAMES[YC_LANES];   /* "io", "git" ..., for the trace and RK_STATS */
void yc_sched_get_stats(yc_sched_stats *out);

#endif
