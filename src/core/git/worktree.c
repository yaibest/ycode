/* A thread's own worktree (docs/design/worktree/model-create.md, step 1): registered in the worktrees table first,
 * then made by a GIT task, one repository at a time, while the thread already shows (its first message waiting).
 * A failure, a timeout, a cancel or a crash all end the one way back: the rollback (yc_git_worktree_rollback) on a
 * task of its own, then the thread says why, with "try again" and "run in the project's folder" (CMD_WORKTREE).
 * Never quietly run in the project's folder instead. Location: yb_worktree_parent(project)/t<thread> (by default
 * <project>/.worktrees, kept out of git by .git/info/exclude), branch ycode/t<thread>: never reused (Claude Code keeps
 * sessions by folder). */
#include "core/agent/tasks.h"
#include "core/core_internal.h"
#include "core/res.h"
#include "os/env.h"
#include "core/git/gitops.h"
#include "core/git/wttrees.h"
#include "core/lanes.h"
#include "core/mcp/mcp.h"
#include "core/term/runconfig.h"
#include "core/store.h"
#include "proto/wtname.h"
#include "os/proc.h"
#include "os/copy.h"
#include "text/ignorepat.h"
#include "yyjson.h"
#include <stdio.h>
#include <uv.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#ifdef _WIN32
#include <process.h>   /* _exit */
#else
#include <unistd.h>
#endif

#define WT_ADD_SECONDS 600.0   /* git worktree add, a large repository's checkout: ten minutes */
#define WT_ROLLBACK_SECONDS 60.0
#define WT_STARTUP_MAX 64
#define WT_TRASH_DAYS 30       /* a deleted worktree's snapshot is kept this long, then its ref goes (git's gc takes the objects) */      /* rows left being made by a crash, rolled back at start; more wait for the next start */

/* step 3: what it starts from (opts' "base"), whether the folder's uncommitted changes go with it ("carry"), the
 * folder they and the start come from ("from"; default the project's). JSON in the worktrees row (schema 16) */
enum { BASE_HEAD = 0, BASE_BRANCH, BASE_REMOTE };

#define INCLUDE_FILES 1000              /* .worktreeinclude: files copied at most; past it the rest left (said) */
#define INCLUDE_BYTES (256ull << 20)    /* all of them together */
#define INCLUDE_FILE_MAX (64ull << 20)  /* one file; a larger one left (said) */

typedef struct {
    int64_t thread, wt, project;
    char *repo, *path, *branch, *oid, *ref, *err;
    int base;
    char *base_name, *from, *carry_ref, *carry_index, *note, *copied;
    bool ok, carry;
    char *setup, *setup_out, *project_root;   /* step 6: run.json's worktree.setup (agreed to in the window), its output's end */
    bool setup_wait, setup_failed;
    int slot;
    bool tool;                    /* plan 25 AW1: an agent asked for it: attached to its conversation, whose own folder stays */
    bool by_agent;                /* opts' "by": a conversation an agent or ycode started, its own (yc_new_thread) */
    bool setup_left;              /* these two: run.json's setup is one the person has not agreed to: not run */
    bool setup_done;              /* its task ran (setup_go) */
    int ncopied, nleft;           /* .worktreeinclude: files copied, left */
    bool env_left;                /* ignored .env files not copied */
} wt_job;

static void job_free(wt_job *j) {
    free(j->repo); free(j->path); free(j->branch); free(j->oid); free(j->ref); free(j->err);
    free(j->base_name); free(j->from); free(j->carry_ref); free(j->carry_index); free(j->note); free(j->copied);
    free(j->setup); free(j->setup_out); free(j->project_root);
    free(j);
}

static void read_opts(wt_job *j, const char *opts) {
    yyjson_doc *d = opts ? yyjson_read(opts, strlen(opts), 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d);
    const char *base = yyjson_get_str(yyjson_obj_get(o, "base")), *ref = yyjson_get_str(yyjson_obj_get(o, "ref"));
    const char *from = yyjson_get_str(yyjson_obj_get(o, "from"));
    j->base = base && !strcmp(base, "branch") && ref && *ref ? BASE_BRANCH : base && !strcmp(base, "remote") ? BASE_REMOTE : BASE_HEAD;
    if (j->base == BASE_BRANCH) j->base_name = yb_strdup(ref);
    j->carry = yyjson_get_bool(yyjson_obj_get(o, "carry"));
    if (from && *from) j->from = yb_strdup(from);
    j->by_agent = yyjson_is_str(yyjson_obj_get(o, "by"));
    const char *setup = yyjson_get_str(yyjson_obj_get(o, "setup"));
    yyjson_val *wait = yyjson_obj_get(o, "wait");
    if (setup && *setup && strlen(setup) < 1000) { j->setup = yb_strdup(setup); j->setup_wait = !yyjson_is_bool(wait) || yyjson_get_bool(wait); }
    yyjson_doc_free(d);
}

#define SETUP_OUT_KEEP 4096   /* the setup's output kept for the card: its end */

/* step 6 (the pool): run.json's setup in the new worktree, through the shell, with what it may want to know; false failed
 * (its output's end in setup_out). The task's deadline is each command's (10 minutes) */
static bool run_setup(wt_job *j) {
    const char *sh = yb_env_get("SHELL");
    char *argv[] = { (char *)(sh && *sh ? sh : "/bin/sh"), "-c", j->setup, NULL };
    char *e1 = yb_printf("YCODE_PROJECT_ROOT=%s", j->project_root ? j->project_root : j->repo), *e2 = yb_printf("YCODE_WORKTREE_PATH=%s", j->path),
         *e3 = yb_printf("YCODE_WORKTREE_BRANCH=%s", j->branch), *e4 = yb_printf("YCODE_THREAD_ID=%lld", (long long)j->thread),
         *e5 = yb_printf("YCODE_WORKTREE_SLOT=%d", j->slot);
    char *env[] = { e1, e2, e3, e4, e5, NULL };
    char *out = NULL;
    int rc = yb_run(j->path, argv, env, &out, 1 << 20);
    size_t n = out ? strlen(out) : 0;
    free(j->setup_out);
    j->setup_out = yb_strdup(out && n > SETUP_OUT_KEEP ? out + n - SETUP_OUT_KEEP : out ? out : "");
    free(out);
    free(e1); free(e2); free(e3); free(e4); free(e5);
    return rc == 0;
}


/* its row's state written: an attached one's conversations told too (wttrees.c) */
static void wt_set(int64_t id, int state, int step, const char *base_ref, const char *base_oid) {
    yc_store_wt_set(id, state, step, base_ref, base_oid);
    yc_tree_changed(id);
}

static char *cancel_key(int64_t wt) { return yb_printf("wt:%lld", (long long)wt); }
static void cancel(int64_t wt) {   /* a queued one is dropped (create_after ran = false), a running one's git is stopped */
    char *key = cancel_key(wt);
    yb_sched_cancel_key(key);
    free(key);
}

void yc_emit_worktree(yc_thread *t) {
    yc_msg *m = yc_msg_new(EV_WORKTREE);
    m->thread = t->id;
    m->i1 = t->wt_state;
    m->i2 = t->wt_merging;
    m->ver = (uint64_t)t->wt_id;
    m->s1 = yb_strdup(t->wt_error);
    yc_emit(m);
}

static void set_state(yc_thread *t, int state, const char *err) {
    t->wt_state = state;
    yb_replace(&t->wt_error, err);
    yc_emit_worktree(t);
    yc_res_invalidate((yc_rkey){ RK_WTSUMMARY, t->id, 0, NULL });   /* (it cannot be deleted while it is made: asked then, it said so still when it was there) */
}

/* the default place (<project>/.worktrees) kept out of git: ".worktrees/" in the repository's info/exclude (the shared
 * one, so every worktree has it), not in its .gitignore; once (said there: left as it is) */
#define EXCLUDE_MAX (1 << 20)   /* a larger info/exclude: left alone (the folder then shows as untracked) */
static void exclude_worktrees(const char *repo) {
    char *argv[] = { "git", "rev-parse", "--git-common-dir", NULL };
    char *dir = NULL;
    if (yb_run(repo, argv, NULL, &dir, 4096) != 0 || !dir || !*dir) { free(dir); return; }
    dir[strcspn(dir, "\r\n")] = 0;
    if (!yb_path_absolute(dir)) { char *a = yb_printf("%s/%s", repo, dir); free(dir); dir = a; }   /* (relative to repo) */
    char *info = yb_printf("%s/info", dir), *path = yb_printf("%s/info/exclude", dir);
    size_t n = 0;
    char *text = yb_fs_read(path, EXCLUDE_MAX, &n);
    bool have = false;
    for (char *l = text; l && *l; ) {
        size_t len = strcspn(l, "\r\n");
        if ((len == 11 && !strncmp(l, YB_WORKTREES_SUBDIR "/", 11)) || (len == 12 && !strncmp(l, "/" YB_WORKTREES_SUBDIR "/", 12))) have = true;
        l += len;
        while (*l == '\r' || *l == '\n') l++;
    }
    if (!have && (text || !yb_fs_exists(path))) {   /* (unreadable or too large: left alone) */
        yb_fs_mkdirs(info, YB_FS_SHARED, NULL);
        bool nl = n && text[n - 1] != '\n';
        char *out = yb_printf("%.*s%s# ycode's worktrees\n" YB_WORKTREES_SUBDIR "/\n", (int)n, text ? text : "", nl ? "\n" : "");
        yb_fs_write_atomic(path, out, strlen(out), YB_FS_FILE_SHARED, NULL);
        free(out);
    }
    free(text);
    free(path);
    free(info);
    free(dir);
}

