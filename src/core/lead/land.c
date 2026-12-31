/* What passed and is to be merged goes into the main branch, which is what the project's folder is at (leads.h; docs/design/lead/merge.md MG0). Either that is a fast-forward to the
 * commit that was judged, or nothing is changed there: where the main branch has moved, it is merged into the item's worktree first, and whoever did the item is asked whether it still
 * holds. All of it on the pool, one thing at a time in a repository; what comes of it is found anew at the next look when the app went in the middle (push.c). */
#include "core/lead/leads.h"
#include "core/core_internal.h"
#include "core/git/gitops.h"
#include "core/lanes.h"
#include "os/fs.h"
#include "os/proc.h"
#include "os/sched.h"
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define LAND_SECS 600             /* a git command of it, at most (as for a worktree) */
#define LIST_MOST (4u << 20)      /* bytes of a list of git's: past it the first of it */
#define SUBS_MOST 64              /* submodules at another commit, in one repository; more: not merged, said */
#define SUBS_DEEP 3               /* submodules in submodules */
#define ASK_SECS 120              /* a submodule's address asked, at most: then it is as if it had nothing */
#define SUB_BEING_MADE "ycode-sub"   /* in a repository's git folder: a submodule's before it has its place. One left there is of no use to anyone */
#define NAMED 20                  /* files, commits named; the others are counted */
/* None of the repository's hooks: they are files that an agent may just have written (commit.c). What the person left there is not put aside and back, and its submodules are followed here */
#define PLAINLY "-c", "core.hooksPath=/dev/null", "-c", "merge.autoStash=false", "-c", "submodule.recurse=false", "-c", "core.commentChar=#"
#define LOCK_TRIES 5
#define LOCK_MS 500
#define LINE 160                  /* bytes of a commit's title */

enum { LANDED = 1, BROUGHT, ANEW, HELD };   /* it is in; the main branch is in its worktree now; its conversation is gone, and it needs one; it could not be (why, text) */

typedef struct {
    int64_t lead, work;
    unsigned job;
    char *root, *tree, *tip, *branch, *main;   /* the project's folder; the item's worktree, its commit as it was judged, its branch; the one it was begun from (NULL not known) */
    bool force, asks, last;                    /* asks: its conversation is there to be asked; last: the main branch was brought in often enough */
    int what, why;                             /* (from here on: what came of it) */
    char *text, *on, *left;                    /* on: what the folder is at; left: submodules that stayed where they were, a line each */
    yc_moved m;
    char *log, *both, *conflicts;
} landing;

static void landing_free(landing *j) {
    char *const all[] = { j->root, j->tree, j->tip, j->branch, j->main, j->text, j->on, j->left, j->log, j->both, j->conflicts };
    for (size_t i = 0; i < sizeof all / sizeof *all; i++) free(all[i]);
    free(j);
}

static void held(landing *j, int why, char *text) {   /* (taken) */
    j->what = HELD;
    j->why = why;
    free(j->text);
    j->text = text;
}

/* git's own words. Somebody else's git had the repository for a moment: over by itself */
static void failed(landing *j, const char *out) {
    char *said = yc_lead_clean(out ? out : "", out ? strlen(out) : 0, 600);
    size_t n = strlen(said);
    while (n && (said[n - 1] == '\n' || said[n - 1] == ' ')) said[--n] = 0;
    held(j, out && strstr(out, ".lock'") ? YC_LAND_STATE : YC_LAND_FAILED, yc_t("core-land-failed", said, NULL));
    free(said);
}

/* somebody else's git has it for a moment (the person's, an editor's): once more, a few times */
static bool in_turn(const char *repo, char **argv, char **out) {
    for (int i = 0;; i++) {
        free(*out);
        *out = NULL;
        if (yb_run_merged(repo, argv, out, 256u << 10) == 0) return true;
        if (i == LOCK_TRIES || !*out || !strstr(*out, ".lock'")) return false;
        uv_sleep(LOCK_MS);
    }
}

static char *in_line(char *list) {   /* (taken) */
    yb_buf b = { 0 };
    for (const char *p = list; p && *p; p++) { if (*p == '\n') yb_buf_puts(&b, ", "); else yb_buf_append(&b, p, 1); }
    free(list);
    return b.len ? yb_buf_take(&b) : NULL;
}

static bool within(const char *repo, const char *older, const char *newer) {
    char *in[] = { "git", "merge-base", "--is-ancestor", (char *)older, (char *)newer, NULL };
    return yb_run(repo, in, NULL, NULL, 0) == 0;
}

