/* The core's resources (res.h). The keys a client uses are few (tens): a list, scanned. */
#include "core/res.h"
#include "os/net.h"
#include "os/ws.h"
#include "core/usage/usage.h"
#include "proto/route.h"
#include "core/core_internal.h"
#include "core/fs/watch.h"
#include "core/lanes.h"
#include "core/ssh/ssh.h"
#include "core/agent/errand.h"
#include "core/agent/intro.h"
#include "core/group/group.h"
#include "core/lead/leads.h"
#include "core/mcp/owncall.h"
#include "core/git/gitops.h"   /* YC_ERR_TRANSIENT */
#include "core/git/wttrees.h"
#include "core/git/turnfolders.h"
#include "os/env.h"
#include "os/proc.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* what of the root a key needs to hear of (watch.c): nothing, a folder's entries, the folder a file is
 * in, that and .git (HEAD, the index), or anything in the root (git status) */
enum { WATCH_NONE, WATCH_DIR, WATCH_PARENT, WATCH_PARENT_GIT, WATCH_ROOT, WATCH_SKILLS };   /* SKILLS: agent/skills.c's own (folders outside any root) */

#define SLOW_RECHECK_MS 10000
#define RETRY_MAX_S 30          /* A5: a passing failure computed again after 1, 2, 4 .. this many seconds, while subscribed */   /* without a recursive watch (Linux): a root's git state looked at again this often */

/* what a key's id is: a root; a thread, whose folder (and checkpoint refs) the data is of; a thread, whose items it is of */
enum { ID_ROOT, ID_THREAD_FOLDER, ID_THREAD, ID_TREE, ID_TURN, ID_NONE };   /* ID_TURN: a turn's row (YC_TURN_FOLDER), whose folder it is; ID_TREE: a worktree attached to a thread, whose folder it is; ID_NONE: not of a folder (the agent catalog) */

typedef struct {
    int kind, lane;
    bool needs_env;                  /* waits for the login shell's PATH */
    YC_RES_COMPUTE((*compute));      /* on the pool */
    /* on the loop first: in-memory data. NULL without an error: compute on the pool, or (no compute) not
     * there yet: whoever has it later invalidates the key */
    char *(*now)(yc_rkey key, size_t *n, char **err);
    int watch;                       /* WATCH_*: changes compute it again */
    int id;                          /* ID_* */
    int min_ms;                      /* for a watch's events, at most one computation in this long (git status is slow) */
    YC_RES_STREAM((*stream));        /* on the pool, instead of compute: batches as they are found */
} provider;