/* ---- rolling back ---- */

static void rollback_work(void *u) {
    wt_job *j = u;
    yc_git_worktree_rollback(j->repo, j->path, j->branch, j->oid);
}

/* plan 25 AW1: what came of one an agent asked for, to its call (mcp/treetool.c words it) */
static void tell_asker(const wt_job *j, const char *err) {
    yc_mcp_tree_made(&(yc_tree_made){ .id = j->wt, .thread = j->thread, .err = err, .path = j->path, .branch = j->branch, .base_ref = j->ref, .base_oid = j->oid,
                                      .from = j->from, .carried = j->carry, .copied = j->ncopied, .left = j->nleft, .env_left = j->env_left,
                                      .setup = j->setup, .setup_out = j->setup_out, .setup_failed = j->setup_failed, .setup_left = j->setup_left });
}

static void rollback_after(void *u, bool ran) {
    wt_job *j = u;
    (void)ran;
    if (j->tool) {   /* nothing of it stays: not on its conversation, its number not used again */
        yc_tree_unmade(j->wt);
        yc_store_wt_set(j->wt, YC_WT_DELETED, 0, NULL, NULL);
        tell_asker(j, j->err ? j->err : YC_T("core-worktree-cancelled"));
        job_free(j);
        return;
    }
    if (j->wt) wt_set(j->wt, YC_WT_FAILED, 0, NULL, NULL);
    yc_thread *t = yc_thread_get(j->thread);
    if (t && t->wt_id == j->wt) {
        set_state(t, YC_WT_FAILED, j->err ? j->err : YC_T("core-worktree-cancelled"));
        t->wt_making = false;
        yc_term_folder_made(yc_root_of(j->path), false);   /* the terminals waiting for it: told why */
        yc_wt_settled(t, false);
    }
    job_free(j);
}

static void rollback(wt_job *j) {   /* its own task: the create's cancel flag would stop these commands too */
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_GIT, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .serial = j->repo, .seconds = WT_ROLLBACK_SECONDS },
             rollback_work, rollback_after, j);
}

/* ---- making it ---- */

static bool lsize(const char *path, unsigned long long *size) {   /* there (a link not followed), its size */
    uv_fs_t req;
    bool ok = uv_fs_lstat(NULL, &req, path, NULL) == 0;
    if (ok && size) *size = req.statbuf.st_size;
    uv_fs_req_cleanup(&req);
    return ok;
}

/* .worktreeinclude: the untracked ignored files of the folder its patterns name, copied (copy on write where it can),
 * within INCLUDE_*. Without the file only the agents' own local settings; ignored .env files then said, never copied */
static void copy_included(wt_job *j, const char *src) {
    char *inc_path = yb_printf("%s/.worktreeinclude", src);
    size_t tn = 0;
    char *text = yb_fs_read(inc_path, YB_IGNORE_TEXT_MAX, &tn);   /* larger: as if none (the defaults) */
    free(inc_path);
    int copied = 0, skipped = 0, failed = 0;
    unsigned long long bytes = 0;
    bool env_seen = false;
    size_t ln = 0;
    bool cut = false;
    char *list = yc_git_ignored(src, &ln, &cut);
    yb_ignore ig;
    yb_ignore_parse(&ig, text, tn);
    static const char *const own[] = { ".claude/settings.local.json", "CLAUDE.local.md", ".mcp.json" };
    for (size_t at = 0, k = 0; ; ) {
        const char *name;
        if (text) {   /* the file's patterns over the ignored files */
            if (at >= ln) break;
            name = list + at;
            at += strlen(name) + 1;
            if (!yb_ignore_match(&ig, name, false)) continue;
        } else {      /* no file: the agents' own local files that are not tracked */
            if (k == sizeof own / sizeof own[0]) break;
            name = own[k++];
        }
        char *from = yb_printf("%s/%s", src, name), *to = yb_printf("%s/%s", j->path, name);
        unsigned long long size = 0;
        bool there = lsize(from, &size), taken = !there || lsize(to, NULL);   /* tracked: checked out already */
        if (there && !taken) {
            if (copied >= INCLUDE_FILES || size > INCLUDE_FILE_MAX || bytes + size > INCLUDE_BYTES) skipped++;
            else {
                char *dir = yb_strdup(to);
                char *slash = strrchr(dir, '/');
                if (slash) { *slash = 0; yb_fs_mkdirs(dir, YB_FS_SHARED, NULL); }
                free(dir);
                bool cloned;
                if (yb_copy_file(from, to, &cloned) == 0) { copied++; bytes += size; }
                else failed++;
            }
        }
        free(from);
        free(to);
    }
    if (!text)   /* ignored .env files: said once, not copied (a key is not ycode's to spread) */
        for (size_t at = 0; at < ln && !env_seen; at += strlen(list + at) + 1) {
            const char *b = strrchr(list + at, '/');
            env_seen = !strncmp(b ? b + 1 : list + at, ".env", 4);
        }
    yb_ignore_free(&ig);
    free(list);
    free(text);
    j->ncopied = copied;
    j->nleft = skipped + failed + (cut ? 1 : 0);
    j->env_left = env_seen;
    char a[16], b[16];
    yb_snprintf(a, sizeof a, "%d", j->ncopied);
    yb_snprintf(b, sizeof b, "%d", j->nleft);
    if (skipped || failed || cut) j->copied = yc_t("core-worktree-copied-some", a, b);
    else if (copied && text) j->copied = yc_t("core-worktree-copied", a, NULL);
    if (env_seen) { char *e = yc_t("core-worktree-env-hint", NULL, NULL); if (j->copied) { char *both = yb_printf("%s\n%s", j->copied, e); free(j->copied); free(e); j->copied = both; } else j->copied = e; }
}

/* a branch's name, the repository's own or a remote's: what it can be updated to later (a tag, a commit: not) */
static bool names_branch(const char *repo, const char *name) {
    static const char *const at[] = { "refs/heads/%s", "refs/remotes/%s" };
    for (int i = 0; i < 2; i++) {
        char *ref = yb_printf(at[i], name);
        bool there = yc_git_ref_exists(repo, ref);
        free(ref);
        if (there) return true;
    }
    return false;
}

/* an agent's: its branch's name taken (its conversation's own, one it asked for before): "-2" and on */
static void free_name(wt_job *j) {
    char *want = yb_strdup(j->branch);
    for (int k = 2; k < 100; k++) {   /* (99 taken: git says so) */
        char *ref = yb_printf("refs/heads/%s", j->branch);
        bool taken = yc_git_ref_exists(j->repo, ref);
        free(ref);
        if (!taken) break;
        free(j->branch);
        j->branch = yb_printf("%s-%d", want, k);
    }
    free(want);
}

/* nobody was asked in the window: run.json's setup only when the person agreed to this very command before, in this project */
static void agreed_setup(wt_job *j) {
    char *cmd = yc_run_setup(j->repo);
    if (cmd && yc_store_consented(j->project, YC_CONSENT_SETUP, cmd)) { j->setup = cmd; return; }
    j->setup_left = cmd != NULL;
    free(cmd);
}

/* NULL, or why nothing can start there: no repository, one with no commit, or git did not get to say */
static char *no_start(const char *src) {
    char *argv[] = { "git", "rev-parse", "--verify", "--quiet", "HEAD", NULL }, *out = NULL, *why = NULL;
    const int rc = yb_run(src, argv, NULL, &out, 4096);
    free(out);
    if (rc == 1) return yb_strdup(YC_T("core-worktree-no-commit"));
    if (rc == YB_RUN_CANCELLED || rc == YB_RUN_TIMEOUT) return yb_strdup(YC_T("core-worktree-cancelled"));
    if (rc && !(why = yc_git_failure(src, rc))) why = yb_strdup(YC_T("core-not-git"));
    return why;
}