static char *line(const char *repo, char **argv) {   /* NULL nothing, or it failed */
    char *out = NULL;
    if (yb_run(repo, argv, NULL, &out, 4096) != 0 || !out || !*out) { free(out); return NULL; }
    out[strcspn(out, "\r\n")] = 0;
    return out;
}

static char *paths_of(const char *repo, char **argv, size_t *n) {   /* a NUL after each */
    char *out = NULL;
    bool cut = false;
    *n = 0;
    if (yb_run_bytes_head(repo, argv, &out, n, LIST_MOST, &cut) != 0) { free(out); *n = 0; return NULL; }
    return out;
}

static char *between(const char *repo, const char *a, const char *b, size_t *n) {
    char *df[] = { "git", "diff-tree", "-r", "--name-only", "--no-renames", "-z", (char *)a, (char *)b, NULL };
    return paths_of(repo, df, n);
}

/* ---- submodules ---- */

static bool has_commit(const char *repo, const char *oid) {
    char *spec = yb_printf("%s^{commit}", oid), *has[] = { "git", "cat-file", "-e", spec, NULL };
    const bool yes = yb_run(repo, has, NULL, NULL, 0) == 0;
    free(spec);
    return yes;
}

/* there is a checkout of its own there (without one git would answer for the repository around it) */
static bool is_out(const char *folder) {
    char *git = yb_printf("%s/.git", folder);
    const bool yes = yb_fs_exists(git);
    free(git);
    return yes;
}

static int raw_subs(const char *repo, const char *was, const char *is, char **raw, yc_sub_at *subs) {   /* is NULL: what is in the index */
    char *trees[] = { "git", "diff-tree", "-r", "--raw", "--no-renames", "-z", (char *)was, (char *)is, NULL }, *index[] = { "git", "diff-index", "--cached", "--raw", "--no-renames", "-z", (char *)was, NULL };
    size_t n;
    *raw = paths_of(repo, is ? trees : index, &n);
    return yc_lead_subs(*raw, n, subs, SUBS_MOST + 1);
}

/* git, in a repository whose files may not be out anywhere (its own config names a folder that is not there: git would not begin) */
static bool in_git(const char *git, char **out, ...) {
    char *argv[16] = { "git", yb_printf("--git-dir=%s", git), yb_printf("--work-tree=%s", git) };
    int n = 3;
    va_list more;
    va_start(more, out);
    while (n < 15 && (argv[n] = va_arg(more, char *))) n++;
    va_end(more);
    argv[n] = NULL;
    const bool ok = yb_run(git, argv, NULL, out, 4096) == 0;
    free(argv[1]); free(argv[2]);
    if (out && *out) (*out)[strcspn(*out, "\r\n")] = 0;
    return ok;
}

static bool git_has(const char *git, const char *oid) {
    char *spec = yb_printf("%s^{commit}", oid);
    const bool yes = in_git(git, NULL, "cat-file", "-e", spec, NULL);
    free(spec);
    return yes;
}

static bool at_remote(const char *repo, const char *oid) {   /* as far as is known there */
    char *has[] = { "git", "branch", "-r", "--contains", (char *)oid, NULL }, *one = line(repo, has);
    free(one);
    return one != NULL;
}

static char *git_of(const char *folder) {
    char *rp[] = { "git", "rev-parse", "--absolute-git-dir", NULL };
    return line(folder, rp);
}

/* The submodules that a folder did not have out and gets: the repository of each is put where git keeps those (modules/<name> in its git folder) before anything is merged, as one that is
 * not to be had must be known by then; checked out from there once it is merged, which asks no network. */
enum { NO_COMMIT = 1, NO_NAME, IN_THE_WAY };
typedef struct { char *repo, *path, *name, *git, is[65]; bool made, used; } new_sub;   /* repo, path: whose it is, where in it; name: as it is said; made: git is new; used: it has its files elsewhere */
typedef struct {
    const char *ref;           /* what keeps the commits */
    bool must;                 /* false: those that can be */
    int why;                   /* the first that could not be, */
    char lacks[65];            /* ... and at which commit */
    int n;
    new_sub at[SUBS_MOST];
} new_subs;

static void new_subs_end(new_subs *g, bool undo) {   /* undo: it was not merged after all */
    while (g->n) {
        new_sub *s = &g->at[--g->n];
        if (undo && s->made) yb_fs_rmtree(s->git, 64, NULL);
        free(s->repo); free(s->path); free(s->name); free(s->git);
    }
}

