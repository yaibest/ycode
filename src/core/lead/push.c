/* What follows from how the lists stand, done by the program (leads.h; docs/design/lead/worklist.md WL5-WL8, WL11): an item whose turn
 * it is gets a worktree and a conversation; one whose conversation ended its turn is looked at and given back to the main conversation;
 * what is in the main branch already is found there. What happens only says that a list is to be looked at (yc_lead_due); the look
 * (pass) goes by how things are and not by what happened. So a start in the middle of it, or something that was missed, comes to the same:
 * every list is looked at each minute as well. */
#include "core/lead/leads.h"
#include "core/core_internal.h"
#include "core/agent/errand.h"
#include "core/agent/intro.h"
#include "core/agent/roles.h"
#include "core/agent/tasks.h"
#include "core/git/gitops.h"
#include "core/group/group.h"
#include "core/lanes.h"
#include "core/mcp/treetool.h"
#include "core/term/runconfig.h"
#include "os/fs.h"
#include "os/proc.h"
#include "os/sched.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define GIT_SECS 30             /* git at one item, at most */
#define COMMIT_SECS 90          /* ... where it commits as well: a signature may be asked for */
#define FIND_SECS 60            /* ... at all of a list's */
#define SAID_MOST (64u << 10)   /* bytes of its last words read: the commit message is at their end; of its account YC_WORK_REPORT are kept */
#define GIT_LIST (4u << 20)     /* bytes of a list of git's read; past it what is there of it is taken */
#define GIT_DIFF (1u << 20)     /* bytes of what would be merged read; what is past them is told to be there */
#define NEW_COUNTED 100         /* files git does not know yet whose lines are counted ... */
#define NEW_MOST (1u << 20)     /* ... and of what size at most; the others are named without */

static uv_timer_t soon;
static bool on;                 /* the loop has the timer */
static bool going;              /* conversations can be started (yc_leads_start) */
static unsigned jobs;           /* what is looked at on the pool, numbered: yc_work.job */
static double looked;           /* when all lists were looked at for the time's sake (yb_now) */

static void pass(yc_lead *l);

/* ---- small things ---- */

static bool runs(const yc_thread *t) { return t->status == TH_RUNNING || t->status == TH_STARTING; }

bool yc_lead_still(const yc_thread *t) {
    return !runs(t) && (!t->turn_open || t->interrupted) && !t->wt_wait && !t->cap_wait && !t->prompt_waiting && !t->asking && !t->deferred && (!t->nqueue || t->queue_held);
}

static bool behind(const yc_thread *t, double now) {   /* a task of its that the core keeps (its deadline ends it, and it tells then); a sub-agent of its, or a command in the background, goes on (only so long: an agent may leave a server running) */
    if (yc_tasks_on(t)) return true;
    bool any = t->bg != NULL;
    for (int i = 0; i < t->nsubs; i++) any |= !t->subs[i].ended_ms;
    return any && !(t->ended_at > 0 && now - t->ended_at > YC_LEAD_BG_SECS);
}

/* Its turn is over and nothing it started is to come: neither a message that waits, nor its account's limit, nor what it left running */
static bool rests(const yc_thread *t, double now) { return yc_lead_still(t) && !t->limit_until && !behind(t, now); }

unsigned yc_lead_job(yc_work *w) { return w->job = ++jobs ? jobs : ++jobs; }

static const char *member_name(const yc_lead *l, const yc_work *w) {   /* a project group's list: whose repository it is in; NULL: the list is one project's */
    const yc_project *p = yc_group_is(l->project) ? yc_project_get(w->project) : NULL;
    return p ? p->name : NULL;
}

static void spent(yc_lead *l, yc_work *w, int kind, int whose, const char *text) {   /* its turn ended so: with what it spent since the last time */
    yc_lead_log(l, w, kind, whose, w->tokens > w->counted ? w->tokens - w->counted : 0, text);
    w->counted = w->tokens;
}

/* ---- what one is like after its turn, looked at on the pool ---- */

typedef struct {
    int64_t lead, work, thread;
    unsigned job;
    char *root;                            /* its project's folder: what is in the main branch already is not its own (since) */
    char *tree, *base;                     /* its worktree, and the commit it began from; NULL: the project's own folder, nothing is counted */
    char *begun, *refs, *index, *title;    /* yc_work.begun; its checkpoints' names; for commit.c; the message when it wrote none */
    bool whole, commit;                    /* the worktree was made for the item; its turn ended well: what it changed is committed */
    bool settles;                          /* a merge left there is finished: the main branch was brought into it, and conflicts left to it (land.c), or it did that itself */
    bool may_wait;                         /* the person may have told it to wait: then it says so, and nothing is done yet (yc_work_awaits) */
    bool read;                             /* (from here on: what was found) */
    char *said, *error;
    bool failed;
    int ahead, nfiles;                     /* -1 not known */
    char *files, *tip, *change;
    char *ran;                             /* the commands it ran after it last changed a file (yc_work_ran), found before */
    yc_lead_commits c;
} gathered;

static int new_lines(void *u, const char *path) {   /* a file git does not know yet: its lines, 0 one of bytes or too large */
    const char *tree = u;
    char *full = yb_printf("%s/%s", tree, path);
    size_t n = 0;
    char *text = yb_fs_kind_of(full, false) == YB_FS_FILE ? yb_fs_read(full, NEW_MOST, &n) : NULL;
    int lines = 0;
    if (text && !memchr(text, 0, n)) {
        for (const char *p = text; (p = memchr(p, '\n', (size_t)(text + n - p))); p++) lines++;
        lines += n && text[n - 1] != '\n';
    }
    free(text);
    free(full);
    return lines;
}

typedef struct { const char *tree; int left; } counting;
static int new_file(void *u, const char *path) { counting *c = u; return c->left-- > 0 ? new_lines((void *)c->tree, path) : 0; }

/* What it changed is counted from here: the commit it began from; the main branch brought into it since, or gone on with after it was merged: from there. malloc'd, NULL: as before */
static char *since(const char *tree, const char *root, const char *base, const char *tip) {
    char *head = root ? yc_git_head_oid(root, NULL) : NULL, *mb[] = { "git", "merge-base", head, (char *)tip, NULL }, *at = NULL;
    if (head && yb_run(tree, mb, NULL, &at, 100) == 0 && at) at[strcspn(at, "\n")] = 0;
    char *in[] = { "git", "merge-base", "--is-ancestor", (char *)base, at, NULL };
    if (at && (!*at || !strcmp(at, tip) || !strcmp(at, base) || yb_run(tree, in, NULL, NULL, 0) != 0)) { free(at); at = NULL; }
    free(head);
    return at;
}