static void make_it(wt_job *j) {
    const char *src = j->from ? j->from : j->repo;   /* where the start (HEAD) and the carried changes come from */
    if (j->tool && (j->err = no_start(src))) return;
    if (j->base == BASE_BRANCH) {
        j->oid = yc_git_resolve_commit(j->tool ? src : j->repo, j->base_name);   /* (an agent's words: HEAD~2 is its folder's) */
        if (j->oid) j->ref = !j->tool || names_branch(j->repo, j->base_name) ? yb_strdup(j->base_name) : NULL;
        else { j->err = yc_t("core-worktree-no-branch", j->base_name, NULL); return; }
    } else if (j->base == BASE_REMOTE) {
        char *b = NULL;
        j->err = yc_git_remote_start(j->repo, &j->oid, &b, &j->note);
        if (b) { j->ref = yb_printf("origin/%s", b); free(b); }
        if (j->err) return;
    } else j->oid = yc_git_head_oid(src, &j->ref);
    if (!j->oid) { j->err = yb_strdup(YC_T("core-worktree-no-commit")); return; }
    char *slash = strchr(j->branch, '/');   /* a branch named as the prefix's first part there ("ycode"): "ycode-..." instead */
    if (slash) {
        char *head = yb_printf("refs/heads/%.*s", (int)(slash - j->branch), j->branch);
        if (yc_git_ref_exists(j->repo, head)) *slash = '-';
        free(head);
    }
    if (j->tool) free_name(j);
    if (j->carry) {   /* the folder's changes as a checkpoint (its branch and staging area untouched), put in after */
        j->err = yc_git_checkpoint(src, j->carry_ref, j->carry_index, false);
        if (j->err) return;
    }
    char *parent = yb_worktree_parent(j->repo);
    yb_fs_mkdirs(parent, YB_FS_SHARED, NULL);
    free(parent);
    char *root = yb_worktrees_dir();
    if (!root) exclude_worktrees(j->repo);   /* (the default: inside the project) */
    free(root);
    const char *slow = getenv("YCODE_WT_SLOW");   /* tests: a slow checkout (a command, so a cancel stops it as it stops git) */
    if (slow && *slow) {
        char *sleep_argv[] = { "sleep", (char *)slow, NULL };
        char *o = NULL;
        int rc = yb_run(NULL, sleep_argv, NULL, &o, 1024);
        free(o);
        if (rc == YB_RUN_CANCELLED || rc == YB_RUN_TIMEOUT) { j->err = yb_strdup(YC_T("core-worktree-cancelled")); return; }
    }
    j->err = yc_git_worktree_add(j->repo, j->branch, j->path, j->oid);
    if (!j->err && j->carry) {
        char *snap = yc_git_resolve_commit(j->repo, j->carry_ref);
        j->err = snap ? yc_git_carry(j->path, snap) : yb_strdup(YC_T("core-worktree-carry-failed"));
        free(snap);
    }
    if (j->carry) { char *del[] = { "git", "update-ref", "-d", j->carry_ref, NULL }; yb_run(j->repo, del, NULL, NULL, 0); }   /* used or not: gone */
    if (!j->err) copy_included(j, src);
    j->ok = !j->err;
    if (j->ok && (j->tool || j->by_agent)) agreed_setup(j);
}

static void create_work(void *u) {
    wt_job *j = u;
    make_it(j);
    /* stopped on the way: every git after that fails too, and what it looks like then (no such branch, no commit) is not why */
    if (j->err && yb_cancel_is_set(yb_run_limits_now().cancel)) yb_replace(&j->err, YC_T("core-worktree-cancelled"));
}

/* made, a thread's own (its start): the thread told, its first message let go */
static void made_own(wt_job *j, yc_thread *t) {
        /* its folder is there now: what was asked of it while git made it (the file tree as soon as the thread showed:
         * not there, unwatched) asked again */
        yc_res_folder_appeared(yc_root_of(t->worktree));
        t->wt_making = false;
        yc_term_folder_made(yc_root_of(t->worktree), true);   /* the terminals asked for meanwhile start (its setup ran already) */
        wt_set(j->wt, YC_WT_READY, 0, j->ref, j->oid);
        yb_replace(&t->wt_base, j->oid);
        if (strcmp(t->branch ? t->branch : "", j->branch)) {   /* "ycode-..." after all */
            yb_replace(&t->branch, j->branch);
            yc_store_wt_set_branch(j->wt, j->branch);
        }
        if (j->note) yc_add_note(t, IT_INFO, j->note);       /* not fetched: the start is as old as it says */
        if (j->copied) yc_add_note(t, IT_INFO, j->copied);   /* .worktreeinclude: what was copied, what not */
        if (j->setup_failed && j->setup_wait) {   /* step 6: made, but its setup failed: the message waits for the person */
            set_state(t, YC_WT_SETUP_FAILED, j->setup_out);
            yc_emit_thread(t);
            yc_wt_settled(t, false);
            return;
        }
        if (j->setup) { char *n = yc_t(j->setup_failed ? "core-worktree-setup-failed-on" : "core-worktree-setup-done", j->setup, NULL); yc_add_note(t, IT_INFO, n); free(n); }
        else if (j->setup_left) yc_add_note(t, IT_INFO, YC_T("core-worktree-setup-left"));
        t->wt_setup = j->setup_left ? YC_SETUP_LEFT : !j->setup ? YC_SETUP_NONE : j->setup_failed ? YC_SETUP_FAILED : YC_SETUP_RAN;
        set_state(t, YC_WT_READY, NULL);
        yc_emit_thread(t);   /* its folder is there now: the files, the terminal */
        yc_wt_settled(t, true);
}

/* made, an agent's: attached already, there now */
static void made_attached(const wt_job *j) {
    int root = (int)yc_root_of(j->path);
    yc_res_folder_appeared(root);
    yc_term_folder_made(root, true);
    yc_store_wt_set_branch(j->wt, j->branch);
    wt_set(j->wt, YC_WT_READY, 0, j->ref, j->oid);
    yc_tree_get(j->wt)->fresh = true;
    yc_res_invalidate_root(RK_REPOS, yc_root_of(j->repo));
    tell_asker(j, NULL);
}

static void setup_go(wt_job *j);

static void create_after(void *u, bool ran) {
    wt_job *j = u;
    yc_thread *t = yc_thread_get(j->thread);
    bool wanted = ran && j->ok && t && (j->tool ? yc_tree_how(yc_tree_get(j->wt), t->id) != 0 : t->wt_id == j->wt && t->wt_state == YC_WT_PREPARING);
    if (wanted && j->setup && !j->setup_done) { setup_go(j); return; }
    if (wanted) {
        if (j->tool) made_attached(j); else made_own(j, t);
        job_free(j);
        return;
    }
    /* failed, cancelled, timed out, or the thread went meanwhile: back to nothing */
    if (!j->err && ran && !j->ok) j->err = yb_strdup(YC_T("core-worktree-cancelled"));
    rollback(j);
}

/* step 6: git has made it, now its setup, minutes maybe: a task of its own on RUN, so that the repository's git (a checkpoint
 * of the project's folder waits for the same serial key) goes on meanwhile. Kept either way: a failure is the card's. Its key
 * the worktree's: a cancel stops it as it stops git. An agent's leaves a place of the lane to what the person waits for */
static void first_setup(void *u) { wt_job *j = u; j->setup_done = true; j->setup_failed = !run_setup(j); }
static void setup_go(wt_job *j) {
    char *key = cancel_key(j->wt);
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_RUN, .prio = j->tool || j->by_agent ? YC_PRIO_BACKGROUND : YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .key = key,
                              .seconds = WT_ADD_SECONDS },
             first_setup, create_after, j);
    free(key);
}

/* one to be made in p for t: what every one has, whoever asked */
static wt_job *job_new(const yc_thread *t, const yc_project *p, const char *opts) {
    wt_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->thread = t->id;
    j->project = p->id;
    j->repo = yb_strdup(p->path);
    j->project_root = yb_strdup(p->path);
    read_opts(j, opts);
    return j;
}

/* its row is there (j->wt): sent off. tag: its number among the refs and index files of what is carried ("t12", "w34") */
static void job_go(wt_job *j, const char *tag) {
    j->slot = yc_store_wt_count(j->project, j->wt) + 1;   /* (a number for this one among the project's worktrees: ports apart) */
    if (j->carry) {
        j->carry_ref = yb_printf("refs/ycode/%s/carry/%s", yc_install_id(), tag);
        char *dir = yb_printf("%s/checkpoint-index", CORE.data_dir);
        yb_fs_mkdirs(dir, YB_FS_SHARED, NULL);
        j->carry_index = yb_printf("%s/carry-%s.index", dir, tag);
        free(dir);
    }
    char *key = cancel_key(j->wt);
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_GIT, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .key = key, .serial = j->repo,
                              .seconds = WT_ADD_SECONDS },
             create_work, create_after, j);
    free(key);
}

static void start(yc_thread *t, yc_project *p, const char *opts, const char *message) {
    wt_job *j = job_new(t, p, opts);
    char *parent = yb_worktree_parent(p->path);
    j->path = yb_printf("%s/t%lld", parent, (long long)t->id);
    free(parent);
    if (t->branch && !strncmp(t->branch, "ycode", 5)) j->branch = yb_strdup(t->branch);   /* a retry: its name as before */
    else {
        char name[96];
        char prefix[64];
        yc_setting_str("worktree.branchPrefix", prefix, sizeof prefix);   /* (step 3; one git would refuse: the default) */
        yc_wt_branch_name(prefix, message, t->id, name, sizeof name);
        j->branch = yb_strdup(name);
    }
    j->wt = yc_store_wt_add(p->id, j->path, j->branch, YC_WT_PREPARING);
    yc_store_wt_set_opts(j->wt, opts);
    if (j->setup) yc_store_consent(p->id, YC_CONSENT_SETUP, j->setup);   /* (the window asked: the ones agents make run it too from now on) */
    t->wt_id = j->wt;
    yc_store_set_thread_wt(t->id, j->wt);
    yb_replace(&t->worktree, j->path);
    yb_replace(&t->branch, j->branch);
    t->wt_making = true;   /* named before it is made: its terminals wait (termhost.c) */
    set_state(t, YC_WT_PREPARING, NULL);
    char tag[32];
    yb_snprintf(tag, sizeof tag, "t%lld", (long long)t->id);
    job_go(j, tag);
}

void yc_wt_create(yc_thread *t, const char *opts, const char *message) {
    yc_project *p = yc_project_get(t->project);
    if (p) start(t, p, opts, message);
}

