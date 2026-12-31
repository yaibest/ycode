/* SQLite persistence, used only from the core thread. */
#ifndef YC_STORE_H
#define YC_STORE_H

#include "proto/msg.h"   /* YC_RUN_* */
#include "base/util.h"   /* yb_buf */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    int64_t thread;
    int seq, kind, status, resolved;
    const char *text, *title, *input, *output;
    bool keep_output;     /* put: the output in the database stays (what is in memory is cut) */
    const char *detail;   /* a tool's detail, JSON (schema 26) */
} yc_item_row;

/* a thread's row: its items are not read with it (yc_store_read_items, when it is opened) */
typedef struct {
    int64_t id, project, updated;
    const char *title, *agent, *session, *branch, *worktree;
    int turns, items, last_seq;   /* its user items, its items, the highest seq: kept in the row (schema 1) */
    const char *review;           /* the turn waiting for review, yc_review_put's text, or NULL (schema 3) */
    const char *usage;            /* "used size\tcost" as the agent last said, or NULL (schema 4) */
    int64_t parent;               /* a sub-agent's conversation: its parent thread and the row there, 0 none (schema 5) */
    int parent_seq;
    const char *queue;            /* its queued messages, JSON [{text, files}], or NULL (schema 6) */
    bool pinned, archived;        /* the list's (schema 7) */
    int64_t snooze_until;
    int handoff;                  /* its turns when its agent was switched, 0 never (schema 8) */
    int handoff_from;             /* the next message's handoff starts after this item, 0 all of it, -1 none (schema 9) */
    const char *parked;           /* the sessions it left, JSON {continuation: {agent, session, seq}} (schema 9) */
    const char *want_config;      /* the choices its next session starts with, JSON {id: value} (schema 10, G7) */
    int64_t worktree_id;          /* its worktree's row, 0 none (schema 11) */
    int worktree_state;           /* that row's YC_WT_* */
    const char *refs_ns;          /* its checkpoint refs' install id, NULL the old names (schema 12, B1) */
    const char *worktree_base;    /* that row's base_oid */
    const char *agent_next;       /* "agent \t model" its next message goes to (schema 13, G20), NULL none */
    int64_t origin;               /* the thread that started it, 0 the person (schema 14, G40) */
    const char *resume_at;        /* schema 15 (G8): a rewound session's point, the usage limit it goes on after */
    int64_t limit_until;
    int limit_item;
    const char *role;             /* the role it runs as (schema 21, batch 8), NULL none */
    int64_t driven;               /* the thread that drives it (schema 22, batch 8 J15), 0 the person's own */
    const char *config_now;       /* the options in effect when its agent last said, JSON {id: value} (schema 27, J59) */
    int turn_open;                /* the turn going when the app last went, 0 none (schema 28, J50) */
    bool queue_held, report_quiet;   /* J56: its queue waits for the person; its turns' ends not reported */
    int driven_turns;             /* J56: turns its driver sent since the person last spoke */
    int cap_wait;                 /* J56: waits for room among the agents at work (G46): its number among those that do, 0 it does not (before 2026-12-30: 1) */
    const char *spent;            /* J54: "in out cache_read cache_write usd" its agents spent (schema 29), NULL none */
    int taken;                    /* J53: the turn the person took it over at (schema 31), 0 not taken */
    int seen_turn;                /* batch 14 D1: the last turn the person saw (schema 32) */
    bool auto_approve;            /* batch 15 AA3: YCode answers its requests (schema 35) */
    bool bot_low;                 /* batch 21 BT3: others speak in it: a tier lower (schema 38) */
    bool account_ok;              /* its session goes on under another account than the one that began it (schema 44) */
    int64_t at_worktree;          /* the attached worktree its agent works in, 0 its own folder (schema 40) */
    int part_told;                /* what its agent was told last of keeping the project's list: YC_PART_* (lead/leads.h; schema 49) */
    int64_t work;                 /* the item of a list it does, or did (schema 49), 0 none */
    int64_t work_of;              /* ... the project whose list that is in, 0 not known (an old one, not kept) */
} yc_thread_row;

