/* Git work on the thread pool (core/sched.h), so the core loop never waits on git.
 *
 * Work functions run on a pool thread and may only call yc_emit (thread
 * safe) and gitops; anything touching core state happens in the after-work
 * callback, back on the loop. Reads (diffs, branches) have a key, so a newer
 * request replaces one still waiting; what changes a repository is kept and
 * runs in order with the others on that repository (its serial key). */
#include "core/core_internal.h"
#include "core/fs/checkers.h"
#include "syntax/lint.h"
#include "syntax/syntax.h"
#include "core/git/gitops.h"
#include "core/git/turnback.h"
#include "core/git/turnfolders.h"
#include "os/proc.h"
#include "core/lanes.h"
#include "core/lead/leads.h"
#include "core/res.h"
#include "text/linediff.h"
#include "core/store.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct job job;
struct job {
    void (*work)(job *j);
    void (*after)(job *j);         /* on the loop; may be NULL */
    int kind, turn;
    int flags;                     /* commits: GIT_COMMIT_* */
    int seq;                       /* diffs: the UI's request, echoed in the events (0: the core's own reload) */
    int64_t project, thread;
    char *path, *a, *b, *message, *err;
    char *ns;                      /* its thread's checkpoint refs' prefix (yc_checkpoint_prefix), for the pool */
    char **argv;                   /* a commit message's writer, worked out on the loop (the agent catalog is the loop's) */
    void (*done)(int64_t thread, void *u);
    void *u;
};

static void run_work(void *u) { job *j = u; j->work(j); }

/* ran false: replaced by a newer request before it started; its after does not run */
static void git_work(job *j);

static void turn_end_work(job *j);
static void lint_free_u(void *u);

static void run_after(void *u, bool ran) {
    job *j = u;
    if (!ran && j->work == turn_end_work) { lint_free_u(j->u); j->u = NULL; }   /* (stopped at quitting: what it kept to check) */
    if (ran && j->after) j->after(j);
    if (!ran && j->work == git_work) {   /* dropped before it ran (CMD_GIT_CANCEL, quitting): the window waits for its answer */
        yc_msg *m = yc_msg_new(EV_GIT_DONE);
        m->project = j->project;
        m->thread = j->thread;
        m->i1 = 0;
        m->i2 = j->kind;
        m->s1 = yb_strdup(YC_T("core-git-cancelled-op"));
        yc_emit(m);
    }
    free(j->path); free(j->a); free(j->b); free(j->message); free(j->err); free(j->ns);
    yc_argv_free(j->argv);
    free(j);
}

static job *job_new(void (*work)(job *), void (*after)(job *)) {
    job *j = calloc(1, sizeof *j);
    j->work = work;
    j->after = after;
    return j;
}

#define NET_SECONDS 120.0        /* push, pull, fetch: the network, a server that is slow to answer */
#define SNAPSHOT_SECONDS 120.0   /* checkpoints and restores go over every file of the worktree */

static void job_start(job *j, int lane, int prio, unsigned flags, const char *key_kind, double seconds) {
    char *key = key_kind ? yb_printf("%s:%s", key_kind, j->path) : NULL;
    /* what changes the repository: one at a time, in order */
    const char *serial = flags & YB_TASK_KEEP ? j->path : NULL;
    char *tag = lane == YC_LANE_NET ? yb_printf("net:%s", j->path) : NULL;   /* C5: CMD_GIT_CANCEL stops it */
    yb_sched(&(yb_task_opts){ .lane = lane, .prio = prio, .flags = flags, .key = key, .serial = serial, .tag = tag, .seconds = seconds },
             run_work, run_after, j);
    free(key);
    free(tag);
}

void yc_job_git_cancel(const char *path) {
    char *tag = yb_printf("net:%s", path);
    yb_sched_cancel_tag(tag);
    free(tag);
}

static char *checkpoint_ref(const job *j, int turn) { return yb_printf("%s/%d", j->ns, turn); }

/* ---- the changes and one file's diff (resources, core/res.h) ---- */

#define COUNT_HUNKS 4096   /* blocks counted for a file's +/-; past them the counts are of the first ones */

/* refs "a \t b" (a turn's two checkpoints) into *a and *b, both NULL (the working tree), or b alone: "a \t" (an attached
 * worktree: its files against the commit a, where it began) */
static void split_refs(const char *extra, char **a, char **b) {
    *a = *b = NULL;
    const char *tab = extra ? strchr(extra, '\t') : NULL;
    if (!tab) return;
    *a = yb_strndup(extra, (size_t)(tab - extra));
    if (tab[1]) *b = yb_strdup(tab + 1);
}