static void gather_work(void *u) {
    gathered *j = u;
    j->c.dirty = j->ahead = j->nfiles = -1;
    char *said = NULL, *account = NULL;
    j->read = yc_store_last_words(j->thread, SAID_MOST, &said, &j->error, &j->failed);
    char *message = yc_work_message(said, &account);
    j->said = account ? yc_lead_clean(account, strlen(account), YC_WORK_REPORT) : NULL;
    free(account);
    free(said);
    if (!j->tree || !j->read) { free(message); return; }
    char *first = yc_lead_first_look(j->tree, j->refs);
    j->c.tree = j->tree;
    j->c.start = j->begun;
    j->c.first = first;
    j->c.whole = j->whole;
    j->c.index = j->index;
    j->c.settles = j->settles;
    j->c.message = !j->commit || j->failed || (j->may_wait && yc_work_awaits(j->said)) ? NULL : message ? message : j->title;
    yc_lead_commit(&j->c);
    free(first);
    free(message);
    j->tip = yc_git_head_oid(j->tree, NULL);   /* (after that, and the commits counted up to it: one made meanwhile is either not seen at all, or whole) */
    if (!j->base || !j->tip) return;
    char *from = since(j->tree, j->root, j->base, j->tip);
    if (from) { free(j->base); j->base = from; }
    char *range = yb_printf("%s..%s", j->base, j->tip), *rl[] = { "git", "rev-list", "--count", range, NULL }, *count = NULL;
    if (yb_run(j->tree, rl, NULL, &count, 64) == 0 && count) j->ahead = atoi(count);
    free(count);
    free(range);
    /* what would be merged; as long as nothing would be, what there is of its own */
    const bool some = j->ahead > 0;
    char *df[] = { "git", "diff", "--numstat", "-z", "--no-renames", j->base, some ? j->tip : "--", some ? "--" : NULL, NULL }, *ls[] = { "git", "ls-files", "--others", "--exclude-standard", "-z", NULL };
    char *stat = NULL, *others = NULL;
    size_t nstat = 0, nothers = 0;
    bool cut = false;
    if (yb_run_bytes_head(j->tree, df, &stat, &nstat, GIT_LIST, &cut) == 0 && (some || yb_run_bytes_head(j->tree, ls, &others, &nothers, GIT_LIST, &cut) == 0)) {
        counting c = { j->tree, NEW_COUNTED };
        if (!some && j->c.since) { yc_work_own(stat, &nstat, 2, j->c.since, j->c.nsince); yc_work_own(others, &nothers, 0, j->c.since, j->c.nsince); }
        j->files = yc_work_files(stat, nstat, others, nothers, new_file, &c, &j->nfiles);
    }
    free(stat);
    free(others);
    if (j->ahead <= 0) return;
    char *dd[] = { "git", "diff", "--no-color", "--no-ext-diff", "--no-textconv", "--no-renames", "--submodule=short", "-U3", "--src-prefix=a/", "--dst-prefix=b/", j->base, j->tip, "--", NULL }, *diff = NULL;
    size_t ndiff = 0;
    cut = false;
    if (yb_run_bytes_head(j->tree, dd, &diff, &ndiff, GIT_DIFF, &cut) == 0) j->change = yc_work_change(diff, ndiff, cut, j->base, j->tip);
    free(diff);
}

/* the main conversation is told of one that is back or held up (t: who did it, NULL it is gone; j: what was found, NULL nothing was looked at) */
static void report(yc_lead *l, const yc_work *w, yc_thread *t, const gathered *j) {
    yc_thread *k = l->thread ? yc_thread_get(l->thread) : NULL;
    if (!k) return;
    char *facts = t ? yc_thread_facts(t) : NULL, *why = w->state == YC_WORK_STUCK ? yc_treetool_said(w->report) : NULL;
    const yc_back b = { .project = member_name(l, w), .facts = facts, .why = why, .said = t ? t->said : NULL, .dirty = j ? j->c.dirty : -1, .ahead = j ? j->ahead : -1, .files = j && j->nfiles > 0 ? j->nfiles : 0, .change = j ? j->change : NULL, .ran = j ? j->ran : NULL,
                        .left = j ? j->c.left : NULL, .cannot = j ? j->c.why : NULL, .nleft = j ? j->c.nleft : 0, .before = j ? j->c.before : 0, .hooks = j && j->c.took && j->c.hooks, .moved = w->state == YC_WORK_BACK && (w->flags & YC_WORKF_LAND) };
    size_t at = 0, len = 0;
    char *text = yc_work_back(w, &b, &at, &len);
    yc_queue_report(k, text, &(yc_card){ .kind = YC_CARD_REPORT, .from = t, .end = w->state == YC_WORK_STUCK ? YC_END_ERROR : YC_END_DONE, .files = j ? j->nfiles : -1, .work = w->id, .name = w->title, .body_at = at, .body_len = len });
    if (t) { free(t->said); t->said = NULL; }   /* (passed on) */
    free(text);
    free(why);
    free(facts);
}

/* it does not go on by itself: why; told, unless the main conversation did it */
static void held_up(yc_lead *l, yc_work *w, yc_thread *t, const char *why, const gathered *j, bool told) {
    char *text = yc_lead_clean(why, why ? strlen(why) : 0, YC_WORK_REPORT);
    w->stopping = !told;   /* (that is no trouble of its own: workstep.c in_a_row) */
    const bool held = yc_work_on(l, w, YC_WE_FAIL);
    w->stopping = false;
    if (!held) { free(text); return; }
    free(w->report);
    w->report = text ? text : yb_strdup(YC_T("core-work-failed"));
    w->job = 0;
    spent(l, w, YC_WL_STUCK, YC_BY_APP, w->report);
    yc_leads_count.stuck++;
    if (told) report(l, w, t, j);
}

static void found(yc_work *w, gathered *j) {   /* what it is like now, kept */
    if (j->tree) {
        if (j->nfiles >= 0) { free(w->files); w->files = j->files; j->files = NULL; }
        if (j->tip) yb_replace(&w->tip, j->tip);
        if (j->c.began && !w->begun) w->begun = yb_strdup(j->c.began);
    }
    yb_replace(&w->head, NULL);   /* (... has not been looked for in the main branch) */
}

static bool loose(const gathered *j) { return j->tree && j->ahead == 0 && j->c.dirty > 0; }   /* files changed, nothing committed: nothing could be merged */