typedef struct {
    int64_t id;
    const char *name, *path;
    int sort_order;               /* batch 14 D1: its place among the projects (schema 33) */
    const char *icon;             /* D6: the person's icon (a file in icons/), "-" its initials, NULL found in the folder */
    int64_t space;                /* batch 23: the space it is in (schema 39), 0 none */
    bool group;                   /* plan 26: a project group (schema 42) */
} yc_project_row;

/* a worktree ycode registered (schema 11; docs/design/worktree/model-create.md). state: YC_WT_* (proto/msg.h) */
typedef struct {
    int64_t id, project;
    char *path, *branch, *base_ref, *base_oid;
    bool managed;
    int state, step;
} yc_wt_row;

typedef struct {
    void (*project)(void *u, const yc_project_row *row);
    void (*thread)(void *u, const yc_thread_row *row);
} yc_store_load_cb;

bool yc_store_open(const char *path);
int yc_store_newer(void);   /* after a failed yc_store_open: the schema of a database a newer build made (left alone), 0 none */
void yc_store_close(void);
void yc_store_load(const yc_store_load_cb *cb, void *u);   /* projects (in their order) and threads, not their items */
void yc_store_load_project(int64_t project, const yc_store_load_cb *cb, void *u);   /* 0: as yc_store_load; else that one and its threads */
void yc_store_thread_seen(int64_t id, int turn);            /* batch 14 D1: the last turn the person saw */
void yc_store_set_bot_low(int64_t id, bool low);   /* schema 38 (BT3): others speak in it: a tier lower */
void yc_store_set_auto(int64_t id, bool on);               /* batch 15 AA3: its "allowed by YCode" switch */
void yc_store_project_order(const int64_t *ids, int n);     /* the projects' order: these, first to last (one transaction) */
void yc_store_load_intros(int64_t project, void (*one)(void *u, int64_t project, const char *card), void *u);   /* schema 41: 0 every shown project's */
/* schema 42: every member of every group on the list, by group, in their order; `name` the project's, one set aside too */
void yc_store_load_groups(void (*one)(void *u, int64_t id, int64_t project, const char *name), void *u);
void yc_store_project_group(int64_t project);              /* it is a group from now on */
void yc_store_group_members(int64_t id, const int64_t *projects, int n);   /* these, in this order, in place of those it had */
void yc_store_put_intro(int64_t project, const char *card);   /* (deleted with the project's row) */
void yc_store_load_spaces(void (*space)(void *u, int64_t id, const char *name), void *u);   /* batch 23: in their order */
int64_t yc_store_add_space(const char *name);               /* its id, last; 0 not written */
void yc_store_rename_space(int64_t id, const char *name);
void yc_store_space_place(int64_t id, int order);
void yc_store_delete_space(int64_t id);                     /* its projects in none, set-aside ones too */
void yc_store_project_space(int64_t project, int64_t space);
void yc_store_project_icon(int64_t id, const char *icon);   /* D6: NULL found in its folder, "-" its initials, else a file in icons/ */
/* Any thread (the pool): a thread's items in order, through a read-only connection of its own (WAL lets it
 * read while the core writes). False when the database could not be opened. */
bool yc_store_read_items(int64_t thread, void (*item)(void *u, const yc_item_row *row), void *u);
/* On their own read-only connection (any thread): rows offset.. (limit -1: all), and every row's sizes only */
bool yc_store_read_items_at(int64_t thread, int offset, int limit, void (*item)(void *u, const yc_item_row *row), void *u);
typedef struct { int seq, kind, status, resolved; int64_t text_len, lines, out_len; } yc_index_row;
bool yc_store_read_index(int64_t thread, void (*item)(void *u, const yc_index_row *row), void *u);
void yc_store_update_counts(int64_t thread, int turns, int items, int last_seq);
char *yc_store_read_output(int64_t thread, int seq, size_t *n);   /* any thread (its own connection) */
/* the tool rows of a thread and of its sub-agents', newest first, whose detail has `has` in it or whose title has `named`, until
 * one is taken (true returned): any thread, its own connection. output: its first bytes only */
