/* The Git view's other parts, after Winc's (crates/winc-app/src/view/git/commit/others.rs,
 * worktrees.rs, Apache-2.0): the git repositories inside a folder besides its own, and a
 * repository's worktrees. Blocking: the thread pool runs them (jobs.c). */
#include "core/git/gitops.h"
#include "core/git/wtparse.h"
#include "os/proc.h"
#include "base/util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>

#define MAX_REPOS 32
#define MAX_DEPTH 4
#define MAX_DIRS 3000
#define MAX_FILES 50              /* a repository's changed files listed */

static bool skip_dir(const char *name) {
    static const char *const names[] = { "node_modules", "target", "dist", "build", "venv", "__pycache__" };
    if (name[0] == '.') return true;   /* .git, .venv, .cache... */
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) if (!strcmp(name, names[i])) return true;
    return false;
}

static bool has_git(const char *dir) {
    char *p = yb_printf("%s/.git", dir);
    uv_fs_t req;
    bool yes = uv_fs_stat(NULL, &req, p, NULL) == 0;   /* a folder, or a file (a worktree, a submodule) */
    uv_fs_req_cleanup(&req);
    free(p);
    return yes;
}

typedef struct { yb_buf *out; const char *root; int repos, dirs; } walk;

static void add_repo(walk *w, const char *abs, const char *rel) {
    char *branch = yc_git_branch(abs);
    char *st = NULL;
    size_t n = 0;
    char *stv[] = { "git", "status", "--porcelain=v1", "-z", "--untracked-files=all", NULL };
    if (yb_run_bytes(abs, stv, &st, &n, 4u << 20) != 0) { free(st); st = NULL; n = 0; }
    static yc_git_entry e[2000];
    int k = st ? yc_git_parse_status(st, n, e, 2000) : 0;
    char *line = yb_printf("R\t%s\t%s\t%d\n", rel, branch ? branch : "", k);
    yb_buf_puts(w->out, line);
    free(line);
    for (int i = 0; i < k && i < MAX_FILES; i++) {
        if (strchr(e[i].path, '\t') || strchr(e[i].path, '\n')) continue;
        char *f = yb_printf("F\t%c\t%s\n", e[i].change, e[i].path);
        yb_buf_puts(w->out, f);
        free(f);
    }
    free(st);
    free(branch);
    w->repos++;
}

static void walk_dir(walk *w, const char *abs, const char *rel, int depth) {
    if (depth > MAX_DEPTH || w->repos >= MAX_REPOS || w->dirs >= MAX_DIRS) return;
    w->dirs++;
    uv_fs_t req;
    if (uv_fs_scandir(NULL, &req, abs, 0, NULL) < 0) { uv_fs_req_cleanup(&req); return; }
    uv_dirent_t d;
    char *names[512];
    int nn = 0;
    while (uv_fs_scandir_next(&req, &d) != UV_EOF && nn < 512)
        if (d.type == UV_DIRENT_DIR && !skip_dir(d.name)) names[nn++] = yb_strdup(d.name);
    uv_fs_req_cleanup(&req);
    for (int i = 0; i < nn; i++) {   /* in name order */
        for (int j = i + 1; j < nn; j++) if (strcmp(names[j], names[i]) < 0) { char *t = names[i]; names[i] = names[j]; names[j] = t; }
    }
    for (int i = 0; i < nn; i++) {
        char *a = yb_printf("%s/%s", abs, names[i]);
        char *r = rel[0] ? yb_printf("%s/%s", rel, names[i]) : yb_strdup(names[i]);
        if (has_git(a)) { if (w->repos < MAX_REPOS) add_repo(w, a, r); }   /* a repository: not looked into */
        else walk_dir(w, a, r, depth + 1);
        free(a);
        free(r);
        free(names[i]);
    }
}

char *yc_git_repos(const char *folder) {
    yb_buf b = { 0 };
    walk w = { &b, folder, 0, 0 };
    walk_dir(&w, folder, "", 1);
    return b.p ? yb_buf_take(&b) : yb_strdup("");
}

static int count_changes(const char *dir) {
    char *argv[] = { "git", "status", "--porcelain=v1", "-z", NULL };
    char *out = NULL;
    size_t n = 0;
    if (yb_run_bytes(dir, argv, &out, &n, 4u << 20) != 0) { free(out); return 0; }
    yc_git_entry *e = malloc(sizeof *e * 4000);   /* (a pool thread's: not static, two may run at once) */
    if (!e) abort();
    int k = yc_git_parse_status(out, n, e, 4000);
    free(e);
    free(out);
    return k;
}

static char *toplevel(const char *dir) {
    char *argv[] = { "git", "rev-parse", "--show-toplevel", NULL };
    char *out = NULL;
    if (yb_run(dir, argv, NULL, &out, 4096) != 0) { free(out); return NULL; }
    char *nl = out ? strchr(out, '\n') : NULL;
    if (nl) *nl = 0;
    return out;
}

/* the worktrees whose state (commits ahead, changes) is worked out: two git commands each; past them only listed
 * (-1 unknown), so 30 worktrees cost no more than WT_DETAILS (worktree step 4, WTLIST) */
#define WT_DETAILS 12

/* the line of known (core/store.h yc_store_wt_known: the registered ones, then the threads' folders; "id \t managed \t thread \t
 * state \t path") that is the folder git printed resolved as path: its name the same (cheap), then its real path. */