int64_t yc_tree_make(yc_thread *t, const char *words, const char *base, bool carry) {
    yc_project *p = yc_project_get(t->project);
    if (!p || !yc_tree_room(t)) return 0;
    const yc_tree *at = yc_tree_get(t->at_tree);
    wt_job *j = job_new(t, p, NULL);
    j->tool = true;
    j->from = yb_strdup(at ? at->path : yc_thread_cwd(t));
    j->carry = carry;
    if (base && *base) { j->base = BASE_BRANCH; j->base_name = yb_strdup(base); }
    char name[96], prefix[64];
    yc_setting_str("worktree.branchPrefix", prefix, sizeof prefix);
    yc_wt_branch_name(prefix, words, t->id, name, sizeof name);
    j->branch = yb_strdup(name);
    /* its folder has its row's number, so no two are ever alike: known once the row is there */
    char *parent = yb_worktree_parent(p->path), *unnamed = yb_printf("%s/t%lld-new", parent, (long long)t->id);
    j->wt = yc_store_wt_add(p->id, unnamed, j->branch, YC_WT_PREPARING);
    j->path = yb_printf("%s/t%lld-%lld", parent, (long long)t->id, (long long)j->wt);
    free(unnamed);
    free(parent);
    int64_t id = j->wt;
    if (id) yc_store_wt_set_path(id, j->path);
    if (!id || !yc_tree_attach(t, id, YC_TREE_TOOL)) {
        if (id) yc_store_wt_set(id, YC_WT_DELETED, 0, NULL, NULL);
        job_free(j);
        return 0;
    }
    char tag[32];
    yb_snprintf(tag, sizeof tag, "w%lld", (long long)id);
    job_go(j, tag);
    return id;
}

void yc_tree_make_cancel(int64_t id) {
    const yc_tree *w = yc_tree_get(id);
    if (w && w->state == YC_WT_PREPARING) cancel(id);
}

void yc_tree_make_cancel_of(const yc_thread *t) {
    yc_tree *w[YC_TREES_MAX];
    for (int i = 0, n = yc_trees_of(t, w, YC_TREES_MAX); i < n; i++) if (yc_tree_how(w[i], t->id) == YC_TREE_TOOL) yc_tree_make_cancel(w[i]->id);
}

void yc_wt_cancel(yc_thread *t) {
    if (t->wt_state == YC_WT_PREPARING) cancel(t->wt_id);
}

void yc_wt_forget(yc_thread *t) {
    yc_wt_cancel(t);
    yc_tree_make_cancel_of(t);
    free(t->wt_error);
    t->wt_error = NULL;
}

static void recreate(yc_thread *t);

/* ---- step 5: the work brought back (docs/design/worktree/bring-back-ui.md) ----
 * APPLY: the branch's changes from its base into the project's folder as uncommitted changes (merge --squash): the
 * folder must have no changes of its own (ycode does not stash for you), the worktree none either unless asked (then a
 * checkpoint of it is what goes). A conflict leaves nothing half merged there (reset --merge) and names the files.
 * UPDATE: the base merged into the worktree (not a rebase: the commits the agent knows stay); a remote base fetched
 * first. A conflict stays in the worktree (the agent's to resolve), said; MERGE_ABORT takes it back. One GIT task,
 * the repository's serial key, KEEP */
enum { BACK_LIST_MAX = 20 };   /* conflicted files named in a note; past it "and N more" */

typedef struct {
    int64_t thread, tree;   /* tree: an attached one's (plan 25), 0 the thread's own */
    int what, conflicts;
    bool with_changes, merging, ok;
    char *repo, *path, *branch, *base, *snap_ref, *snap_index, *note;
} back_job;

static void back_free(back_job *j) {
    free(j->repo); free(j->path); free(j->branch); free(j->base); free(j->snap_ref); free(j->snap_index); free(j->note);
    free(j);
}

/* changes of tracked files (and, when asked, untracked ones) in dir */
static bool has_changes(const char *dir, bool untracked_too) {
    char *argv[] = { "git", "status", "--porcelain=v1", "-z", untracked_too ? "--untracked-files=normal" : "--untracked-files=no", NULL };
    char *out = NULL;
    size_t n = 0;
    bool any = yb_run_bytes(dir, argv, &out, &n, 1u << 20) != 0 || n > 0;   /* (it could not say: as if changed) */
    free(out);
    return any;
}

/* the files left conflicted in dir: their count, the first BACK_LIST_MAX named (one a line) */
static int conflicted(const char *dir, char **names) {
    char *argv[] = { "git", "diff", "--name-only", "--diff-filter=U", "-z", NULL };
    char *out = NULL;
    size_t n = 0;
    *names = NULL;
    if (yb_run_bytes(dir, argv, &out, &n, 1u << 20) != 0) { free(out); return 0; }
    yb_buf b = { 0 };
    int k = 0;
    for (size_t at = 0; at < n; at += strlen(out + at) + 1, k++)
        if (k < BACK_LIST_MAX) { yb_buf_puts(&b, out + at); yb_buf_puts(&b, "\n"); }
    if (k > BACK_LIST_MAX) { char more[48]; yb_snprintf(more, sizeof more, "(%d more)\n", k - BACK_LIST_MAX); yb_buf_puts(&b, more); }
    free(out);
    *names = yb_buf_take(&b);
    yb_buf_free(&b);
    return k;
}

static void back_work(void *u) {
    back_job *j = u;
    char *out = NULL, *names = NULL;
    char count[16];
    if (j->what == YC_WT_MERGE_ABORT) {
        char *ab[] = { "git", "merge", "--abort", NULL };
        int rc = yb_run_merged(j->path, ab, &out, 64u << 10);
        j->ok = rc == 0;
        j->note = j->ok ? yb_strdup(YC_T("core-wt-merge-aborted")) : yc_t("core-git-op-failed", "merge --abort", out ? out : "");
        free(out);
        return;
    }
    if (j->what == YC_WT_APPLY) {
        if (has_changes(j->repo, false)) { j->note = yb_strdup(YC_T("core-wt-project-dirty")); return; }
        const char *src = j->branch;
        char *snap = NULL;
        if (has_changes(j->path, true)) {
            if (!j->with_changes) { j->note = yb_strdup(YC_T("core-wt-commit-first")); return; }
            char *err = yc_git_checkpoint(j->path, j->snap_ref, j->snap_index, false);   /* its uncommitted changes as a commit */
            if (err) { j->note = err; return; }
            snap = yc_git_resolve_commit(j->repo, j->snap_ref);
            src = snap;
        }
        char *merge[] = { "git", "merge", "--squash", "--no-commit", (char *)src, NULL };
        int rc = src ? yb_run_merged(j->repo, merge, &out, 256u << 10) : -1;
        if (rc != 0) {
            int k = conflicted(j->repo, &names);
            char *reset[] = { "git", "reset", "-q", "--merge", NULL };   /* nothing half merged left in the folder */
            yb_run(j->repo, reset, NULL, NULL, 0);
            yb_snprintf(count, sizeof count, "%d", k);
            j->note = k ? yc_t("core-wt-apply-conflicts", count, names ? names : "") : yc_t("core-git-op-failed", "merge --squash", out ? out : "");
        } else { j->ok = true; j->note = yb_strdup(YC_T("core-wt-applied")); }
        if (snap) { char *del[] = { "git", "update-ref", "-d", j->snap_ref, NULL }; yb_run(j->repo, del, NULL, NULL, 0); }
        free(snap);
        free(names);
        free(out);
        return;
    }
    /* YC_WT_UPDATE */
    if (!j->base || !*j->base) { j->note = yb_strdup(YC_T("core-wt-no-base")); return; }
    if (!strncmp(j->base, "origin/", 7)) {   /* a remote base: fetched first (its deadline the fetch's) */
        char *spec = yb_printf("refs/heads/%s:refs/remotes/%s", j->base + 7, j->base);
        char *fetch[] = { "git", "fetch", "--no-tags", "origin", spec, NULL };
        yb_run_limits was = yb_run_limit(YC_GIT_FETCH_SECONDS, NULL);
        yb_run_limit(YC_GIT_FETCH_SECONDS, was.cancel);
        yb_run_merged(j->repo, fetch, &out, 64u << 10);   /* not fetched: merged with what is here */
        yb_run_limit_restore(was);
        free(spec);
        free(out);
        out = NULL;
    }
    if (has_changes(j->path, false)) { j->note = yb_strdup(YC_T("core-wt-commit-first")); return; }
    char *merge[] = { "git", "merge", "--no-edit", j->base, NULL };
    int rc = yb_run_merged(j->path, merge, &out, 256u << 10);
    if (rc != 0) {
        int k = conflicted(j->path, &names);
        yb_snprintf(count, sizeof count, "%d", k);
        if (k) { j->merging = true; j->conflicts = k; j->note = yc_t("core-wt-update-conflicts", count, names ? names : ""); }
        else j->note = yc_t("core-git-op-failed", "merge", out ? out : "");
    } else { j->ok = true; j->note = yb_strdup(out && strstr(out, "Already up to date") ? YC_T("core-wt-up-to-date") : YC_T("core-wt-updated")); }
    free(names);
    free(out);
}

static void back_after(void *u, bool ran) {
    back_job *j = u;
    yc_thread *t = yc_thread_get(j->thread);
    yc_tree *w = yc_tree_get(j->tree);
    bool *busy = w ? &w->busy : t && !j->tree ? &t->wt_busy : NULL, *merging = w ? &w->merging : t && !j->tree ? &t->wt_merging : NULL;
    if (busy) *busy = false;
    if (merging && j->what == YC_WT_UPDATE) *merging = j->merging;
    if (merging && j->what == YC_WT_MERGE_ABORT && j->ok) *merging = false;
    if (t && ran && j->note) yc_add_note(t, IT_INFO, j->note);
    if (w) yc_tree_changed(w->id);
    else if (t) yc_emit_worktree(t);
    yc_git_changed_at(j->repo);   /* both folders' git state again */
    yc_git_changed_at(j->path);
    back_free(j);
}

