/* The phone client's read model (plan 17; docs/design/mobile/mobile.md "功能和优先级" P0): what the core's events and
 * resources say about projects, threads and their items, kept on the client's thread for the views (client/views.c)
 * to write out. Smaller than the window's (ui/model.c): no editor, terminals, git, bots or settings. The core owns all
 * of it; this is a copy that only follows the events.
 *
 * Items are kept as the window keeps them: a thread's index (RK_ITEMS: an entry per item, no text) while one of its
 * views is used, an item's content only while a view shows it (its page's RK_PAGE, then EV_ITEM / EV_APPEND). What a
 * view no longer uses is let go of (cmodel_trim), so memory follows what is shown, not the conversation's length.
 *
 * Each change marks the view keys it touches dirty (cmodel_dirty_*); client/views.c writes the used ones out again.
 * The client's thread only. */
#ifndef YC_CLIENT_MODEL_H
#define YC_CLIENT_MODEL_H
#include "base/util.h"
#include "proto/msg.h"
#include "proto/items.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define YCC_PROJECTS 512      /* projects kept; past them a new one is not (counted: cm_stats) */
#define YCC_THREADS 8192      /* threads kept; likewise */
#define YCC_BOTS 64           /* bots kept (the core's most); likewise */
#define YCC_TOASTS 16         /* toasts kept for the app view; the oldest goes */
#define YCC_DIRTY 256         /* view keys marked dirty between two writes; past them everything is written again */
#define YCC_KEY 600           /* a view key's most bytes (YCC_KEY_MAX of include/ycode_client.h) */

typedef struct { int64_t id; char *name; } cm_member;   /* a project group's; its name as the core knows it (a member off the list) */
typedef struct {
    int64_t id, root;
    char *name, *path, *tile;
    bool group;                            /* a project group (plan 26; EV_PROJECT seq 1), its members (EV_GROUP) */
    cm_member *members;                    /* at most YC_GROUP_MEMBERS */
    int nmembers;
    int order;
    int running, waiting, review, errors;   /* EV_PROJECT_SUMMARY */
} cm_project;

/* a bot (EV_BOT): how much of it waits for its owner, beside its conversations' requests (those are the threads' own) */
typedef struct {
    int64_t id, project;
    char *name;
    bool shown;               /* bots are on */
    int asks, stopped, memory;
} cm_bot;

typedef struct {
    int seq, kind, status, resolved;
    uint64_t ver;
    uint32_t text_len, lines, out_full;
    bool loaded;              /* its content is here (text ... detail) */
    bool handed;              /* a card that stays in sight, out of a run of tool calls (client/owntool.h); kept when the content goes */
    unsigned char own;        /* YC_OWN_*: a call of one of ycode's own tools, 0 not one */
    int64_t about;            /* the conversation that call is about, 0 none */
    yb_buf text;
    char *title, *input, *output, *detail;
} cm_item;

typedef struct {
    int64_t id, project, root, parent;   /* parent: a sub-agent's own conversation's thread (EV_THREAD ver), 0 none */
    int parent_seq;           /* ... and the row in it that is this sub-agent (EV_THREAD seq) */
    int64_t by;               /* the thread whose agent started it (EV_THREAD base), 0 the person */
    char *title, *agent, *branch, *worktree, *error;   /* worktree: its path when the thread works in one, else "" or NULL */
    int status;               /* TH_* */
    bool force_stop;          /* EV_STATUS i2: it did not stop when asked */
    uint32_t saved;           /* Unix s */
    int pending, item_count, turns;
    uint64_t started_ms;      /* the current turn's start (core's clock), 0 none */
    bool unseen, auto_approve, pinned, archived;
    yc_review review;         /* the turn waiting for review (EV_SUMMARY s4; turn 0 none): its files and counts */
    int64_t snooze_until;
    int ask_seq;              /* the oldest request waiting (its item), 0 none */
    char *ask_title, *ask_options, *ask_detail;
    char *configs;            /* EV_CONFIG's JSON as it came */
    int64_t used_tokens, context;
    char *cost;
    char *queue;              /* EV_QUEUE's JSON (its queued messages), NULL none */
    bool queue_held;
    char *agent_next, *agent_next_model;   /* EV_AGENT_NEXT: who takes it over with the next message (G20), its model; NULL none */
    int wt_state;             /* EV_WORKTREE: its worktree's YC_WT_* (0 none heard), wt_error git's words, wt_merging a merge with conflicts */
    char *wt_error;
    bool wt_merging;
    bool can_revert, can_restart;   /* EV_CHECKPOINTS i2 (YC_REVERT_*): the agent rewinds itself (after handoff_turn); a new session */
    int handoff_turn;
    char *cmds;               /* EV_COMMANDS' JSON (its session's "/" commands), NULL none yet or past YCC_CMDS_MAX */
    char *bg;                 /* EV_SUMMARY's blob: its background tasks, those just ended, its sub-agents (msg.h), NULL none */
    /* the index (RK_ITEMS) while a view of it is used */
    bool indexed;
    cm_item *items;
    int nitems;
} cm_thread;