void yc_store_find_row(int64_t thread, const char *has, const char *named,
                       bool (*take)(void *u, int64_t thread, int seq, const char *title, const char *output, const char *detail), void *u);

/* bots (schema 18, core/bot/bot.c) */
typedef struct {
    int64_t id, project;
    const char *name, *folder, *agent, *model, *mode;   /* folder: its name under <data>/bots; model, mode: NULL the agent's */
    bool paused;
    const char *role;             /* schema 23: its entry in roles.json before batch 21, kept as it was (not used after); NULL none */
    int64_t home_thread;          /* schema 25 (the bot page): its main conversation, 0 none */
    const char *limits;           /* J51: its home's unattended settings, JSON (the column made for them at schema 18), NULL none */
    const char *projects;         /* J55: the projects its home's threads may work in, JSON {all, ids} (schema 18's column), NULL none */
    const char *def;              /* schema 38 (BT2): who it is and what it runs on, its yc_role as JSON; NULL not split off yet */
    const char *purpose;          /* schema 38 (BT9): its background as it was made with, or as set_purpose last wrote it: another one is its owner's */
} yc_bot_row;
int64_t yc_store_add_bot(const char *name, const char *agent);   /* its id; the rest set by yc_store_update_bot */
void yc_store_update_bot(const yc_bot_row *b);
void yc_store_run_note(int64_t run, const char *note);   /* J51: a word on a run (its status kept) */
typedef struct { int64_t run, thread, bot, automation; } yc_run_ref;
int yc_store_runs_going(yc_run_ref *out, int cap);       /* J50: the runs left going (before yc_store_runs_unknown) */
void yc_store_delete_bot(int64_t id);
void yc_store_bot_threads_over(int64_t project, const char *was, const char *now);   /* batch 21: its threads' role, and what names it, from one to the other */
bool yc_store_role_used(const char *role, int64_t but);   /* a thread outside that project runs as it */
void yc_store_load_bots(void (*bot)(void *u, const yc_bot_row *b), void *u);

/* a bot's memory (schema 24, core/bot/memory.c) */
void yc_store_mem_history_add(int64_t bot, int by, const char *label, int64_t thread, const char *added, const char *removed, int keep);
int yc_store_mem_pending_add(int64_t bot, const char *label, const char *line, int keep);   /* the oldest dropped past keep */
char *yc_store_mem_pending_take(int64_t id, int64_t bot);
int yc_store_mem_pending_count(int64_t bot);
bool yc_store_mem_undo_info(int64_t id, int64_t bot, char **added, char **removed, char **later);   /* marks it undone */
void yc_store_mem_forget_bot(int64_t bot);
void yc_store_bot_tidy(int64_t bot, bool *on, char *day, size_t cap, int *fails);   /* M4: its switch, the day last, failures in a row */
void yc_store_bot_tidy_set(int64_t bot, bool on, const char *day, int fails);
char *yc_store_mem_tidied(int64_t bot, int64_t since);   /* the lines tidy-ups took out since (NULL none) */
char *yc_store_mem_json(int64_t bot, size_t *n);
   /* the pool: {"pending": [...], "history": [...]} */