static char *not_had(new_subs *g, int why, const yc_sub_at *s) {
    g->why = why;
    yb_snprintf(g->lacks, sizeof g->lacks, "%s", s->is);
    return yb_strdup(s->path);
}

/* the commit into a repository that is there: from the copy at `from`, or (NULL) from its own address */
static bool get_commit(const char *git, const char *from, const char *oid, const char *ref) {
    if (from) {
        char *spec = yb_printf("+%s:%s", oid, ref);
        in_git(git, NULL, "fetch", "-q", "--no-tags", "--no-recurse-submodules", from, spec, NULL);
        free(spec);
        return git_has(git, oid);
    }
    const yb_run_limits before = yb_run_limit(ASK_SECS, yb_run_limits_now().cancel);
    in_git(git, NULL, "fetch", "-q", "--no-tags", "--no-recurse-submodules", "origin", NULL);
    if (!git_has(git, oid)) in_git(git, NULL, "fetch", "-q", "--no-tags", "--no-recurse-submodules", "origin", oid, NULL);
    yb_run_limit_restore(before);
    return git_has(git, oid) && in_git(git, NULL, "update-ref", ref, oid, NULL);
}

/* A repository of its own at `to`, with that commit: of the copy at `from` (its branches and tags; nothing of its files is shared), or (NULL) of its address, which has the last word on
 * where it is fetched from later. Whole or not at all */
static bool make_git(const char *super, const char *to, const char *from, const char *name, const char *url, const char *oid, const char *ref) {
    char *tmp = yb_printf("%s/" SUB_BEING_MADE, super), *key = yb_printf("submodule.%s.url", name), *known = NULL, *got = NULL;
    if (!url || !strncmp(url, "./", 2) || !strncmp(url, "../", 3)) {   /* (beside this one's own: git has worked that out where it was added or set up) */
        in_git(super, &known, "config", "--get", key, NULL);
        if (known && *known) url = known;
        else if (!from) url = NULL;
    }
    yb_fs_rmtree(tmp, 64, NULL);
    if (from) {
        char *cl[] = { "git", "clone", "-q", "--bare", "--no-local", "--template=", "--", (char *)from, tmp, NULL };
        if (yb_run(super, cl, NULL, NULL, 0) == 0) got = yb_strdup(tmp);
    } else if (url) {   /* (it is the repository's word, not the person's: git's rules for those hold) */
        char *cl[] = { "git", "clone", "-q", "--no-checkout", "--template=", "--", (char *)url, tmp, NULL }, *env[] = { "GIT_PROTOCOL_FROM_USER=0", NULL };
        const yb_run_limits before = yb_run_limit(ASK_SECS, yb_run_limits_now().cancel);
        if (yb_run(super, cl, env, NULL, 0) == 0) got = yb_printf("%s/.git", tmp);
        yb_run_limit_restore(before);
    }
    bool ok = got && (git_has(got, oid) || get_commit(got, from, oid, ref)) && in_git(got, NULL, "update-ref", ref, oid, NULL);
    if (ok && from) ok = in_git(got, NULL, "config", "core.bare", "false", NULL) && in_git(got, NULL, "config", "remote.origin.fetch", "+refs/heads/*:refs/remotes/origin/*", NULL) && (!url || in_git(got, NULL, "config", "remote.origin.url", url, NULL));
    if (ok) {
        char *in = yb_strdup(to), *slash = strrchr(in, '/');
        if (slash) *slash = 0;
        ok = yb_fs_mkdirs(in, YB_FS_SHARED, NULL) && yb_fs_rename(got, to, NULL);
        free(in);
    }
    yb_fs_rmtree(tmp, 64, NULL);
    free(tmp); free(key); free(known); free(got);
    return ok;
}

static bool used_elsewhere(const char *git) {   /* its files are out somewhere (it was put at another path, and what is at the old one stays) */
    char *w = NULL;
    in_git(git, &w, "config", "--get", "core.worktree", NULL);
    char *at = !w || !*w ? NULL : *w == '/' || w[1] == ':' ? yb_strdup(w) : yb_printf("%s/%s", git, w);
    const bool yes = at && is_out(at);
    free(w); free(at);
    return yes;
}

static bool something_there(const char *folder, const char *path) {   /* that git does not have (it would merge around it) */
    char *ls[] = { "git", "--literal-pathspecs", "ls-files", "--others", "-z", "--", (char *)path, NULL };
    size_t n;
    free(paths_of(folder, ls, &n));
    return n != 0;
}