/* the worktree's row, one of thread t (tree: its attached one's id, 0 its own): started; false it could not */
static bool back_start(yc_thread *t, int64_t wt, int64_t tree, const char *path, int what, bool with_changes) {
    yc_project *p = yc_project_get(t->project);
    yc_wt_row r;
    if (!p || !yc_store_wt_get(wt, &r)) return false;
    back_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->thread = t->id;
    j->tree = tree;
    j->what = what;
    j->with_changes = with_changes;
    j->repo = yb_strdup(p->path);
    j->path = yb_strdup(path);
    j->branch = yb_strdup(r.branch);
    j->base = yb_strdup(r.base_ref && *r.base_ref ? r.base_ref : r.base_oid);
    yc_wt_row_free(&r);
    j->snap_ref = yb_printf("refs/ycode/%s/apply/%s%lld", yc_install_id(), tree ? "w" : "t", (long long)(tree ? tree : t->id));
    char *dir = yb_printf("%s/checkpoint-index", CORE.data_dir);
    yb_fs_mkdirs(dir, YB_FS_SHARED, NULL);
    j->snap_index = yb_printf("%s/apply-%s%lld.index", dir, tree ? "w" : "", (long long)(tree ? tree : t->id));
    free(dir);
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_GIT, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .serial = j->repo, .seconds = WT_ADD_SECONDS },
             back_work, back_after, j);
    return true;
}

void yc_wt_back(yc_thread *t, int what, bool with_changes) {
    if (!t->wt_id || t->wt_state != YC_WT_READY || !t->worktree) return;
    if (t->status == TH_RUNNING || t->status == TH_STARTING || t->wt_busy) { yc_toast(YC_T("core-agent-busy"), 0); return; }
    if (what == YC_WT_APPLY && t->wt_merging) { yc_toast(YC_T("core-wt-merging"), 0); return; }
    t->wt_busy = back_start(t, t->wt_id, 0, t->worktree, what, with_changes);
}

/* an attached one's (plan 25): as the thread's own; its agent may be writing in either, so not while it works */
bool yc_wt_tree_back(yc_thread *t, int64_t id, int what, bool with_changes) {
    yc_tree *w = yc_tree_get(id);
    if (!w || !yc_tree_how(w, t->id) || w->state != YC_WT_READY) return false;
    if (t->status == TH_RUNNING || t->status == TH_STARTING || w->busy) { yc_toast(YC_T("core-agent-busy"), 0); return false; }
    if (what == YC_WT_APPLY && w->merging) { yc_toast(YC_T("core-wt-merging"), 0); return false; }
    return w->busy = back_start(t, id, id, w->path, what, with_changes);
}

/* step 6: the setup again (its worktree there) */
static void setup_work(void *u) { wt_job *j = u; j->setup_failed = !run_setup(j); }
static void setup_after(void *u, bool ran) {
    wt_job *j = u;
    yc_thread *t = yc_thread_get(j->thread);
    if (t && (t->wt_state == YC_WT_SETUP_FAILED || t->wt_state == YC_WT_PREPARING)) {
        if (ran && !j->setup_failed) { set_state(t, YC_WT_READY, NULL); yc_wt_settled(t, true); }
        else set_state(t, YC_WT_SETUP_FAILED, j->setup_out ? j->setup_out : t->wt_error);
    }
    job_free(j);
}

void yc_wt_command(yc_thread *t, int what) {
    if (t->wt_state == YC_WT_SETUP_FAILED && what == YC_WT_SETUP_SKIP) { set_state(t, YC_WT_READY, NULL); yc_wt_settled(t, true); return; }
    if (t->wt_state == YC_WT_SETUP_FAILED && what == YC_WT_SETUP_AGAIN) {
        yc_project *p = yc_project_get(t->project);
        char *opts = t->wt_id ? yc_store_wt_opts(t->wt_id) : NULL;
        wt_job *j = calloc(1, sizeof *j);
        if (!j) abort();
        j->thread = t->id;
        read_opts(j, opts);
        free(opts);
        if (!j->setup || !p || !t->worktree) { job_free(j); return; }
        j->repo = yb_strdup(p->path);
        j->project_root = yb_strdup(p->path);
        j->path = yb_strdup(t->worktree);
        j->branch = yb_strdup(t->branch ? t->branch : "");
        j->slot = 1;
        set_state(t, YC_WT_PREPARING, NULL);
        yb_sched(&(yb_task_opts){ .lane = YC_LANE_RUN, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .seconds = WT_ADD_SECONDS }, setup_work, setup_after, j);
        return;
    }
    if (what == YC_WT_RECREATE && t->wt_state == YC_WT_MISSING) { recreate(t); return; }
    if (t->wt_state != YC_WT_FAILED && t->wt_state != YC_WT_MISSING) return;
    if (what == YC_WT_RETRY && t->wt_state == YC_WT_FAILED) {   /* as it was asked (schema 16) */
        char *opts = t->wt_id ? yc_store_wt_opts(t->wt_id) : NULL;
        yc_wt_create(t, opts, NULL);
        free(opts);
        return;
    }
    if (what != YC_WT_IN_PROJECT) return;
    /* the person chose it: the project's folder, its branch from the pool */
    if (t->wt_id) wt_set(t->wt_id, YC_WT_DELETED, 0, NULL, NULL);
    t->wt_id = 0;
    yc_store_set_thread_wt(t->id, 0);
    free(t->worktree);
    t->worktree = NULL;
    free(t->branch);
    t->branch = NULL;
    set_state(t, YC_WT_NONE, NULL);
    yc_save_thread(t);
    yc_emit_thread(t);
    yc_thread_branch_later(t);
    yc_wt_settled(t, true);
}

static void del_start(const yc_wt_row *r, const char *repo, int from, bool force_branch);
static void check_folders(void);
static void expire_trash(void);

/* the last run ended while some were being made: rolled back now (the thread shows it could not be made); while
 * some were being deleted: deleted on from the step it got to; the ready ones' folders looked at (gone: "missing") */
void yc_wt_startup(void) {
    int64_t dels[WT_STARTUP_MAX];
    int nd = yc_store_wt_in_state(YC_WT_DELETING, dels, WT_STARTUP_MAX);
    for (int i = 0; i < nd; i++) {
        yc_wt_row r;
        if (!yc_store_wt_get(dels[i], &r)) continue;
        yc_project *p = yc_project_get(r.project);
        if (p) del_start(&r, p->path, r.step + 1, false);
        yc_wt_row_free(&r);
    }
    check_folders();
    expire_trash();
    int64_t ids[WT_STARTUP_MAX];
    int n = yc_store_wt_in_state(YC_WT_PREPARING, ids, WT_STARTUP_MAX);
    for (int i = 0; i < n; i++) {
        yc_wt_row r;
        if (!yc_store_wt_get(ids[i], &r)) continue;
        yc_project *p = yc_project_get(r.project);
        wt_job *j = calloc(1, sizeof *j);
        if (!j) abort();
        j->wt = r.id;
        j->repo = yb_strdup(p ? p->path : NULL);
        j->path = yb_strdup(r.path);
        j->branch = yb_strdup(r.branch);
        j->oid = yb_strdup(r.base_oid);   /* NULL: add had not said; the branch is left alone */
        j->err = yb_strdup(YC_T("core-worktree-interrupted"));
        for (yc_thread *t = CORE.threads; t; t = t->next) if (t->wt_id == r.id) j->thread = t->id;
        j->tool = !j->thread && yc_tree_get(r.id);   /* plan 25: an agent's; its call went with the last run */
        yc_wt_row_free(&r);
        if (!j->repo) { wt_set(j->wt, YC_WT_FAILED, 0, NULL, NULL); job_free(j); continue; }
        rollback(j);
    }
}

/* ---- a thread's branch, off the loop ---- */

typedef struct { int64_t thread; char *path, *branch; } branch_job;

static void branch_work(void *u) { branch_job *j = u; j->branch = yc_git_branch(j->path); }

static void branch_after(void *u, bool ran) {
    branch_job *j = u;
    yc_thread *t = yc_thread_get(j->thread);
    if (ran && t && !t->worktree && j->branch && (!t->branch || strcmp(t->branch, j->branch))) {
        yb_replace(&t->branch, j->branch);
        yc_save_thread(t);
        yc_emit_thread(t);
    }
    free(j->path); free(j->branch); free(j);
}

void yc_thread_branch_later(yc_thread *t) {
    yc_project *p = yc_project_get(t->project);
    if (!p) return;
    branch_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->thread = t->id;
    j->path = yb_strdup(p->path);
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_GIT, .prio = YC_PRIO_VISIBLE }, branch_work, branch_after, j);
}

/* ---- deleting a worktree (docs/design/worktree/delete-restore.md, step 2) ----
 * Only when the person deletes its thread and asks for it (CMD_DELETE_THREAD i1 1). A chain of steps, one GIT task each
 * (one repository at a time); each step done is written in the row (step), so a crash resumes there (yc_wt_startup):
 *   1 registered as being deleted   2 a snapshot of it (untracked files too) under refs/ycode/<install>/trash/<id>
 *   3 git worktree remove --force; a folder left with something in it stops the chain (never rm -rf)
 *   4 git worktree prune            5 its branch: deleted when it has no commit of its own, kept otherwise (said so)
 *   6 registered as deleted. Its thread's checkpoint refs go with the thread (B1, yc_job_drop_refs). */

