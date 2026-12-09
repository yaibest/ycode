/* The Git view's other parts, after Winc's (crates/winc-app/src/view/git/commit/others.rs,
 * worktrees.rs, Apache-2.0): the git repositories inside a folder besides its own, and a
 * repository's worktrees. Blocking: the thread pool runs them (jobs.c). */
#include "core/git/gitops.h"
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
    char *p = yc_printf("%s/.git", dir);
    uv_fs_t req;
    bool yes = uv_fs_stat(NULL, &req, p, NULL) == 0;   /* a folder, or a file (a worktree, a submodule) */
    uv_fs_req_cleanup(&req);
    free(p);
    return yes;
}

typedef struct { yc_buf *out; const char *root; int repos, dirs; } walk;

static void add_repo(walk *w, const char *abs, const char *rel) {
    char *branch = yc_git_branch(abs);
    char *st = NULL;
    size_t n = 0;
    char *stv[] = { "git", "status", "--porcelain=v1", "-z", "--untracked-files=all", NULL };
    if (yc_run_bytes(abs, stv, &st, &n, 4u << 20) != 0) { free(st); st = NULL; n = 0; }
    static yc_git_entry e[2000];
    int k = st ? yc_git_parse_status(st, n, e, 2000) : 0;
    char *line = yc_printf("R\t%s\t%s\t%d\n", rel, branch ? branch : "", k);
    yc_buf_puts(w->out, line);
    free(line);
    for (int i = 0; i < k && i < MAX_FILES; i++) {
        if (strchr(e[i].path, '\t') || strchr(e[i].path, '\n')) continue;
        char *f = yc_printf("F\t%c\t%s\n", e[i].change, e[i].path);
        yc_buf_puts(w->out, f);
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
        if (d.type == UV_DIRENT_DIR && !skip_dir(d.name)) names[nn++] = yc_strdup(d.name);
    uv_fs_req_cleanup(&req);
    for (int i = 0; i < nn; i++) {   /* in name order */
        for (int j = i + 1; j < nn; j++) if (strcmp(names[j], names[i]) < 0) { char *t = names[i]; names[i] = names[j]; names[j] = t; }
    }
    for (int i = 0; i < nn; i++) {
        char *a = yc_printf("%s/%s", abs, names[i]);
        char *r = rel[0] ? yc_printf("%s/%s", rel, names[i]) : yc_strdup(names[i]);
        if (has_git(a)) { if (w->repos < MAX_REPOS) add_repo(w, a, r); }   /* a repository: not looked into */
        else walk_dir(w, a, r, depth + 1);
        free(a);
        free(r);
        free(names[i]);
    }
}

char *yc_git_repos(const char *folder) {
    yc_buf b = { 0 };
    walk w = { &b, folder, 0, 0 };
    walk_dir(&w, folder, "", 1);
    return b.p ? yc_buf_take(&b) : yc_strdup("");
}

static int count_changes(const char *dir) {
    char *argv[] = { "git", "status", "--porcelain=v1", "-z", NULL };
    char *out = NULL;
    size_t n = 0;
    if (yc_run_bytes(dir, argv, &out, &n, 4u << 20) != 0) { free(out); return 0; }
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
    if (yc_run(dir, argv, NULL, &out, 4096) != 0) { free(out); return NULL; }
    char *nl = out ? strchr(out, '\n') : NULL;
    if (nl) *nl = 0;
    return out;
}

/* the worktrees whose state (commits ahead, changes) is worked out: two git commands each; past them only listed
 * (-1 unknown), so 30 worktrees cost no more than WT_DETAILS (worktree step 4, WTLIST) */
#define WT_DETAILS 12

/* the line of known (the threads' worktrees, a line each) that is the folder git printed resolved as path: its name the
 * same (cheap), then its real path. Into out; false none. A pool task's: realpath reads the disk */
static bool known_as(const char *known, const char *path, char *out, size_t cap) {
    const char *name = yc_basename(path);
    size_t nn = strlen(name);
    for (const char *line = known; line && *line;) {
        const char *nl = strchr(line, '\n');
        size_t len = nl ? (size_t)(nl - line) : strlen(line);
        if (len >= nn + 1 && len < 4096 && !memcmp(line + len - nn, name, nn) && (line[len - nn - 1] == '/' || line[len - nn - 1] == '\\')) {
            char *k = yc_strndup(line, len);
            uv_fs_t rq;
            bool same = uv_fs_realpath(NULL, &rq, k, NULL) == 0 && rq.ptr && !strcmp((const char *)rq.ptr, path);
            uv_fs_req_cleanup(&rq);
            if (same) yc_snprintf(out, cap, "%s", k);
            free(k);
            if (same) return true;
        }
        line = nl ? nl + 1 : NULL;
    }
    return false;
}

char *yc_git_worktrees(const char *repo, const char *known) {
    char *argv[] = { "git", "worktree", "list", "--porcelain", NULL };
    char *out = NULL;
    if (yc_run(repo, argv, NULL, &out, 1 << 20) != 0) { free(out); return NULL; }
    char *here = toplevel(repo);
    yc_buf b = { 0 };
    char path[1024] = "", raw[1024] = "", branch[256] = "";
    bool locked = false;
    int detailed = 0;
    char *ours = yc_worktree_parent(repo);   /* under it (or another project's .worktrees): ycode made it (else "external", no delete) */
    /* git prints resolved paths; ycode's folder (and its threads' worktrees) as set: one under a symlink (macOS's /var,
     * /tmp) shown as the threads have it, so it is ours and the UI finds its thread */
    char *ours_real = NULL;
    uv_fs_t rq;
    if (ours && uv_fs_realpath(NULL, &rq, ours, NULL) == 0 && rq.ptr && strcmp((const char *)rq.ptr, ours)) ours_real = yc_strdup(rq.ptr);
    uv_fs_req_cleanup(&rq);
    size_t nreal = ours_real ? strlen(ours_real) : 0;
    size_t nours = strlen(ours);
    for (char *line = out; line;) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        if (!strncmp(line, "worktree ", 9)) {
            const char *p = line + 9;
            yc_snprintf(raw, sizeof raw, "%s", p);   /* (as git has it: compared with the toplevel, also git's) */
            if (known_as(known, p, path, sizeof path)) {}   /* a thread's: as it has it (the UI finds its thread so) */
            else if (nreal && !strncmp(p, ours_real, nreal) && p[nreal] == '/') yc_snprintf(path, sizeof path, "%s%s", ours, p + nreal);
            else yc_snprintf(path, sizeof path, "%s", p);
        }
        else if (!strncmp(line, "branch refs/heads/", 18)) yc_snprintf(branch, sizeof branch, "%s", line + 18);
        else if (!strncmp(line, "locked", 6)) locked = true;
        bool last = !nl || !nl[1];
        if ((!line[0] || last) && path[0]) {   /* path \t name \t branch \t current \t ahead (-1 unknown) \t changes (-1) \t locked \t ycode's */
            const char *slash = strrchr(path, '/');
            bool current = here && !strcmp(here, raw);
            bool detail = current || detailed < WT_DETAILS;
            if (!current && detail) detailed++;
            int ahead = -1;
            if (!current && branch[0] && detail) {   /* its commits not in this one's HEAD: 0 is merged */
                char range[300];
                yc_snprintf(range, sizeof range, "HEAD..%s", branch);
                char *rv[] = { "git", "rev-list", "--count", range, NULL };
                char *c = NULL;
                if (yc_run(repo, rv, NULL, &c, 64) == 0 && c) ahead = atoi(c);
                free(c);
            }
            bool mine = (!strncmp(path, ours, nours) && path[nours] == '/') || yc_worktree_ours(path);
            char *row = yc_printf("W\t%s\t%s\t%s\t%d\t%d\t%d\t%d\t%d\n", path, slash ? slash + 1 : path, branch, current, ahead,
                                  detail ? count_changes(path) : -1, locked, mine);
            yc_buf_puts(&b, row);
            free(row);
            path[0] = branch[0] = 0;
            locked = false;
        }
        line = nl ? nl + 1 : NULL;
    }
    free(out);
    free(here);
    free(ours);
    free(ours_real);
    return b.p ? yc_buf_take(&b) : yc_strdup("");
}
