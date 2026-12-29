/* What the conversation of an item changed in its worktree, committed by the program at the end of its turn (leads.h; docs/design/lead/worklist.md WL7), on the pool. What is not
 * committed cannot be merged, and to have it do so was one more thing for the person to allow each time: in its own default sandbox Codex may not write in .git, Claude Code asks
 * before a command. It writes the message, at the end of its account (uncommitted.c yc_work_message).
 *
 * Only what is otherwise than when the item was begun there: an install that rewrote a lock file, or what the person left there, is not its own. The repository's hooks are not run:
 * they are files the agent may just have written, and here nothing would keep them in its sandbox. */
#include "core/lead/leads.h"
#include "core/core_internal.h"
#include "core/git/gitops.h"
#include "os/fs.h"
#include "os/proc.h"
#include <stdlib.h>
#include <string.h>
#include <uv.h>

#define LIST_MOST (4u << 20)      /* bytes of a list of git's: more, and nothing is committed (said) */
#define ARGS_MOST (20u << 10)     /* bytes of paths in one command (Windows takes 32 KB in all) */
#define MARKS_MOST (4u << 20)     /* bytes of a file that was in conflict, looked through for its marks; one that is larger is taken as it is */
#define NO_HOOKS "core.hooksPath=/dev/null"

static char *line_of(const char *folder, char **argv) {   /* what git says to it, a line; NULL nothing, or it failed */
    char *out = NULL;
    if (yb_run(folder, argv, NULL, &out, 4096) != 0 || !out) { free(out); return NULL; }
    out[strcspn(out, "\r\n")] = 0;
    if (*out) return out;
    free(out);
    return NULL;
}

static char *tree_of(const char *folder, const char *name) {   /* a tree, of a commit's or its own name; NULL there is none */
    char *spec = yb_printf("%s^{tree}", name), *argv[] = { "git", "rev-parse", "--quiet", "--verify", spec, NULL }, *oid = line_of(folder, argv);
    free(spec);
    return oid;
}

static bool in_git_dir(const char *folder, const char *const *of, size_t n) {   /* one of these is there */
    char *dir[] = { "git", "rev-parse", "--absolute-git-dir", NULL }, *at = line_of(folder, dir);
    bool yes = false;
    for (size_t i = 0; at && !yes && i < n; i++) {
        char *path = yb_printf("%s/%s", at, of[i]);
        yes = yb_fs_exists(path);
        free(path);
    }
    free(at);
    return yes;
}

/* a merge, a rebase, a pick that is not over: what is there is half of each */
bool yc_lead_half(const char *folder) {
    static const char *const of[] = { "MERGE_HEAD", "CHERRY_PICK_HEAD", "REVERT_HEAD", "rebase-merge", "rebase-apply" };
    return in_git_dir(folder, of, sizeof of / sizeof *of);
}

static bool hooked(const char *folder) {   /* it has hooks that look at what is committed */
    static const char *const of[] = { "pre-commit", "commit-msg", "prepare-commit-msg" };
    char *argv[] = { "git", "rev-parse", "--git-path", "hooks", NULL }, *dir = line_of(folder, argv);
    bool yes = false;
    for (size_t i = 0; dir && !yes && i < sizeof of / sizeof *of; i++) {
        char *path = yb_path_absolute(dir) ? yb_printf("%s/%s", dir, of[i]) : yb_printf("%s/%s/%s", folder, dir, of[i]);
        yes = yb_fs_exists(path);
        free(path);
    }
    free(dir);
    return yes;
}

static int64_t size_in(void *u, const char *path) {
    char *full = yb_printf("%s/%s", (const char *)u, path);
    uv_fs_t st;
    const int64_t n = uv_fs_lstat(NULL, &st, full, NULL) == 0 ? (int64_t)st.statbuf.st_size : 0;
    uv_fs_req_cleanup(&st);
    free(full);
    return n;
}