/* a changed file: status \t added \t removed \t staged \t path, the counts as the diff view shows them (linediff.c) */
static void count_file(void *u, const char *path, char status, const char *old_text, const char *new_text, const char *index_text) {
    yb_buf *b = u;
    int added = 0, removed = 0;
    if (strcmp(old_text, "(binary file)") && strcmp(new_text, "(binary file)")) {
        yb_hunk *h = malloc(sizeof *h * COUNT_HUNKS);
        if (!h) abort();
        int k = yb_line_diff(old_text, strlen(old_text), new_text, strlen(new_text), true, h, COUNT_HUNKS);
        for (int i = 0; i < k && i < COUNT_HUNKS; i++) { added += h[i].new_count; removed += h[i].old_count; }
        free(h);
    }
    char head[64];
    yb_snprintf(head, sizeof head, "%c\t%d\t%d\t%d\t", status, added, removed, index_text != NULL);
    yb_buf_puts(b, head);
    yb_buf_puts(b, path);
    yb_buf_append(b, "\n", 1);
}

/* RK_CHANGES: the files changed, a line each (count_file); the texts are not kept: RK_DIFFFILE has a file's */
char *yc_res_changes(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)key;
    char *a, *b;
    split_refs(extra, &a, &b);
    yb_buf out = { 0 };
    char *e = a && !b ? yc_git_changes_since(root, a, count_file, &out) : a ? yc_git_changes_between(root, a, b, count_file, &out) : yc_git_changes(root, count_file, &out);
    free(a);
    free(b);
    if (e) { yb_buf_free(&out); *err = e; return NULL; }
    *n = out.len;
    return out.len ? yb_buf_take(&out) : yb_strdup("");
}

/* RK_DIFFFILE: "old \t new \t staged" lengths (-1: none), a newline, then the three texts, each ended by a NUL */
char *yc_res_difffile(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)err;
    char *a, *b, *old_text, *new_text, *index_text;
    split_refs(extra, &a, &b);
    yc_git_file(root, a, b, key.path ? key.path : "", &old_text, &new_text, &index_text);
    free(a);
    free(b);
    yb_buf out = { 0 };
    char head[96];
    yb_snprintf(head, sizeof head, "%lld\t%lld\t%lld\n", old_text ? (long long)strlen(old_text) : -1LL, new_text ? (long long)strlen(new_text) : -1LL,
             index_text ? (long long)strlen(index_text) : -1LL);
    yb_buf_puts(&out, head);
    const char *texts[3] = { old_text, new_text, index_text };
    for (int i = 0; i < 3; i++) {   /* each ended by a NUL: the UI's copy points into the data */
        if (texts[i]) yb_buf_puts(&out, texts[i]);
        yb_buf_append(&out, "", 1);
    }
    free(old_text);
    free(new_text);
    free(index_text);
    *n = out.len;
    return yb_buf_take(&out);
}

/* RK_DIFFIMAGE: a picture before and after (proto/msg.h) */
char *yc_res_diffimage(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    const char *path = key.path ? key.path : "";
    if (!*path || !yc_safe_rel(path)) { *err = yb_strdup(YC_T("core-outside")); return NULL; }
    char *a, *b, *side[2] = { NULL, NULL };
    size_t len[2] = { 0, 0 };
    int kind[2];
    split_refs(extra, &a, &b);
    for (int i = 0; i < 2; i++) {
        size_t got = 0;
        int why;
        char *wrong = NULL;
        uint8_t *bytes = yc_git_bytes(root, i ? b : a ? a : "HEAD", path, YC_IMAGE_FILE_MAX, &got, &why);
        if (bytes) side[i] = yc_image_blob(bytes, got, YC_DIFFIMAGE_SIDE, &len[i], &wrong);   /* (takes the bytes) */
        else if (why != YC_BYTES_NONE) wrong = yb_strdup(why == YC_BYTES_LARGE ? YC_T("core-image-too-large") : YC_T("core-unreadable"));
        if (wrong) { side[i] = wrong; len[i] = strlen(wrong); }
        kind[i] = wrong ? YC_DIFFIMAGE_WHY : side[i] ? YC_DIFFIMAGE_PICTURE : YC_DIFFIMAGE_NONE;
    }
    free(a);
    free(b);
    char head[96];
    size_t hn = (size_t)yb_snprintf(head, sizeof head, "%d\t%zu\t%d\t%zu\n", kind[0], len[0], kind[1], len[1]);
    char *out = malloc(hn + len[0] + len[1] + 1);
    if (!out) { free(side[0]); free(side[1]); *err = yb_strdup(YC_T("core-image-too-large")); return NULL; }
    memcpy(out, head, hn);
    if (len[0]) memcpy(out + hn, side[0], len[0]);
    if (len[1]) memcpy(out + hn + len[0], side[1], len[1]);
    *n = hn + len[0] + len[1];
    out[*n] = 0;
    free(side[0]);
    free(side[1]);
    return out;
}

/* a repository changed (a commit, a stage, files put back): its git resources are computed again */
static void git_changed(const char *repo);
void yc_git_changed_at(const char *repo) { git_changed(repo); }