enum { DEL_SNAPSHOT = 1, DEL_REMOVE, DEL_PRUNE, DEL_BRANCH, DEL_DONE };

typedef struct {
    int64_t wt, project;
    char *repo, *path, *branch, *base, *trash, *err, *kept;
    int step;           /* the step to do now */
    bool ok;
    bool force_branch;  /* "and its branch": its own commits go too (the dialog said so); the only -D */
} del_job;

static void del_free(del_job *j) {
    free(j->repo); free(j->path); free(j->branch); free(j->base); free(j->trash); free(j->err); free(j->kept);
    free(j);
}

static bool dir_exists(const char *path) { return yb_fs_exists(path); }

static void del_work(void *u) {
    del_job *j = u;
    j->ok = true;
    char *out = NULL;
    switch (j->step) {
    case DEL_SNAPSHOT:   /* what was in it, untracked files too: restorable for 30 days (the storage page, step 6) */
        if (!dir_exists(j->path)) break;   /* already gone: nothing to keep */
        {
            char *idx = yb_printf("%s/trash-%lld.index", CORE.data_dir, (long long)j->wt);
            char *e = yc_git_checkpoint(j->path, j->trash, idx, false);
            yb_fs_remove(idx, NULL);
            free(idx);
            if (e) { j->ok = false; j->err = e; }   /* not deleted without its snapshot */
        }
        break;
    case DEL_REMOVE: {
        char *rm[] = { "git", "worktree", "remove", "--force", j->path, NULL };
        yb_run_merged(j->repo, rm, &out, 64u << 10);
        if (yb_fs_kind_of(j->path, false) == YB_FS_DIR) yb_fs_remove(j->path, NULL);   /* (empty only: a folder with files stays) */
        if (dir_exists(j->path)) {   /* something git does not own is left in it: stop here and say so */
            j->ok = false;
            j->err = out && *out ? yb_strdup(out) : yb_strdup(YC_T("core-worktree-left"));
        }
        break;
    }
    case DEL_PRUNE: {
        char *prune[] = { "git", "worktree", "prune", NULL };
        yb_run_merged(j->repo, prune, &out, 64u << 10);
        break;
    }
    case DEL_BRANCH: {   /* never -D: gone only when it holds nothing of its own */
        if (!j->branch) break;
        char *ref = yb_printf("refs/heads/%s", j->branch);
        char *tip = NULL;
        char *rv[] = { "git", "rev-parse", "--verify", "--quiet", ref, NULL };
        if (yb_run(j->repo, rv, NULL, &tip, 256) == 0 && tip) {
            tip[strcspn(tip, "\r\n")] = 0;
            bool own = true;
            if (j->base) {   /* commits past where it started */
                char *range = yb_printf("%s..%s", j->base, tip);
                char *cnt = NULL;
                char *rl[] = { "git", "rev-list", "--count", range, NULL };
                if (yb_run(j->repo, rl, NULL, &cnt, 64) == 0 && cnt) own = atoi(cnt) > 0;
                free(cnt);
                free(range);
            }
            if (!own || j->force_branch) {   /* compared: one that moved meanwhile is not deleted */
                char *del[] = { "git", "update-ref", "-d", ref, tip, NULL };
                char *o = NULL;
                yb_run_merged(j->repo, del, &o, 4096);
                free(o);
            } else j->kept = yb_strdup(j->branch);
        }
        free(tip);
        free(ref);
        break;
    }
    default: break;
    }
    free(out);
}

static void del_next(del_job *j);

static void del_after(void *u, bool ran) {
    del_job *j = u;
    if (!ran || !j->ok) {   /* stopped: it stays "being deleted" at this step, tried again at the next start */
        yc_toast(j->err ? j->err : YC_T("core-worktree-delete-failed"), 2);
        del_free(j);
        return;
    }
    const char *die = getenv("YCODE_WT_DIE_AT");   /* tests (WTCRASH): the core ends right after this step */
    wt_set(j->wt, YC_WT_DELETING, j->step, NULL, NULL);
    if (j->step == DEL_SNAPSHOT) yc_store_wt_trash(j->wt, j->trash);
    if (die && atoi(die) == j->step) _exit(9);
    j->step++;
    if (j->step == DEL_DONE) {
        wt_set(j->wt, YC_WT_DELETED, DEL_DONE, NULL, NULL);
        if (j->kept) {
            char *note = yc_t("core-worktree-branch-kept", j->kept, NULL);
            yc_toast(note, 0);
            free(note);
        }
        del_free(j);
        return;
    }
    del_next(j);
}

static void del_next(del_job *j) {
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_GIT, .prio = YC_PRIO_BACKGROUND, .flags = YB_TASK_KEEP, .serial = j->repo, .seconds = WT_ADD_SECONDS },
             del_work, del_after, j);
}

static void del_start(const yc_wt_row *r, const char *repo, int from, bool force_branch) {
    /* its threads' idle agents ended first, as hibernation ends them (yc_config_keep; the next message starts them again):
     * one still running in the folder keeps it on Windows (a program's current folder cannot be removed there) */
    for (yc_thread *t = CORE.threads; t; t = t->next)
        if ((t->wt_id == r->id || t->at_tree == r->id) && t->drv && t->status == TH_IDLE) { yc_config_keep(t); yc_agent_stop(t); t->idle_since = 0; }
    del_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->wt = r->id;
    j->project = r->project;
    j->repo = yb_strdup(repo);
    j->path = yb_strdup(r->path);
    j->branch = yb_strdup(r->branch);
    j->base = yb_strdup(r->base_oid);
    j->trash = yb_printf("refs/ycode/%s/trash/%lld", yc_install_id(), (long long)r->id);
    j->step = from < DEL_SNAPSHOT ? DEL_SNAPSHOT : from;
    yc_tasks_dir_gone(r->path);
    j->force_branch = force_branch;
    if (from <= DEL_SNAPSHOT) wt_set(r->id, YC_WT_DELETING, 0, NULL, NULL);
    del_next(j);
}

/* its own folder is that worktree (by its row, or picked by its path: a thread sent into one, plan 25) */
static bool lives_in(const yc_thread *x, int64_t id, const char *path) { return x->wt_id == id || (x->worktree && path && !strcmp(x->worktree, path)); }

bool yc_wt_deletable(const yc_thread *t) {
    if (!t->wt_id || t->wt_state != YC_WT_READY) return false;
    for (yc_thread *x = CORE.threads; x; x = x->next)
        if (x != t && lives_in(x, t->wt_id, t->worktree) && x->parent != t->id) return false;   /* another thread works there */
    const yc_tree *w = yc_tree_get(t->wt_id);   /* plan 25: attached to another conversation */
    return !w || w->nlinks == (yc_tree_how(w, t->id) != 0);
}

void yc_wt_delete(yc_thread *t, bool force_branch) {
    if (!yc_wt_deletable(t)) return;
    yc_project *p = yc_project_get(t->project);
    yc_wt_row r;
    if (!p || !yc_store_wt_get(t->wt_id, &r)) return;
    if (r.managed) del_start(&r, p->path, 0, force_branch);
    yc_wt_row_free(&r);
}

/* the worktree folders of the threads (deleted ones went with their thread; a thread may work in one ycode did not register),
 * so the Git view's rows (git's resolved paths) come back as the threads have them. Past YC_WT_PATHS_MAX the rest are left out: their rows show git's path, no
 * thread found for them (no "Open" to it, the menu without its thread's items) */
#define YC_WT_PATHS_MAX 4096
char *yc_wt_paths_extra(void) {
    yb_buf b = { 0 };
    int n = 0;
    for (yc_thread *t = CORE.threads; t && n < YC_WT_PATHS_MAX; t = t->next)
        if (t->worktree && *t->worktree && !strpbrk(t->worktree, "\t\n")) {
            char *line = yb_printf("0\t0\t%lld\t%d\t%s\n", (long long)t->id, YC_WT_READY, t->worktree);
            yb_buf_puts(&b, line);
            free(line);
            n++;
        }
    return b.p ? yb_buf_take(&b) : NULL;
}

char *yc_wt_summary_extra(int64_t thread) {   /* "deletable \t start oid \t base ref" (a small read of its row) */
    yc_thread *t = yc_thread_get(thread);
    if (!t) return NULL;
    yc_wt_row r;
    bool got = t->wt_id && yc_store_wt_get(t->wt_id, &r);
    char *x = yb_printf("%d\t%s\t%s", yc_wt_deletable(t), t->wt_base ? t->wt_base : "", got && r.base_ref ? r.base_ref : "");
    if (got) yc_wt_row_free(&r);
    return x;
}

/* an attached one (plan 25): ycode's to clean up, and no other conversation has it */
bool yc_wt_tree_deletable(int64_t id) {
    const yc_tree *w = yc_tree_get(id);
    yc_wt_row r;
    if ((w && (w->busy || w->nlinks > 1)) || !yc_store_wt_get(id, &r)) return false;
    bool ok = r.managed && r.state == YC_WT_READY;
    for (yc_thread *x = CORE.threads; x && ok; x = x->next) ok = !lives_in(x, id, r.path);
    yc_wt_row_free(&r);
    return ok;
}