static const provider PROVIDERS[] = {
    /* PATH looked through for each agent: on the pool (it took 100 ms of the loop at start) */
    { RK_AGENTS, YC_LANE_IO, true, yc_res_agents, NULL, WATCH_NONE, ID_NONE, 0 },
    { RK_BRANCHES, YC_LANE_GIT, true, yc_res_branches, NULL, WATCH_NONE, ID_ROOT, 0 },
    { RK_REPOS, YC_LANE_GIT, true, yc_res_repos, NULL, WATCH_NONE, ID_ROOT, 0 },
    { RK_RUNCONFIGS, YC_LANE_IO, false, yc_res_runconfigs, NULL, WATCH_NONE, ID_ROOT, 0 },
    { RK_ITEMS, YC_LANE_DB, false, NULL, NULL, WATCH_NONE, ID_THREAD, 0 },   /* the thread's own: state.c sends its index and changes */
    { RK_PAGE, YC_LANE_DB, false, yc_res_page, yc_res_page_now, WATCH_NONE, ID_THREAD, 0 },
    { RK_TOOLOUT, YC_LANE_DB, false, yc_res_toolout, yc_res_toolout_now, WATCH_NONE, ID_THREAD, 0 },
    { RK_DIR, YC_LANE_IO, false, yc_res_dir, NULL, WATCH_DIR, ID_ROOT, 500 },   /* V5: an agent writing in it: listed (and git asked) twice a second at most */
    { RK_FILE, YC_LANE_IO, false, yc_res_file, NULL, WATCH_PARENT, ID_ROOT, 0 },
    { RK_BACKUP, YC_LANE_IO, false, yc_res_backup, NULL, WATCH_NONE, ID_ROOT, 0 },   /* a folder's document's (backup.c) */
    { RK_MARKS, YC_LANE_GIT, true, yc_res_marks, NULL, WATCH_PARENT_GIT, ID_ROOT, 0 },
    { RK_GITSTATUS, YC_LANE_GIT, true, yc_res_gitstatus, NULL, WATCH_ROOT, ID_ROOT, 1000 },
    { RK_AGENTCHG, YC_LANE_GIT, true, yc_res_agentchg, NULL, WATCH_ROOT, ID_THREAD_FOLDER, 1000 },
    { RK_CHANGES, YC_LANE_GIT, true, yc_res_changes, NULL, WATCH_ROOT, ID_THREAD_FOLDER, 3000 },   /* V4: exact +/- of every changed file (660 ms on 50,000 files) */
    { RK_DIFFFILE, YC_LANE_GIT, true, yc_res_difffile, NULL, WATCH_PARENT_GIT, ID_THREAD_FOLDER, 0 },
    { RK_DIFFIMAGE, YC_LANE_GIT, true, yc_res_diffimage, NULL, WATCH_PARENT_GIT, ID_THREAD_FOLDER, 500 },   /* plan 32 C1: a picture before and after, decoded */
    /* git's list: on GIT, not BULK, so a long search does not hold quick open up; files come and go often */
    { RK_FILEINDEX, YC_LANE_GIT, true, yc_res_fileindex, NULL, WATCH_ROOT, ID_ROOT, 2000 },
    { RK_SEARCH, YC_LANE_BULK, true, NULL, NULL, WATCH_NONE, ID_ROOT, 0, yc_res_search },
    { RK_AGENTOPTS, YC_LANE_IO, false, NULL, yc_res_agentopts_now, WATCH_NONE, ID_NONE, 0 },   /* in memory; invalidated as sessions report */
    { RK_IMPORTS, YC_LANE_BULK, false, yc_res_imports, NULL, WATCH_NONE, ID_NONE, 0 },   /* the home folder's session files, read */
    { RK_IMAGE, YC_LANE_IO, false, yc_res_image, NULL, WATCH_PARENT, ID_ROOT, 0 },
    { RK_FILEBODY, YC_LANE_IO, false, yc_res_filebody, NULL, WATCH_NONE, ID_ROOT, 0 },
    { RK_FILEBYTES, YC_LANE_IO, false, yc_res_filebytes, NULL, WATCH_PARENT, ID_ROOT, 500 },   /* plan 32 C3 (files.c) */
    { RK_FILEHEAD, YC_LANE_IO, false, yc_res_filehead, NULL, WATCH_PARENT, ID_ROOT, 0 },   /* a large file's start, for a phone (files.c) */   /* a large file for a remote editor (files.c) */   /* a picture of a Markdown file, decoded */
    { RK_PROJECT_ICON, YC_LANE_IO, false, yc_res_project_icon, NULL, WATCH_NONE, ID_NONE, 0 },   /* batch 14 D6: extra its folder, its choice */
    { RK_PERMS, YC_LANE_IO, false, yc_res_perms, NULL, WATCH_NONE, ID_NONE, 0 },   /* no prompt: whose they are, Full Disk Access */
    { RK_WTSUMMARY, YC_LANE_GIT, true, yc_res_wtsummary, NULL, WATCH_NONE, ID_THREAD_FOLDER, 0 },   /* the delete dialog's */
    { RK_OWN_AT, YC_LANE_DB, false, yc_res_own_at, yc_res_own_at_now, WATCH_NONE, ID_THREAD, 0 },   /* plan 25 (mcp/owncall.c) */
    { RK_INTRO, YC_LANE_IO, false, NULL, yc_res_intro_now, WATCH_NONE, ID_NONE, 0 },   /* plan 26 (agent/intro.c): in memory, looked at for changes */
    { RK_INTROS, YC_LANE_IO, false, NULL, yc_res_intros_now, WATCH_NONE, ID_NONE, 0 },
    { RK_TREE, YC_LANE_GIT, true, yc_res_tree, NULL, WATCH_ROOT, ID_TREE, 3000 },   /* plan 25 (git/wttrees.c) */
    { RK_TURNFOLDERS, YC_LANE_DB, false, yc_res_turnfolders, NULL, WATCH_NONE, ID_THREAD, 0 },   /* plan 26 step 3b (git/turnfolders.c) */
    { RK_TURNBACK, YC_LANE_GIT, true, yc_res_turnback, NULL, WATCH_NONE, ID_THREAD, 0 },
    { RK_TURNMINE, YC_LANE_GIT, true, yc_res_turnmine, NULL, WATCH_NONE, ID_THREAD, 0 },   /* step 3d: the commit dialog's */
    { RK_PROBLEMS, YC_LANE_BULK, true, yc_res_problems, NULL, WATCH_PARENT, ID_ROOT, 0 },   /* lint step 2: a file's, with a checker */
    { RK_THREADSEARCH, YC_LANE_DB, false, yc_res_threadsearch, NULL, WATCH_NONE, ID_NONE, 0 },   /* F3: the conversations' words (FTS5) */
    { RK_BOT_HOME, YC_LANE_DB, false, yc_res_bot_home, NULL, WATCH_NONE, ID_NONE, 0 },   /* bot/bothome.c: extra its project, its threads that wait and work */
    { RK_BOT_MEMORY, YC_LANE_IO, false, yc_res_bot_memory, NULL, WATCH_NONE, ID_NONE, 0 },   /* bot/memory.c: extra its home's folder */
    { RK_BOT_SKILLS, YC_LANE_IO, false, yc_res_bot_skills, NULL, WATCH_NONE, ID_NONE, 0 },   /* bot/botskill.c: extra its folder */
    { RK_BGOUT, YC_LANE_IO, false, yc_res_bgout, NULL, WATCH_NONE, ID_NONE, 0 },   /* F5: a background task's output, its end */
    { RK_BGCMD, YC_LANE_IO, false, NULL, yc_res_bgcmd_now, WATCH_NONE, ID_NONE, 0 },   /* its command whole: in memory (state.c) */
    { RK_LOG, YC_LANE_GIT, true, yc_res_log, NULL, WATCH_ROOT, ID_ROOT, 1000 },   /* F7 (git/history.c) */
    { RK_COMMIT, YC_LANE_GIT, true, yc_res_commit, NULL, WATCH_NONE, ID_ROOT, 0 },
    { RK_CONFLICTS, YC_LANE_IO, false, yc_res_conflicts, NULL, WATCH_PARENT, ID_ROOT, 0 },
    { RK_THEMES, YC_LANE_IO, false, yc_res_themes, NULL, WATCH_NONE, ID_NONE, 0 },
    { RK_SYNTAXES, YC_LANE_IO, false, yc_res_syntaxes, NULL, WATCH_NONE, ID_NONE, 0 },   /* Y4 (fs/syntaxes.c: its own watch) */
    { RK_SHELLS, YC_LANE_IO, true, yc_res_shells, NULL, WATCH_NONE, ID_NONE, 0 },   /* the PATH looked through */
    { RK_STASHES, YC_LANE_GIT, true, yc_res_stashes, NULL, WATCH_ROOT, ID_ROOT, 1000 },   /* F7's stash (git/history.c) */
    { RK_BLAME, YC_LANE_GIT, true, yc_res_blame, NULL, WATCH_PARENT_GIT, ID_ROOT, 1000 },   /* the current line's blame (git/history.c) */
    { RK_WTCAN, YC_LANE_GIT, true, yc_res_wtcan, NULL, WATCH_NONE, ID_ROOT, 0 },   /* worktree step 3 (git/worktree.c) */
    { RK_NETIMAGE, YC_LANE_NET, false, yc_res_netimage, NULL, WATCH_NONE, ID_NONE, 0 },   /* F10 (fs/files.c) */
    { RK_ATTACHIMAGE, YC_LANE_IO, false, yc_res_attachimage, NULL, WATCH_NONE, ID_NONE, 0 },   /* an attachment's picture (fs/files.c) */
    { RK_STORAGE, YC_LANE_IO, false, yc_res_storage, NULL, WATCH_NONE, ID_NONE, 0 },
    { RK_ROLES, YC_LANE_IO, false, NULL, yc_res_roles_now, WATCH_NONE, ID_NONE, 0 },
    { RK_BOT_CHANNELS, YC_LANE_IO, false, NULL, yc_res_bot_channels_now, WATCH_NONE, ID_NONE, 0 },   /* bot step 3 (bot/chanhost.c): in memory */
    { RK_SKILLS, YC_LANE_IO, false, yc_res_skills, NULL, WATCH_SKILLS, ID_ROOT, 0 },        /* batch 8 step 4 (agent/skills.c) */
    { RK_MCP, YC_LANE_IO, false, yc_res_mcp, NULL, WATCH_NONE, ID_ROOT, 0 },              /* batch 8 step 5 (mcp/mcpstate.c) */        /* batch 8: in memory (agent/roles.c) */      /* worktree step 6 (git/storage.c) */
    { RK_LEAD, YC_LANE_IO, false, NULL, yc_res_lead_now, WATCH_NONE, ID_NONE, 0 },        /* plan 30 (lead/works.c): in memory */
    { RK_LEADDONE, YC_LANE_DB, false, yc_res_leaddone, NULL, WATCH_NONE, ID_NONE, 0 },
    { RK_LEADLOG, YC_LANE_DB, false, yc_res_leadlog, NULL, WATCH_NONE, ID_NONE, 0 },
    { RK_WORK, YC_LANE_DB, false, yc_res_work, NULL, WATCH_NONE, ID_NONE, 0 },            /* extra: an unfinished one, as it is in memory */
    { RK_CRONNEXT, YC_LANE_IO, false, NULL, yc_res_cronnext_now, WATCH_NONE, ID_NONE, 0 },   /* the automation form's (bot/auto.c): a sum */
    { RK_STATS, YC_LANE_IO, false, NULL, yc_res_stats_now, WATCH_NONE, ID_NONE, 0 },   /* V3: in memory, as of its subscription */
    { RK_DIRSIZE, YC_LANE_BULK, false, yc_res_dirsize, NULL, WATCH_NONE, ID_NONE, 0 },
    { RK_USAGE, YC_LANE_DB, false, yc_res_usage, NULL, WATCH_NONE, ID_NONE, 0 },        /* batch 13 (usage/uquery.c): invalidated as batches go in */
    { RK_USAGE_HEAT, YC_LANE_DB, false, yc_res_usage_heat, NULL, WATCH_NONE, ID_NONE, 0 },
    { RK_QUOTA, YC_LANE_IO, false, NULL, yc_res_quota_now, WATCH_NONE, ID_NONE, 0 },
    /* translation.md TR4: a job's in memory, else the table's (agent/translate.c) */
    { RK_TRANSLATION, YC_LANE_DB, false, yc_res_translation, yc_res_translation_now, WATCH_NONE, ID_THREAD, 0 },
    { RK_TRANSLATIONS, YC_LANE_DB, false, yc_res_translations, NULL, WATCH_NONE, ID_THREAD, 0 },
    { RK_UPDATE, YC_LANE_IO, false, NULL, yc_res_update_now, WATCH_NONE, ID_NONE, 0 },
    { RK_TEXT_TRANSLATION, YC_LANE_IO, false, NULL, yc_res_seltr_now, WATCH_NONE, ID_NONE, 0 },   /* agent/seltr.c: in memory */
    { RK_PROMPTS, YC_LANE_DB, false, yc_res_prompts, NULL, WATCH_NONE, ID_NONE, 0 },
    { RK_BROWSE, YC_LANE_IO, false, yc_res_browse, NULL, WATCH_NONE, ID_NONE, 0 },
    { RK_SERVERS, YC_LANE_IO, false, NULL, yc_res_servers_now, WATCH_NONE, ID_NONE, 0 },   /* plan 22 (ssh/servers.c): in memory */
    { RK_HOME_SERVERS, YC_LANE_IO, false, NULL, yc_res_servers_now, WATCH_NONE, ID_NONE, 0 },   /* ... the same, asked of the window's own core */
    { RK_SERVER, YC_LANE_IO, false, NULL, yc_res_server_now, WATCH_NONE, ID_NONE, 0 },
    { RK_SRVDIR, YC_LANE_NET, true, NULL, yc_res_srvdir_now, WATCH_NONE, ID_NONE, 0 },   /* ssh/sshfile.c: over SSH */
    { RK_SRVXFERS, YC_LANE_IO, false, NULL, yc_res_srvxfers_now, WATCH_NONE, ID_NONE, 0 },
    { RK_SSHCONF, YC_LANE_IO, false, yc_res_sshconf, NULL, WATCH_NONE, ID_NONE, 0 },   /* ~/.ssh/config's names: extra the ones there */
    { RK_SSHADDR, YC_LANE_NET, true, yc_res_sshaddr, NULL, WATCH_NONE, ID_NONE, 0 },   /* `ssh -G` */
    { RK_SRVLOG, YC_LANE_DB, false, yc_res_srvlog, NULL, WATCH_NONE, ID_NONE, 0 },   /* ssh/srvlog.c */
    { RK_DEVICES, YC_LANE_IO, false, NULL, yc_res_devices_now, WATCH_NONE, ID_NONE, 0 },   /* batch 9: in memory */
    { RK_TERMS, YC_LANE_IO, false, NULL, yc_res_terms_now, WATCH_NONE, ID_ROOT, 0 },   /* a root's shells (term/termhost.c): in memory */
    { RK_REMOTE, YC_LANE_IO, false, NULL, yc_res_remote_now, WATCH_NONE, ID_NONE, 0 },   /* batch 9 (remote/browse.c): a folder's folders */   /* Up in the composer (state.c) */   /* update/update.c: in memory */        /* batch 13 (usage/quota.c): in memory; invalidated as answers come */   /* S6 (fs/themes.c: its own watch) */   /* a bot's automations and runs (bot/auto.c) */
#ifdef YC_HAVE_DESK
    { RK_DESK, YC_LANE_IO, false, NULL, yc_res_desk_now, WATCH_NONE, ID_NONE, 0 },   /* plan 19 (remote/desk.c): in memory */
#endif
};