static void git_changed(const char *repo) {
    int64_t root = yc_root_of(repo);
    int kinds[] = { RK_GITSTATUS, RK_CHANGES, RK_DIFFFILE, RK_DIFFIMAGE, RK_MARKS, RK_REPOS, RK_BLAME, RK_TREE };
    for (size_t i = 0; i < sizeof kinds / sizeof kinds[0]; i++) yc_res_invalidate_root(kinds[i], root);
    yc_lead_git_moved(root);   /* plan 30: something of a list may be merged */
}

/* ---- commit and push ---- */

#define MESSAGE_DIFF (24u << 10)   /* the diff a commit message is written from, cut there */

/* what a commit of these paths (one a line; NULL every change) would hold: the staged diff, else the working tree's */
static char *commit_diff(const char *repo, const char *paths) {
    char *out = NULL;
    char *staged[] = { "git", "diff", "--cached", "--stat", "-p", NULL };
    if (!paths) yb_run(repo, staged, NULL, &out, 4u << 20);   /* (files asked for: those, as the commit takes them) */
    if (out && *out) return out;
    free(out);
    out = NULL;
    char *argv[72] = { "git", "--literal-pathspecs", "diff", "HEAD", "--stat", "-p", "--" };
    int n = 7;
    char *copy = paths ? yb_strdup(paths) : NULL;
    for (char *p = copy ? strtok(copy, "\n") : NULL; p && n < 70; p = strtok(NULL, "\n")) argv[n++] = p;
    argv[n] = NULL;
    yb_run(repo, argv, NULL, &out, 4u << 20);
    /* and the new files git does not follow yet (a diff leaves them out): their start */
    char *others[72] = { "git", "--literal-pathspecs", "ls-files", "--others", "--exclude-standard", "--" }, *list = NULL;
    int k = 6;
    for (int i = 7; i < n && k < 70; i++) others[k++] = argv[i];
    others[k] = NULL;
    yb_run(repo, others, NULL, &list, 1u << 20);
    yb_buf b = { 0 };
    if (out) yb_buf_puts(&b, out);
    int files = 0;
    for (char *p = list ? strtok(list, "\n") : NULL; p && files < 20; p = strtok(NULL, "\n"), files++) {
        char *path = yb_printf("%s/%s", repo, p), head[2048];
        FILE *f = fopen(path, "rb");
        size_t got = f ? fread(head, 1, sizeof head - 1, f) : 0;
        if (f) fclose(f);
        head[got] = 0;
        yb_buf_puts(&b, "\nNew file ");
        yb_buf_puts(&b, p);
        yb_buf_puts(&b, ":\n");
        yb_buf_puts(&b, head);
        free(path);
    }
    free(list);
    free(out);
    free(copy);
    return b.len ? yb_buf_take(&b) : (yb_buf_free(&b), NULL);
}

/* the writer's answer as a commit message: no fences, no blank lines around it */
static char *clean_message(char *s) {
    if (!s) return NULL;
    char *p = s;
    while (*p == ' ' || *p == '\n' || *p == '\r') p++;
    if (!strncmp(p, "```", 3)) { p = strchr(p, '\n'); p = p ? p + 1 : s + strlen(s); }
    char *out = yb_strdup(p);
    free(s);
    size_t n = strlen(out);
    while (n && (out[n - 1] == '\n' || out[n - 1] == ' ' || out[n - 1] == '\r')) out[--n] = 0;
    if (n >= 3 && !strcmp(out + n - 3, "```")) { out[n - 3] = 0; n -= 3; while (n && out[n - 1] == '\n') out[--n] = 0; }
    return out;
}

#define MESSAGE_ASK "Write a git commit message for the change below: a subject line of at most 72 characters in the imperative mood, " \
    "then, when the change needs it, a blank line and a few short lines saying what changed and why. " \
    "Reply with the commit message only, no quotes or code fences.\n\n"

/* on the pool: the prompt for the change (its diff, cut at MESSAGE_DIFF); NULL and *err when there is nothing to say */
static char *message_prompt(job *j, char **err) {
    char *diff = commit_diff(j->path, j->a);
    if (!diff || !*diff) { free(diff); *err = yb_strdup(YC_T("core-message-nothing")); return NULL; }
    if (strlen(diff) > MESSAGE_DIFF) { size_t n = MESSAGE_DIFF; while (n && ((unsigned char)diff[n] & 0xC0) == 0x80) n--; diff[n] = 0; }
    char *p = yb_printf("%s%s", MESSAGE_ASK, diff);
    free(diff);
    return p;
}