/* It ended so, and the program could not commit it, or would not unasked (commit.c). When it was left to those who do the items, Codex ended so 2 times of 5, where its
 * sandbox kept git from writing (2026-12-27): passed, merged with "Already up to date", and the person was told that it is in. So the one who did it is told to commit
 * first, once, before anyone is asked to judge it */
static bool urged(yc_lead *l, yc_work *w, yc_thread *t, gathered *j) {
    if (!loose(j) || !yc_work_on(l, w, YC_WE_URGE)) return false;
    free(w->report);
    w->report = j->said;
    j->said = NULL;
    spent(l, w, YC_WL_URGED, YC_BY_APP, NULL);
    char *text = yc_work_urge(w, j->c.left, j->c.why);
    yc_work_say(t, text, YC_CARD_MORE);
    free(text);
    return true;
}

static void settle(yc_lead *l, yc_work *w, yc_thread *t, gathered *j) {
    found(w, j);
    const bool stopped = w->stopping && (t->last_end == YC_END_STOPPED || (w->flags & YC_WORKF_TELL));   /* (asked to stop as it ended by itself: what it did counts, if it knew what it was to do) */
    w->stopping = false;
    if (stopped || (t->ended_at > 0 ? t->last_end == YC_END_ERROR : j->failed)) {
        held_up(l, w, t, stopped ? YC_T("core-work-stopped") : j->error, j, !stopped);
        return;
    }
    const char *awaits = j->may_wait ? yc_work_awaits(j->said) : NULL;
    if (awaits && yc_work_on(l, w, YC_WE_WAIT)) {   /* they had told it to wait, and that still holds: theirs to say when */
        free(w->report);
        w->report = yb_strdup(awaits);
        spent(l, w, YC_WL_HELD, YC_BY_WORKER, w->report);
        return;
    }
    if (urged(l, w, t, j)) return;
    const bool caught = w->flags & YC_WORKF_CATCH;
    if (caught && !yc_work_unready(j->said) && !j->c.why && !loose(j) && j->ahead >= 0 && yc_work_on(l, w, YC_WE_HOLDS)) {   /* it still holds: to be merged, by who does it. Nobody judges it again */
        char *all = yc_work_account(w->report, j->said);
        free(w->report);
        w->report = all;
        spent(l, w, YC_WL_HOLDS, YC_BY_WORKER, NULL);
        return;
    }
    char *account = caught || (w->flags & YC_WORKF_URGED) ? yc_work_account(w->report, j->said) : NULL;
    if (!yc_work_on(l, w, YC_WE_END)) { free(account); return; }
    free(w->report);
    w->report = account ? account : j->said;
    if (!account) j->said = NULL;
    if (w->plain || (j->ahead == 0 && j->c.dirty == 0)) w->flags |= YC_WORKF_EMPTY;   /* nothing of it is to be merged */
    if (loose(j)) w->flags |= YC_WORKF_LOOSE;
    else l->now->find = true;
    w->again = 0;
    spent(l, w, YC_WL_BACK, YC_BY_WORKER, NULL);
    yc_leads_count.back++;
    report(l, w, t, j);
}

/* one that is back with nothing committed: somebody has seen to it since. The main conversation was told that it cannot pass: told anew */
static bool no_more_loose(yc_lead *l, yc_work *w, yc_thread *t, gathered *j) {
    if (w->state != YC_WORK_BACK || !(w->flags & YC_WORKF_LOOSE) || j->ahead < 0 || j->c.dirty < 0 || loose(j)) return false;
    found(w, j);
    l->now->find = true;
    w->flags &= ~(unsigned)(YC_WORKF_LOOSE | YC_WORKF_NUDGED | YC_WORKF_SILENT);   /* (it is asked about another thing now) */
    w->left = 0;
    if (!j->ahead) w->flags |= YC_WORKF_EMPTY;
    w->changed = true;
    report(l, w, t, j);
    return true;
}

static void gather_after(void *u, bool ran) {   /* (not run: the app ends, or it was in the way: the next look does it again) */
    gathered *j = u;
    yc_lead *l = yc_lead_by_id(j->lead);
    yc_work *w = l ? yc_lead_work(l, j->work) : NULL;
    if (w && w->job == j->job) {
        w->job = 0;
        yc_thread *t = yc_thread_get(j->thread);
        if (ran && j->read && t && w->thread == t->id && w->state == YC_WORK_DOING && !w->making && !(w->flags & (YC_WORKF_TAKEN | YC_WORKF_HALT)) && rests(t, yb_now())) {
            settle(l, w, t, j);   /* (the main conversation has it in its queue before the item is written: killed between them, it is told twice, not never) */
            yc_lead_save(l);
            yc_lead_due(l);       /* there is room for the next one */
        } else if (ran && no_more_loose(l, w, t, j)) {
            yc_lead_save(l);
            yc_lead_due(l);
        }
    }
    free(j->tree); free(j->base); free(j->said); free(j->error); free(j->files); free(j->tip); free(j->change); free(j->ran); free(j->root); free(j->begun); free(j->refs); free(j->index); free(j->title);
    yc_lead_commits_free(&j->c);
    free(j);
}

static void gather(yc_lead *l, yc_work *w, yc_thread *t) {
    gathered *j = yb_calloc(1, sizeof *j);
    j->lead = l->id;
    j->work = w->id;
    j->thread = t->id;
    j->job = yc_lead_job(w);
    if (!w->plain && w->tree) {
        j->tree = yb_strdup(w->tree);
        j->base = yb_strdup(w->base);
        j->begun = yb_strdup(w->begun);
        j->refs = yc_checkpoint_prefix(t);
        j->index = yb_printf("%s/lead-%lld.idx", CORE.data_dir, (long long)w->id);
        j->title = yb_strdup(w->title);
        const yc_project *p = yc_project_get(w->project);
        j->root = p ? yb_strdup(p->path) : NULL;
        j->whole = w->source != YC_WORK_HANDED || w->was;
        j->settles = j->whole || (w->flags & YC_WORKF_LAND);
        j->commit = w->state == YC_WORK_DOING && !w->stopping && (t->ended_at <= 0 || t->last_end == YC_END_DONE);
    }
    if (t->loaded) j->ran = yc_work_ran(t->items, t->nitems);
    j->may_wait = w->source == YC_WORK_HANDED && !(w->flags & YC_WORKF_GOAHEAD);
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_GIT, .prio = YC_PRIO_BACKGROUND, .seconds = j->commit ? COMMIT_SECS : GIT_SECS }, gather_work, gather_after, j);
}

/* ---- one is started ---- */