void yc_wt_delete_attached(yc_thread *t, const char *ids) {
    yc_project *p = yc_project_get(t->project);
    int n = 0;
    for (const char *s = ids; p && s && *s && n < YC_TREES_MAX; n++) {
        char *end;
        int64_t id = strtoll(s, &end, 10);
        if (end == s) break;
        bool branch = *end == '!';
        yc_wt_row r;
        if (yc_tree_how(yc_tree_get(id), t->id) && yc_wt_tree_deletable(id) && yc_store_wt_get(id, &r)) { del_start(&r, p->path, 0, branch); yc_wt_row_free(&r); }
        s = end + branch;
        while (*s == ' ') s++;
    }
}

char *yc_wt_tree_summary_extra(int64_t id) {
    char *from = yc_tree_extra(id), *x = from ? yb_printf("%d\t%s", yc_wt_tree_deletable(id), from) : NULL;
    free(from);
    return x;
}

/* RK_WTSUMMARY (res.h): root its folder, extra "deletable \t base" */
char *yc_res_wtsummary(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)key;
    int deletable = extra ? atoi(extra) : 0;
    const char *tab = extra ? strchr(extra, '\t') : NULL;
    char base_buf[64] = "", ref_buf[256] = "";
    if (tab) {
        const char *t2 = strchr(tab + 1, '\t');
        yb_snprintf(base_buf, sizeof base_buf, "%.*s", (int)(t2 ? t2 - tab - 1 : (long)strlen(tab + 1)), tab + 1);
        if (t2) yb_snprintf(ref_buf, sizeof ref_buf, "%s", t2 + 1);
    }
    const char *base = base_buf[0] ? base_buf : NULL, *base_ref = ref_buf[0] ? ref_buf : NULL;
    yb_buf b = { 0 };
    char line[160];
    yb_snprintf(line, sizeof line, "deletable\t%d\n", deletable);
    yb_buf_puts(&b, line);
    char *st = NULL;
    size_t sn = 0;
    char *sv[] = { "git", "status", "--porcelain=v1", "-z", "--untracked-files=all", NULL };
    int rc = yb_run_bytes(root, sv, &st, &sn, 4u << 20);
    if (rc != 0) { free(st); yb_buf_free(&b); *err = yc_git_failure(root, rc); if (!*err) *err = yb_strdup(YC_T("core-not-git")); return NULL; }
    int changed = 0;
    for (size_t i = 0; i < sn;) {   /* entries "XY path\0", a rename's second path after it */
        const char *e = st + i;
        size_t len = strnlen(e, sn - i);
        if (len >= 3) changed++;
        bool rename = len >= 2 && (e[0] == 'R' || e[0] == 'C');
        i += len + 1;
        if (rename && i < sn) i += strnlen(st + i, sn - i) + 1;
    }
    free(st);
    yb_snprintf(line, sizeof line, "changed\t%d\n", changed);
    yb_buf_puts(&b, line);
    int ahead = 0;
    if (base) {
        char *range = yb_printf("%s..HEAD", base), *cnt = NULL;
        char *rl[] = { "git", "rev-list", "--count", range, NULL };
        if (yb_run(root, rl, NULL, &cnt, 64) == 0 && cnt) ahead = atoi(cnt);
        free(cnt);
        free(range);
    }
    yb_snprintf(line, sizeof line, "ahead\t%d\n", ahead);
    yb_buf_puts(&b, line);
    /* step 5: commits of its base it does not have; whether merging them would conflict (git 2.38's merge-tree;
     * older: -1, not said) */
    int behind = -1, conflicts = -1;
    if (base_ref) {
        char *range = yb_printf("HEAD..%s", base_ref), *cnt = NULL;
        char *rl[] = { "git", "rev-list", "--count", range, NULL };
        if (yb_run(root, rl, NULL, &cnt, 64) == 0 && cnt) behind = atoi(cnt);
        free(cnt);
        free(range);
        char *mt[] = { "git", "merge-tree", "--write-tree", "--name-only", "--no-messages", (char *)base_ref, "HEAD", NULL };
        char *mo = NULL;
        int mrc = yb_run(root, mt, NULL, &mo, 64u << 10);
        if (mrc == 0) conflicts = 0;
        else if (mrc == 1 && mo) {   /* the tree, then a conflicted file a line */
            conflicts = 0;
            for (char *p = strchr(mo, '\n'); p && p[1]; p = strchr(p + 1, '\n')) if (p[1] != '\n') conflicts++;
        }
        free(mo);
    }
    yb_snprintf(line, sizeof line, "behind\t%d\nconflicts\t%d\n", behind, conflicts);
    yb_buf_puts(&b, line);
    char *ig = NULL;
    size_t gn = 0;
    char *gv[] = { "git", "ls-files", "--others", "--ignored", "--exclude-standard", "-z", NULL };
    bool cut = false;
    yb_run_bytes_head(root, gv, &ig, &gn, 4u << 20, &cut);   /* a huge node_modules: the first 4 MB of names counted */
    int nig = 0;
    long long bytes = 0;
    yb_buf names = { 0 };
    for (size_t i = 0; ig && i < gn && nig < 10000;) {
        const char *e = ig + i;
        size_t len = strnlen(e, gn - i);
        if (len) {
            char *full = yb_printf("%s/%s", root, e);
            struct stat sb;
            if (stat(full, &sb) == 0) bytes += (long long)sb.st_size;
            free(full);
            if (nig < 5) { yb_buf_append(&names, e, len); yb_buf_puts(&names, "\n"); }
            nig++;
        }
        i += len + 1;
    }
    free(ig);
    yb_snprintf(line, sizeof line, "ignored\t%d\t%lld\n", nig, bytes);
    yb_buf_puts(&b, line);
    if (names.len) yb_buf_append(&b, names.p, names.len);
    yb_buf_free(&names);
    *n = b.len;
    return yb_buf_take(&b);
}

/* ---- a worktree whose folder went (deleted by hand, a disk not there): made again on request ---- */

typedef struct { int64_t thread, wt; char *repo, *path, *branch, *base, *ckpt, *err; int turns; } re_job;   /* ckpt: the refs' prefix */

static void re_work(void *u) {
    re_job *j = u;
    char *out = NULL;
    char *prune[] = { "git", "worktree", "prune", NULL };
    yb_run_merged(j->repo, prune, &out, 64u << 10);
    free(out);
    out = NULL;
    char *ref = yb_printf("refs/heads/%s", j->branch ? j->branch : "");
    char *rv[] = { "git", "rev-parse", "--verify", "--quiet", ref, NULL };
    bool have = j->branch && yb_run(j->repo, rv, NULL, &out, 256) == 0;
    free(out);
    out = NULL;
    free(ref);
    char *parent = yb_strdup(j->path);
    char *slash = strrchr(parent, '/');
    if (slash) { *slash = 0; yb_fs_mkdirs(parent, YB_FS_SHARED, NULL); }
    free(parent);
    int rc;
    if (have) {   /* its branch is there: checked out again */
        char *add[] = { "git", "-c", "checkout.workers=0", "worktree", "add", j->path, j->branch, NULL };
        rc = yb_run_merged(j->repo, add, &out, 64u << 10);
    } else if (j->base && j->branch) {   /* from where it started */
        char *add[] = { "git", "-c", "checkout.workers=0", "worktree", "add", "--no-track", "-b", j->branch, j->path, j->base, NULL };
        rc = yb_run_merged(j->repo, add, &out, 64u << 10);
    } else rc = -1;
    if (rc != 0) { j->err = out && *out ? yb_strdup(out) : yb_strdup(YC_T("core-worktree-recreate-failed")); free(out); return; }
    free(out);
    for (int turn = j->turns; j->ckpt && turn >= 0; turn--) {   /* its newest checkpoint: what was not committed comes back too */
        char *ref = yb_printf("%s/%d", j->ckpt, turn);
        bool there = yc_git_ref_exists(j->repo, ref);
        if (there) { char *e = yc_git_restore(j->path, ref); free(e); }
        free(ref);
        if (there) break;
    }
}

static void re_after(void *u, bool ran) {
    re_job *j = u;
    yc_thread *t = yc_thread_get(j->thread);
    if (t && t->wt_id == j->wt) {
        t->wt_making = false;
        yc_term_folder_made(yc_root_of(t->worktree), ran && !j->err);
        if (ran && !j->err) {
            yc_res_folder_appeared(yc_root_of(t->worktree));   /* (as when made: listed and watched while it was gone) */
            wt_set(j->wt, YC_WT_READY, 0, NULL, NULL);
            set_state(t, YC_WT_READY, NULL);
            yc_emit_thread(t);
            yc_wt_settled(t, true);
        } else set_state(t, YC_WT_MISSING, j->err ? j->err : YC_T("core-worktree-recreate-failed"));
    }
    free(j->repo); free(j->path); free(j->branch); free(j->base); free(j->ckpt); free(j->err);
    free(j);
}

static void recreate(yc_thread *t) {
    yc_project *p = yc_project_get(t->project);
    if (!p || !t->worktree) return;
    re_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->thread = t->id;
    j->wt = t->wt_id;
    j->repo = yb_strdup(p->path);
    j->path = yb_strdup(t->worktree);
    j->branch = yb_strdup(t->branch);
    j->base = yb_strdup(t->wt_base);
    j->ckpt = yc_checkpoint_prefix(t);
    j->turns = t->turn;
    t->wt_making = true;
    set_state(t, YC_WT_PREPARING, NULL);
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_GIT, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .serial = j->repo, .seconds = WT_ADD_SECONDS },
             re_work, re_after, j);
}

/* a ready worktree whose folder went (looked at when a message is sent: the checkpoint finds it gone) */
void yc_wt_missing(yc_thread *t) {
    if (t->wt_id && t->wt_state == YC_WT_READY) set_state(t, YC_WT_MISSING, NULL);
}