/* the tests' stand-in writer (YCODE_TEXT_CMD), run here on the pool */
static char *write_message(job *j, char **summary) {
    char *diff = commit_diff(j->path, j->a);
    if (!diff || !*diff) { free(diff); return yb_strdup(YC_T("core-message-nothing")); }
    if (strlen(diff) > MESSAGE_DIFF) { size_t n = MESSAGE_DIFF; while (n && ((unsigned char)diff[n] & 0xC0) == 0x80) n--; diff[n] = 0; }
    char *path = yb_printf("%s/commit-message-%p.txt", CORE.data_dir, (void *)j);
    yb_fs_part parts[2] = { { MESSAGE_ASK, strlen(MESSAGE_ASK) }, { diff, strlen(diff) } };
    bool wrote = yb_fs_write_atomic_parts(path, parts, 2, YB_FS_FILE_PRIVATE, NULL);
    free(diff);
    if (!wrote) { free(path); return yb_strdup(YC_T("core-message-failed")); }
    char *out = NULL;
    /* run in an empty folder of ycode's (the diff is in the prompt): not the repository's CLAUDE.md, AGENTS.md (TR9) */
    char *dd = yb_data_dir(), *cwd = yb_printf("%s/agents/commit-message", dd);
    free(dd);
    int rc = yb_fs_mkdirs(cwd, YB_FS_SHARED, NULL) ? yb_run_stdin(cwd, j->argv, path, &out, 64u << 10) : -1;
    free(cwd);
    yb_fs_remove(path, NULL);
    free(path);
    out = clean_message(out);
    if (rc != 0 || !out || !*out) { free(out); return yb_strdup(YC_T("core-message-failed")); }
    *summary = out;
    return NULL;
}

/* the tests' stand-in for the writer (YCODE_TEXT_CMD): run on the pool; NULL: the person's text task writes it (AP8) */
static char **message_writer(void) {
    const char *test = getenv("YCODE_TEXT_CMD");
    if (!test || !*test) return NULL;
    char **argv = calloc(12, sizeof(char *));
    if (!argv) abort();
#ifdef _WIN32   /* (Git for Windows' sh, found on the PATH) */
    argv[0] = yb_strdup("sh"); argv[1] = yb_strdup("-c"); argv[2] = yb_strdup(test);
#else
    argv[0] = yb_strdup("/bin/sh"); argv[1] = yb_strdup("-c"); argv[2] = yb_strdup(test);
#endif
    return argv;
}

/* ---- a commit message by a text job (api-client.md AP8): the agent chosen for text tasks (a CLI, or asked directly) ---- */

typedef struct { int64_t project, root; uint64_t job; } msg_job;

static void message_done(msg_job *w, bool ok, char *text) {
    yc_msg *m = yc_msg_new(EV_GIT_DONE);
    m->project = w->project;
    m->thread = w->root;
    m->i1 = ok;
    m->i2 = CMD_GIT_MESSAGE;
    m->s1 = text;
    yc_emit(m);
    free(w);
}

static void on_message_text(void *u, int what, const char *text, size_t n, bool cut) {
    (void)cut;
    msg_job *w = u;
    if (what == YC_TEXTJOB_DELTA) return;
    if (what == YC_TEXTJOB_DONE) {
        char *msg = clean_message(yb_strndup(text, n));
        if (msg && *msg) { message_done(w, true, msg); return; }
        free(msg);
        message_done(w, false, yb_strdup(YC_T("core-message-failed")));
        return;
    }
    message_done(w, false, n ? yb_strndup(text, n) : yb_strdup(YC_T("core-message-failed")));
}

static void message_by_text_job(job *j) {
    msg_job *w = calloc(1, sizeof *w);
    if (!w) abort();
    w->project = j->project;
    w->root = j->thread;
    char *agent, *model, *effort;
    const char *why = yc_translate_pick(&agent, &model, &effort);   /* (the same choice as the translation's: text tasks') */
    if (why) { message_done(w, false, yb_strdup(YC_T("core-message-no-agent"))); return; }
    yc_textjob_req r = { agent, model, effort, "You write git commit messages.", j->b, "commit-message", 16u << 10 };
    w->job = yc_textjob_start(&r, on_message_text, w);
    free(agent); free(model); free(effort);
    if (!w->job) message_done(w, false, yb_strdup(YC_T("core-message-failed")));
}

static bool uses_network(const job *j) {
    return j->kind == CMD_GIT_PUSH || j->kind == CMD_GIT_PULL || j->kind == CMD_GIT_FETCH || (j->kind == CMD_GIT_MESSAGE && j->argv) || j->kind == CMD_GIT_PR ||
           (j->kind == CMD_GIT_COMMIT && (j->flags & GIT_COMMIT_PUSH));
}

