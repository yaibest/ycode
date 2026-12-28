/* The core's side of resources (research/ycode-异步资源设计.html 7): who subscribes to which key,
 * computing the data of a key (on the pool, its kind's lane), versions, and sending it.
 *
 * A key is computed when a client subscribes to it and when it is invalidated while subscribed;
 * a key invalidated while nobody subscribes is only marked, and computed when someone does. Each
 * key has at most one computation at a time; one asked while it runs comes after it. The result
 * goes out as RES_SNAP with a new version, or RES_SAME when it is what was sent last (its hash).
 * Kinds without a watch of their own (all of step 1's) are computed again on each subscription,
 * since nothing tells the core they changed meanwhile.
 *
 * A streamed kind (RK_SEARCH) sends its data as it is found: RES_SNAP with the first batch, then a
 * RES_DELTA (base the version before) for each next one, from the pool thread itself
 * (yc_res_stream_put, which drops the batch once the task is cancelled: nobody wants it). One whose
 * last computation finished is not computed again on a subscription that holds its version: it has
 * no watch, a refresh (RES_FRESH) asks for it again.
 *
 * Loop thread only. */
#ifndef YC_RES_H
#define YC_RES_H

#include "proto/msg.h"
#include <stdbool.h>
#include <stddef.h>

#define YC_RES_MAX 4096   /* keys remembered; past it, the longest unused unsubscribed one goes */
/* V6 (docs/design/performance/resource-layer.md): each key's last result kept, so a view come back to gets it at once
 * (RES_SAME, or the data) and is computed again only when it may have changed */
#define YC_RES_KEEP_BYTES (64u << 20)   /* all kept together; past it the least recently used goes (its key computed afresh next time) */
#define YC_RES_KEEP_ONE (4u << 20)      /* a result larger than this is not kept */
#define YC_RES_LINGER 30.0              /* seconds a key let go of stays watched: a change meanwhile marks it, none means its kept result stands */

void yc_res_init(void);
void yc_res_sub(int client, yc_rkey key, int prio, uint64_t have, bool fresh);   /* CMD_SUB */
void yc_res_unsub(int client, yc_rkey key);                                     /* CMD_UNSUB */
void yc_res_client_gone(int client);                                             /* its connection closed: all its subscriptions go */
void yc_res_invalidate(yc_rkey key);
void yc_res_invalidate_root(int kind, int64_t root);   /* kind's key on that root (RK_NONE: every kind's) */
void yc_res_invalidate_kind(int kind);                 /* every key of the kind, on any root */
void yc_res_folder_appeared(int64_t root);             /* the root's folder made (a worktree): watches started, keys computed again */
/* batch 13: fn(path, u) for each key of kind a client holds now (or let go of within YC_RES_LINGER): what to keep fresh
 * (the quotas a view shows); fn must not subscribe or drop keys */
int yc_res_watched(int kind, void (*fn)(const char *path, void *u), void *u);
void yc_res_env_ready(void);   /* the login shell's environment came: what waited for it is computed */
void yc_res_env_changed(void);   /* V11: the environment replaced by a different one: what runs programs computed again */
uint64_t yc_res_epoch(void);
char *yc_res_stats_now(yc_rkey key, size_t *n, char **err);   /* RK_STATS (V3) */
unsigned long yc_res_retries(void);   /* computations tried again after a passing failure (A5), so far */   /* this core's: versions start again with another one (EV_HELLO) */

/* ---- the kinds' data (each in its domain's file) ---- */

/* core/fs/watch.c: paths (relative to the root) changed; all: anything under it may have */
void yc_res_paths_changed(int64_t root, const char *const *paths, int n, bool all);

/* On the pool: a key's data. root: the folder (the key's root, or its thread's folder); extra: what its kind
 * needs besides (a turn's checkpoint refs "a \t b", the current turn's first one), NULL none. malloc'd, *n its
 * length; NULL and *err when it could not be had. */