/* One of them, and those in it that from has out. git: the git folder of the one it belongs to, which has the commit `in` that names it; from: that one's folder there, to: here. What
 * could not be, as bring_subs says it */
static char *new_sub_in(new_subs *g, const char *from, const char *to, const char *git, const char *in, const yc_sub_at *s, const char *before, int deep) {
    char *dir = yb_printf("--git-dir=%s", git), *spec = yb_printf("%s:.gitmodules", in), *tree = yb_printf("--work-tree=%s", git), *list[] = { "git", dir, tree, "config", "-z", "--blob", spec, "--get-regexp", "^submodule\\..*\\.(path|url)$", NULL };
    char *a = yb_printf("%s/%s", from, s->path), *b = yb_printf("%s/%s", to, s->path), *shown = yb_printf("%s%s", before, s->path), *name = NULL, *url = NULL, *no = NULL, *at = NULL;
    size_t n;
    char *rows = paths_of(git, list, &n);
    const bool here = is_out(a) && has_commit(a, s->is);
    bool made = false;
    yc_lead_sub_named(rows, n, s->path, &name, &url);
    if (!name) { if (!here || !at_remote(a, s->is)) no = not_had(g, NO_NAME, s); }
    else if (something_there(to, s->path)) no = not_had(g, IN_THE_WAY, s);
    else if (g->n == SUBS_MOST) no = not_had(g, NO_COMMIT, s);
    else {
        at = yb_printf("%s/modules/%s", git, name);
        if (!yb_fs_exists(at)) made = make_git(git, at, here ? a : NULL, name, url, s->is, g->ref);
        if (!git_has(at, s->is) && (made || !get_commit(at, here ? a : NULL, s->is, g->ref))) no = not_had(g, NO_COMMIT, s);
        else {
            new_sub *w = &g->at[g->n++];
            memset(w, 0, sizeof *w);
            w->repo = yb_strdup(to); w->path = yb_strdup(s->path); w->name = yb_strdup(shown); w->git = yb_strdup(at);
            memcpy(w->is, s->is, sizeof w->is);
            w->made = made;
            w->used = !made && used_elsewhere(at);
        }
    }
    if (at && !no && here && deep < SUBS_DEEP) {
        char *none[] = { "git", "hash-object", "-t", "tree", "--stdin", NULL }, *empty = line(a, none), *raw = NULL, *deeper = yb_printf("%s/", shown);
        yc_sub_at subs[SUBS_MOST + 1];
        const int k = empty ? raw_subs(a, empty, s->is, &raw, subs) : 0;
        for (int i = 0; i < k && !no; i++) {
            char *c = yb_printf("%s/%s", a, subs[i].path), *lacks = is_out(c) ? new_sub_in(g, a, b, at, s->is, &subs[i], deeper, deep + 1) : NULL;
            if (lacks) no = yb_printf("%s/%s", s->path, lacks);
            free(c); free(lacks);
        }
        free(empty); free(raw); free(deeper);
    }
    free(dir); free(tree); free(spec); free(rows); free(a); free(b); free(shown); free(name); free(url); free(at);
    return no;
}

/* ... once it is merged: checked out where they belong, each that is at the commit it was brought for. One that is not: into *left */
static void new_subs_out(new_subs *g, yb_buf *left) {
    for (int i = 0; i < g->n; i++) {
        const new_sub *s = &g->at[i];
        if (!is_out(s->repo)) continue;   /* (the one it is in was said) */
        char *spec = yb_printf(":0:%s", s->path), *rp[] = { "git", "rev-parse", "-q", "--verify", spec, NULL }, *is = line(s->repo, rp), *at = yb_printf("%s/%s", s->repo, s->path);
        char *up[] = { "git", "--literal-pathspecs", PLAINLY, "submodule", "--quiet", "update", "--init", "--checkout", "--", s->path, NULL }, *sync[] = { "git", "--literal-pathspecs", "submodule", "--quiet", "sync", "--", s->path, NULL };
        if (!s->used && is && !strcmp(is, s->is)) {
            yb_run(s->repo, up, NULL, NULL, 0);
            if (s->made && is_out(at)) yb_run(s->repo, sync, NULL, NULL, 0);   /* (the address that .gitmodules has now, worked out where it is beside this one's) */
        }
        char *now = is_out(at) ? yc_git_head_oid(at, NULL) : NULL;
        if ((!now || strcmp(now, s->is)) && left->len < 2000) { if (left->len) yb_buf_puts(left, "\n"); yb_buf_puts(left, s->name); }
        free(spec); free(is); free(at); free(now);
    }
}