static void git_work(job *j) {
    char *summary = NULL, *err = NULL;
    if (j->kind == CMD_GIT_COMMIT) {
        bool amend = j->flags & GIT_COMMIT_AMEND;
        err = yc_git_commit(j->path, j->message, j->a, amend, &summary);
        if (!err && summary && !(j->flags & GIT_COMMIT_PUSH)) { char *s = yc_t("core-committed-as", summary, NULL); free(summary); summary = s; }
        if (!err && (j->flags & GIT_COMMIT_PUSH)) {   /* and push: the commit's summary, then the push's outcome */
            err = yc_git_push(j->path);
            if (!err) { char *both = yc_t("core-committed-pushed", summary ? summary : "", NULL); free(summary); summary = both; }
        }
    } else if (j->kind == CMD_GIT_DISCARD) {
        err = yc_git_discard(j->path, j->a);
        if (!err) summary = yc_t("core-discarded", j->a, NULL);
    } else if (j->kind == CMD_GIT_SWITCH) {
        err = yc_git_switch(j->path, j->a, j->flags);
        if (!err) { j->b = yc_git_branch(j->path); summary = yc_t("core-on-branch", j->b ? j->b : j->a, NULL); }
    } else if (j->kind == CMD_GIT_PULL) {
        err = yc_git_pull(j->path);
        if (!err) summary = yb_strdup(YC_T("core-pulled"));
    } else if (j->kind == CMD_GIT_FETCH) {
        err = yc_git_fetch(j->path);
        if (!err) summary = yb_strdup(YC_T("core-fetched"));
    } else if (j->kind == CMD_GIT_MESSAGE) {
        if (!j->argv) {   /* the prompt only: a text job writes it, on the loop (git_after) */
            j->b = message_prompt(j, &err);
            if (j->b) return;
        } else err = write_message(j, &summary);
    } else if (j->kind == CMD_GIT_PR) {   /* the page to create it on, filled from the commits: the person confirms it there */
        char *argv[] = { "gh", "pr", "create", "--fill", "--web", NULL }, *out = NULL;
        int rc = yb_run_merged(j->path, argv, &out, 64u << 10);
        if (rc != 0) err = out && *out ? yb_strdup(out) : yb_strdup(YC_T("core-pr-failed"));
        else summary = yb_strdup(YC_T("core-pr-opened"));
        free(out);
    } else err = yc_git_push(j->path);
    yc_msg *m = yc_msg_new(EV_GIT_DONE);
    m->project = j->project;
    m->thread = j->thread;
    m->i1 = err == NULL;
    m->i2 = j->kind;
    m->s1 = err ? err : summary ? summary : yb_strdup(j->kind == CMD_GIT_COMMIT ? YC_T("core-committed") : YC_T("core-pushed"));
    if (err) free(summary);
    yc_emit(m);
}

/* after a switch, on the loop: every thread on that folder (the project's own, or a worktree's)
 * shows the branch it is on now */
static void git_after(job *j) {
    if (j->kind == CMD_GIT_MESSAGE) { if (!j->argv && j->b) message_by_text_job(j); return; }
    yc_res_invalidate_root(RK_BRANCHES, yc_root_of(j->path));   /* a commit, a switch, a pull or fetch: other branches, other counts */
    git_changed(j->path);
    if (j->kind != CMD_GIT_SWITCH || !j->b) return;
    for (yc_thread *t = CORE.threads; t; t = t->next)   /* a folder with no thread: the UI reads it from its branch list (RK_BRANCHES) */
        if (!strcmp(yc_thread_cwd(t), j->path)) {
            free(t->branch);
            t->branch = yb_strdup(j->b);
            yc_emit_thread(t);
        }
}

/* ---- resources (core/res.h): a root's branches, its repositories and worktrees ---- */

char *yc_res_branches(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)extra;
    (void)err; (void)key;
    char *s = yc_git_branches(root, err);   /* NULL: not a repository (an empty list), or failed (*err, A4) */
    if (!s && *err) return NULL;
    if (!s) s = yb_strdup("");
    *n = strlen(s);
    return s;
}

char *yc_res_repos(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)err; (void)key;
    /* whose each is: the registered ones (the database), then the threads' (extra: yc_wt_paths_extra), some not registered */
    char *known = yc_store_wt_known();
    char *all = yb_printf("%s%s", known ? known : "", extra ? extra : "");
    char *repos = yc_git_repos(root), *trees = yc_git_worktrees(root, all);
    char *s = yb_printf("%s--\n%s", repos ? repos : "", trees ? trees : "");
    free(known);
    free(all);
    free(repos);
    free(trees);
    *n = strlen(s);
    return s;
}

void yc_job_git(int kind, int64_t project, int64_t root, const char *path, const char *message, const char *paths, int flags) {
    job *j = job_new(git_work, git_after);
    j->kind = kind;
    j->project = project;
    j->thread = root;   /* EV_GIT_DONE's: the root it was done in */
    j->flags = flags;
    j->path = yb_strdup(path);
    /* amending with no message keeps the last one's */
    j->message = message && *message ? yb_strdup(message) : (flags & GIT_COMMIT_AMEND) ? NULL : yb_strdup("Changes from ycode");
    j->a = paths && *paths ? yb_strdup(paths) : NULL;
    if (kind == CMD_GIT_MESSAGE) j->argv = message_writer();
    bool net = uses_network(j);
    job_start(j, net ? YC_LANE_NET : YC_LANE_GIT, YC_PRIO_VISIBLE, YB_TASK_KEEP, NULL, net ? NET_SECONDS : 0);
}

