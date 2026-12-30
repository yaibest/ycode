/* The background tasks an agent starts and the core keeps (docs/design/agent/tasks.md): a command run once (a test suite, a build), or
 * looked at again and again until it exits with 0 (a CI run, a deploy). It goes on when the turn ends, the agent sleeps or its
 * process goes; when it is over its conversation is told in a message. tasks.c keeps them and runs them, tasktext.c has the words
 * (pure), mcp/tasktool.c is the agent's side. The loop's, but tasktext.c. */
#ifndef YC_TASKS_H
#define YC_TASKS_H
#include "core/core_internal.h"

#define YC_TASKS_EACH 4              /* a conversation's that are not over; past it refused, told which */
#define YC_TASKS_ALL 24              /* everyone's; past it refused */
#define YC_TASKS_KEPT 50             /* those over, kept to be asked about and their output with them (YC_TASKS_DAYS at most); the oldest go */
#define YC_TASKS_DAYS 7
#define YC_TASK_COMMAND (8u << 10)   /* bytes of a command; longer refused: the person could not see it whole */
#define YC_TASK_TITLE 100            /* bytes of a title, cut there */
#define YC_TASK_MINUTES 60           /* its deadline, unless asked */
#define YC_TASK_MINUTES_MAX 1440
#define YC_TASK_EVERY_MIN 15         /* seconds between two looks; others are taken as the nearest */
#define YC_TASK_EVERY_MAX 3600
#define YC_TASK_LOOK 60              /* seconds a look may take; then it is ended, and has not found it over */
#define YC_TASK_LOG (64u << 20)      /* bytes of output; past it the task is ended */
#define YC_TASK_TAIL (4u << 10)      /* bytes of its end given to the agent */
#define YC_TASK_HOLD 5.0             /* its call waits so long (s) for a command that fails at once */
#define YC_TASK_HOLD_LOOK 20.0       /* ... for a first look */
#define YC_TASK_ID "yc:"             /* before its number, among the background tasks of EV_SUMMARY (an agent's own have other ids) */

enum { YC_TASK_ASKED, YC_TASK_ON, YC_TASK_OVER };
enum { YC_TASK_WHY_NONE, YC_TASK_WHY_LOG, YC_TASK_WHY_START, YC_TASK_WHY_ABSENT, YC_TASK_WHY_DIR };   /* over because: its output grew past YC_TASK_LOG; it could not be started; a look has no such command (126, 127); its folder was deleted */

struct yc_shrun;
typedef struct yc_task {
    int64_t id, thread;
    char *title, *cmd, *dir;         /* dir: where its agent worked when it asked */
    int every;                       /* s between two looks, 0: run once */
    int since;                       /* the conversation's last item when it began (what was changed after it, it has not seen) */
    int64_t began, until, ended;     /* Unix ms */
    int state;
    int how;                         /* over: YC_BG_END_*; LEFT: it never ran (reason) */
    int why;                         /* YC_TASK_WHY_* */
    char *reason;                    /* why it never ran, for its agent; or why it could not be started */
    int looks, status;               /* looks ended; the last status (a signal negative) */
    bool slow;                       /* the last look did not end in YC_TASK_LOOK */
    char *out;                       /* the end of what it said last, as text; NULL nothing read yet */
    int64_t size;                    /* bytes it said (the last look's) */
    /* tasks.c's own */
    int step, ending;                /* where its process is; ending: YC_BG_END_* it is to be over with, 0 not */
    struct yc_shrun *run;
    double at, next;                 /* yb_now(): this run began; the next look */
    double heard;                    /* a call waits for it: asked about then last; 0: none */
    bool told;                       /* its agent knows how it ended, or need not */
    bool at_once;                    /* its agent can be told in the middle of a turn */
    bool during;                     /* it ended while a turn ran that could not be told: that turn may have used it already */
    int ask;                         /* the request to the person */
    struct yc_task *link;
} yc_task;

/* ---- tasks.c ---- */
yc_task *yc_task_start(yc_thread *t, const char *title, const char *cmd, int every, int minutes, char **no);   /* NULL: refused, *no why (malloc'd). It may be over at once: refused by its mode */
yc_task *yc_task_of(const yc_thread *t, int64_t id);    /* NULL: none of its */
int yc_tasks_each(const yc_thread *t, yc_task **out, int max);   /* its, the newest first, those over too */
void yc_task_heard(yc_task *k, bool waits);             /* its call still waits (each tick), or has been answered: from now on a message tells; over, the one that waits is taken back */
void yc_task_stop(yc_task *k, bool by_agent);           /* by its agent: which is not told again */
bool yc_tasks_on(const yc_thread *t);                   /* one of its is not over */
int yc_tasks_going(void);                               /* everyone's that are not over (the core stays for them) */
void yc_tasks_turn_ended(yc_thread *t);                 /* what the person was asked lapsed with the turn */
void yc_tasks_thread_gone(int64_t thread);
void yc_tasks_dir_gone(const char *dir);                /* a folder goes (a worktree deleted): what runs in it is ended */
void yc_tasks_load(void);                               /* at the start: those the last run left */
void yc_tasks_go(void);                                 /* the environment is there: they go on */
void yc_tasks_tick(void);                               /* each second */
void yc_tasks_quit(void);
/* (the request to the person: core_internal.h yc_task_token, yc_task_answer) */
/* among its background tasks (state.c) */
void yc_tasks_lines(const yc_thread *t, yb_buf *b);
char *yc_task_log(int64_t thread, const char *id);      /* its output's file, malloc'd; NULL not one of these */
const char *yc_task_command(int64_t thread, const char *id);
bool yc_task_stop_id(const yc_thread *t, const char *id);   /* CMD_BG_STOP: false: not one of these */

/* ---- tasktext.c: pure, English: for the agent ---- */
char *yc_task_began(const yc_task *k, const char *log, int64_t now);           /* start_task's answer: it goes on */
char *yc_task_ended(const yc_task *k, const char *log, bool message, size_t *at, size_t *len);   /* how it ended; message: with the head of one ycode sends. at, len: its output in it, for the card (NULL: not asked) */
char *yc_task_stands(const yc_task *k, const char *log, int64_t now);          /* check_task's: how it is */
char *yc_task_line(const yc_task *k, int64_t now);                             /* ... of a list */
char *yc_task_plain(const char *s, size_t n);   /* a command's output as text: no colours, a line drawn over itself as it was last, no bytes that are no text */

#endif