static bool added(const char *folder, const char *paths, size_t n, char **why) {   /* a NUL after each */
    for (size_t at = 0; at < n;) {
        size_t end = at, count = 0;
        while (end < n && (end == at || end - at + strlen(paths + end) < ARGS_MOST)) { end += strlen(paths + end) + 1; count++; }
        char **argv = yb_calloc(count + 8, sizeof *argv), *out = NULL;
        int k = 0;
        argv[k++] = "git"; argv[k++] = "--literal-pathspecs"; argv[k++] = "-c"; argv[k++] = "core.safecrlf=false"; argv[k++] = "add"; argv[k++] = "-A"; argv[k++] = "--";
        for (size_t p = at; p < end; p += strlen(paths + p) + 1) argv[k++] = (char *)paths + p;
        const bool ok = yb_run_merged(folder, argv, &out, 64u << 10) == 0;
        if (!ok) { *why = out; out = NULL; }
        free(out);
        free(argv);
        if (!ok) return false;
        at = end;
    }
    return true;
}

static char *submodule_unsettled(const char *tree) {   /* one that both sides moved: what is checked out there has both. Else it would be taken as it stands, and the other side's lost */
    char *ls[] = { "git", "ls-files", "-u", "-z", NULL }, *rows = NULL, *why = NULL;
    size_t n = 0;
    bool cut = false;
    if (yb_run_bytes_head(tree, ls, &rows, &n, LIST_MOST, &cut) != 0) n = 0;
    for (size_t at = 0; at < n && !why; at += strlen(rows + at) + 1) {   /* "<mode> <name> <stage>\t<path>" */
        char *row = rows + at, *tab = strchr(row, '\t'), *oid = row + 7, *end = tab ? strchr(oid, ' ') : NULL;
        if (!end || strncmp(row, "160000 ", 7) || end[1] == '1') continue;
        *end = 0;
        char *sub = yb_printf("%s/%s", tree, tab + 1), *in[] = { "git", "merge-base", "--is-ancestor", oid, "HEAD", NULL };
        if (yb_run(sub, in, NULL, NULL, 0) != 0) why = yb_printf("the conflict in the submodule %s is not settled: what is checked out there does not have the commits of both sides", tab + 1);
        *end = ' ';
        free(sub);
    }
    free(rows);
    return why;
}

/* A merge left there for the one who does the item to settle. A file that has its marks still is not settled; any other is taken as it is (that was said to them): so
 * is one that git can leave no marks in, a picture, one that a side deleted. NULL: all are, and in the index; else what is not, or git's words */
static char *settle(const char *tree) {
    char *ls[] = { "git", "diff", "--name-only", "--diff-filter=U", "-z", NULL }, *names = NULL, *why = NULL;
    size_t n = 0;
    bool cut = false;
    if (yb_run_bytes_head(tree, ls, &names, &n, LIST_MOST, &cut) != 0 || cut) { free(names); return yb_strdup("git did not say what is in conflict"); }
    if (n) why = submodule_unsettled(tree);
    for (size_t at = 0; at < n && !why; at += strlen(names + at) + 1) {
        char *full = yb_printf("%s/%s", tree, names + at);
        size_t len = 0;
        char *text = yb_fs_kind_of(full, false) == YB_FS_FILE ? yb_fs_read(full, MARKS_MOST, &len) : NULL;
        if (text && yc_lead_marks(text, len)) why = yb_printf("the conflict in %s is not settled", names + at);
        free(text);
        free(full);
    }
    if (!why && n) added(tree, names, n, &why);
    free(names);
    return why;
}

/* p: what else it changed */
static void finish(yc_lead_commits *c, const yc_picked *p) {
    char *ci[] = { "git", "-c", NO_HOOKS, "-c", "core.commentChar=#", "commit", "-q", "--no-verify", "--no-edit", "--cleanup=strip", NULL }, *why = NULL;
    if ((!p->ntaken || added(c->tree, p->take, p->ntaken, &why)) && yb_run_merged(c->tree, ci, &why, 64u << 10) == 0) {
        c->took = p->ntake;
        c->dirty -= p->ntake;
        free(why);
        return;
    }
    c->why = why ? yc_lead_clean(why, strlen(why), 400) : yb_strdup("git did not say why");
    free(why);
}