/* how a key's id names its folder: ID_THREAD_FOLDER's (a thread's changes) with turn 0 are the working
 * tree's, which is the folder's whoever looks at it: those keys name the root (RK_AGENTCHG stays the
 * thread's: its turn running) */
static int id_kind(const provider *p, yc_rkey key) {
    if (!p) return ID_ROOT;
    if (key.n == YC_TURN_TREE && p->id == ID_THREAD_FOLDER) return ID_TREE;   /* an attached worktree's changes, since it began */
    if (key.n == YC_TURN_FOLDER && p->id == ID_THREAD_FOLDER) return ID_TURN;
    if (p->id == ID_THREAD_FOLDER && key.n == 0 && key.kind != RK_AGENTCHG && key.kind != RK_WTSUMMARY) return ID_ROOT;
    return p->id;
}

static const provider *provider_of(int kind) {
    for (size_t i = 0; i < sizeof PROVIDERS / sizeof PROVIDERS[0]; i++) if (PROVIDERS[i].kind == kind) return &PROVIDERS[i];
    return NULL;
}

typedef struct entry {
    yc_rkey key;            /* path owned */
    int64_t root;           /* the root it is on: its id, or its thread's folder's (0: none); a thread's items: the thread */
    uint32_t clients;       /* a bit per subscribed client */
    int prio;
    uint64_t ver, hash;     /* what was sent last; ver 0: nothing yet */
    uint64_t has[YC_CLIENTS];   /* the version each subscriber holds (it says so in CMD_SUB; then what was sent it), by client id - 1 */
    uint32_t owed;          /* the subscribers waiting for an answer (a new subscription, or a fresh one): RES_SAME is theirs */
    bool dirty;             /* invalidated, or waiting for the environment */
    bool busy, again;       /* computing; asked again meanwhile */
    bool quiet;             /* computed again for a watch's event: nothing is sent when it did not change */
    bool watching;          /* holds a watch.c ref */
    bool done;              /* a streamed kind: its last computation finished (ver is whole) */
    bool failed;            /* the last computation failed (RES_ERROR sent): the next good one answers every subscriber */
    int fails;              /* passing failures in a row (A5): the next try waits 2^(fails-1) s, at most RETRY_MAX_S */
    double last_used, last_run, due;   /* due: a computation put off for min_ms (yb_now), 0 none */
    double asked_at;        /* V3: when a subscriber began to wait for an answer (owed), 0 none waits */
    char *kept;             /* V6: the last result published (version ver), kept_n bytes; NULL none */
    size_t kept_n;
    double linger_until;    /* V6: let go of, still watched until then (yb_now); 0 not lingering */
    unsigned long computes; /* its computations started (RK_STATS with a key: the tests count one key's, not every key's) */
    struct entry *next;
} entry;

static entry *entries;
static int nentries;
static size_t kept_bytes;            /* V6: every entry's kept_n together, at most YC_RES_KEEP_BYTES */
static unsigned long computed, kept_answers, kept_dropped;   /* V6: computations started; answers from a kept result; kept ones let go for room */
static yb_hist first_answer;   /* V3: a subscription (new, or fresh) to its answer: data, the same, or an error */
#define TRACE_FIRST 0.2
static int trace = -1, trace_left = YB_TRACE_LINES;

/* the subscribers waiting were answered: how long it took, and said when slow (YCODE_TRACE_RES) */
static void answered(entry *e, const char *how) {
    if (!e->asked_at) return;
    double took = yb_now() - e->asked_at;
    e->asked_at = 0;
    yb_hist_add(&first_answer, took);
    if (trace < 0) trace = yb_trace_on();
    if (trace && took >= TRACE_FIRST)
        yb_trace_line(&trace_left, "res kind %d id %lld n %d %s: %s after %.0f ms", e->key.kind, (long long)e->key.id, e->key.n, e->key.path ? e->key.path : "", how, took * 1000);
}
static unsigned long retries;   /* computations tried again after a passing failure (yc_res_retries) */
static uint64_t epoch;
/* a key's first version: another in each core's run, never 1, 2, 3 in all of them. What a window has decoded it keeps by (id, version),
 * and a bot, a project, a thread of another computer has the same small ids: with the same small versions too, the one's was taken
 * for the other's when the window went there (a bot moved: its automations shown on, plan 29 BR6) */
static uint64_t first_ver;
static uv_timer_t tick, slow;   /* computations put off; the slow recheck (Linux) */
static bool timers_on;

static uint64_t hash_of(const char *p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) h = (h ^ (unsigned char)p[i]) * 1099511628211ull;
    return h ? h : 1;
}

void yc_res_init(void) {
    epoch = ((uint64_t)time(NULL) << 16) ^ (uint64_t)(uintptr_t)&epoch;
    if (!epoch) epoch = 1;
    uv_timeval64_t tv;
    first_ver = uv_gettimeofday(&tv) ? 0 : ((uint64_t)tv.tv_sec * 1000 + (uint64_t)tv.tv_usec / 1000) << 10;
}

uint64_t yc_res_epoch(void) { return epoch; }

static entry *find(yc_rkey key) {
    for (entry *e = entries; e; e = e->next) if (yc_rkey_eq(e->key, key)) return e;
    return NULL;
}

static void unkeep(entry *e) {
    kept_bytes -= e->kept_n;
    free(e->kept);
    e->kept = NULL;
    e->kept_n = 0;
}

static void entry_free(entry *e) {
    unkeep(e);
    free((char *)e->key.path);
    free(e);
}

/* may a kind's results be kept? not a streamed one (its batches), an in-memory one (computed on the loop at once anyway),
 * a backup (read once and forgotten) */