typedef struct { long long id, thread; bool managed; char path[1024]; } known_row;

static bool known_as(const char *known, const char *path, known_row *out) {
    const char *name = yb_basename(path);
    size_t nn = strlen(name);
    for (const char *line = known, *next; line && *line; line = next) {
        const char *nl = strchr(line, '\n');
        size_t len = nl ? (size_t)(nl - line) : strlen(line);
        next = nl ? nl + 1 : NULL;
        if (len < nn + 1 || memcmp(line + len - nn, name, nn) || (line[len - nn - 1] != '/' && line[len - nn - 1] != '\\')) continue;
        long long id = 0, thread = 0;
        int managed = 0, state = 0, at = 0;
        if (sscanf(line, "%lld\t%d\t%lld\t%d\t%n", &id, &managed, &thread, &state, &at) < 4 || !at || (size_t)at >= len || len - (size_t)at >= sizeof out->path) continue;
        char *k = yb_strndup(line + at, len - (size_t)at);
        bool same = !strcmp(k, path);
        if (!same) {
            uv_fs_t rq;
            same = uv_fs_realpath(NULL, &rq, k, NULL) == 0 && rq.ptr && !strcmp((const char *)rq.ptr, path);
            uv_fs_req_cleanup(&rq);
        }
        if (same) { out->id = id; out->thread = thread; out->managed = managed != 0; yb_snprintf(out->path, sizeof out->path, "%s", k); }
        free(k);
        if (same) return true;
    }
    return false;
}

char *yc_git_worktrees(const char *repo, const char *known) {
    char *argv[] = { "git", "worktree", "list", "--porcelain", NULL };
    char *out = NULL;
    size_t on = 0;
    if (yb_run_bytes(repo, argv, &out, &on, YC_WT_LIST_MAX) != 0 || !out) { free(out); return NULL; }
    yc_wt_listed *e = malloc(sizeof *e * YC_WT_LISTED);
    if (!e) abort();
    int n = yc_wt_parse_list(out, on, e, YC_WT_LISTED);
    char *here = toplevel(repo);
    yb_buf b = { 0 };
    int detailed = 0;
    char *ours = yb_worktree_parent(repo);
    /* git prints resolved paths; ycode's folder (and the registered ones) as set: one under a symlink (macOS's /var,
     * /tmp) shown as it was registered, so the UI finds its thread. Whose it is: what is registered, not where it is */
    char *ours_real = NULL;
    uv_fs_t rq;
    if (ours && uv_fs_realpath(NULL, &rq, ours, NULL) == 0 && rq.ptr && strcmp((const char *)rq.ptr, ours)) ours_real = yb_strdup(rq.ptr);
    uv_fs_req_cleanup(&rq);
    size_t nreal = ours_real ? strlen(ours_real) : 0;
    char *repo_real = uv_fs_realpath(NULL, &rq, repo, NULL) == 0 && rq.ptr && strcmp((const char *)rq.ptr, repo) ? yb_strdup(rq.ptr) : NULL;   /* ... and those in the folder itself */
    uv_fs_req_cleanup(&rq);
    size_t nrepo = repo_real ? strlen(repo_real) : 0;
    for (int i = 0; i < n; i++) {   /* path \t name \t branch \t current \t ahead (-1 unknown) \t changes (-1) \t locked \t ycode's \t its row \t its thread */
        known_row k = { 0 };
        const char *p = e[i].path, *branch = e[i].branch ? e[i].branch : "";
        if (strchr(p, '\t')) continue;
        if (known_as(known, p, &k)) {}
        else if (nreal && !strncmp(p, ours_real, nreal) && p[nreal] == '/') yb_snprintf(k.path, sizeof k.path, "%s%s", ours, p + nreal);
        else if (nrepo && !strncmp(p, repo_real, nrepo) && p[nrepo] == '/') yb_snprintf(k.path, sizeof k.path, "%s%s", repo, p + nrepo);   /* (as it will be registered: wtfound.c as_seen) */
        else yb_snprintf(k.path, sizeof k.path, "%s", p);
        const char *slash = strrchr(k.path, '/');
        bool current = here && !strcmp(here, p);
        bool detail = !e[i].prunable && (current || detailed < WT_DETAILS);   /* (its folder gone: nothing to count) */
        if (!current && detail) detailed++;
        int ahead = -1;
        if (!current && branch[0] && detail) {   /* its commits not in this one's HEAD: 0 is merged */
            char range[300];
            yb_snprintf(range, sizeof range, "HEAD..%s", branch);
            char *rv[] = { "git", "rev-list", "--count", range, NULL };
            char *c = NULL;
            if (yb_run(repo, rv, NULL, &c, 64) == 0 && c) ahead = atoi(c);
            free(c);
        }
        char *row = yb_printf("W\t%s\t%s\t%s\t%d\t%d\t%d\t%d\t%d\t%lld\t%lld\n", k.path, slash ? slash + 1 : k.path, branch, current, ahead,
                              detail ? count_changes(k.path) : -1, e[i].locked, k.id && k.managed, k.id, k.thread);
        yb_buf_puts(&b, row);
        free(row);
    }
    free(e);
    free(out);
    free(here);
    free(ours);
    free(ours_real);
    free(repo_real);
    return b.p ? yb_buf_take(&b) : yb_strdup("");
}