/* The commits that from's submodules are at in `is` and not in `was`, brought to the same ones of to (g->ref: what keeps them there). A commit that is nowhere but in from's copy would be
 * lost with it. One that to has not out: into g. The path of the first that could not be (g->why), malloc'd; NULL all of them are there */
static char *bring_subs(new_subs *g, const char *from, const char *to, const char *was, const char *is, const char *before, int deep) {
    yc_sub_at subs[SUBS_MOST + 1];
    char *raw, *no = NULL;
    const int n = raw_subs(from, was, is, &raw, subs);
    if (n > SUBS_MOST && g->must) no = not_had(g, NO_COMMIT, &subs[SUBS_MOST]);
    for (int i = 0; i < n && i < SUBS_MOST && !no; i++) {
        const yc_sub_at *s = &subs[i];
        if (!s->is[0]) continue;
        char *a = yb_printf("%s/%s", from, s->path), *b = yb_printf("%s/%s", to, s->path), *deeper = yb_printf("%s%s/", before, s->path);
        const bool there = is_out(b), here = is_out(a) && has_commit(a, s->is), ask = g->must && !deep;
        if (there && !has_commit(b, s->is)) {
            char *git = here || ask ? git_of(b) : NULL;
            if (!git || !get_commit(git, here ? a : NULL, s->is, g->ref)) no = not_had(g, NO_COMMIT, s);
            free(git);
        } else if (!there && (s->was[0] ? here && g->must && !at_remote(a, s->is) : is_out(a) || ask)) {   /* (one that was there and nobody has out: it is enough that its remote has the commit) */
            char *git = git_of(to);
            if (git) no = new_sub_in(g, from, to, git, is, s, before, deep);
            free(git);
        }
        if (!no && there && here && s->was[0] && deep < SUBS_DEEP && has_commit(a, s->was)) {
            char *in = bring_subs(g, a, b, s->was, s->is, deeper, deep + 1);
            if (in) no = yb_printf("%s/%s", s->path, in);
            free(in);
        }
        if (!g->must) { free(no); no = NULL; }
        free(a); free(b); free(deeper);
    }
    free(raw);
    return no;
}

/* The folder's submodules go to where they are now (is NULL: as the index has them), each that stood where it was (was). A branch that is checked out there goes with it. One with changes
 * or commits of its own stays: into *left */
static void follow_subs(const char *folder, const char *was, const char *is, const char *in, yb_buf *left, int deep) {
    yc_sub_at subs[SUBS_MOST + 1];
    char *raw;
    const int n = raw_subs(folder, was, is, &raw, subs);
    for (int i = 0; i < n && i < SUBS_MOST; i++) {
        const yc_sub_at *s = &subs[i];
        char *at = yb_printf("%s/%s", folder, s->path), *name = yb_printf("%s%s", in, s->path), *now = s->is[0] && is_out(at) ? yc_git_head_oid(at, NULL) : NULL;
        bool stays = now != NULL && strcmp(now, s->is);
        if (stays && !strcmp(now, s->was)) {
            char *st[] = { "git", "status", "--porcelain", "--untracked-files=no", NULL }, *dirty = line(at, st), *sy[] = { "git", "symbolic-ref", "-q", "HEAD", NULL }, *branch = line(at, sy);
            char *ff[] = { "git", PLAINLY, "merge", "-q", "--ff-only", "--no-overwrite-ignore", (char *)s->is, NULL }, *co[] = { "git", PLAINLY, "checkout", "--no-overwrite-ignore", "-q", "--detach", (char *)s->is, NULL };
            if (!dirty && yb_run(at, branch ? ff : co, NULL, NULL, 0) == 0) {
                stays = false;
                char *deeper = yb_printf("%s/", name);
                if (deep < SUBS_DEEP) follow_subs(at, s->was, s->is, deeper, left, deep + 1);
                free(deeper);
            }
            free(dirty); free(branch);
        }
        if (stays && left->len < 2000) { if (left->len) yb_buf_puts(left, "\n"); yb_buf_puts(left, name); }
        free(at); free(name); free(now);
    }
    free(raw);
}

/* ---- the two ways ---- */