static bool keepable(const provider *p) { return p && !p->stream && !p->now && p->kind != RK_BACKUP && p->kind != RK_FILEBODY; }   /* (RK_FILEBODY: up to 64 MB, the editor's once taken) */

/* V6: copy (malloc'd, on the pool or the loop) of what is published, for keeping: NULL when it is not to be kept */
static char *keep_copy(const provider *p, const char *blob, size_t n) {
    if (!keepable(p) || !blob || n > YC_RES_KEEP_ONE) return NULL;
    char *c = malloc(n ? n : 1);
    if (!c) return NULL;   /* (large: not kept, nothing lost) */
    if (n) memcpy(c, blob, n);
    return c;
}

/* past YC_RES_KEEP_BYTES: the kept results used longest ago go, those of keys nobody subscribes to first */
static void keep_trim(void) {
    while (kept_bytes > YC_RES_KEEP_BYTES) {
        entry *worst = NULL;
        for (entry *e = entries; e; e = e->next) {
            if (!e->kept) continue;
            bool better = !worst || (!e->clients && worst->clients) || ((!e->clients) == (!worst->clients) && e->last_used < worst->last_used);
            if (better) worst = e;
        }
        if (!worst) return;
        unkeep(worst);
        kept_dropped++;
    }
}

static void keep(entry *e, char *copy, size_t n) {
    if (!copy) { unkeep(e); return; }   /* (a result that is not kept: an older one must not stand for it) */
    unkeep(e);
    e->kept = copy;
    e->kept_n = n;
    kept_bytes += n;
    keep_trim();
}

static void watch(entry *e, bool on);

/* over YC_RES_MAX: the unsubscribed key used longest ago, and not computing, goes; never keep, the key being added
 * (new, it has no clients and last_used 0 yet: it was the one freed, then returned and written, a use after free) */
static void trim(const entry *keep) {
    while (nentries > YC_RES_MAX) {
        entry **worst = NULL;
        for (entry **pp = &entries; *pp; pp = &(*pp)->next)
            if (*pp != keep && !(*pp)->clients && !(*pp)->busy && (!worst || (*pp)->last_used < (*worst)->last_used)) worst = pp;
        if (!worst) return;
        entry *e = *worst;
        *worst = e->next;
        if (e->watching) watch(e, false);   /* (a lingering one, V6) */
        entry_free(e);
        nentries--;
    }
}

/* the folder of a key: its root's, or its thread's (a worktree, the project); "" for a thread's items;
 * NULL when it went */
static const char *folder_of(const entry *e, const provider *p) {
    int id = id_kind(p, e->key);
    if (id == ID_NONE) return "";
    if (id == ID_ROOT) return yc_root_path(e->key.id);
    if (id == ID_TREE) return yc_tree_folder(e->key.id);
    if (id == ID_TURN) return yc_turn_folder(e->key.id);
    yc_thread *t = e->key.id ? yc_thread_get(e->key.id) : NULL;
    if (!t) return NULL;
    return id == ID_THREAD ? "" : yc_thread_cwd(t);
}

static entry *find_or_add(yc_rkey key) {
    entry *e = find(key);
    if (e) return e;
    e = calloc(1, sizeof *e);
    if (!e) abort();
    e->key = key;
    e->key.path = yb_strdup(key.path);
    e->prio = YC_PRIO_BACKGROUND;
    const provider *p = provider_of(key.kind);
    bool by_thread = id_kind(p, key) == ID_THREAD_FOLDER || id_kind(p, key) == ID_TREE || id_kind(p, key) == ID_TURN;   /* (its folder's root, not its id) */
    const char *folder = by_thread ? folder_of(e, p) : NULL;
    e->root = by_thread ? (folder ? yc_root_of(folder) : 0) : key.id;
    e->next = entries;
    entries = e;
    nentries++;
    trim(e);
    return e;
}

/* to those clients (a bit each; 0: the client whose command or task this is, proto/route.h); seq 1 on a RES_ERROR:
 * it is tried again (the data held is old, not gone) */
static void send_res_seq(uint32_t to, yc_rkey key, int op, uint64_t ver, char *blob, size_t n, int seq) {
    yc_msg *m = yc_msg_new(EV_RES);
    m->seq = seq;
    m->to = to;
    yc_msg_set_key(m, key);
    m->i3 = op;
    m->ver = ver;
    m->blob = blob;
    m->nblob = blob ? n : 0;
    yc_emit(m);
}

static void send_res(uint32_t to, yc_rkey key, int op, uint64_t ver, char *blob, size_t n) { send_res_seq(to, key, op, ver, blob, n, 0); }

static void arm_tick(void);

unsigned long yc_res_retries(void) { return retries; }

/* a passing failure (A5): computed again after a while, for as long as someone subscribes */
static void retry_later(entry *e) {
    if (!e->clients) return;
    e->fails++;
    retries++;
    int s = e->fails > 5 ? RETRY_MAX_S : 1 << (e->fails - 1);
    e->due = yb_now() + (s < RETRY_MAX_S ? s : RETRY_MAX_S);
    arm_tick();
}

/* the data is in: RES_SAME when it is what the subscriber holds, else the data (a new version when it
 * changed; the same version again for a subscriber that does not hold it, its copy dropped) */
/* Each subscriber on its own (research/ycode-core拆分设计.html 6.1): one that holds this version gets RES_SAME if it
 * waits for an answer (else nothing), the others the data, in one message to all of them (encoded once). */
/* hash: the blob's (hash_of), 0 not yet (computed here: in-memory data, small) */
static void publish(entry *e, char *blob, size_t n, char *err, uint64_t hash, char *copy) {
    bool quiet = e->quiet;
    e->quiet = false;
    uint32_t owed = e->owed & e->clients;
    if (err || !blob) {
        free(blob);
        free(copy);
        if (!err) err = yb_strdup(YC_T("core-res-failed"));
        bool passing = err[0] == YC_ERR_TRANSIENT[0];   /* a timeout, a stop, a lock: tried again (A5) */
        if (passing) memmove(err, err + 1, strlen(err));
        e->owed = 0;
        bool told = e->failed;
        e->failed = true;
        if (passing) retry_later(e); else e->fails = 0;
        if (passing && told) { free(err); return; }   /* said already: tried again quietly */
        answered(e, "error");
        send_res_seq(e->clients, e->key, RES_ERROR, e->ver, err, strlen(err), passing);
        return;
    }
    if (e->failed) { e->failed = false; e->fails = 0; owed = e->clients; quiet = false; }   /* the error held goes on every subscriber */
    uint64_t h = hash ? hash : hash_of(blob, n);   /* a pool job's came with it (C6: up to 16 MB, not on the loop) */
    if (quiet && !owed && e->ver && h == e->hash) { free(blob); if (!e->kept) keep(e, copy, n); else free(copy); return; }   /* a change nearby that did not touch it */
    if (!e->ver || h != e->hash || !e->kept) { if (!e->ver || h != e->hash) { e->hash = h; e->ver++; } keep(e, copy, n); }
    else free(copy);   /* the same as kept */
    e->owed = 0;
    uint32_t same = 0, snap = 0;
    for (int c = 0; c < YC_CLIENTS; c++) {
        uint32_t bit = 1u << c;
        if (!(e->clients & bit)) continue;
        if (e->has[c] == e->ver) { if (owed & bit) same |= bit; }
        else { snap |= bit; e->has[c] = e->ver; }
    }
    if (same || snap) answered(e, snap ? "data" : "same");
    if (same) send_res(same, e->key, RES_SAME, e->ver, NULL, 0);
    if (snap) send_res(snap, e->key, RES_SNAP, e->ver, blob, n);
    else free(blob);
}

struct yc_res_stream {
    yc_rkey key;            /* the job's */
    uint64_t ver;           /* the version sent last (the first batch's to be, before it) */
    bool sent, finished;
    yb_cancel *cancel;      /* the task's (sched.c), while it runs */
    uint32_t to;            /* the subscribers when it started: the batches go to them */
};