/* automations and their runs (schema 19, core/bot/auto.c) */
typedef struct {
    int64_t id, bot;
    const char *name, *prompt, *schedule, *precheck;   /* schedule: 5 fields of cron (text/cron.h); precheck NULL none */
    int grace_min;
    bool enabled;
    int64_t next_at;                                   /* seconds, 0 not worked out yet */
    int runs_in;                                       /* schema 25: 0 a new thread each time, 1 the bot's main conversation */
    int auto_mode;                                     /* schema 30 (J51): -1 the bot's, 0 off, 1 on */
    const char *agent, *model, *effort;                /* schema 36 (P5b): its own agent and its choices, NULL the bot's */
    /* schema 38 (batch 21 BT4, BT5) */
    int64_t at, until;                                 /* seconds: one time instead of a schedule ("" then); its end; 0 none */
    bool once;                                         /* over after the first run it wakes its bot for */
    int check_when;                                    /* YC_CHECK_*; its last output: yc_store_auto_seen */
    int fails;                                         /* failures in a row; YC_AUTO_FAILS: it stopped itself */
    const char *permission;                            /* NULL the bot's, "low" a tier lower (BT3) */
    /* schema 45 (plan 29 BR3) */
    const char *watch, *match;                         /* a command kept running, what a line of it is to have in it; NULL none (then a schedule or at) */
    bool hook;                                         /* woken by a request to its own address (hook.c) */
} yc_auto_row;
/* what a bot asks its owner (schema 38, core/bot/asks.c) */
typedef struct {
    int64_t id, bot, thread, created, answered;
    int kind, state;                                   /* YC_ASK_*, YC_ASKED_* */
    const char *question, *detail, *options, *payload, *answer;   /* options: a JSON array, payload: JSON; NULL none */
} yc_ask_row;
#define YC_ASKS_KEPT 200                               /* answered ones a bot keeps; past it the oldest go */
int64_t yc_store_ask_save(const yc_ask_row *a);        /* id 0: added; else its state, answer and answered; its id */
void yc_store_load_asks(void (*row)(void *u, const yc_ask_row *a), void *u);   /* the open ones */
int64_t yc_store_auto_last(int64_t id, int *status);     /* its latest run: when, YC_BOTRUN_*; 0 none */
char *yc_store_auto_seen(int64_t id);                  /* its check's output as its bot last got it, malloc'd, NULL none yet */
void yc_store_auto_seen_set(int64_t id, const char *text);
void yc_store_run_unchanged(int64_t automation, int64_t bot, int64_t due);   /* a YC_BOTRUN_UNCHANGED run: its latest one moved on when it is that */
int64_t yc_store_auto_save(const yc_auto_row *a);      /* id 0: added; its id */
void yc_store_auto_delete(int64_t id);                 /* its runs too */
void yc_store_bot_forget(int64_t bot);                 /* a bot's automations and runs */
/* a bot's channels (schema 37, docs/bots.md) */
typedef struct {
    int64_t id, bot;
    const char *kind, *owner, *owner_addr, *members, *saved, *config;   /* owner_addr: where to write to them; config: its settings, JSON */
    bool enabled, owner_low;
} yc_chan_row;
int64_t yc_store_chan_save(const yc_chan_row *c);          /* id 0: added; all but saved */
void yc_store_chan_saved(int64_t id, const char *saved);   /* what its adapter keeps ("key=value" lines) */
void yc_store_chan_delete(int64_t id);                     /* its events, places and outbox with it */
void yc_store_load_chans(void (*row)(void *u, const yc_chan_row *c), void *u);
bool yc_store_event_add(int64_t chan, const char *key, int64_t at, const char *from_id, const char *from_name, const char *place, int state, int64_t *id);   /* false: a repeat */
void yc_store_event_set(int64_t id, int state, int64_t thread);
int64_t yc_store_place_thread(int64_t chan, const char *place);   /* the thread a place talks in, 0 none */
void yc_store_place_set(int64_t chan, const char *place, int64_t thread, const char *ref);
bool yc_store_thread_place(int64_t thread, int64_t *chan, char **ref);   /* the channel a thread answers on, the message it replies to */
int64_t yc_store_outbox_add(int64_t chan, const char *ref, const char *text, int64_t ask);   /* ask: what it asks (bot_asks), 0 nothing */
int64_t yc_store_outbox_ask(int64_t id);
void yc_store_outbox_file_set(int64_t id, const char *file);   /* it is a file (botchan.c: JSON); its text is empty then */
char *yc_store_outbox_file(int64_t id);                        /* malloc'd, NULL a plain answer */
void yc_store_ask_sent(int64_t ask, int64_t chan, const char *msg);   /* a question went as that message; forgotten once it is closed */
int64_t yc_store_ask_of(int64_t chan, const char *msg);               /* the open question that message asks, 0 none */
int yc_store_outbox_count(int64_t chan);
void yc_store_outbox_set(int64_t id, int state, int64_t next_try, const char *why);   /* 1 sent (gone), 0 again at next_try, 2 given up */
#define YC_OUTBOX_LOST_KEPT 100   /* given up answers kept, newest first; older ones go */
#define YC_OUTBOX_LOST_DAYS 30
void yc_store_outbox_tidy(int64_t now);
void yc_store_outbox_due(int64_t now, int most, void (*row)(void *u, int64_t id, int64_t chan, const char *ref, const char *text, const char *file, int64_t created), void *u);
int64_t yc_store_outbox_next(void);                      /* when the next is due, 1 at the least; 0 none waits */
int yc_store_outbox_now(int64_t chan, const char *why);  /* those that wait for this reason: due now; how many */
void yc_store_load_autos(void (*row)(void *u, const yc_auto_row *a), void *u);
int64_t yc_store_run_add(int64_t automation, int64_t bot, int64_t thread, int64_t due, int status, const char *note);
void yc_store_run_set(int64_t id, int64_t thread, int status, const char *note);   /* note NULL: kept */
int yc_store_runs_unknown(void);                       /* at start: running ones made YC_BOTRUN_UNKNOWN; how many */
/* a bot's looks (storelook.c, schema 47): the last one, YC_LOOKED_*, sig what was given to it (0 none came to its end); note malloc'd */
typedef struct { int64_t at, sig, tokens, thread; int state; char *note; } yc_look_row;
bool yc_store_look_get(int64_t bot, yc_look_row *r);     /* false: none, r zeroed */
void yc_store_look_set(int64_t bot, const yc_look_row *r);
enum { YC_SUGGEST_OPEN, YC_SUGGEST_TAKEN, YC_SUGGEST_REFUSED };
#define YC_SUGGEST_NO 50                               /* answered ones a bot keeps, of each answer: not suggested again; past it the oldest go */
typedef struct { int64_t id, at; char *what, *why; } yc_suggest_row;
int64_t yc_store_suggest_add(int64_t bot, int64_t at, const char *what, const char *why);
bool yc_store_suggest_set(int64_t id, int64_t bot, int state);   /* false: not open any more */
void yc_store_suggest_drop(int64_t id);
int yc_store_suggest_list(int64_t bot, int state, yc_suggest_row *out, int max);   /* the newest max, oldest first */
void yc_suggest_rows_free(yc_suggest_row *r, int n);
void yc_store_look_forget(int64_t bot);
/* on the pool, for a look: what the database has of what lies there (projects "1,2": their ids); the worktrees ycode made in them */
char *yc_store_look_text(int64_t bot, const char *projects, int ask_days);
char *yc_store_look_trees(const char *projects, int max);