/* what the person has there that is not committed and would be written over; NULL nothing */
static char *in_the_way(const char *root, const char *head, const char *to, int *n) {
    char *tracked[] = { "git", "diff-index", "--name-only", "--no-renames", "--ignore-submodules=dirty", "-z", "HEAD", NULL }, *fresh[] = { "git", "ls-files", "--others", "-z", NULL };
    size_t nd, nt, nf;
    char *d = between(root, head, to, &nd), *t = paths_of(root, tracked, &nt), *f = paths_of(root, fresh, &nf);
    char *both = yb_calloc(1, nt + nf + 1), *names;
    if (nt) memcpy(both, t, nt);
    if (nf) memcpy(both + nt, f, nf);
    names = yc_lead_in_both(both, nt + nf, d, nd, NAMED, n);
    free(d); free(t); free(f); free(both);
    return names;
}

static void forward(landing *j, const char *head, const char *to, const char *from) {   /* from: where its submodules' commits are */
    char *ref = yb_printf("refs/ycode/list/%lld", (long long)j->work), *out = NULL;
    new_subs subs = { .ref = ref, .must = true };
    char *no = bring_subs(&subs, from, j->root, head, to, "", 0);
    char *ff[] = { "git", PLAINLY, "merge", "--ff-only", "--no-overwrite-ignore", (char *)to, NULL };
    if (no && subs.why == IN_THE_WAY) held(j, YC_LAND_DIRTY, yc_t("core-land-dirty", "1", no));
    else if (no) {
        char oid[13];
        yb_snprintf(oid, sizeof oid, "%s", subs.lacks);
        held(j, YC_LAND_FAILED, yc_t(subs.why == NO_NAME ? "core-land-sub-unnamed" : "core-land-sub", no, oid));
    } else if (!in_turn(j->root, ff, &out)) {
        int n = 0;
        char *files = in_the_way(j->root, head, to, &n), count[16];
        yb_snprintf(count, sizeof count, "%d", n);
        files = in_line(files);
        if (files) held(j, YC_LAND_DIRTY, yc_t("core-land-dirty", count, files));
        else failed(j, out);
        free(files);
    } else {
        yb_buf left = { 0 };
        j->what = LANDED;
        follow_subs(j->root, head, to, "", &left, 0);
        new_subs_out(&subs, &left);
        j->left = left.len ? in_line(yb_buf_take(&left)) : NULL;
    }
    new_subs_end(&subs, j->what != LANDED);
    free(ref);
    free(no);
    free(out);
}

/* what came into it between two commits, for the one who is asked; files: those that both sides changed since they parted (base) */
static void came_in(landing *j, const char *mine, const char *head) {
    char *mb[] = { "git", "merge-base", (char *)mine, (char *)head, NULL }, *base = line(j->tree, mb), *range = yb_printf("%s..%s", mine, head), most[24], *out = NULL;
    char *count[] = { "git", "rev-list", "--count", range, NULL }, *n = line(j->tree, count);
    yb_snprintf(most, sizeof most, "--max-count=%d", NAMED);
    char *log[] = { "git", "-c", "log.showSignature=false", "log", "--no-color", "--format=%h %s", most, range, "--", NULL };
    j->m.commits = n ? atoi(n) : 0;
    if (yb_run(j->tree, log, NULL, &out, 64u << 10) == 0 && out) {
        yb_buf b = { 0 };
        for (const char *p = out; *p;) {
            const size_t e = strcspn(p, "\n");
            char *one = yc_lead_path(p, yb_utf8_cut(p, e, LINE));
            if (one && *one) { if (b.len) yb_buf_puts(&b, "\n"); yb_buf_puts(&b, one); }
            free(one);
            p += e + (p[e] == '\n');
        }
        j->log = b.len ? yb_buf_take(&b) : NULL;
    }
    if (base) {
        size_t na, nb;
        char *a = between(j->tree, base, mine, &na), *b = between(j->tree, base, head, &nb);
        j->both = yc_lead_in_both(a, na, b, nb, NAMED, &j->m.nboth);
        free(a); free(b);
    }
    free(base); free(range); free(n); free(out);
}

static void in_conflict(landing *j) {
    char *ls[] = { "git", "diff", "--name-only", "--diff-filter=U", "-z", NULL };
    size_t n;
    char *names = paths_of(j->tree, ls, &n);
    j->conflicts = yc_lead_in_both(names, n, names, n, NAMED, &j->m.nconflicts);
    free(names);
}

