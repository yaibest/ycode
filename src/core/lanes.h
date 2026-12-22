/* The core's lanes on the scheduler (os/sched.h): which work waits for which (CLAUDE.md 不阻塞、能取消、有截止时间).
 * DB (C8): the conversation's reads of the database (a thread's items, its index, a page, a tool's output), apart from
 * IO, so a folder on a stuck network disk does not hold the conversation up.
 * GITW (V4): git that changes a repository or works over all of it (checkpoints, a turn's counts, commits, worktrees):
 * every KEEP task asked for on GIT runs here, so the reads a view waits for are not queued behind them.
 * RUN (SC20): programs of the person's that may take their whole deadline (an automation's check, a formatter), so two
 * of them do not hold up opening a file. */
#ifndef YC_LANES_H
#define YC_LANES_H

#include "os/sched.h"

enum { YC_LANE_IO, YC_LANE_GIT, YC_LANE_BULK, YC_LANE_NET, YC_LANE_DB, YC_LANE_GITW, YC_LANE_RUN, YC_LANES };
extern const yb_lane YC_CORE_LANES[YC_LANES];
#define yc_core_sched_init(loop) yb_sched_init((loop), YC_CORE_LANES, YC_LANES)

/* the client whose command the core handles (proto/route.h YC_AUD_REQUESTER): the scheduler's context */
#define yc_requester yb_sched_ctx
#define yc_requester_now yb_sched_ctx_now

#endif