char *yc_store_bot_home_json(int64_t bot, int64_t project, size_t *n);   /* RK_BOT_HOME, the pool: {automations, asks, memory, recent}; NULL on error */

int64_t yc_store_add_project(const char *name, const char *path);
void yc_store_delete_project(int64_t id);
void yc_store_set_aside_project(int64_t id);            /* removed from the list, its threads kept (deleted = 2) */
int64_t yc_store_take_back_project(const char *path);   /* that folder's set-aside project shown again: its id, 0 none */
void yc_store_rename_project(int64_t id, const char *name);
bool yc_store_project_path_taken(const char *path);   /* a project's row (a deleted one too) has this path */
bool yc_store_move_project(int64_t id, const char *path);   /* its folder; false when another project has that path */
bool yc_store_purge_step(void);   /* C7: deleted threads' rows removed a step at a time; false when none is left */
int64_t yc_store_add_thread(int64_t project, const char *title, const char *agent);
void yc_store_update_thread(int64_t id, const char *title, const char *agent, const char *session,
                            const char *branch, const char *worktree);
void yc_store_delete_thread(int64_t id);
void yc_store_set_review(int64_t thread, const char *review);   /* NULL: none */
void yc_store_set_usage(int64_t thread, const char *usage);     /* "used size\tcost" */
void yc_store_set_parent(int64_t thread, int64_t parent, int parent_seq);
void yc_store_set_queue(int64_t thread, const char *queue);   /* NULL: none */
void yc_store_set_handoff(int64_t thread, int turn);
void yc_store_set_account_ok(int64_t thread, bool ok);
void yc_store_set_part_told(int64_t thread, int part);
void yc_store_set_work(int64_t thread, int64_t item);
char *yc_store_told(int64_t thread);            /* what it was told of itself (agent/knows.c, JSON), NULL nothing known; malloc'd */
void yc_store_set_told(int64_t thread, const char *what);   /* NULL: no row */
void yc_store_set_parked(int64_t thread, int handoff_from, const char *parked);   /* the switch's sessions left, the handoff to come */
void yc_store_set_want(int64_t thread, const char *want_config);   /* NULL: none */
void yc_store_set_config_now(int64_t thread, const char *config_now);   /* J59; NULL: none */
void yc_store_set_turn_open(int64_t thread, int turn);   /* J50: 0 none */
void yc_store_set_spent(int64_t thread, const char *spent);   /* J54 */
void yc_store_set_taken(int64_t thread, int turn);            /* J53: 0 not taken */
void yc_store_set_chain(int64_t thread, bool held, bool quiet, int driven_turns, int cap_wait);   /* J56 */
int64_t yc_store_wt_add(int64_t project, const char *path, const char *branch, int state);   /* its id (a path registered before: reused) */
void yc_store_wt_set(int64_t id, int state, int step, const char *base_ref, const char *base_oid);   /* NULL: kept */
bool yc_store_wt_get(int64_t id, yc_wt_row *out);
bool yc_store_fts_backfill(void);   /* F3: the next items of before the search, indexed; false when done (the loop's) */
/* F3, plan 29 BR1 (storesearch.c; on the pool): the messages and replies whose text has every term (each as it is written, ASCII's case
 * aside). thread: that one's, in order; threads: only those', else all but sub-agents': best first. A term under 3 characters is
 * in no index: with no longer one beside it only the YC_SEARCH_RECENT messages written last are looked at, newest first (recent) */