/* the main branch into its worktree */
static void bring(landing *j, const char *head, const char *mine) {
    char *mb[] = { "git", "merge-base", (char *)mine, (char *)head, NULL }, *base = line(j->tree, mb);
    char *msg = yb_printf("Merge branch '%s' into %s", j->on, j->branch ? j->branch : "HEAD"), *out = NULL;
    char *merge[] = { "git", PLAINLY, "merge", "--no-verify", "--no-ff", "--no-edit", "-m", msg, (char *)head, NULL };
    new_subs subs = { .ref = "refs/ycode/list/main" };
    if (base) bring_subs(&subs, j->root, j->tree, base, head, "", 0);
    came_in(j, mine, head);
    const bool clean = in_turn(j->tree, merge, &out);
    if (!clean) in_conflict(j);
    if (!clean && !j->conflicts) {   /* it refused to begin, or could not commit it: as it was */
        char *back[] = { "git", "merge", "--abort", NULL };
        if (yc_lead_half(j->tree)) yb_run(j->tree, back, NULL, NULL, 0);
        failed(j, out);
    } else {
        yb_buf left = { 0 };   /* (its own: a submodule it left changes in is told of when its turn is over) */
        follow_subs(j->tree, mine, NULL, "", &left, 0);
        new_subs_out(&subs, &left);
        yb_buf_free(&left);
        j->what = BROUGHT;
    }
    new_subs_end(&subs, j->what != BROUGHT);
    free(base); free(msg); free(out);
}

static void land_work(void *u) {
    landing *j = u;
    char *sy[] = { "git", "symbolic-ref", "--short", "-q", "HEAD", NULL };
    j->on = line(j->root, sy);
    char *head = yc_git_head_oid(j->root, NULL), *mine = j->tree && yb_fs_exists(j->tree) ? yc_git_head_oid(j->tree, NULL) : NULL;
    const char *it = mine ? mine : j->tip;
    if (!j->on || !head) held(j, YC_LAND_STATE, yb_strdup(YC_T("core-land-detached")));
    else if (within(j->root, it, head)) j->what = LANDED;   /* (whoever did it) */
    else if (j->main && strcmp(j->main, j->on) && !j->force) held(j, YC_LAND_BRANCH, yc_t("core-land-branch", j->on, j->main));
    else if (yc_lead_half(j->root)) held(j, YC_LAND_STATE, yb_strdup(YC_T("core-land-half")));
    else if (mine && (strcmp(mine, j->tip) || yc_lead_half(j->tree))) {   /* not what was judged: brought in before the app went, most likely, and nobody was told */
        in_conflict(j);
        if (!j->conflicts && yc_lead_half(j->tree)) held(j, YC_LAND_STATE, yb_strdup(YC_T("core-land-half-tree")));
        else j->what = j->asks ? BROUGHT : ANEW;
    } else if (within(j->root, head, it)) forward(j, head, it, mine ? j->tree : j->root);
    else if (!j->asks) j->what = ANEW;
    else if (!mine) held(j, YC_LAND_STATE, yb_strdup(YC_T("core-land-no-tree")));
    else if (j->last) held(j, YC_LAND_MOVING, yb_strdup(YC_T("core-land-moving")));
    else bring(j, head, mine);
    free(head);
    free(mine);
}

/* ---- on the loop ---- */

static void landed(yc_lead *l, yc_work *w, const landing *j) {
    if (!yc_work_on(l, w, YC_WE_MERGED)) return;
    w->ended = (int64_t)time(NULL);
    char *left = j->left ? yc_t("core-land-left", j->left, NULL) : NULL;
    yc_lead_log(l, w, YC_WL_MERGED, YC_BY_APP, 0, left);
    free(left);
    yc_leads_count.merged++;
    yc_leads_count.landed++;
    yc_lead_then(l, w);
}

static void brought(yc_lead *l, yc_work *w, landing *j) {
    yc_thread *t = yc_thread_get(w->thread);
    if (!t || !yc_work_on(l, w, YC_WE_CATCH)) return;   /* (the next look finds it so) */
    j->m.log = j->log;
    j->m.both = j->both;
    j->m.conflicts = j->conflicts;
    char *text = yc_work_moved(w, &j->m), n[16];
    yb_snprintf(n, sizeof n, "%d", j->m.nconflicts);
    yc_lead_log(l, w, YC_WL_BROUGHT, YC_BY_APP, j->m.commits, j->m.nconflicts ? n : NULL);
    yc_leads_count.brought++;
    yc_work_say(t, text, YC_CARD_MORE);   /* (before the item is written: killed between them, it is judged once more, not merged unasked) */
    free(text);
}