#define YC_RES_COMPUTE(name) char *name(const char *root, yc_rkey key, const char *extra, size_t *n, char **err)
YC_RES_COMPUTE(yc_res_leaddone);     /* core/lead/works.c (plan 30), with the next two; yc_res_work: extra yc_lead_work_extra's */
YC_RES_COMPUTE(yc_res_leadlog);
YC_RES_COMPUTE(yc_res_work);
YC_RES_COMPUTE(yc_res_project_icon);   /* core/fs/files.c (batch 14 D6): extra yc_project_icon_extra's */
YC_RES_COMPUTE(yc_res_agents);       /* core/agent/agents.c: extra the catalog's snapshot */
YC_RES_COMPUTE(yc_res_branches);     /* core/git/jobs.c */
YC_RES_COMPUTE(yc_res_repos);        /* core/git/jobs.c */
YC_RES_COMPUTE(yc_res_changes);      /* core/git/jobs.c */
YC_RES_COMPUTE(yc_res_difffile);     /* core/git/jobs.c */
YC_RES_COMPUTE(yc_res_diffimage);
YC_RES_COMPUTE(yc_res_runconfigs);   /* core/term/termhost.c */
YC_RES_COMPUTE(yc_res_dir);          /* core/fs/files.c */
YC_RES_COMPUTE(yc_res_file);         /* core/fs/files.c */
YC_RES_COMPUTE(yc_res_image);        /* core/fs/files.c */
YC_RES_COMPUTE(yc_res_filebody);     /* core/fs/files.c */
YC_RES_COMPUTE(yc_res_filebytes);    /* core/fs/files.c */
YC_RES_COMPUTE(yc_res_filehead);     /* core/fs/files.c */
YC_RES_COMPUTE(yc_res_backup);       /* core/fs/files.c */
YC_RES_COMPUTE(yc_res_marks);        /* core/fs/files.c */
YC_RES_COMPUTE(yc_res_problems);     /* core/fs/checkers.c */
YC_RES_COMPUTE(yc_res_threadsearch); /* core/state.c (F3) */
YC_RES_COMPUTE(yc_res_prompts);      /* core/state.c: a project's messages, for Up in the composer */
YC_RES_COMPUTE(yc_res_bot_skills);   /* core/bot/botskill.c */
YC_RES_COMPUTE(yc_res_bot_memory);   /* core/bot/memory.c */
YC_RES_COMPUTE(yc_res_bot_home);     /* core/bot/bothome.c */
YC_RES_COMPUTE(yc_res_bgout);        /* core/state.c (F5) */
YC_RES_COMPUTE(yc_res_log);          /* core/git/history.c (F7) */
YC_RES_COMPUTE(yc_res_blame);        /* core/git/history.c: the editor's current line blame */
YC_RES_COMPUTE(yc_res_commit);
YC_RES_COMPUTE(yc_res_stashes);
YC_RES_COMPUTE(yc_res_wtcan);        /* (worktree step 3: can one be made here) */      /* (F7's stash) */
YC_RES_COMPUTE(yc_res_conflicts);
YC_RES_COMPUTE(yc_res_themes);
YC_RES_COMPUTE(yc_res_syntaxes);     /* core/fs/syntaxes.c (Y4) */
char *yc_res_cronnext_now(yc_rkey key, size_t *n, char **err);   /* core/bot/auto.c */
YC_RES_COMPUTE(yc_res_shells);       /* core/term/termhost.c: the shells installed */
YC_RES_COMPUTE(yc_res_netimage);     /* core/fs/files.c (F10) */
YC_RES_COMPUTE(yc_res_usage);        /* core/usage/uindex.c (batch 13): extra the index's (yc_usage_extra) */
YC_RES_COMPUTE(yc_res_usage_heat);
char *yc_res_quota_now(yc_rkey key, size_t *n, char **err);   /* core/usage/quota.c (batch 13): in memory, its fetch started when old */
YC_RES_COMPUTE(yc_res_attachimage);  /* core/fs/files.c: an attachment's picture */
YC_RES_COMPUTE(yc_res_storage);      /* core/git/storage.c (worktree step 6) */
YC_RES_COMPUTE(yc_res_dirsize);       /* core/fs/themes.c (S6) */
YC_RES_COMPUTE(yc_res_gitstatus);    /* core/fs/files.c */
YC_RES_COMPUTE(yc_res_agentchg);     /* core/fs/files.c */
YC_RES_COMPUTE(yc_res_fileindex);    /* core/fs/files.c */
YC_RES_COMPUTE(yc_res_toolout);      /* core/state.c: from the database */
YC_RES_COMPUTE(yc_res_page);         /* core/state.c: from the database, a thread not read */
YC_RES_COMPUTE(yc_res_translation);   /* core/agent/translate.c: from the table */
YC_RES_COMPUTE(yc_res_translations);
YC_RES_COMPUTE(yc_res_wtsummary);
YC_RES_COMPUTE(yc_res_tree);           /* RK_TREE (git/wttrees.c) */
YC_RES_COMPUTE(yc_res_turnfolders);    /* git/turnfolders.c */
YC_RES_COMPUTE(yc_res_turnback);
YC_RES_COMPUTE(yc_res_turnmine);
YC_RES_COMPUTE(yc_res_own_at);         /* RK_OWN_AT (mcp/owncall.c): from the database */
char *yc_res_own_at_now(yc_rkey key, size_t *n, char **err);   /* ... from what is in memory */
YC_RES_COMPUTE(yc_res_browse);
char *yc_res_servers_now(yc_rkey key, size_t *n, char **err);   /* core/ssh/servers.c (plan 22): in memory */
char *yc_res_server_now(yc_rkey key, size_t *n, char **err);
char *yc_res_srvdir_now(yc_rkey key, size_t *n, char **err);    /* core/ssh/sshfile.c: listed over SSH, invalidated when it is there */
char *yc_res_srvxfers_now(yc_rkey key, size_t *n, char **err);
YC_RES_COMPUTE(yc_res_sshconf);
YC_RES_COMPUTE(yc_res_sshaddr);
YC_RES_COMPUTE(yc_res_srvlog);       /* core/ssh/srvlog.c: from its own database */
char *yc_res_devices_now(yc_rkey key, size_t *n, char **err);   /* core/remote/devices.c: in memory */
char *yc_res_terms_now(yc_rkey key, size_t *n, char **err);     /* core/term/termhost.c: a root's shells running, in memory */
char *yc_res_desk_now(yc_rkey key, size_t *n, char **err);      /* core/remote/desk.c (plan 19): in memory */
char *yc_res_remote_now(yc_rkey key, size_t *n, char **err);    /* core/remote/hostrun.c: in memory */       /* core/remote/browse.c (batch 9): a folder's folders, for a remote window's "add project" */    /* core/git/worktree.c: extra its base commit and "deletable" */
/* On the pool: a streamed kind's data, put out in batches */
typedef struct yc_res_stream yc_res_stream;
#define YC_RES_STREAM(name) void name(const char *root, yc_rkey key, yc_res_stream *s)
YC_RES_STREAM(yc_res_search);        /* core/fs/search.c */
/* a batch (malloc'd, owned from now on); last: the data is whole. false once cancelled (it was dropped):
 * stop */
bool yc_res_stream_put(yc_res_stream *s, char *blob, size_t n, bool last);
bool yc_res_stream_stopped(const yc_res_stream *s);

/* On the loop: a thread's items' data (core/state.c). NULL with no error: see core/res.c's provider */
char *yc_res_page_now(yc_rkey key, size_t *n, char **err);
char *yc_res_update_now(yc_rkey key, size_t *n, char **err);   /* update/update.c: from memory */
char *yc_res_agentopts_now(yc_rkey key, size_t *n, char **err);   /* agents.c: from memory */
char *yc_res_roles_now(yc_rkey key, size_t *n, char **err);       /* agent/roles.c: from memory */
char *yc_res_bot_channels_now(yc_rkey key, size_t *n, char **err);   /* bot/chanhost.c: from memory */
YC_RES_COMPUTE(yc_res_skills);       /* agent/skills.c (batch 8 step 4) */
YC_RES_COMPUTE(yc_res_mcp);          /* mcp/mcpstate.c (batch 8 step 5) */
char *yc_res_toolout_now(yc_rkey key, size_t *n, char **err);

#endif