/* ---- at start: the ready worktrees' folders still there? (IO, a stat each) ---- */

#define WT_CHECK_MAX 256   /* folders looked at once at start; more are found when a message is sent */

typedef struct { int n; int64_t thread[WT_CHECK_MAX]; char *path[WT_CHECK_MAX]; bool gone[WT_CHECK_MAX]; } check_job;

static void check_work(void *u) {
    check_job *j = u;
    for (int i = 0; i < j->n; i++) j->gone[i] = !yb_fs_exists(j->path[i]);
}

static void check_after(void *u, bool ran) {
    check_job *j = u;
    for (int i = 0; i < j->n; i++) {
        yc_thread *t = ran && j->gone[i] ? yc_thread_get(j->thread[i]) : NULL;
        if (t) yc_wt_missing(t);
        free(j->path[i]);
    }
    free(j);
}

static void check_folders(void) {
    check_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    for (yc_thread *t = CORE.threads; t && j->n < WT_CHECK_MAX; t = t->next)
        if (t->wt_id && t->wt_state == YC_WT_READY && t->worktree) { j->thread[j->n] = t->id; j->path[j->n++] = yb_strdup(t->worktree); }
    if (!j->n) { free(j); return; }
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND }, check_work, check_after, j);
}

/* ---- snapshots of deleted worktrees past WT_TRASH_DAYS: their refs go ---- */

typedef struct { int64_t id; char *ref, *repo; } trash_job;

static void trash_work(void *u) {
    trash_job *j = u;
    char *out = NULL;
    char *del[] = { "git", "update-ref", "-d", j->ref, NULL };
    yb_run_merged(j->repo, del, &out, 4096);
    free(out);
}

static void trash_after(void *u, bool ran) {
    trash_job *j = u;
    if (ran) yc_store_wt_trash(j->id, NULL);
    free(j->ref); free(j->repo); free(j);
}

static void expire_trash(void) {
    int64_t ids[WT_STARTUP_MAX];
    char *refs[WT_STARTUP_MAX], *repos[WT_STARTUP_MAX];
    int n = yc_store_wt_expired((int64_t)time(NULL) - WT_TRASH_DAYS * 86400, ids, refs, repos, WT_STARTUP_MAX);
    for (int i = 0; i < n; i++) {
        trash_job *j = calloc(1, sizeof *j);
        if (!j) abort();
        j->id = ids[i]; j->ref = refs[i]; j->repo = repos[i];
        yb_sched(&(yb_task_opts){ .lane = YC_LANE_GIT, .prio = YC_PRIO_BACKGROUND, .flags = YB_TASK_KEEP, .serial = j->repo }, trash_work, trash_after, j);
    }
}

/* ---- the storage page (step 6): a worktree by its row ---- */

/* deleted (its snapshot kept, as a thread's delete does): none of its threads may be working there */
bool yc_wt_delete_row(int64_t id, bool force_branch) {
    yc_wt_row r;
    if (!yc_store_wt_get(id, &r)) return false;
    yc_project *p = yc_project_get(r.project);
    bool busy = false;
    for (yc_thread *t = CORE.threads; t; t = t->next)
        busy |= (lives_in(t, id, r.path) || t->at_tree == id) && (t->status == TH_RUNNING || t->status == TH_STARTING || t->wt_state == YC_WT_PREPARING);
    const yc_tree *w = yc_tree_get(id);
    for (int i = 0; w && i < w->nlinks && !busy; i++) {   /* (one it is attached to at work: it may be in it, whatever it said last) */
        const yc_thread *t = yc_thread_get(w->links[i].thread);
        busy = t && (t->status == TH_RUNNING || t->status == TH_STARTING);
    }
    bool ok = p && r.managed && r.state == YC_WT_READY && !busy && !(w && w->busy);
    if (ok) del_start(&r, p->path, 0, force_branch);
    yc_wt_row_free(&r);
    return ok;
}

/* restored from its snapshot (deleted in the last WT_TRASH_DAYS): its branch checked out again (or made at the snapshot),
 * the snapshot's files put back */
typedef struct { int64_t id; char *repo, *path, *branch, *ref, *err; } restore_job;

static void restore_work(void *u) {
    restore_job *j = u;
    char *parent = yb_strdup(j->path);
    char *slash = strrchr(parent, '/');
    if (slash) { *slash = 0; yb_fs_mkdirs(parent, YB_FS_SHARED, NULL); }
    free(parent);
    char *out = NULL;
    char *prune[] = { "git", "worktree", "prune", NULL };
    yb_run(j->repo, prune, NULL, NULL, 0);
    char *full = yb_printf("refs/heads/%s", j->branch);
    bool have = j->branch && *j->branch && yc_git_ref_exists(j->repo, full);
    free(full);
    int rc;
    if (have) { char *add[] = { "git", "-c", "checkout.workers=0", "worktree", "add", j->path, j->branch, NULL }; rc = yb_run_merged(j->repo, add, &out, 64u << 10); }
    else { char *add[] = { "git", "-c", "checkout.workers=0", "worktree", "add", "--no-track", "-b", j->branch, j->path, j->ref, NULL }; rc = yb_run_merged(j->repo, add, &out, 64u << 10); }
    if (rc != 0) { j->err = out && *out ? yb_strdup(out) : yb_strdup(YC_T("core-worktree-recreate-failed")); free(out); return; }
    free(out);
    char *e = yc_git_restore(j->path, j->ref);   /* what was not committed when it was deleted */
    free(e);
}

static void restore_after(void *u, bool ran) {
    restore_job *j = u;
    if (ran && !j->err) {
        wt_set(j->id, YC_WT_READY, 0, NULL, NULL);
        for (yc_thread *t = CORE.threads; t; t = t->next) if (t->wt_id == j->id) { set_state(t, YC_WT_READY, NULL); yc_emit_thread(t); }
    } else if (j->err) yc_toast(j->err, 2);
    yc_res_invalidate((yc_rkey){ RK_STORAGE, 0, 0, NULL });
    free(j->repo); free(j->path); free(j->branch); free(j->ref); free(j->err);
    free(j);
}

bool yc_wt_restore_row(int64_t id) {
    yc_wt_row r;
    if (!yc_store_wt_get(id, &r)) return false;
    yc_project *p = yc_project_get(r.project);
    char *ref = yc_store_wt_trash_ref(id);
    bool ok = p && r.state == YC_WT_DELETED && ref && r.branch;
    if (ok) {
        restore_job *j = calloc(1, sizeof *j);
        if (!j) abort();
        j->id = id; j->repo = yb_strdup(p->path); j->path = yb_strdup(r.path); j->branch = yb_strdup(r.branch); j->ref = ref; ref = NULL;
        yb_sched(&(yb_task_opts){ .lane = YC_LANE_GIT, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .serial = j->repo, .seconds = WT_ADD_SECONDS },
                 restore_work, restore_after, j);
    }
    free(ref);
    yc_wt_row_free(&r);
    return ok;
}

/* ---- RK_WTCAN (worktree step 3): can a worktree be made from this folder; "" yes, else why not (a message id) ---- */
static int git_version_ok = -1;   /* 2.17 or later (worktree remove, worktree add --no-track); asked once, the pool's (a race: the same answer) */

char *yc_res_wtcan(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)key; (void)extra; (void)err;
    const char *why = NULL;
    if (git_version_ok < 0) {
        char *argv[] = { "git", "--version", NULL }, *out = NULL;
        int major = 0, minor = 0;
        if (yb_run(NULL, argv, NULL, &out, 256) == 0 && out) sscanf(out, "git version %d.%d", &major, &minor);
        free(out);
        git_version_ok = major > 2 || (major == 2 && minor >= 17);
    }
    if (!git_version_ok) why = YC_T("core-wt-old-git");
    char *out = NULL;
    char *rp[] = { "git", "rev-parse", "--is-bare-repository", "--absolute-git-dir", "--git-common-dir", NULL };
    if (!why && yb_run(root, rp, NULL, &out, 4096) == 0 && out) {
        char bare[16] = "", gd[2048] = "", cd[2048] = "";
        sscanf(out, "%15s %2047[^\n] %2047[^\n]", bare, gd, cd);
        char *cd_abs = cd[0] && !yb_path_absolute(cd) ? yb_printf("%s/%s", root, cd) : yb_strdup(cd);
        uv_fs_t a, b;   /* the same folder, links and ".." undone: the main one; else this is a linked worktree */
        bool ra = uv_fs_realpath(NULL, &a, gd, NULL) == 0, rb = uv_fs_realpath(NULL, &b, cd_abs, NULL) == 0;
        bool linked = ra && rb && strcmp(a.ptr, b.ptr);
        uv_fs_req_cleanup(&a);
        uv_fs_req_cleanup(&b);
        free(cd_abs);
        if (!strcmp(bare, "true")) why = YC_T("core-wt-bare");
        else if (linked) why = YC_T("core-wt-linked");
    } else if (!why) why = YC_T("core-wt-not-repo");
    free(out);
    if (!why) {
        char *hv[] = { "git", "rev-parse", "--verify", "--quiet", "HEAD", NULL }, *o = NULL;
        if (yb_run(root, hv, NULL, &o, 256) != 0) why = YC_T("core-wt-no-commit");
        free(o);
    }
    char *r = yb_strdup(why ? why : "");
    *n = strlen(r);
    return r;
}