typedef struct {
    yc_rkey key;            /* path owned */
    const provider *p;
    char *root, *extra;
    char *blob, *err;
    size_t n;
    uint64_t hash;          /* the blob's, worked out on the pool (C6) */
    char *copy;             /* V6: the blob's copy to keep, made on the pool (NULL: not kept) */
    yc_res_stream s;        /* a streamed kind's */
} job;

static void job_free(job *j) {
    free((char *)j->key.path);
    free(j->root);
    free(j->extra);
    free(j->blob);
    free(j->err);
    free(j->copy);
    free(j);
}

bool yc_res_stream_stopped(const yc_res_stream *s) { return yb_cancel_is_set(s->cancel); }

bool yc_res_stream_put(yc_res_stream *s, char *blob, size_t n, bool last) {
    if (yc_res_stream_stopped(s)) { free(blob); return false; }
    yc_msg *m = yc_msg_new(EV_RES);
    yc_msg_set_key(m, s->key);
    m->to = s->to;
    if (!s->sent) { m->i3 = RES_SNAP; m->ver = s->ver; s->sent = true; }
    else { m->i3 = RES_DELTA; m->base = s->ver; m->ver = ++s->ver; }
    m->blob = blob;
    m->nblob = blob ? n : 0;
    yc_emit(m);
    if (last) s->finished = true;
    return true;
}

static void job_work(void *u) {
    job *j = u;
    if (j->p->stream) {
        j->s.key = j->key;
        j->s.cancel = yb_run_limits_now().cancel;
        j->p->stream(j->root, j->key, &j->s);
        if (!j->s.finished) yc_res_stream_put(&j->s, yb_strdup("\tdone\n"), 6, true);   /* it ended without saying so */
        j->s.cancel = NULL;   /* the task's, gone after it */
        return;
    }
    j->blob = j->p->compute(j->root, j->key, j->extra, &j->n, &j->err);
    if (j->blob) { j->hash = hash_of(j->blob, j->n); j->copy = keep_copy(j->p, j->blob, j->n); }
}

static void compute(entry *e);

static void job_done(void *u, bool ran) {
    job *j = u;
    entry *e = find(j->key);
    if (e) {
        e->busy = false;
        if (j->p->stream) {   /* sent already: what it reached */
            if (j->s.sent) { e->ver = j->s.ver; for (int c = 0; c < YC_CLIENTS; c++) if (j->s.to & (1u << c)) e->has[c] = e->ver; }
            if (j->s.sent) answered(e, "streamed");   /* (its first batch came earlier: counted when it ended) */
            e->done = ran && j->s.finished;   /* its last batch went out: whole, cancelled after or not */
            if (!e->done) e->dirty = true;
        } else if (ran && e->clients) { publish(e, j->blob, j->n, j->err, j->hash, j->copy); j->blob = j->err = j->copy = NULL; }
        else {   /* nobody wanted it any more, or the scheduler dropped it: computed again when someone does */
            e->dirty = true;
            if (!ran && e->clients && !e->again) retry_later(e);   /* dropped while wanted: a passing failure too */
        }
        if (e->again && e->clients) { e->again = false; e->quiet = true; compute(e); }   /* asked meanwhile: no reply owed now */
    }
    job_free(j);
}

static char *task_key(yc_rkey k) {
    return yb_printf("res:%d:%lld:%d:%s", k.kind, (long long)k.id, k.n, k.path ? k.path : "");
}

/* what a thread's kind needs besides its folder: the refs of a turn's checkpoints, or the current turn's first */
static char *extra_of(const entry *e) {
    yc_thread *t = yc_thread_get(e->key.id);
    if (!t) return NULL;
    if (e->key.kind == RK_AGENTCHG && e->key.n == 1)   /* A11: the files changed since its last checkpoint (the revert dialog) */
        return t->turn > 0 ? yc_checkpoint_ref(t, t->turn) : NULL;
    if (e->key.kind == RK_AGENTCHG)
        return (t->status == TH_RUNNING || t->status == TH_STARTING) && t->turn > 0 ? yc_checkpoint_ref(t, t->turn - 1) : NULL;
    if (e->key.n > 0) {
        char *a = yc_checkpoint_ref(t, e->key.n - 1), *b = yc_checkpoint_ref(t, e->key.n);
        char *both = yb_printf("%s\t%s", a, b);
        free(a); free(b);
        return both;
    }
    return NULL;
}

/* an attached worktree's: "start commit \t base branch" (RK_TREE), "start commit \t" (its changes: jobs.c split_refs) */
static char *tree_extra(const entry *e) {
    char *x = yc_tree_extra(e->key.id);
    char *tab = x ? strchr(x, '\t') : NULL;
    if (tab && e->key.kind != RK_TREE) tab[1] = 0;
    if (tab == x && e->key.kind != RK_TREE) { free(x); return NULL; }   /* (where it began not known: its files not committed) */
    return x;
}

static void tick_fired(uv_timer_t *t);

static void timers_init(void) {
    if (timers_on) return;
    timers_on = true;
    uv_timer_init(&CORE.loop, &tick);
    uv_timer_init(&CORE.loop, &slow);
    uv_unref((uv_handle_t *)&tick);   /* they never keep the loop from ending */
    uv_unref((uv_handle_t *)&slow);
}

/* the tick for the soonest computation put off */
static void arm_tick(void) {
    double soonest = 0;
    for (entry *e = entries; e; e = e->next) if (e->due > 0 && (!soonest || e->due < soonest)) soonest = e->due;
    if (!soonest) return;
    double wait = soonest - yb_now();
    timers_init();
    uv_timer_start(&tick, tick_fired, wait > 0 ? (uint64_t)(wait * 1000) + 1 : 1, 0);
}

static void tick_fired(uv_timer_t *t) {
    (void)t;
    double now = yb_now();
    for (entry *e = entries; e; e = e->next)
        if (e->due > 0 && e->due <= now) { e->due = 0; if (e->clients) compute(e); }
    arm_tick();
}

/* self tests: while the file YCODE_TEST_RES_FAIL names is there, the kinds in it (RK_*, " 12 " each) fail */
static bool test_fails(int kind) {
    static const char *file;
    static bool read;
    if (!read) { read = true; file = getenv("YCODE_TEST_RES_FAIL"); }
    if (!file) return false;
    char b[256] = "", k[16];
    FILE *f = fopen(file, "r");
    if (!f) return false;
    size_t n = fread(b, 1, sizeof b - 1, f);
    b[n] = 0;
    fclose(f);
    yb_snprintf(k, sizeof k, " %d ", kind);
    return strstr(b, k) != NULL;
}