typedef struct { int id, tone; char *text; } cm_toast;

typedef struct {
    int link;                 /* YC_LINK_* */
    char status[200];         /* the link's step (client/link_npf.h's words) */
    bool failed;
    char *hello;              /* EV_HELLO's s1 (the host), NULL before */
    uint64_t epoch;
    cm_toast toasts[YCC_TOASTS];
    int ntoasts, toast_next;
    char *agents;             /* RK_AGENTS' JSON while used */
    char *settings;           /* EV_SETTINGS' JSON (only those changed from their defaults), NULL before */
    bool notifier;            /* EV_NOTIFIER: this client posts the notifications */
    /* pictures attached (CMD_ATTACH_IMAGE's EV_ATTACHED), the latest YCC_ATTACHED: the composer's seq, the path or why not */
    struct { int seq; char *path, *why; } attached[8];
    int nattached;
    /* the files saved (CMD_SAVE_FILE's EV_FILE_SAVED), the latest YCC_SAVED: root, path, saved or why not, a count to tell
     * two saves of one file apart */
    struct { int64_t root; char *path, *why; bool ok; unsigned n; } saved[8];
    int nsaved;
    unsigned saves;
} cm_app;

typedef struct { unsigned long events, projects_dropped, threads_dropped, bots_dropped, dirty_overflows, items_loaded_peak; } cm_stats;

void cmodel_reset(void);                  /* everything gone: another environment, or closing */
void cmodel_apply(const yc_msg *m);       /* an event of the core's (EV_RES goes to client/res.c first: cmodel_res_kinds) */
void cmodel_res_kinds(void);              /* RK_ITEMS, RK_PAGE, RK_AGENTS into this model (ui_res_kind_set) */

int cmodel_project_count(void);
const cm_project *cmodel_project_at(int i);
int cmodel_bot_count(void);
const cm_bot *cmodel_bot_at(int i);
int cmodel_thread_count(void);
const cm_thread *cmodel_thread_at(int i);
const cm_thread *cmodel_thread(int64_t id);
cm_app *cmodel_app(void);
const cm_item *cmodel_item(const cm_thread *t, int seq);   /* NULL: not in its index */
int cmodel_item_index(const cm_thread *t, int seq);        /* -1: not there */

/* each tick, before res' frame ends: the resources the used views need (the thread's index, the pages of the items
 * shown); after: the content of items no view shows let go of */
void cmodel_use_thread(int64_t id, int prio);
void cmodel_use_page(int64_t id, int page, int prio);
void cmodel_use_item(int64_t id, int seq, int prio);
void cmodel_use_agents(int prio);
void cmodel_trim(void);

/* dirty view keys (client/views.c reads and clears them) */
void cmodel_dirty(const char *key);
void cmodel_dirty_term(int64_t root, int idx);   /* "term:<root>:<idx>" */
bool cmodel_is_dirty(const char *key);
void cmodel_dirty_clear(void);
void cmodel_get_stats(cm_stats *out);

#endif