typedef struct {
    int64_t lead, work, project;
    unsigned job;
    char *root, *tree;                     /* its project's folder; the worktree it was done in before, NULL none */
    bool plain, there;                     /* (found) no git repository; that worktree is there still */
    char *command;                         /* its setup, not agreed to */
    char *on;                              /* the branch its folder is at, NULL none */
} opening;

static void open_work(void *u) {
    opening *j = u;
    j->plain = !yc_git_ref_exists(j->root, "HEAD");
    j->there = !j->plain && j->tree && yb_fs_exists(j->tree) && yc_git_ref_exists(j->tree, "HEAD");
    if (j->plain || j->there) return;
    j->on = yc_git_branch(j->root);
    j->command = yc_run_setup(j->root);
    if (j->command && yc_store_consented(j->project, YC_CONSENT_SETUP, j->command)) { free(j->command); j->command = NULL; }
}

yyjson_val *yc_lead_option(yyjson_val *options, const char *part) {
    size_t i, n;
    yyjson_val *o;
    if (yyjson_is_arr(options)) yyjson_arr_foreach(options, i, n, o) {
        const char *id = yyjson_get_str(yyjson_obj_get(o, "id")), *category = yyjson_get_str(yyjson_obj_get(o, "category"));
        if (id && ((category && !strcmp(category, part)) || !strcmp(id, part))) return o;
    }
    return NULL;
}

/* Who does it: as the item says, else the list, else as the person starts their own conversations. *agent, and the choices its session begins
 * with, under the agent's own names for them (its options, by what each is for): the item's, the list's where that is the same agent, the
 * agent's as they stand. False: that agent or role is not there (any more) */
static bool who_does(const yc_lead *l, const yc_work *w, char **agent, char **choices) {
    static const char *const parts[] = { "model", "thought_level", "mode" };
    yyjson_doc *own = w->who ? yyjson_read(w->who, strlen(w->who), 0) : NULL, *lists = l->who ? yyjson_read(l->who, strlen(l->who), 0) : NULL;
    yyjson_val *mine = yyjson_doc_get_root(own), *theirs = yyjson_doc_get_root(lists), *from = yyjson_get_str(yyjson_obj_get(mine, "agent")) || yyjson_get_str(yyjson_obj_get(mine, "role")) ? mine : theirs;
    const char *role = yyjson_get_str(yyjson_obj_get(from, "role"));
    bool ok = true;
    *agent = *choices = NULL;
    if (role) {
        ok = yc_role_exists(role) && !yc_role_is_bot(role) && (!yc_role_agent(role) || yc_agent_find(yc_role_agent(role)));
        if (ok) *choices = yc_json_with(NULL, "role", role);
        if (ok && !yc_role_agent(role)) *agent = yc_prefs_agent();
    } else {
        const char *named = yyjson_get_str(yyjson_obj_get(from, "agent"));
        *agent = named ? yb_strdup(named) : yc_prefs_agent();
        ok = !named || yc_agent_find(named);
        const char *lists_agent = yyjson_get_str(yyjson_obj_get(theirs, "agent"));
        const bool same = !yyjson_get_str(yyjson_obj_get(theirs, "role")) && (!lists_agent || (*agent && !strcmp(lists_agent, *agent)));   /* (a model is one agent's) */
        const char *want[3];
        for (int i = 0; i < 3; i++) {
            want[i] = yyjson_get_str(yyjson_obj_get(mine, parts[i]));
            if (!want[i] && same) want[i] = yyjson_get_str(yyjson_obj_get(theirs, parts[i]));
        }
        char *options = ok && *agent ? yc_catalog_options(*agent, want[0], NULL, 0) : NULL;
        yyjson_doc *od = options ? yyjson_read(options, strlen(options), 0) : NULL;
        for (int i = 0; ok && i < 3; i++) {
            yyjson_val *o = yc_lead_option(yyjson_doc_get_root(od), parts[i]);
            const char *id = yyjson_get_str(yyjson_obj_get(o, "id")), *now = yyjson_get_str(yyjson_obj_get(o, "currentValue")), *value = want[i] ? want[i] : now;
            if (!value || (!id && od)) continue;   /* (its agent has none of the kind) */
            char *more = yc_json_with(*choices, id ? id : parts[i], value);
            free(*choices);
            *choices = more;
        }
        yyjson_doc_free(od);
        free(options);
    }
    yyjson_doc_free(own);
    yyjson_doc_free(lists);
    if (!ok) { free(*agent); free(*choices); *agent = *choices = NULL; }
    return ok;
}

static void opened(yc_lead *l, yc_work *w, const yc_thread *t) {   /* its conversation has a folder to work in */
    if (t->wt_id) {   /* one made for it. (In the worktree of the one before: that one's stay) */
        yb_replace(&w->branch, t->branch);
        yb_replace(&w->tree, t->worktree);
        yb_replace(&w->base, t->wt_base);
        yb_replace(&w->begun, NULL);
    }
    w->plain = !t->worktree;
    if (!w->started) w->started = (int64_t)time(NULL);
    if (!yc_work_on(l, w, YC_WE_OPENED)) return;
    yc_lead_log(l, w, YC_WL_STARTED, YC_BY_APP, t->id, NULL);
    yc_leads_count.opened++;
}

void yc_lead_order(yc_lead *l, yc_work *w, yc_thread *t) {
    if ((w->flags & YC_WORKF_TELL) && w->was) yc_lead_take_over(l, w, t);
    else yc_lead_order_with(l, w, t, NULL, NULL, 0);
}