/* ---- staging a file's hunks ---- */

static void stage_work(job *j) {
    j->err = yc_git_stage_text(j->path, j->a, j->b, CORE.data_dir);
}

static void stage_after(job *j) {
    if (j->err) yc_toast(j->err, 2);
    git_changed(j->path);   /* the Git view sees what is staged now */
}

void yc_job_stage(int64_t project, const char *repo, const char *path, const char *text) {
    job *j = job_new(stage_work, stage_after);
    j->project = project;
    j->path = yb_strdup(repo);
    j->a = yb_strdup(path);
    j->b = text ? yb_strdup(text) : NULL;
    job_start(j, YC_LANE_GIT, YC_PRIO_VISIBLE, YB_TASK_KEEP, NULL, 0);
}

/* ---- checkpoints ---- */

static void emit_checkpoints(yc_thread *t);

/* K2: the folder's long-lived index (by its path's hash): git hashes only what changed since the last one */
char *yc_checkpoint_index(const char *path) {
    unsigned h = 2166136261u;
    for (const char *p = path; *p; p++) { h ^= (unsigned char)*p; h *= 16777619u; }
    char *dir = yb_printf("%s/checkpoint-index", CORE.data_dir);
    yb_fs_mkdirs(dir, YB_FS_SHARED, NULL);
    char *idx = yb_printf("%s/%08x.index", dir, h);
    free(dir);
    return idx;
}

static void checkpoint_work(job *j) {
    if (!yb_fs_exists(j->path)) { j->kind = -1; j->err = yb_strdup(YC_T("core-folder-gone")); return; }   /* a worktree's that went */
    if (!yc_git_is_repo(j->path)) { j->err = yb_strdup(YC_T("core-wt-not-repo")); return; }
    char *ref = checkpoint_ref(j, j->turn);
    char *idx = yc_checkpoint_index(j->path);
    j->err = yc_git_checkpoint(j->path, ref, idx, true);
    j->a = ref;
    free(idx);
}

static void checkpoint_after(job *j) {
    yc_thread *t = yc_thread_get(j->thread);
    if (t && j->kind == -1) yc_wt_missing(t);   /* its message then waits for it (core.c) */
    if (t && !j->err) {
        yc_store_put_checkpoint(t->id, j->turn, j->a);
        emit_checkpoints(t);
        /* a turn's diff needs both its checkpoints: one asked before this one was there is computed again */
        yc_res_invalidate((yc_rkey){ RK_CHANGES, t->id, j->turn, NULL });
        yc_res_invalidate((yc_rkey){ RK_CHANGES, t->id, j->turn + 1, NULL });
    }
    if (j->done) j->done(j->thread, j->u);
}

void yc_job_checkpoint(yc_thread *t, int turn, void (*done)(int64_t thread, void *u), void *u) {
    job *j = job_new(checkpoint_work, checkpoint_after);
    j->thread = t->id;
    j->ns = yc_checkpoint_prefix(t);
    j->turn = turn;
    j->path = yb_strdup(yc_thread_cwd(t));
    j->done = done;
    j->u = u;
    /* the one before a turn holds the prompt back: it goes first */
    job_start(j, YC_LANE_GIT, done ? YC_PRIO_VISIBLE : YC_PRIO_BACKGROUND, YB_TASK_KEEP, NULL, SNAPSHOT_SECONDS);
}

/* ---- after a turn: its checkpoint, then what it changed ---- */

/* lint step 3: the problems a turn brought into its files: ycode's checks of the file after the turn, less those its
 * text had before (a problem is the same when its rule and its line's text are: lines move). LINT_FILES files at most,
 * LINT_SECONDS of the pool together; YC_REVIEW_LIST_MAX listed ("path \t line \t rule \t level \t arg \t code") */
#define LINT_FILES 50
#define LINT_SECONDS 20.0
#define LINT_CAP 64

/* V4: the files of a turn kept from its counts (GITW) for its checks (BULK), so the repository's next checkpoint does not
 * wait for them: LINT_FILES at most, LINT_BYTES of text together (past it the rest is not checked) */
#define LINT_BYTES (16u << 20)
typedef struct { char *path, *old_text, *new_text; } lint_file;
typedef struct {
    lint_file f[LINT_FILES];
    int n;
    size_t bytes;
    int64_t thread;
    int turn, files, added, removed, problems;
    char *root, *list;
} lint_job;

typedef struct { int files, added, removed, problems, linted; double t0; yb_buf list; const char *root; lint_job *keep; } turn_count;