#define YC_SEARCH_TERMS 8       /* at most: more are not looked at (search_threads says so) */
#define YC_SEARCH_RECENT 5000
#define YC_SEARCH_SECS 5.0      /* its deadline unless told: what was found until then, late set */
typedef struct {
    const char *const *terms;
    int nterms;
    int64_t thread;                          /* 0: threads, or all */
    const int64_t *threads;
    int nthreads;
    int64_t but;                             /* this thread's messages from but_from on left out (the question itself); 0 none */
    int but_from;
    int limit;
    double secs;                             /* 0: YC_SEARCH_SECS */
    bool recent, late;                       /* set by it */
} yc_search;
bool yc_store_search(yc_search *q, void (*hit)(void *u, int64_t thread, int seq, int kind, const char *text), void *u);   /* false: the database could not be read */
char *yc_search_around(const char *text, const char *term, size_t before, size_t after);   /* the first place term is, so many bytes around it, on one line; malloc'd */
bool yc_store_prompts(int64_t project, int limit, void (*fn)(void *u, int64_t thread, const char *text), void *u);   /* RK_PROMPTS */
int yc_store_wt_count(int64_t project, int64_t except);   /* its registered ones that are there, or being made */
void yc_store_wt_set_opts(int64_t id, const char *opts);   /* schema 16: the options it was asked with (JSON) */
void yc_store_wt_set_branch(int64_t id, const char *branch);
char *yc_store_wt_opts(int64_t id);
void yc_store_wt_set_path(int64_t id, const char *path);
/* schema 48: the commands from a repository that the person agreed to run, word for word, in its project */
enum { YC_CONSENT_SETUP = 0, YC_CONSENT_TASK = 1 };   /* a new worktree's (run.json); a background task's, from an agent (agent/tasks.c) */
void yc_store_consent(int64_t project, int kind, const char *cmd);
bool yc_store_consented(int64_t project, int kind, const char *cmd);   /* any thread: a connection of its own */
bool yc_store_consented_now(int64_t project, int kind, const char *cmd);   /* the loop's */
/* schema 50 (storetask.c): the background tasks that are not over (agent/tasks.h). The loop's */
struct yc_task;
int64_t yc_store_task_add(const struct yc_task *k);     /* its number, 0: not kept. Not begun yet */
void yc_store_task_begin(const struct yc_task *k);      /* since, began, until */
void yc_store_task_gone(int64_t id);
void yc_store_load_tasks(void (*row)(void *u, const struct yc_task *k), void *u);   /* the oldest first */
/* schema 49 (plan 30, storelead.c): the lists of work. The loop's, but those that say the pool; written between yc_store_begin and
 * _commit. A project's rows go with it */