void yc_lead_order_with(yc_lead *l, yc_work *w, yc_thread *t, const char *told, const char *left, int nleft) {
    const bool tell = w->flags & YC_WORKF_TELL, theirs = tell && w->was;   /* a conversation of the person's goes on with it itself; or was did, and this one does now */
    const yc_thread *was = w->was ? yc_thread_get(w->was) : NULL;
    const char *branch = NULL, *base = NULL, *in = theirs && was ? yc_lead_works_in(was, &branch, &base) : w->tree;
    const bool here = t->worktree && w->tree && !t->wt_id && (!was || (in && !strcmp(in, w->tree)));   /* in the worktree of the one before */
    yb_buf before = { 0 };
    for (int i = 0; i < w->non; i++) {
        yc_work *on_it = NULL;
        if (!yc_store_works_over(l->id, w->on[i], &on_it, 1)) continue;
        char *s = yc_work_before(on_it);
        yb_buf_puts(&before, s);
        free(s);
        yc_work_free(on_it);
    }
    char *built_on = before.len ? yb_buf_take(&before) : NULL, *intro = tell && !theirs ? NULL : yc_intro_brief(w->project), *why = w->fails && w->report ? yc_treetool_said(w->report) : NULL;
    const bool told_twice = w->backs && w->backs % (YC_WORK_BACKS + 1) == 0 && w->was;   /* (yc_work_on's RETURN: it is taken over for that, and its report says what was wrong) */
    const yc_order o = { .wrong = told_twice ? w->report : NULL, .project = member_name(l, w), .intro = intro, .before = built_on, .git = !w->plain, .driver = t->driven > 0, .was = was ? was->id : 0, .here = here, .why = told_twice ? NULL : why,
                         .same = tell && !theirs, .theirs = theirs, .gone = theirs && was && in && !here ? branch ? branch : "" : NULL, .told = told, .left = left, .nleft = nleft };
    char *text = yc_work_order(w, &o);
    if (!tell || theirs) yb_replace(&w->steps, NULL);   /* (another conversation than the one whose they are) */
    w->untold = 0;
    w->told = w->nsaid;
    w->again = 0;
    if (intro) yc_intro_use(w->project);
    yc_work_say(t, text, YC_CARD_TASK);
    if (tell) {
        yc_work_on(l, w, YC_WE_TOLD);
        if (!was) w->was = 0;
    }
    free(text); free(built_on); free(intro); free(why);
}

static void opens(yc_lead *l, yc_work *w, opening *j, bool ran) {
    if (!ran || CORE.quitting) { yc_work_on(l, w, YC_WE_REDO); return; }
    if (!yc_project_get(w->project)) { held_up(l, w, NULL, YC_T("core-work-no-project"), NULL, true); return; }
    if (j->command) {
        free(w->command);
        w->command = j->command;
        j->command = NULL;
        yc_work_on(l, w, YC_WE_HELD);
        return;
    }
    bool other = false;   /* no copies of it to work in: one at a time, in the folder itself */
    for (int i = 0; i < l->nworks; i++) {
        yc_work *x = l->works[i];
        if (x->project != w->project) continue;
        x->plain = j->plain;
        other |= x != w && x->state == YC_WORK_DOING && !(x->flags & (YC_WORKF_TAKEN | YC_WORKF_HALT)) && !x->permit;
    }
    if (j->plain && other) { yc_work_on(l, w, YC_WE_REDO); return; }
    char *agent = NULL, *choices = NULL, *in = j->there ? yc_json_with(NULL, "existing", j->tree) : NULL;
    if (!who_does(l, w, &agent, &choices)) held_up(l, w, NULL, YC_T("core-work-no-agent"), NULL, true);
    else {
        yc_thread *t = yc_work_thread(w->project, agent, choices, !j->plain && !j->there, in, w->title, l->thread ? yc_thread_get(l->thread) : NULL, w->id);
        if (!t) held_up(l, w, NULL, YC_T("core-work-no-project"), NULL, true);
        else {
            w->thread = t->id;
            if (j->on) yb_replace(&w->main, j->on);
            yc_lead_save(l);   /* the item knows its conversation before that is told anything */
            yc_emit_summary(t);   /* (and the windows, that its turns' ends are the item's: YC_SUMMARY_LISTED) */
            if (!(w->flags & YC_WORKF_TELL)) yc_lead_order(l, w, t);   /* (one that takes over from another: look_at, once its folder is there) */
        }
    }
    free(agent); free(choices); free(in);
}

static void open_after(void *u, bool ran) {
    opening *j = u;
    yc_lead *l = yc_lead_by_id(j->lead);
    yc_work *w = l ? yc_lead_work(l, j->work) : NULL;
    if (w && w->job == j->job) {
        w->job = 0;
        if (w->state == YC_WORK_DOING && w->making && !w->thread) {
            opens(l, w, j, ran);
            yc_lead_save(l);
            if (ran) yc_lead_due(l);   /* (not run: with the next look, not at once again) */
        }
    }
    free(j->root); free(j->tree); free(j->command); free(j->on);
    free(j);
}

static void open_it(yc_lead *l, yc_work *w) {   /* its turn has come: what its project's folder is like, looked at first */
    const yc_project *p = yc_project_get(w->project);
    if (!p || !p->path) { held_up(l, w, NULL, YC_T("core-work-no-project"), NULL, true); return; }
    opening *j = yb_calloc(1, sizeof *j);
    j->lead = l->id;
    j->work = w->id;
    j->project = w->project;
    j->job = yc_lead_job(w);
    j->root = yb_strdup(p->path);
    j->tree = yb_strdup(w->tree);
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_GIT, .prio = YC_PRIO_VISIBLE, .seconds = GIT_SECS }, open_work, open_after, j);
}

/* ---- what is in the main branch already ---- */

/* An item's last commit is in what its project's folder is at: it was merged, by whoever and however git does it. One squashed into
 * another commit is not found so; the person says it themselves (YC_WORKCMD_MERGED) */
typedef struct { int64_t work; char *root, *tip, *head; bool in; } sought;   /* head: where it was looked for before; then where it was now */
typedef struct { int64_t lead; int n; sought s[]; } finding;

static void find_work(void *u) {
    finding *f = u;
    char *head = NULL;
    for (int i = 0; i < f->n; i++) {
        sought *s = &f->s[i];
        if (!i || strcmp(s->root, f->s[i - 1].root)) { free(head); head = yc_git_head_oid(s->root, NULL); }
        if (!head || (s->head && !strcmp(s->head, head))) continue;   /* (nothing new there) */
        char *in[] = { "git", "merge-base", "--is-ancestor", s->tip, head, NULL };
        const int rc = yb_run(s->root, in, NULL, NULL, 0);
        s->in = rc == 0;
        if (rc >= 0) yb_replace(&s->head, head);
    }
    free(head);
}

void yc_lead_then(yc_lead *l, yc_work *w) {
    if (!w->then) return;
    yc_thread *k = l->thread ? yc_thread_get(l->thread) : NULL;
    for (int i = 0; k && i < l->nworks; i++) {   /* (several merged by one call: once the last of them is in) */
        const yc_work *x = l->works[i];
        if (x != w && !yc_work_over(x->state) && (x->flags & YC_WORKF_LAND) && x->then && !strcmp(x->then, w->then)) k = NULL;
    }
    if (k) {
        const yc_project *p = yc_project_get(w->project);
        char *text = yc_lead_in_main(w, p ? p->path : NULL);
        yc_queue_report(k, text, &(yc_card){ .kind = YC_CARD_MERGED, .end = YC_END_DONE, .files = -1, .name = w->title });   /* (not its account: a turn of its own, in sight; woke.c) */
        free(text);
    }
    yb_replace(&w->then, NULL);
    w->changed = true;
}