static void land_after(void *u, bool ran) {
    landing *j = u;
    yc_lead *l = yc_lead_by_id(j->lead);
    yc_work *w = l ? yc_lead_work(l, j->work) : NULL;
    char *root = ran && j->what != HELD ? yb_strdup(j->root) : NULL, *tree = root ? yb_strdup(j->tree) : NULL;
    if (w && w->job == j->job) {
        w->job = 0;
        if (ran && w->state == YC_WORK_DONE && (w->flags & YC_WORKF_LAND)) {
            if (j->what == LANDED) landed(l, w, j);
            else if (j->what == BROUGHT) brought(l, w, j);
            else if (j->what == ANEW) {   /* whoever takes it over brings the main branch in, and it is judged once more */
                if (w->thread) { w->was = w->thread; w->thread = 0; }
                if (yc_work_on(l, w, YC_WE_AGAIN)) { yb_replace(&w->report, YC_T("core-land-anew")); w->fails += !w->fails; yc_lead_log(l, w, YC_WL_AGAIN, YC_BY_APP, 0, NULL); }
            } else if (w->land != j->why || !w->unmerged || strcmp(w->unmerged, j->text)) {
                w->land = j->why;
                free(w->unmerged);
                w->unmerged = j->text;
                j->text = NULL;
                w->changed = true;
                yc_leads_count.unmerged++;
            }
            yc_lead_save(l);
            yc_lead_due(l);   /* (the next one) */
        }
    }
    landing_free(j);
    if (root) yc_git_changed_at(root);
    if (tree) yc_git_changed_at(tree);
    free(root);
    free(tree);
}

/* a conversation is at work in the project's folder itself: what it read would change under it, and its turn's changes would have these among them */
static bool busy(int64_t project) {
    for (const yc_thread *t = CORE.threads; t; t = t->next) if (t->project == project && !t->worktree && !t->parent && (t->status == TH_RUNNING || t->status == TH_STARTING)) return true;
    return false;
}

static void begin(yc_lead *l, yc_work *w) {
    const yc_project *p = yc_project_get(w->project);
    if (!p || !p->path || !w->tip) {   /* (nothing it could be known by) */
        w->land = YC_LAND_FAILED;
        yb_replace(&w->unmerged, !p || !p->path ? YC_T("core-work-no-project") : YC_T("core-land-no-tree"));
        w->changed = true;
        return;
    }
    const yc_thread *t = w->thread ? yc_thread_get(w->thread) : NULL;
    landing *j = yb_calloc(1, sizeof *j);
    j->lead = l->id;
    j->work = w->id;
    j->job = yc_lead_job(w);
    j->root = yb_strdup(p->path);
    j->tree = yb_strdup(w->tree);
    j->tip = yb_strdup(w->tip);
    j->branch = yb_strdup(w->branch);
    j->main = yb_strdup(w->main);
    j->force = w->force;
    j->asks = t != NULL;
    j->last = w->moved >= YC_LAND_TRIES;
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_GIT, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .serial = j->root, .seconds = LAND_SECS }, land_work, land_after, j);
}

void yc_lead_land(yc_lead *l, bool anew) {
    if (CORE.quitting) return;
    if (l->lands && yc_lead_paused(l) == YC_LEAD_GOES)
        for (int i = 0; i < l->nworks; i++) if (yc_work_waits(l, l->works[i]).why == YC_WAIT_MERGE) yc_work_on(l, l->works[i], YC_WE_LAND);
    for (int i = 0; i < l->nworks; i++) {
        yc_work *w = l->works[i];
        if (w->state != YC_WORK_DONE || !(w->flags & YC_WORKF_LAND) || w->job) continue;
        if (!w->land || w->land == YC_LAND_BUSY) {
            const int land = !w->force && busy(w->project) ? YC_LAND_BUSY : 0;
            w->changed |= land != w->land;
            w->land = land;
        }
        const int land = w->land;
        if (anew && (land == YC_LAND_BRANCH || land == YC_LAND_DIRTY || land == YC_LAND_STATE) && (w->force || !busy(w->project))) w->land = 0;   /* (as if nothing were known: is it its turn?) */
        const bool turn = yc_work_waits(l, w).why == YC_WAIT_LAND;
        w->land = land;   /* (it says so until it is known to be over) */
        if (turn) begin(l, w);
    }
}
