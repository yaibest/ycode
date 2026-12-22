/* The core's lanes (lanes.h): how many of each run at once, 14 together (the pool has two more threads). */
#include "core/lanes.h"
#include "proto/msg.h"

const yb_lane YC_CORE_LANES[YC_LANES] = {
    [YC_LANE_IO] = { "io", 2, -1 },
    [YC_LANE_GIT] = { "git", 2, YC_LANE_GITW },
    [YC_LANE_BULK] = { "bulk", 1, -1 },
    [YC_LANE_NET] = { "net", 3, -1 },     /* C5: a push stuck does not hold the rest of NET */
    [YC_LANE_DB] = { "db", 2, -1 },       /* C8 */
    [YC_LANE_GITW] = { "gitw", 2, -1 },   /* V4 */
    [YC_LANE_RUN] = { "run", 2, -1 },     /* SC20: a check in the background leaves one for a formatter someone waits for */
};

/* the core hands the UI's priorities (YC_PRIO_*, CMD_SUB) to the scheduler as they are */
typedef char prio_visible_same[YC_PRIO_VISIBLE == YB_TASK_VISIBLE ? 1 : -1];
typedef char prio_prefetch_same[YC_PRIO_PREFETCH == YB_TASK_PREFETCH ? 1 : -1];
typedef char prio_background_same[YC_PRIO_BACKGROUND == YB_TASK_BACKGROUND ? 1 : -1];