static void find_after(void *u, bool ran) {
    finding *f = u;
    yc_lead *l = yc_lead_by_id(f->lead);
    if (l) l->now->finding = false;
    bool any = false;
    for (int i = 0; i < f->n; i++) {
        sought *s = &f->s[i];
        yc_work *w = l && ran ? yc_lead_work(l, s->work) : NULL;
        if (w && w->tip && !strcmp(w->tip, s->tip)) {   /* (it was not changed meanwhile) */
            if (!s->in) yb_replace(&w->head, s->head);
            else if (yc_work_on(l, w, YC_WE_MERGED)) {
                w->ended = (int64_t)time(NULL);
                yc_lead_log(l, w, YC_WL_MERGED, YC_BY_APP, 0, NULL);
                yc_leads_count.merged++;
                yc_lead_then(l, w);
                any = true;
            }
        }
        free(s->root); free(s->tip); free(s->head);
    }
    free(f);
    if (any) { yc_lead_save(l); yc_lead_due(l); }
}

static void find_merged(yc_lead *l) {
    if (!l->now->find || l->now->finding || CORE.quitting) return;
    l->now->find = false;
    finding *f = yb_calloc(1, sizeof *f + (size_t)l->nworks * sizeof f->s[0]);
    f->lead = l->id;
    for (int i = 0; i < l->nworks; i++) {
        const yc_work *w = l->works[i];
        const yc_project *p = yc_project_get(w->project);
        if ((w->state != YC_WORK_BACK && w->state != YC_WORK_DONE && w->state != YC_WORK_STUCK) || !w->tip || (w->base && !strcmp(w->tip, w->base)) || !p || !p->path) continue;
        sought *s = &f->s[f->n++];
        s->work = w->id;
        s->root = yb_strdup(p->path);
        s->tip = yb_strdup(w->tip);
        s->head = yb_strdup(w->head);
    }
    if (!f->n) { free(f); return; }
    l->now->finding = true;
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_GIT, .prio = YC_PRIO_BACKGROUND, .seconds = FIND_SECS }, find_work, find_after, f);
}

/* ---- a look at a list ---- */

static void lost(yc_lead *l, yc_work *w) {   /* its conversation is deleted */
    const bool doing = w->state == YC_WORK_DOING || w->state == YC_WORK_CHECK;
    if (!yc_work_on(l, w, YC_WE_LOST)) return;
    w->job = 0;
    w->stopping = false;
    yc_leads_count.lost++;
    if (!doing || w->state != YC_WORK_STUCK) return;   /* (judged, merged and dropped without it; or it had not begun) */
    yb_replace(&w->report, YC_T("core-work-lost"));
    spent(l, w, YC_WL_STUCK, YC_BY_PERSON, w->report);
    report(l, w, NULL, NULL);
}

static bool made(yc_lead *l, yc_work *w, yc_thread *t) {   /* its worktree: being made, there (true), or not to be had */
    if (!t || t->wt_state == YC_WT_PREPARING) return false;
    if (t->wt_state != YC_WT_FAILED) { opened(l, w, t); return true; }
    char *why = yb_strdup(t->wt_error);
    const bool cut = why && !strcmp(why, YC_T("core-worktree-interrupted"));   /* the app went in the middle of it */
    w->thread = 0;   /* (first: it is not lost, there was nothing in it) */
    yc_thread_delete(t);
    if (cut) yc_work_on(l, w, YC_WE_REDO);
    else held_up(l, w, NULL, why, NULL, true);
    free(why);
    return false;
}

static void look_at(yc_lead *l, yc_work *w, double now, bool anew) {   /* anew: what is in its repository may have changed */
    yc_thread *t = w->thread ? yc_thread_get(w->thread) : NULL;
    if (w->thread && !t) { lost(l, w); return; }
    if (w->making && !made(l, w, t)) return;
    if (!t) return;
    if (w->state != YC_WORK_DOING) {   /* (a turn of it that nobody told of) */
        if (runs(t) && (w->state == YC_WORK_BACK || w->state == YC_WORK_DONE || w->state == YC_WORK_STUCK)) yc_work_on(l, w, YC_WE_TURN);
        else if (anew && !w->job && w->state == YC_WORK_BACK && (w->flags & YC_WORKF_LOOSE)) gather(l, w, t);
        return;
    }
    w->permit = t->pending > 0;
    w->crowd = t->cap_wait && !runs(t);
    if (w->flags & YC_WORKF_HALT) yc_limit_off(t);   /* it goes on when the person says so, not when that resets */
    w->until = t->limit_until;
    w->net = yc_limit_net(t);
    if ((w->flags & (YC_WORKF_TAKEN | YC_WORKF_HALT)) || w->job || runs(t)) return;
    if (t->wt_state == YC_WT_MISSING || t->wt_state == YC_WT_DELETED) { held_up(l, w, t, YC_T("core-work-no-folder"), NULL, true); return; }
    const bool tell = w->flags & YC_WORKF_TELL;   /* handed over, and the one that does it is not told so yet: that comes next, however its turn before ended */
    if (t->turn_open && !t->cap_wait && !(tell && t->interrupted)) {   /* cut off by the end of the app: it goes on by itself (core.c), when it can */
        if (now - l->now->since > YC_LEAD_CUT_SECS) held_up(l, w, t, YC_T("core-work-cut"), NULL, true);
        return;
    }
    if (tell ? !yc_lead_still(t) || t->limit_until : !rests(t, now)) return;
    if (!t->turn) { yc_lead_order(l, w, t); return; }   /* the app went after it was made and before it was told; or it takes over from another */
    if (t->ended_at > 0 && t->last_end == YC_END_STOPPED && !w->stopping) {   /* the person stopped it: theirs to go on with */
        if (yc_work_on(l, w, YC_WE_HALT)) spent(l, w, YC_WL_STOPPED, YC_BY_PERSON, NULL);
        return;
    }
    if (tell && !w->stopping) yc_lead_order(l, w, t);
    else gather(l, w, t);
}

/* What is the main conversation's to decide, and that has not been at work for long and said nothing of it (a small one did: it used the turn that brought it the
 * account to answer what it had been asked before, and an item lay there for good; 2026-12-27): it is told once more, all of them in one message; nor then: the
 * person's. One that would not read it now is not told, theirs then: its queue is held after a turn that failed, the person stopped it, its account is at its limit,
 * it waits for its folder or for a place among the agents, it has no tools of ycode's */