static void compute(entry *e) {
    const provider *p = provider_of(e->key.kind);
    if (!p) { send_res(e->clients, e->key, RES_ERROR, 0, yb_strdup(YC_T("core-no-resource")), strlen(YC_T("core-no-resource")));
 return; }
    if (p->needs_env && !yb_env_ready()) { e->dirty = true; return; }   /* yc_res_env_ready computes it */
    if (e->busy) { e->again = true; return; }
    if (test_fails(e->key.kind)) { publish(e, NULL, 0, NULL, 0, NULL); return; }
    double now = yb_now();
    if (e->quiet && p->min_ms && now - e->last_run < p->min_ms / 1000.0) {   /* a watch's event soon after the last time: later */
        if (!e->due) { e->due = e->last_run + p->min_ms / 1000.0; arm_tick(); }
        return;
    }
    e->dirty = false;
    e->due = 0;
    if (p->now) {
        size_t n = 0;
        char *err = NULL;
        char *blob = p->now(e->key, &n, &err);
        if (blob || err) { publish(e, blob, n, err, 0, NULL); return; }
        if (!p->compute) { e->dirty = true; return; }   /* not there yet: invalidated when it is */
    }
    const char *folder = folder_of(e, p);
    if (!folder) { send_res(e->clients, e->key, RES_GONE, e->ver, NULL, 0); return; }
    job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->key = e->key;
    j->key.path = yb_strdup(e->key.path);
    j->p = p;
    j->root = yb_strdup(folder);
    j->extra = e->key.kind == RK_PROBLEMS ? yb_printf("%d%d", yc_setting_bool("editor.problemTools", true), yc_setting_bool("editor.problemHints", false))   /* (the settings are the loop's) */
             : e->key.kind == RK_WTSUMMARY ? (e->key.n == YC_TURN_TREE ? yc_wt_tree_summary_extra(e->key.id) : yc_wt_summary_extra(e->key.id))
             : id_kind(p, e->key) == ID_TREE ? tree_extra(e) : e->key.kind == RK_REPOS ? yc_wt_paths_extra()   /* (the threads are the loop's) */
             : id_kind(p, e->key) == ID_TURN ? yc_turn_refs(e->key.id) : e->key.kind == RK_TURNBACK ? yc_turnback_extra(e->key.id, e->key.n) : e->key.kind == RK_TURNMINE ? yc_turnmine_extra(e->key.id, e->key.n)   /* (the threads and the rows are the loop's) */
             : id_kind(p, e->key) == ID_THREAD_FOLDER ? extra_of(e) : e->key.kind == RK_AGENTS ? yc_agents_snapshot() : e->key.kind == RK_IMPORTS ? yc_import_known_sessions()
             : e->key.kind == RK_BACKUP ? yc_backup_old_ids(folder)
             : e->key.kind == RK_BOT_MEMORY ? yc_memory_extra(e->key.id)
             : e->key.kind == RK_BOT_SKILLS ? yc_bot_folder(e->key.id)
             : e->key.kind == RK_PROJECT_ICON ? yc_project_icon_extra(e->key.id)   /* (the project's record is the loop's) */
             : e->key.kind == RK_BOT_HOME ? yc_bot_home_extra(e->key.id)
             : e->key.kind == RK_WORK ? yc_lead_work_extra(e->key.id)
             : e->key.kind == RK_SKILLS ? yc_skills_dirs(folder)   /* (the agent catalog is the loop's) */
             : e->key.kind == RK_MCP ? yc_mcp_extra(folder)        /* (the library is the loop's) */
             : e->key.kind == RK_SSHCONF ? yc_srv_aliases()
             : e->key.kind == RK_USAGE || e->key.kind == RK_USAGE_HEAT ? yc_usage_extra()
             : e->key.kind == RK_BGOUT ? yc_bg_output_path(e->key.id, e->key.path) : NULL;   /* a backup: its folder's threads, for their old ones */
    j->s.to = e->clients;   /* a streamed kind: its batches to the subscribers of now */
    j->s.ver = e->ver + 1;
    e->done = false;
    e->busy = true;
    e->last_run = now;
    computed++;
    e->computes++;
    char *key = task_key(e->key);
    char *serial = e->key.kind == RK_BACKUP ? yc_backup_serial(folder, e->key.path) : NULL;   /* after a save of it asked before */
    /* V4: computed again for a change nearby (quiet), with its old copy on screen: not as urgent as a view with nothing */
    int prio = e->quiet && e->prio == YC_PRIO_VISIBLE ? YC_PRIO_PREFETCH : e->prio;
    yb_sched(&(yb_task_opts){ .lane = p->lane, .prio = prio, .key = key, .serial = serial }, job_work, job_done, j);
    free(serial);
    free(key);
}

/* ---- watches ---- */

/* the folder a key's watch is on: its own (a folder's listing), the one it is in (a file), or the root */
static char *watch_dir(const entry *e, const provider *p) {
    const char *path = e->key.path ? e->key.path : "";
    if (p->watch == WATCH_ROOT) return yb_strdup("");
    if (p->watch == WATCH_DIR) return yb_strdup(path);
    const char *slash = strrchr(path, '/');
    return slash ? yb_strndup(path, (size_t)(slash - path)) : yb_strdup("");
}

static void slow_fired(uv_timer_t *t);

static void watch(entry *e, bool on) {
    const provider *p = provider_of(e->key.kind);
    if (!p || p->watch == WATCH_NONE || e->watching == on) return;
    if (p->watch == WATCH_SKILLS) { e->watching = on; yc_skills_watch(on); return; }   /* (the home's folders: a root or not) */
    if (!e->root) return;
    e->watching = on;
    char *dir = watch_dir(e, p);
    if (on) yc_watch_ref(e->root, dir); else yc_watch_unref(e->root, dir);
    if ((p->watch == WATCH_PARENT_GIT || p->watch == WATCH_ROOT) && !yc_watch_recursive()) {   /* HEAD and the index: .git's own watch */
        if (on) yc_watch_ref(e->root, ".git"); else yc_watch_unref(e->root, ".git");
    }
    if (on && p->watch == WATCH_ROOT && !yc_watch_recursive()) {   /* changes deeper than the folders watched: looked for now and then */
        timers_init();
        if (!uv_is_active((uv_handle_t *)&slow)) uv_timer_start(&slow, slow_fired, SLOW_RECHECK_MS, SLOW_RECHECK_MS);
    }
    free(dir);
}

static void slow_fired(uv_timer_t *t) {
    (void)t;
    for (entry *e = entries; e; e = e->next) {
        const provider *p = provider_of(e->key.kind);
        if (p && p->watch == WATCH_ROOT && e->clients) { if (!e->busy) e->quiet = true; compute(e); }
    }
}

/* ---- subscriptions ---- */

void yc_res_sub(int client, yc_rkey key, int prio, uint64_t have, bool fresh) {
    if (client < 1 || client > YC_CLIENTS || !provider_of(key.kind)) return;
    entry *e = find_or_add(key);
    uint32_t bit = 1u << (client - 1);
    bool was = (e->clients & bit) != 0;
    e->clients |= bit;
    e->prio = prio;
    e->last_used = yb_now();
    if (e->busy) { char *k = task_key(key); yb_sched_raise(k, prio); free(k); }   /* its computation waiting: at the new priority */
    if (was && !fresh) return;   /* a new priority only */
    if (!e->ver && key.kind != RK_ITEMS) e->ver = have ? have : first_ver;   /* new here (or forgotten): versions go on above the client's copy */
    if (client <= YC_CLIENTS) e->has[client - 1] = have;
    e->owed |= bit;
    if (!e->asked_at) e->asked_at = yb_now();
    const provider *p = provider_of(key.kind);
    if (p->stream && !fresh && e->done && have && have == e->ver && !e->busy) { e->owed &= ~bit; answered(e, "same"); send_res(bit, key, RES_SAME, have, NULL, 0); return; }
    e->quiet = false;   /* the subscriber waits for an answer */
    e->due = 0;
    bool lingered = e->linger_until > 0;   /* let go of, but watched since: a change would have marked it dirty */
    e->linger_until = 0;
    watch(e, true);
    if (key.kind == RK_ITEMS) { e->asked_at = 0; yc_items_sub(key.id, have, client); return; }   /* (state.c answers it: the UI times it) */
    /* V6: a kept result. It stands, without computing, when nothing can have changed it unseen: watched all along (still
     * subscribed by another, or lingering), not dirty, not failed, a kind that has a watch (a branch list, a log: changed
     * by git outside ycode unseen), and on Linux only the kinds whose own folder is watched (no recursive watch there) */
    if (e->kept && e->ver && !fresh) {
        bool watched = was || lingered || (e->clients & ~bit);
        bool trusted = watched && !e->dirty && !e->failed && !e->busy && p->watch != WATCH_NONE && p->watch != WATCH_SKILLS &&
                       (yc_watch_recursive() || p->watch == WATCH_DIR || p->watch == WATCH_PARENT);
        if (have != e->ver) {   /* the client has none of it (or an older one): what is kept, at once */
            char *copy = malloc(e->kept_n ? e->kept_n : 1);
            if (!copy) abort();
            if (e->kept_n) memcpy(copy, e->kept, e->kept_n);
            send_res_seq(bit, key, RES_SNAP, e->ver, copy, e->kept_n, trusted ? 0 : 2);   /* seq 2: old, computed again now */
            e->has[client - 1] = e->ver;
            kept_answers++;
        }
        if (trusted) { e->owed &= ~bit; answered(e, have == e->ver ? "same (kept)" : "kept"); if (have == e->ver) send_res(bit, key, RES_SAME, e->ver, NULL, 0); return; }
        answered(e, "kept, old");
    }
    /* unwatched meanwhile, or not to be trusted: computed again whatever the client has (RES_SAME if it did not change) */
    compute(e);
}

