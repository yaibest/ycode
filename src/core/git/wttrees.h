/* The worktrees attached to conversations besides their own (docs/design/worktree/agent-made.md AW2): made with ycode's
 * tool, found made by the agent, or gone into by it. A conversation's own folder never changes for them; each is a root of
 * its own (files, terminals, git), and EV_TREES tells the clients. The loop's, like the threads. */
#ifndef YC_WTTREES_H
#define YC_WTTREES_H

#include "core/core_internal.h"
#include "proto/trees.h"

typedef struct { int64_t thread; int how; unsigned order; int turn; } yc_tree_link;   /* how: YC_TREE_*; order: a later one is larger; turn: the thread's when it was attached, 0 before this run */

typedef struct yc_tree {
    int64_t id, project;                     /* the worktrees row's */
    char *path, *branch, *base_ref, *base_oid;
    bool managed;
    int state;                               /* YC_WT_* */
    bool busy, merging;                      /* an apply or update of it runs; one left conflicts in it */
    bool fresh;                              /* made for its agent (yc_tree_make), which has not gone into it yet */
    yc_tree_link *links;
    int nlinks;
    struct yc_tree *next;
} yc_tree;

void yc_trees_load(int64_t project);         /* the attached ones read (0: every project's), after the threads */
yc_tree *yc_tree_get(int64_t id);            /* NULL: attached to none */
yc_tree *yc_tree_at_path(const char *path);
int yc_tree_how(const yc_tree *w, int64_t thread);   /* 0: not attached to it */
int yc_tree_turn(const yc_tree *w, int64_t thread);  /* the turn it was attached in, 0 an earlier run's */
/* the row attached to it (there already: true, as it was). false: the conversation has YC_TREES_MAX that are still there
 * (deleted ones make room, the oldest first), or no such row */
bool yc_tree_attach(yc_thread *t, int64_t id, int how);
bool yc_tree_room(const yc_thread *t);       /* one more can be attached to it */
void yc_tree_changed(int64_t id);            /* its row was written: read again, its conversations' clients told */
void yc_tree_set_at(yc_thread *t, int64_t id);   /* where its agent works now: an attached one, 0 its own folder (or not known) */
void yc_trees_forget(yc_thread *t);          /* the thread goes out of memory; its rows go with its own (store.c's purge) */
void yc_trees_emit(yc_thread *t);            /* EV_TREES */
bool yc_trees_any(const yc_thread *t);
int yc_trees_of(const yc_thread *t, yc_tree **out, int max);   /* first attached first */
unsigned long yc_trees_refused(void);        /* not attached for want of room, since start (tests) */

void yc_tree_unmade(int64_t id);             /* it could not be made: attached to none any more */

/* one made for a conversation whose agent asks (AW1): attached at once (being made), made by worktree.c as a thread's own is;
 * its end goes to yc_mcp_tree_made. words: its branch's (NULL: the thread alone names it); base: a branch or a commit, NULL
 * the HEAD of the folder the agent works in; carry: that folder's uncommitted changes too. Its row's id; 0: no room */
#define YC_TREES_MADE_MAX 8                  /* a conversation's, made so and still there; past it refused (treetool.c) */
int64_t yc_tree_make(yc_thread *t, const char *words, const char *base, bool carry);
void yc_tree_make_cancel(int64_t id);        /* being made: rolled back */
void yc_tree_make_cancel_of(const yc_thread *t);
typedef struct yc_tree_made {
    int64_t id, thread;
    const char *err;                         /* NULL made; else why not: a core message, or git's words */
    const char *path, *branch, *base_ref, *base_oid, *from;
    bool carried, env_left;
    int copied, left;                        /* ignored files (.worktreeinclude) */
    const char *setup, *setup_out;           /* the command that ran, NULL none; its output's end */
    bool setup_failed, setup_left;           /* setup_left: there is one, not agreed to by the person: not run */
} yc_tree_made;

/* a request of Claude Code's to go into one it was just let make (EnterWorktree, once): allowed for the person, who agreed to
 * it with the making (the request's card says so) */
bool yc_tree_enter_asked(yc_thread *t, yc_item *it);

void yc_wt_delete_attached(yc_thread *t, const char *ids);   /* worktree.c: with t, which goes right after (CMD_DELETE_THREAD's s1) */
bool yc_wt_tree_deletable(int64_t id);       /* worktree.c: ycode's, at most one conversation has it, none works on it as its own */
const char *yc_tree_folder(int64_t id);      /* a registered one's folder while it is there (attached to a conversation or not), NULL else; the roots' own string */
char *yc_tree_extra(int64_t id);             /* RK_TREE's, and the start of the kinds with n YC_TURN_TREE: "start commit \t base branch" */

/* wtfound.c (AW3, AW4): what git's list has that was not there before, and whose agent made it. The looks run on the GIT
 * lane, one a project at a time (asked meanwhile: once more after) */
void yc_wtfound_look(yc_thread *t, bool begins);   /* a turn of it begins, or ended */
void yc_wtfound_tool(yc_thread *t, const yc_item *it);   /* a command's row changed: one about worktrees is remembered, and looked after once it ended */
void yc_wtfound_folder(yc_thread *t, const char *path);  /* its agent says it works in this folder now (NULL: its own) */
void yc_wtfound_adopt(int64_t project, const char *path);   /* the person: this one git lists, ycode's from now on */
void yc_wtfound_forget(int64_t thread);
typedef struct { unsigned long looks, again, found, unowned, gone, refused; double longest; } yc_wtfound_stats;   /* longest: a look's seconds, off the loop */
void yc_wtfound_get_stats(yc_wtfound_stats *out);

#endif