static void left_to_it(yc_lead *l, double now) {
    yc_thread *k = l->thread ? yc_thread_get(l->thread) : NULL;
    if (!k || CORE.quitting) return;
    const bool busy = runs(k) || k->prompt_waiting || (k->nqueue && !k->queue_held && !k->cap_wait) || behind(k, now) || yc_errands_of(k) || yc_limit_net(k);   /* (cut off: it goes on by itself, and then reads) */
    const bool reads = yc_lead_still(k) && !k->limit_until && !k->queue_held && !(k->ended_at > 0 && k->last_end == YC_END_STOPPED) && yc_lead_keeps(k);
    yc_work *told[YC_WORKS_MAX];
    int n = 0;
    for (int i = 0; i < l->nworks; i++) {
        yc_work *w = l->works[i];
        const yc_wait q = yc_work_waits(l, w);
        if (q.whom != YC_FOR_LEAD || q.why == YC_WAIT_PILE) { w->left = 0; continue; }   /* (one that waits for the pile: those in it are what is to be decided) */
        if (w->left <= 0 || w->left > now) w->left = now;   /* (above: the clock was set back) */
        const double since = k->ended_at > w->left && k->ended_at <= now ? k->ended_at : w->left;
        if (busy || now - since < YC_LEAD_JUDGE_SECS) continue;
        if (reads && yc_work_on(l, w, YC_WE_NUDGE)) {
            w->left = now;
            told[n++] = w;
            yc_lead_log(l, w, YC_WL_NUDGED, YC_BY_APP, 0, NULL);
            yc_leads_count.nudged++;
        } else if (yc_work_on(l, w, YC_WE_SILENT)) {
            yc_lead_log(l, w, YC_WL_SILENT, YC_BY_APP, 0, NULL);
            yc_leads_count.silent++;
        }
    }
    if (!n) return;
    const yc_lead_view v = yc_lead_view_for(k, l);
    size_t at = 0, len = 0;
    char *text = yc_lead_nudge(l, told, n, &v, &at, &len);
    yc_queue_report(k, text, &(yc_card){ .kind = YC_CARD_LEFT, .end = -1, .files = -1, .body_at = at, .body_len = len });
    free(text);
}

/* No place is left for one more item: those at work that agents started, in every project, and the items that are about to be (looked for a folder, or their message waits) */
static bool crowded(void) {
    const int most = yc_agents_most();
    if (most <= 0) return false;
    int n = yc_agents_started();
    for (const yc_lead *l = yc_leads_all(); l; l = l->next)
        for (int i = 0; i < l->nworks; i++) {
            const yc_work *w = l->works[i];
            const yc_thread *t = w->thread ? yc_thread_get(w->thread) : NULL;
            n += w->state == YC_WORK_DOING && (w->making || (t && t->cap_wait)) && !(t && runs(t));
        }
    return n >= most;
}

static void pass(yc_lead *l) {
    const double now = yb_now();
    yc_leads_count.passes++;
    const bool anew = l->now->find;
    l->now->due = false;
    l->crowded = crowded();
    yc_lead_land(l, anew);
    for (int i = 0; i < l->nworks; i++) look_at(l, l->works[i], now, anew);   /* (none is freed before the save) */
    left_to_it(l, now);
    find_merged(l);
    for (yc_work *w; !CORE.quitting && (w = yc_lead_next(l)) && yc_work_on(l, w, YC_WE_OPEN);) {
        yc_lead_save(l);   /* written first: killed now, the next start finds that it was being started */
        open_it(l, w);
        l->crowded = crowded();
    }
    yc_lead_save(l);
}

void yc_leads_places(void) { for (yc_lead *l = yc_leads_all(); l; l = l->next) yc_lead_due(l); }

void yc_leads_run(void) {
    if (CORE.quitting) return;
    for (yc_lead *l = yc_leads_all(); l; l = l->next) if (l->now->due) pass(l);   /* (a look makes and frees no list) */
}

static void fire(uv_timer_t *h) { (void)h; yc_leads_run(); }

void yc_lead_due(yc_lead *l) {
    l->now->due = true;
    if (on && going && !CORE.quitting) uv_timer_start(&soon, fire, 0, 0);
}

void yc_leads_init(uv_loop_t *loop) {
    uv_timer_init(loop, &soon);
    uv_unref((uv_handle_t *)&soon);
    on = true;
}

void yc_leads_close(void) {
    if (on) uv_close((uv_handle_t *)&soon, NULL);
    on = going = false;
}

void yc_leads_start(void) {
    if (going) return;
    going = true;
    looked = yb_now();
    for (yc_lead *l = yc_leads_all(); l; l = l->next) { l->now->find = true; yc_lead_due(l); }
}

void yc_leads_tick(void) {
    const double now = yb_now(), since = now - looked;
    if (!going || CORE.quitting || (since >= 0 && since < YC_LEAD_LOOK_SECS)) return;   /* (below 0: the clock was set back) */
    looked = now;
    for (yc_lead *l = yc_leads_all(); l; l = l->next) {
        const bool due = l->now->due;
        const int64_t day = l->now->day;
        const uint64_t was = l->now->shown;
        const unsigned long silent = yc_leads_count.silent;   /* (that is for the time to do, nothing was missed) */
        l->now->find = true;
        yc_leads_count.looks++;
        pass(l);
        if (!due && l->now->shown != was && l->now->day == day && yc_leads_count.silent == silent) yc_leads_count.acted++;
    }
}

/* ---- what is told of the conversations ---- */

/* the person says more in the conversation of one that is merged: it goes on, as the item it is. (One they had handed over is theirs again since: not that) */
static yc_work *goes_on_again(const yc_thread *t, yc_lead **of, const char *text) {
    for (yc_lead *l = yc_leads_all(); l; l = l->next) {
        yc_work *w = yc_lead_bring_back(l, t->work);
        if (!w) continue;
        if (w->thread != t->id || (w->source == YC_WORK_HANDED && t->driven <= 0) || !yc_work_on(l, w, YC_WE_MORE)) { yc_lead_sweep(l); return NULL; }
        w->again = 0;
        yc_lead_log(l, w, YC_WL_MORE, YC_BY_PERSON, 0, text);
        *of = l;
        return w;
    }
    return NULL;
}