struct yc_lead;   /* lead/lead.h */
struct yc_work;
typedef struct { int64_t work, at, n; int kind, whose; char *text; } yc_lead_note;   /* work_log: work 0 the list itself; YC_WL_*, YC_BY_* */
int64_t yc_store_lead_add(int64_t project);                          /* its id; 0: it has one, or no such project */
void yc_store_lead_put(const struct yc_lead *l);
struct yc_lead *yc_store_leads(int64_t project);                     /* that one's (0: all), with their unfinished items, one after another (next) */
int64_t yc_store_work_last(void);                                    /* the highest number an item was ever given */
void yc_store_work_put(int64_t lead, const struct yc_work *w);
int yc_store_work_state(int64_t lead, int64_t id);                   /* -1: none such in that list */
int yc_store_works_over(int64_t lead, int64_t id, struct yc_work **out, int max);   /* the finished, the last first (id: that one alone); yc_work_free each */
void yc_store_works_trim(int64_t lead);                              /* the finished past what is kept (500) */
void yc_store_lead_note(int64_t lead, const yc_lead_note *r);        /* 5000 a list are kept */
void yc_store_lead_since(int64_t lead, int64_t at, int *done, int64_t *tokens);   /* finished, and spent, from then on */
char *yc_store_lead_done_json(int64_t project, const char *find, int page, size_t *n); /* find: those whose title has it, NULL all. RK_LEADDONE, RK_LEADLOG, RK_WORK (now: an unfinished one, as the loop has it; NULL: from its row), the pool */
char *yc_store_lead_log_json(int64_t project, int page, size_t *n);
char *yc_store_lead_decided_json(int64_t project, int page, size_t *n);   /* YC_WL_DECIDED's rows alone */
char *yc_store_work_json(int64_t id, const char *now, size_t *n);
/* what a conversation answered to the last message it was given (the pool): its last text, its last error (at most max bytes of each; NULL none), and
 * whether that came after the text. False: the database could not be read */
bool yc_store_last_words(int64_t thread, size_t max, char **said, char **error, bool *failed);
void yc_wt_row_free(yc_wt_row *r);
void yc_store_wt_trash(int64_t id, const char *ref);
char *yc_store_storage_json(size_t *n);           /* RK_STORAGE's rows (any thread), JSON; NULL on error */
char *yc_store_project_paths(int max);            /* the projects' folders, one a line, `max` at most (any thread); NULL on error */
void yc_store_wt_set_keep(int64_t id, bool keep);
char *yc_store_wt_trash_ref(int64_t id);
/* schema 40 (plan 25): the worktrees attached to a conversation besides its own */
int64_t yc_store_wt_add_found(int64_t project, const char *path, const char *branch, const char *base_ref, const char *base_oid);   /* one ycode did not make: managed 0, ready; its id */
void yc_store_wt_set_managed(int64_t id, bool managed);
void yc_store_tree_link(int64_t thread, int64_t wt, int how);      /* there already: as it was */
void yc_store_tree_unlink(int64_t thread, int64_t wt);
void yc_store_set_at(int64_t thread, int64_t wt);
void yc_store_load_trees(int64_t project, void (*row)(void *u, int64_t thread, int how, const yc_wt_row *w), void *u);   /* 0 every project's; first attached first */
#define YC_WT_KNOWN_MAX 4096   /* registered worktrees told to a look at git's list; past it the rest count as not registered */
/* the registered ones that are not deleted, "id \t managed \t thread \t state \t path" a line (thread: whose own it is, else the
 * first it is attached to, 0 none); any thread: a connection of its own. NULL failed */