static void commit(yc_lead_commits *c, const yc_picked *p) {
    char *reset[] = { "git", "reset", "-q", NULL }, *none[] = { "git", "diff", "--cached", "--quiet", NULL }, *why = NULL;
    char *ci[] = { "git", "-c", NO_HOOKS, "commit", "-q", "--no-verify", "-m", (char *)c->message, NULL };
    if (yb_run_merged(c->tree, reset, &why, 64u << 10) == 0) {   /* (what it had staged is among what is taken, or is left for a reason) */
        free(why);
        why = NULL;
        if (added(c->tree, p->take, p->ntaken, &why)) {
            if (yb_run(c->tree, none, NULL, NULL, 0) == 0) { c->dirty -= p->ntake; return; }   /* (nothing is other in it: a mode, the ends of its lines) */
            if (yb_run_merged(c->tree, ci, &why, 64u << 10) == 0) {
                c->took = p->ntake;
                c->dirty -= p->ntake;
                c->hooks = hooked(c->tree);
                free(why);
                return;
            }
        }
        yb_run(c->tree, reset, NULL, NULL, 0);
    }
    c->why = why ? yc_lead_clean(why, strlen(why), 400) : NULL;
    if (!c->why) c->why = yb_strdup("git did not say why");
    free(why);
}

void yc_lead_commit(yc_lead_commits *c) {
    c->dirty = -1;
    static const char *const merge[] = { "MERGE_HEAD" };
    const bool half = yc_lead_half(c->tree), settles = half && c->settles && c->message && in_git_dir(c->tree, merge, 1);
    char *unsettled = settles ? settle(c->tree) : NULL;
    char *st[] = { "git", "status", "--porcelain=v2", "-z", "--untracked-files=all", "--no-renames", "--ignore-submodules=none", NULL }, *status = NULL;
    size_t n = 0;
    bool cut = false;
    if (yb_run_bytes_head(c->tree, st, &status, &n, LIST_MOST, &cut) != 0) { free(status); c->why = unsettled; return; }
    c->began = c->start ? tree_of(c->tree, c->start) : NULL;
    if (!c->began && c->first) c->began = tree_of(c->tree, c->first);
    char now[YC_GIT_OID] = "", *err = c->began ? yc_git_tree_now(c->tree, c->index, false, now, sizeof now) : NULL;
    const bool known = c->began && !err;
    if (known) {
        char *df[] = { "git", "diff-tree", "-r", "--name-only", "--no-renames", "-z", c->began, now, NULL };
        bool more = false;
        if (yb_run_bytes_head(c->tree, df, &c->since, &c->nsince, LIST_MOST, &more) != 0) { free(c->since); c->since = NULL; c->nsince = 0; }
        cut |= more;
        if (!c->since) c->since = yb_strdup("");   /* (nothing: known, however) */
    }
    free(err);
    yc_picked p;
    yc_work_pick(status, n, c->since, c->nsince, known, size_in, (void *)c->tree, &p);
    free(status);
    c->dirty = p.ntake + p.nleft;
    c->before = p.before;
    c->left = p.left;
    c->nleft = p.nleft;
    if (settles) {
        if (unsettled) { c->why = unsettled; if (c->dirty < 1) c->dirty = 1; }
        else finish(c, &p);
    } else if (c->message && p.ntake) {
        if (cut) c->why = yb_strdup("more files are changed than ycode looks at");
        else if (!known && !c->whole) c->why = yb_strdup("it is not known which of these were so before the item was begun here");
        else if (p.merging || half) c->why = yb_strdup("a merge, a rebase or the like is under way there");
        else commit(c, &p);
    }
    free(p.take);
}

void yc_lead_commits_free(yc_lead_commits *c) {
    free(c->began); free(c->since); free(c->left); free(c->why);
    c->began = c->since = c->left = c->why = NULL;
}