void yc_lead_turn_began(yc_thread *t, bool theirs, const char *text) {
    yc_lead *l = NULL;
    yc_work *w = yc_lead_work_of(t, &l);
    if (!w && theirs && t->work > 0) w = goes_on_again(t, &l, text);
    if (!w || (!theirs && (w->flags & YC_WORKF_HALT))) return;
    w->job = 0;   /* (what was being looked at is another thing now) */
    w->stopping = false;
    if (w->making) {
        if (t->wt_state == YC_WT_PREPARING) return;   /* (its first message waits for the worktree) */
        opened(l, w, t);
    }
    yc_work_on(l, w, YC_WE_TURN);
    if (theirs && text && *text) yc_work_on(l, w, YC_WE_UNLAND);   /* (it is about something else than what was to be merged) */
    if (text && *text) {
        char *s = yb_strndup(text, yb_utf8_cut(text, strlen(text), 400));
        yc_lead_log(l, w, YC_WL_SPOKE, YC_BY_PERSON, 0, s);
        free(s);
    }
    yc_lead_due(l);
}

void yc_lead_planned(yc_thread *t, const char *plan) {
    yc_lead *l = NULL;
    yc_work *w = yc_leads_all() ? yc_lead_work_of(t, &l) : NULL;
    char *steps = w ? yc_work_steps(plan) : NULL;
    if (!steps || (w->steps && !strcmp(steps, w->steps))) { free(steps); return; }   /* (an emptied one: as it was) */
    free(w->steps);
    w->steps = steps;
    w->changed = true;
    yc_lead_due(l);
}

void yc_lead_turn_ended(yc_thread *t) {
    if (!yc_leads_all()) return;
    const int64_t n = yc_spent_tokens(&t->turn_spent);
    yc_lead *l = yc_lead_kept_by(t);
    if (l) {
        yc_lead_log(l, NULL, YC_WL_TURN, yc_from_owner(t->turn_from) ? YC_BY_PERSON : YC_BY_APP, n, NULL);
        l->now->find = true;   /* (it may have merged something) */
        yc_lead_due(l);
        yc_lead_woke_over(t);
    }
    yc_work *w = yc_lead_work_of(t, &l);
    if (w) {
        w->tokens += n;
        w->changed = true;
        yc_lead_due(l);
    }
    for (l = yc_leads_all(); l; l = l->next) {
        bool due = l->crowded;   /* a place among all the agents is free */
        for (int i = 0; i < l->nworks && !due && !t->worktree; i++) due = l->works[i]->land == YC_LAND_BUSY && l->works[i]->project == t->project;   /* ... the project's folder is */
        if (due) yc_lead_due(l);
    }
}

bool yc_lead_stop(yc_thread *t) {
    yc_work *w = yc_lead_work_of(t, NULL);
    if (!w) return false;
    if (w->state == YC_WORK_DOING && !w->making && (runs(t) || t->cap_wait)) w->stopping = true;
    return true;
}

void yc_lead_not_begun(yc_thread *t) {
    yc_lead *l = NULL;
    yc_work *w = yc_lead_work_of(t, &l);
    if (!w || w->state != YC_WORK_DOING || w->making) return;
    if (w->stopping) held_up(l, w, t, YC_T("core-work-stopped"), NULL, false);
    else if (yc_work_on(l, w, YC_WE_HALT)) spent(l, w, YC_WL_STOPPED, YC_BY_PERSON, NULL);
    w->job = 0;
    yc_lead_save(l);
    yc_lead_due(l);
}

void yc_lead_resumed(const yc_thread *t) {
    yc_lead *l = NULL;
    yc_work *w = yc_lead_work_of(t, &l);
    if (!w || !(w->flags & YC_WORKF_HALT) || !yc_work_on(l, w, YC_WE_TURN)) return;
    yc_lead_log(l, w, YC_WL_GO, YC_BY_PERSON, 0, NULL);
    yc_lead_save(l);
    yc_lead_due(l);
}

void yc_lead_changed(const yc_thread *t) {
    yc_lead *l = NULL;
    const yc_work *w = yc_leads_all() ? yc_lead_work_of(t, &l) : NULL;
    if (w && w->state == YC_WORK_DOING && !w->making && (w->permit != (t->pending > 0) || w->until != t->limit_until || w->crowd != (t->cap_wait && !runs(t)))) yc_lead_due(l);
}

void yc_lead_settled(const yc_thread *t) {
    yc_lead *l = NULL;
    if (yc_lead_work_of(t, &l)) yc_lead_due(l);
}

void yc_lead_thread_gone(const yc_thread *t) {
    for (yc_lead *l = yc_leads_all(); l; l = l->next) {
        if (l->thread == t->id) {   /* what it would do is the person's; those that do the items have nobody to ask but them */
            l->thread = 0;
            l->changed = true;
            yc_lead_log(l, NULL, YC_WL_KEEPER, YC_BY_PERSON, 0, NULL);
            for (int i = 0; i < l->nworks; i++) {
                yc_thread *x = l->works[i]->thread ? yc_thread_get(l->works[i]->thread) : NULL;
                if (x && x->driven == t->id) { x->driven = 0; yc_store_set_driven(x->id, 0); yc_emit_thread(x); }
            }
            yc_lead_due(l);
        }
        for (int i = 0; i < l->nworks; i++) {
            yc_work *w = l->works[i];
            if (w->was == t->id && !(w->flags & YC_WORKF_TELL)) { w->was = 0; w->changed = true; }   /* (not told yet: whoever does it is to hear that there was one) */
            if (w->thread == t->id) { lost(l, w); yc_lead_due(l); }
        }
    }
}

/* A folder no window looks at is not watched: then what was merged in it is found after a turn of the main conversation, or within the minute */
void yc_lead_git_moved(int64_t root) {
    const char *folder = yc_leads_all() ? yc_root_path(root) : NULL;
    for (yc_lead *l = folder ? yc_leads_all() : NULL; l; l = l->next)
        for (int i = 0; i < l->nworks; i++) {
            const yc_project *p = l->works[i]->tip && l->works[i]->state != YC_WORK_DOING ? yc_project_get(l->works[i]->project) : NULL;
            if (!p || !p->path || strcmp(p->path, folder)) continue;
            l->now->find = true;
            yc_lead_due(l);
            break;
        }
}

bool yc_lead_carries(const yc_thread *t) { return yc_leads_all() && (yc_lead_goes_on(t) || yc_lead_keeps(t)); }

bool yc_lead_goes_on(const yc_thread *t) {
    const yc_work *w = yc_lead_work_of(t, NULL);
    return w && w->state == YC_WORK_DOING && !w->making && !(w->flags & (YC_WORKF_TAKEN | YC_WORKF_HALT))
           && t->wt_state != YC_WT_FAILED && t->wt_state != YC_WT_PREPARING && t->wt_state != YC_WT_MISSING;
}