char *yc_store_wt_known(void);
int yc_store_wt_idle(int64_t before, int64_t *ids, int max);   /* the auto clean's candidates (ids) */
/* deleted ones whose snapshot is older than before (Unix s): ids, refs and their repositories (malloc'd), at most max */
int yc_store_wt_expired(int64_t before, int64_t *ids, char **refs, char **paths, int max);   /* the snapshot taken before it was deleted */
int yc_store_wt_in_state(int state, int64_t *ids, int max);   /* the rows in that state (at most max) */
void yc_store_set_thread_wt(int64_t thread, int64_t wt);
void yc_store_set_refs_ns(int64_t thread, const char *ns);
void yc_store_set_agent_next(int64_t thread, const char *v);
void yc_store_set_role(int64_t thread, const char *role);
void yc_store_set_driven(int64_t thread, int64_t driven);   /* schema 22 (J15): 0 taken over or the person's */   /* schema 21: the role it runs as, NULL none */
void yc_store_set_origin(int64_t thread, int64_t origin);
void yc_store_set_resume(int64_t thread, const char *resume_at, int64_t limit_until, int limit_item);   /* NULL: none */
void yc_store_set_marks(int64_t thread, bool pinned, bool archived, int64_t snooze_until);
bool yc_store_put_item(const yc_item_row *row);   /* false: not written (kept by the caller, written again later) */
void yc_store_delete_items_from(int64_t thread, int seq);   /* removes items with seq >= seq */
/* translations (docs/design/agent/translation.md TR5): put and delete on the loop; the reads any thread (their own connection) */
void yc_store_put_translation(int64_t thread, int seq, const char *lang, uint64_t hash, const char *text, bool cut, const char *agent,
                              const char *model);
void yc_store_delete_translations_from(int64_t thread, int seq);
char *yc_store_read_item_text(int64_t thread, int seq, int *kind);   /* NULL: not there */
/* 1 kept for this text (hash), its text, agent, model (malloc'd); 0 none (or for another text); -1 not read */
int yc_store_read_translation(int64_t thread, int seq, const char *lang, uint64_t hash, char **text, bool *cut, char **agent, char **model);
bool yc_store_list_translations(int64_t thread, const char *lang, int max, yb_buf *out);   /* "seq\n" each, the newest first */
void yc_store_put_checkpoint(int64_t thread, int turn, const char *ref);
void yc_store_delete_checkpoints_after(int64_t thread, int turn);

/* storeturns.c (schema 43): what a turn changed in a folder besides the conversation's own, git/turnfolders.c's */
typedef struct {
    int64_t id, thread;
    int turn;                     /* 0: the files before the last going back */
    int64_t project, worktree;    /* the project it is of; the attached worktree it is, 0 none */
    char *path;                   /* the folder then */
    int files, added, removed;    /* files -1: not known yet */
    bool missed;                  /* no snapshot of it was there when the turn began */
    int64_t at;
} yc_turn_row;
int64_t yc_store_turn_add(int64_t thread, int turn, int64_t project, int64_t worktree, const char *path);   /* files -1; 0: failed */
void yc_store_turn_end(int64_t id, int files, int added, int removed, bool missed);
void yc_store_turn_delete(int64_t id);
int yc_store_turns(int64_t thread, int from, int to, yc_turn_row **out);   /* by path, then turn */
bool yc_store_turn(int64_t id, yc_turn_row *r);                            /* its path is the caller's to free */
int yc_store_turns_left(int64_t undo_before, yc_turn_row **out);           /* cut off, and the goings back older than that */
void yc_turn_rows_free(yc_turn_row *r, int n);
char *yc_store_turns_text(int64_t thread);   /* RK_TURNFOLDERS; any thread: a connection of its own. NULL failed */
/* The UI's own state (tabs, sidebar), a JSON text per key; get returns NULL or a malloc'd copy. */
char *yc_store_get_ui(const char *key);
void yc_store_put_ui(const char *key, const char *value);
void yc_store_begin(void);
bool yc_store_commit(void);                      /* false: nothing since begin is written */
const char *yc_store_failing(void);              /* SC7: why writes fail (the disk full, the file damaged); NULL they work */
void yc_store_works(void);                       /* what waited is written: no longer failing */

#endif