/* V6: keys let go of past their YC_RES_LINGER: not watched any more, so what they keep may go stale unseen */
static uv_timer_t linger_timer;
static bool linger_on;

static void linger_fired(uv_timer_t *t) {
    (void)t;
    double now = yb_now();
    bool more = false;
    for (entry *e = entries; e; e = e->next) {
        if (!e->linger_until) continue;
        if (e->clients) { e->linger_until = 0; continue; }
        if (now < e->linger_until) { more = true; continue; }
        e->linger_until = 0;
        watch(e, false);
        e->dirty = true;
    }
    if (!more) uv_timer_stop(&linger_timer);
}

static void linger(entry *e) {
    e->linger_until = yb_now() + YC_RES_LINGER;
    if (!linger_on) { uv_timer_init(&CORE.loop, &linger_timer); uv_unref((uv_handle_t *)&linger_timer); linger_on = true; }
    if (!uv_is_active((uv_handle_t *)&linger_timer)) uv_timer_start(&linger_timer, linger_fired, 5000, 5000);
}

void yc_res_unsub(int client, yc_rkey key) {
    entry *e = find(key);
    if (!e || client < 1 || client > YC_CLIENTS) return;
    e->clients &= ~(1u << (client - 1));
    e->owed &= ~(1u << (client - 1));
    e->has[client - 1] = 0;
    e->last_used = yb_now();
    if (key.kind == RK_ITEMS) yc_items_unsub(key.id, client);
    /* V6: nobody subscribes: watched a while yet (a change marks it dirty), its kept result standing till then; past it
     * unwatched and dirty, computed again when used again. A key that keeps nothing is let go of at once, as before */
    if (!e->clients) {
        e->due = 0;
        e->asked_at = 0;
        if (e->kept && keepable(provider_of(key.kind)) && !e->dirty && !e->failed) linger(e);
        else { watch(e, false); e->dirty = true; }
    }
    if (!e->clients && e->busy) {   /* nobody wants it: a computation still waiting goes */
        char *k = task_key(key);
        yb_sched_cancel_key(k);
        free(k);
    }
}

/* a client gone (its connection closed): its subscriptions go, as if it had let go of each */
void yc_res_client_gone(int client) {
    uint32_t bit = client >= 1 && client <= YC_CLIENTS ? 1u << (client - 1) : 0;
    if (!bit) return;
    for (entry *e = entries; e; e = e->next) {
        if (!(e->clients & bit)) continue;
        yc_rkey key = e->key;   /* unsub may cancel its task; the entry stays */
        yc_res_unsub(client, key);
    }
}

void yc_res_invalidate(yc_rkey key) {
    entry *e = find(key);
    if (!e) return;
    if (e->clients) compute(e);
    else e->dirty = true;
}

void yc_res_invalidate_root(int kind, int64_t root) {
    for (entry *e = entries; e; e = e->next)
        if ((kind == RK_NONE || e->key.kind == kind) && e->root == root && e->key.kind != RK_AGENTS && e->key.kind != RK_ITEMS) {
            if (e->clients) compute(e);
            else e->dirty = true;
        }
}

/* a root's folder is there now (a new worktree made, one made again): it was asked for while it was not, so its listings
 * failed and its watches could not start. The watches tried again, and every key on its folder computed again */
void yc_res_folder_appeared(int64_t root) {
    if (!root) return;
    yc_watch_retry(root);
    for (entry *e = entries; e; e = e->next) {
        const provider *p = provider_of(e->key.kind);
        if (!p || e->root != root) continue;
        int id = id_kind(p, e->key);
        if (id != ID_ROOT && id != ID_THREAD_FOLDER) continue;   /* (a thread's items: e->root is the thread's id) */
        e->fails = 0;   /* (a failure's back-off was the folder not there) */
        if (e->clients) compute(e);
        else e->dirty = true;
    }
}

void yc_res_invalidate_kind(int kind) {   /* every key of a kind (whatever its root: a worktree's too) */
    for (entry *e = entries; e; e = e->next)
        if (e->key.kind == kind) {
            if (e->clients) compute(e);
            else e->dirty = true;
        }
}

int yc_res_watched(int kind, void (*fn)(const char *path, void *u), void *u) {
    double now = yb_now();
    int n = 0;
    for (entry *e = entries; e; e = e->next)
        if (e->key.kind == kind && (e->clients || e->linger_until > now)) { fn(e->key.path ? e->key.path : "", u); n++; }
    return n;
}

void yc_res_env_ready(void) {
    for (entry *e = entries; e; e = e->next) if (e->dirty && e->clients) compute(e);
}

void yc_res_env_changed(void) {   /* V11: the kinds that run programs, computed again (what they kept stands no more) */
    for (entry *e = entries; e; e = e->next) {
        const provider *p = provider_of(e->key.kind);
        if (!p || !p->needs_env) continue;
        if (e->clients) compute(e);
        else e->dirty = true;
    }
}

/* does a change of path touch the key? a listing: its folder's entries (or the folder itself); a file:
 * itself, or a folder above it (moved, removed); the root's git state: anything */
static bool touches(const entry *e, const provider *p, const char *path) {
    if (p->watch == WATCH_ROOT) return true;
    const char *k = e->key.path ? e->key.path : "";
    size_t kn = strlen(k), pn = strlen(path);
    if (p->watch == WATCH_DIR) {
        const char *slash = strrchr(path, '/');
        size_t parent = slash ? (size_t)(slash - path) : 0;
        if (parent == kn && !strncmp(path, k, kn)) return true;                 /* an entry of it */
        return pn <= kn && !strncmp(k, path, pn) && (pn == kn || k[pn] == '/');   /* it, or a folder above it */
    }
    return pn <= kn && !strncmp(k, path, pn) && (pn == kn || k[pn] == '/');
}

void yc_res_paths_changed(int64_t root, const char *const *paths, int n, bool all) {
    bool git = all, commits = all;
    for (int i = 0; i < n; i++) {
        git |= !strncmp(paths[i], ".git/", 5);
        commits |= !strcmp(paths[i], ".git/HEAD") || !strncmp(paths[i], ".git/refs/heads/", 16);
    }
    if (commits) yc_lead_git_moved(root);   /* plan 30: something of a list may be merged */
    for (entry *e = entries; e; e = e->next) {
        const provider *p = provider_of(e->key.kind);
        if (e->root != root || !p || p->watch == WATCH_NONE) continue;
        bool hit = all || (git && p->watch == WATCH_PARENT_GIT);
        for (int i = 0; i < n && !hit; i++) hit = touches(e, p, paths[i]);
        if (!hit) continue;
        if (!e->clients) { e->dirty = true; continue; }
        if (!e->busy) e->quiet = true;   /* no reply owed: sent only if it changed */
        compute(e);
    }
}