static void line_of(const char *text, uint32_t line, const char **s, size_t *n) {   /* a line's text, its leading blanks off */
    const char *p = text;
    for (uint32_t i = 0; i < line && p; i++) { p = strchr(p, '\n'); if (p) p++; }
    if (!p) { *s = ""; *n = 0; return; }
    while (*p == ' ' || *p == '\t') p++;
    size_t k = strcspn(p, "\r\n");
    *s = p;
    *n = k;
}

static void turn_problems(turn_count *c, const char *path, const char *old_text, const char *new_text) {
    if (c->linted >= LINT_FILES || yb_now() - c->t0 > LINT_SECONDS) return;
    size_t nn = strlen(new_text), on = strlen(old_text);
    if (nn > YB_LINT_MAX_BYTES) return;
    c->linted++;
    const yb_syn_set *syn = yc_core_syn_hold();   /* Y5: lang is used only until the drop below */
    const yb_language *lang = yb_syn_set_detect(syn, path, NULL);
    yb_problem *now = malloc(sizeof *now * LINT_CAP), *was = malloc(sizeof *was * LINT_CAP);
    if (!now || !was) abort();   /* small: fatal when it fails */
    int k = yb_lint(new_text, nn, lang, path, now, LINT_CAP), w = on <= YB_LINT_MAX_BYTES ? yb_lint(old_text, on, lang, path, was, LINT_CAP) : 0;
    if (c->root) {   /* lint step 5: references to files that are not there (the old text's against the same disk: only new ones count) */
        k += yc_check_refs(c->root, path, new_text, nn, lang, now + k, LINT_CAP - k);
        if (on <= YB_LINT_MAX_BYTES) w += yc_check_refs(c->root, path, old_text, on, lang, was + w, LINT_CAP - w);
    }
    yc_core_syn_drop(syn);
    for (int i = 0; i < k; i++) {
        if (now[i].level > YB_PROB_WARNING) continue;   /* TODOs are not the turn's problems */
        const char *ls;
        size_t ln;
        line_of(new_text, now[i].line, &ls, &ln);
        bool before = false;
        for (int j = 0; j < w && !before; j++) {
            if (was[j].rule != now[i].rule) continue;
            const char *os;
            size_t oln;
            line_of(old_text, was[j].line, &os, &oln);
            before = oln == ln && !memcmp(os, ls, ln);
        }
        if (before) continue;
        c->problems++;
        if (c->problems > YC_REVIEW_LIST_MAX) continue;
        size_t cl = yb_utf8_cut(ls, ln, 120);
        char *row = yb_printf("%s\t%u\t%d\t%d\t%s\t%.*s\n", path, now[i].line, now[i].rule, now[i].level, now[i].arg, (int)cl, ls);
        for (char *q = row; *q && q[1]; q++) if (*q == '\n') *q = ' ';   /* one line a problem */
        yb_buf_puts(&c->list, row);
        free(row);
    }
    free(now);
    free(was);
}

static void count_turn_file(void *u, const char *path, char status, const char *old_text, const char *new_text, const char *index_text) {
    (void)status; (void)index_text;
    turn_count *c = u;
    c->files++;
    if (!strcmp(old_text, "(binary file)") || !strcmp(new_text, "(binary file)")) return;
    if (status != 'D' && c->keep && c->keep->n < LINT_FILES) {   /* checked later, on BULK (lint_work) */
        size_t on = strlen(old_text), nn = strlen(new_text);
        lint_job *lj = c->keep;
        if (nn <= YB_LINT_MAX_BYTES && lj->bytes + on + nn <= LINT_BYTES) {
            lj->f[lj->n++] = (lint_file){ yb_strdup(path), yb_strdup(old_text), yb_strdup(new_text) };
            lj->bytes += on + nn;
        }
    }
    yb_hunk *h = malloc(sizeof *h * COUNT_HUNKS);
    if (!h) abort();
    int k = yb_line_diff(old_text, strlen(old_text), new_text, strlen(new_text), true, h, COUNT_HUNKS);
    for (int i = 0; i < k && i < COUNT_HUNKS; i++) { c->added += h[i].new_count; c->removed += h[i].old_count; }
    free(h);
}

/* the snapshot as checkpoint_work takes it, then the turn's two checkpoints compared (the counts in
 * j->flags, j->seq, j->kind: files, added, removed) */
static void turn_end_work(job *j) {
    checkpoint_work(j);
    if (j->err || j->turn < 1) return;
    char *before = checkpoint_ref(j, j->turn - 1);
    turn_count c = { 0 };
    c.t0 = yb_now();
    c.root = j->path;
    c.keep = calloc(1, sizeof *c.keep);
    if (!c.keep) abort();
    j->u = c.keep;   /* turn_end_after's */
    if (yc_git_ref_exists(j->path, before)) {
        char *e = yc_git_changes_between(j->path, before, j->a, count_turn_file, &c);
        free(e);   /* not counted: nothing waits for review */
    }
    free(before);
    j->flags = c.files;
    j->seq = c.added;
    j->kind = c.removed;   /* (its problems: lint_work's, on BULK) */
}