/* RK_STATS (V3): the lanes' and the subscriptions' measures as they are now */
char *yc_res_stats_now(yc_rkey key, size_t *n, char **err) {
    (void)key; (void)err;
    yb_sched_stats st;
    yb_sched_get_stats(&st);
    yb_buf b = { 0 };
    char line[256];
    for (int l = 0; l < YC_LANES; l++) {
        yb_snprintf(line, sizeof line, "lane\t%s\t%d\t%d\t%u\t%.0f\t%.0f\t%.0f\t%.0f\t%.0f\t%.0f\n", yb_sched_lane_name(l), st.running[l], st.queued[l], st.wait[l].count,
                 yb_hist_ms(&st.wait[l], 0.5), yb_hist_ms(&st.wait[l], 0.95), st.wait[l].max * 1000, yb_hist_ms(&st.run[l], 0.5), yb_hist_ms(&st.run[l], 0.95), st.run[l].max * 1000);
        yb_buf_puts(&b, line);
    }
    yb_snprintf(line, sizeof line, "first\t%u\t%.0f\t%.0f\t%.0f\nkeys\t%d\nkept\t%zu\t%lu\t%lu\t%lu\n", first_answer.count, yb_hist_ms(&first_answer, 0.5),
             yb_hist_ms(&first_answer, 0.95), first_answer.max * 1000, nentries, kept_bytes, kept_answers, kept_dropped, computed);
    yb_buf_puts(&b, line);
    unsigned thr, asks, answered, capw;   /* J57, J58: the chain's counts */
    yc_chain_stats(&thr, &asks, &answered, &capw);
    yb_snprintf(line, sizeof line, "chain\t%u\t%u\t%u\t%u\t%d\n", thr, asks, answered, capw, yc_agents_working());
    yb_buf_puts(&b, line);
    yc_syntaxes_stats(&b);   /* Y5 */
    yc_usage_stats us;   /* batch 13: the usage statistics' index */
    yc_usage_get_stats(&us);
    yb_snprintf(line, sizeof line, "usage\t%d\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%.0f\n", us.state, us.files, us.rounds, us.batches,
                us.records, us.duplicates, us.replays, us.skipped_lines, us.rewritten, us.refused, us.failures, us.last_round * 1000);
    yb_buf_puts(&b, line);
    unsigned long qa, qf;
    int qp;
    yc_quota_get_stats(&qa, &qf, &qp);
    yb_snprintf(line, sizeof line, "quota\t%lu\t%lu\t%d\n", qa, qf, qp);
    yb_buf_puts(&b, line);
    yc_textjob_stats ts;   /* the text jobs (translations, commit messages): their lanes, CLI and direct */
    yc_textjob_get_stats(&ts);
    yb_snprintf(line, sizeof line, "textjob\t%lu\t%lu\t%lu\t%lu\t%lu\t%d\t%d\t%d\t%d\n", ts.started, ts.done, ts.failed, ts.cancelled,
                ts.refused, ts.running, ts.running_http, ts.waiting, ts.waiting_peak);
    yb_buf_puts(&b, line);
    yc_seltr_stats ss;   /* translation-select.md SL3: the selections' cache */
    yc_seltr_get_stats(&ss);
    yb_snprintf(line, sizeof line, "seltr\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%d\t%zu\n", ss.started, ss.done, ss.failed, ss.cancelled,
                ss.reused, ss.refused, ss.evicted, ss.entries, ss.bytes);
    yb_buf_puts(&b, line);
    yc_owncall_stats os = yc_owncall_counts();   /* plan 25 OT3: ycode's own tools' calls and their rows */
    yb_snprintf(line, sizeof line, "owncall\t%lu\t%lu\t%lu\t%lu\t%d\n", os.calls, os.placed, os.late, os.dropped, os.waiting);
    yb_buf_puts(&b, line);
    yc_errand_stats es;   /* plan 26 ER8: agents sent to find something out: each limit's count */
    yc_errand_get_stats(&es);
    yb_snprintf(line, sizeof line, "errand\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%d\t%d\t%d\t%d\n", es.sent, es.done, es.failed, es.late, es.stopped, es.refused,
                es.cut, es.batches, es.later, es.running, es.running_peak, es.waiting, es.batches_open);
    yb_buf_puts(&b, line);
    yc_intro_stats is;   /* plan 26 step 2: the projects' intros */
    yc_intro_get_stats(&is);
    yb_snprintf(line, sizeof line, "intro\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%d\t%d\n", is.asked, is.written, is.failed, is.stopped, is.refused, is.looks,
                is.stale, is.dropped, is.retried, is.readmes, is.kept, is.waiting);
    yb_buf_puts(&b, line);
    yc_group_stats gs;   /* plan 26 step 3: the project groups */
    yc_group_get_stats(&gs);
    yb_snprintf(line, sizeof line, "group\t%lu\t%lu\t%lu\t%lu\t%d\t%d\n", gs.made, gs.failed, gs.refused, gs.told, gs.groups, gs.members);
    yb_buf_puts(&b, line);
    yb_snprintf(line, sizeof line, "knows\t%lu\t%lu\t%lu\n", yc_knows_count.told, yc_knows_count.whole, yc_knows_count.lost);   /* knows.h: messages that began with what is otherwise now; kinds
                                                                                                                              * told whole, as it was not known; sessions of which it was not */
    yb_buf_puts(&b, line);
    yc_leads_stats ls;   /* plan 30: the lists looked at (for the time's sake, and those where something had been missed), items started, back, held up, merged, their
                          * conversation lost; writes that failed, records given up; those the main conversation was told of once more, that then went to the person; lists and
                          * items in memory */
    yc_leads_get_stats(&ls);
    yb_snprintf(line, sizeof line, "lead\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%d\t%d\n", ls.passes, ls.looks, ls.acted, ls.opened, ls.back, ls.stuck,
                ls.merged, ls.lost, ls.unwritten, ls.notes_lost, ls.nudged, ls.silent, ls.lists, ls.works);
    yb_buf_puts(&b, line);
    yc_turns_stats tu;   /* plan 26 step 3b: a turn's looks at other folders, those too late, folders past the limits, files put back, left, undone */
    yc_turns_get_stats(&tu);
    yb_snprintf(line, sizeof line, "turns\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%.0f\n", tu.looks, tu.missed, tu.left_out, tu.back, tu.left, tu.undone, tu.longest * 1000);
    yb_buf_puts(&b, line);
#ifdef YC_HAVE_TOOLS
    yc_tools_stats to;   /* a remote client's files and ports (remote/tools.c): the helper's starts, its pid; channels opened, refused, closed; pauses; bytes; the most that waited */
    yc_tools_get_stats(&to);
    yb_snprintf(line, sizeof line, "tools\t%lu\t%d\t%lu\t%lu\t%lu\t%lu\t%llu\t%llu\t%zu\n", to.starts, to.running, to.opened, to.refused, to.closed, to.paused,
                (unsigned long long)to.in, (unsigned long long)to.out, to.queue_peak);
    yb_buf_puts(&b, line);
#endif
    yc_wtfound_stats fs;   /* plan 25 AW4: the looks for worktrees agents made; trees refused for want of room */
    yc_wtfound_get_stats(&fs);
    yb_snprintf(line, sizeof line, "wtfound\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%.1f\n", fs.looks, fs.again, fs.found, fs.unowned, fs.gone, fs.refused + yc_trees_refused(), fs.longest * 1000);
    yb_buf_puts(&b, line);
    yb_net_stats ns;   /* docs/design/os/network.md: the network host */
    yb_net_get_stats(&ns);
    yb_snprintf(line, sizeof line, "net\t%lu\t%d\t%d\t%d\t%lu\t%lu\t%llu\t%lu\t%lu\t%lu\n", ns.started, ns.running, ns.waiting, ns.waiting_peak,
                ns.redirects, ns.pauses, ns.bytes_in, ns.ends[YB_NET_OK], ns.ends[YB_NET_TIMEOUT], ns.ends[YB_NET_CANCELLED]);
    yb_buf_puts(&b, line);
    yb_ws_stats ws;
    yb_ws_get_stats(&ws);
    yb_snprintf(line, sizeof line, "ws\t%lu\t%d\t%lu\t%lu\t%lu\t%lu\t%llu\t%llu\t%lu\n", ws.opened, ws.open, ws.ended_ok, ws.ended_bad, ws.msgs_in,
                ws.msgs_out, ws.bytes_in, ws.bytes_out, ws.sends_refused);
    yb_buf_puts(&b, line);
    int kk, kn;
    long long kid;
    int at = 0;
    if (key.path && sscanf(key.path, "%d\t%lld\t%d\t%n", &kk, &kid, &kn, &at) == 3 && at > 0) {   /* one key's own count: "kind \t id \t n \t path" */
        const char *kp = key.path + at;
        const entry *ke = find((yc_rkey){ kk, (int64_t)kid, kn, *kp ? kp : NULL });
        yb_snprintf(line, sizeof line, "key\t%lu\n", ke ? ke->computes : 0);
        yb_buf_puts(&b, line);
    }
    *n = b.len;
    return yb_buf_take(&b);
}