static void lint_free(lint_job *lj) {
    if (!lj) return;
    for (int i = 0; i < lj->n; i++) { free(lj->f[i].path); free(lj->f[i].old_text); free(lj->f[i].new_text); }
    free(lj->root);
    free(lj->list);
    free(lj);
}

static void lint_free_u(void *u) { lint_free(u); }

/* a turn that changed files waits for review, unless another one started meanwhile */
void yc_job_review(int64_t thread, int turn, int files, int added, int removed, int problems, const char *list) {
    yc_thread *t = yc_thread_get(thread);
    if (t && files > 0 && t->turn == turn && t->status != TH_RUNNING && t->status != TH_STARTING)
        yc_set_review_list(t, &(yc_review){ turn, files, added, removed, problems }, list);
}

static void set_review(int64_t thread, int turn, int files, int added, int removed, int problems, const char *list) {
    if (!yc_turns_own(thread, turn, files, added, removed, problems, list)) yc_job_review(thread, turn, files, added, removed, problems, list);
}

static void lint_work(void *u) {
    lint_job *lj = u;
    turn_count c = { 0 };
    c.t0 = yb_now();
    c.root = lj->root;
    for (int i = 0; i < lj->n; i++) turn_problems(&c, lj->f[i].path, lj->f[i].old_text, lj->f[i].new_text);
    lj->problems = c.problems;
    lj->list = c.list.len ? yb_buf_take(&c.list) : NULL;
    yb_buf_free(&c.list);
}

static void lint_after(void *u, bool ran) {   /* not run (quitting): the review without its problems */
    lint_job *lj = u;
    set_review(lj->thread, lj->turn, lj->files, lj->added, lj->removed, ran ? lj->problems : 0, ran ? lj->list : NULL);
    lint_free(lj);
}

static void turn_end_after(job *j) {
    checkpoint_after(j);
    lint_job *lj = j->u;
    j->u = NULL;
    if (j->err || j->flags <= 0 || !lj) { lint_free(lj); set_review(j->thread, j->turn, 0, 0, 0, 0, NULL); return; }
    if (!lj->n) { set_review(j->thread, j->turn, j->flags, j->seq, j->kind, 0, NULL); lint_free(lj); return; }
    lj->thread = j->thread;
    lj->turn = j->turn;
    lj->files = j->flags;
    lj->added = j->seq;
    lj->removed = j->kind;
    lj->root = yb_strdup(j->path);
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_BULK, .prio = YC_PRIO_BACKGROUND, .seconds = LINT_SECONDS + 5 }, lint_work, lint_after, lj);
}

void yc_job_turn_end(yc_thread *t, int turn) {
    job *j = job_new(turn_end_work, turn_end_after);
    j->thread = t->id;
    j->ns = yc_checkpoint_prefix(t);
    j->turn = turn;
    j->path = yb_strdup(yc_thread_cwd(t));
    job_start(j, YC_LANE_GIT, YC_PRIO_BACKGROUND, YB_TASK_KEEP, NULL, SNAPSHOT_SECONDS);
}

/* the turns that have both their checkpoints, for the UI's turn picker and revert */
static void emit_checkpoints(yc_thread *t) { yc_emit_checkpoints(t); }

static void restore_work(job *j) {
    j->err = yc_git_restore(j->path, j->a);
}

static void restore_after(job *j) {
    yc_toast(j->err ? j->err : YC_T("core-restored"), j->err ? 2 : 1);

    git_changed(j->path);
}

void yc_job_restore(yc_thread *t, int turn) {
    job *j = job_new(restore_work, restore_after);
    j->thread = t->id;
    j->turn = turn;
    j->path = yb_strdup(yc_thread_cwd(t));
    j->ns = yc_checkpoint_prefix(t);
    j->a = checkpoint_ref(j, turn);
    job_start(j, YC_LANE_GIT, YC_PRIO_VISIBLE, YB_TASK_KEEP, NULL, SNAPSHOT_SECONDS);
}

/* ---- a thread's checkpoint refs, gone with it (B1) ---- */

static void drop_refs_work(job *j) {
    char *tmp = yb_printf("%s/drop-refs-%lld.txt", CORE.data_dir, (long long)j->thread);
    yc_refs_drop(j->path, j->ns, tmp);
    free(tmp);
}

void yc_job_drop_refs(yc_thread *t, const char *repo) {
    job *j = job_new(drop_refs_work, NULL);
    j->thread = t->id;
    j->path = yb_strdup(repo);
    j->ns = yc_checkpoint_prefix(t);
    job_start(j, YC_LANE_GIT, YC_PRIO_BACKGROUND, YB_TASK_KEEP, NULL, 0);
}
