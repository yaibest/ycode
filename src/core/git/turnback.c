/* turnback.h: the turns' pairs of snapshots compared one after another, in one git, and the files put back. */
#include "core/git/turnback.h"
#include "core/git/gitops.h"
#include "proto/msg.h"
#include "os/fs.h"
#include "os/proc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PATHS_ONE_GIT 24000        /* bytes of paths on one command line (Windows takes 32K) */
#define PATHS_MOST 256

char *yc_turn_ref(const char *prefix, int turn, int64_t id, const char *side) {
    return yb_printf("%s/%d/%lld%s%s", prefix, turn, (long long)id, side ? "/" : "", side ? side : "");
}

/* ---- pure ---- */

/* ":<mode> <mode> <oid> <oid> <letter>", a NUL after it */
static bool head_of(const char *s, size_t n, yc_raw_change *c) {
    if (n < 19 || s[0] != ':' || s[7] != ' ' || s[14] != ' ') return false;
    size_t oid = strcspn(s + 15, " ");
    if (!oid || n != 15 + 2 * oid + 3 || s[15 + oid] != ' ' || s[16 + 2 * oid] != ' ') return false;
    c->head = s;
    c->was = memcmp(s + 1, "000000", 6) != 0;
    c->is = memcmp(s + 8, "000000", 6) != 0;
    c->repo = !memcmp(s + 1, "160000", 6) || !memcmp(s + 8, "160000", 6);
    return true;
}

int yc_git_parse_raw(const char *out, size_t n, yc_raw_change *c, int max, int *steps) {
    int k = 0;
    size_t i = 0;
    *steps = 0;
    while (i < n) {
        if (out[i] != ':') {   /* "<tree> <tree>\n": the next pair's */
            const char *nl = memchr(out + i, '\n', n - i);
            if (!nl) break;
            i = (size_t)(nl - out) + 1;
            ++*steps;
            continue;
        }
        const char *end = memchr(out + i, 0, n - i), *path = end ? end + 1 : NULL;
        const char *stop = path && path < out + n ? memchr(path, 0, (size_t)(out + n - path)) : NULL;
        if (!stop) break;   /* cut short */
        if (k == max) return k;
        yc_raw_change x = { .step = *steps - 1, .path = path };
        if (*steps && stop > path && head_of(out + i, (size_t)(end - (out + i)), &x)) c[k++] = x;
        i = (size_t)(stop - out) + 1;
    }
    return k;
}

/* b left the file as a found it: the mode and the name */
static bool same_again(const yc_raw_change *a, const yc_raw_change *b) {
    size_t na = strcspn(a->head + 15, " "), nb = strcspn(b->head + 15, " ");
    return na == nb && !memcmp(a->head + 1, b->head + 8, 6) && !memcmp(a->head + 15, b->head + 16 + nb, na);
}

static int by_path(const void *a, const void *b) {
    const yc_raw_change *x = a, *y = b;
    int d = strcmp(x->path, y->path);
    return d ? d : x->step - y->step;
}

void yc_back_fold(yc_raw_change *c, int n, yc_back_file *back, int *nback, yc_back_file *left, int *nleft) {
    *nback = *nleft = 0;
    yb_qsort(c, (size_t)n, sizeof *c, by_path);
    for (int i = 0, j; i < n; i = j) {
        int first = -1;            /* the turn's change of it the first */
        bool others = false, repo = false;
        for (j = i; j < n && !strcmp(c[j].path, c[i].path); j++) {
            if (first < 0 && c[j].step % 2) continue;   /* before any of the turns touched it */
            if (first < 0) first = j;
            others |= c[j].step % 2 != 0;
            repo |= c[j].repo;
        }
        if (first < 0 || same_again(&c[first], &c[j - 1])) continue;   /* (as it was, whoever put it back) */
        yc_back_file f = { c[i].path, c[first].step / 2, !c[first].was };
        if (others || repo) left[(*nleft)++] = f; else back[(*nback)++] = f;
    }
}

/* ---- git ---- */

typedef struct { char a[YC_GIT_OID], b[YC_GIT_OID], from[YC_GIT_OID]; } pair_trees;

/* every pair's trees, in one git; from: the commit the folder was on before it ("" none) */
static bool trees_of(const char *repo, const char *prefix, const yc_turn_pair *pairs, int n, pair_trees *t) {
    char *under = yb_printf("%s/", prefix), *out = NULL;
    char *ls[] = { "git", "for-each-ref", "--format=%(refname) %(tree) %(parent)", under, NULL };
    bool ok = yb_run(repo, ls, NULL, &out, YC_BACK_OUT) == 0;
    size_t skip = strlen(under);
    for (char *s = out, *nl; ok && s && *s; s = nl ? nl + 1 : NULL) {
        nl = strchr(s, '\n');
        if (nl) *nl = 0;
        int turn = 0, at = 0;
        long long id = 0;
        char side = 0, tree[YC_GIT_OID] = "", from[YC_GIT_OID] = "";
        if (strncmp(s, under, skip) || sscanf(s + skip, "%d/%lld/%c%n", &turn, &id, &side, &at) != 3 || (side != 'a' && side != 'b')) continue;
        if (sscanf(s + skip + at, " %71s %71s", tree, from) < 1) continue;
        for (int i = 0; i < n; i++) {
            if (pairs[i].turn != turn || pairs[i].id != id) continue;
            memcpy(side == 'a' ? t[i].a : t[i].b, tree, sizeof tree);
            if (side == 'a') memcpy(t[i].from, from, sizeof from);
        }
    }
    free(out);
    free(under);
    return ok;
}

static int commits_since(const char *repo, const char *from) {
    char *range = from[0] ? yb_printf("%s..HEAD", from) : yb_strdup("HEAD"), *out = NULL;
    char *argv[] = { "git", "rev-list", "--count", range, NULL };
    int n = yb_run(repo, argv, NULL, &out, 64) == 0 && out ? atoi(out) : 0;
    free(out);
    free(range);
    return n;
}

/* the pairs that are there compared one after another, in one git: a1 b1, b1 a2, a2 b2 … bn now; first: two trees compared before
 * them (NULL none). *of: those pairs' places (malloc'd, *there of them); from: the commit before the first. The records are in
 * *mem; *many: past YC_BACK_OUT, none of them */
static char *chain(const char *repo, const char *prefix, const yc_turn_pair *pairs, int n, const char *first, const char *now, const char *tmp,
                   yc_raw_change **c, int *nc, char **mem, int **of, int *there, char from[YC_GIT_OID], bool *many) {
    pair_trees *t = calloc((size_t)n + 1, sizeof *t);
    int k = 0, *at = calloc((size_t)n + 1, sizeof *at);
    if (!t || !at) abort();
    char *err = NULL, *out = NULL;
    *of = at;
    *there = 0;
    if (n && !trees_of(repo, prefix, pairs, n, t)) { err = yc_t("core-git-step-failed", "for-each-ref", NULL); goto done; }
    for (int i = 0; i < n; i++) if (t[i].a[0] && t[i].b[0]) at[k++] = i;
    *there = k;
    if (!k) goto done;
    memcpy(from, t[at[0]].from, YC_GIT_OID);
    yb_buf in = { 0 };
    if (first) yb_buf_puts(&in, first);
    for (int i = 0; i < k; i++) {
        char line[4 * YC_GIT_OID];
        yb_snprintf(line, sizeof line, "%s %s\n%s %s\n", t[at[i]].a, t[at[i]].b, t[at[i]].b, i + 1 < k ? t[at[i + 1]].a : now);
        yb_buf_puts(&in, line);
    }
    char *dt[] = { "git", "diff-tree", "-r", "-z", "--raw", "--no-renames", "--no-abbrev", "--stdin", NULL };
    size_t len = 0;
    bool wrote = yb_fs_write_file(tmp, in.p, in.len, YB_FS_FILE_PRIVATE, NULL);
    yb_buf_free(&in);
    int rc = wrote ? yb_run_stdin_bytes(repo, dt, tmp, &out, &len, YC_BACK_OUT) : -1;
    yb_fs_remove(tmp, NULL);
    if (rc == 0 && !out) { *many = true; goto done; }
    if (rc != 0) { err = yc_t("core-git-step-failed", "diff-tree", NULL); goto done; }
    int most = 0, steps = 0;
    for (size_t i = 0; i < len; i++) most += !out[i];
    most = most / 2 + 1;
    *c = malloc(sizeof **c * (size_t)most);
    if (!*c) abort();
    *nc = yc_git_parse_raw(out, len, *c, most, &steps);
    if (steps != 2 * k + (first != NULL)) err = yc_t("core-git-step-failed", "diff-tree", NULL);
    *mem = out;
    out = NULL;
done:
    free(out);
    free(t);
    return err;
}

char *yc_back_plan_make(const char *repo, const char *prefix, const yc_turn_pair *pairs, int n, const char *now, const char *tmp, yc_back_plan *p) {
    memset(p, 0, sizeof *p);
    if (n < 1) return NULL;
    yc_raw_change *c = NULL;
    int k = 0, *of = NULL;
    char from[YC_GIT_OID] = "", *err = chain(repo, prefix, pairs, n, NULL, now, tmp, &c, &k, &p->mem, &of, &p->pairs, from, &p->many);
    if (!err && c) {
        p->back = malloc(sizeof *p->back * (size_t)(k + 1));
        p->left = malloc(sizeof *p->left * (size_t)(k + 1));
        if (!p->back || !p->left) abort();
        yc_back_fold(c, k, p->back, &p->nback, p->left, &p->nleft);
        for (int i = 0; i < p->nback; i++) p->back[i].pair = of[p->back[i].pair];
        for (int i = 0; i < p->nleft; i++) p->left[i].pair = of[p->left[i].pair];
        if (p->nback > YC_BACK_FILES) { p->many = true; p->nback = p->nleft = 0; }
        p->commits = commits_since(repo, from);
    }
    free(c);
    free(of);
    return err;
}

/* ---- whose the uncommitted changes are ---- */

/* one side of a record: its mode and its name; the same of both: the same content */
typedef struct { const char *mode, *oid; size_t n; } side;
static side was_of(const yc_raw_change *c) { return (side){ c->head + 1, c->head + 15, strcspn(c->head + 15, " ") }; }
static side is_of(const yc_raw_change *c) { size_t n = strcspn(c->head + 15, " "); return (side){ c->head + 8, c->head + 16 + n, n }; }
static bool same_side(side a, side b) { return a.n == b.n && !memcmp(a.mode, b.mode, 6) && !memcmp(a.oid, b.oid, a.n); }

int yc_mine_fold(yc_raw_change *c, int n, yc_mine_file *out) {
    int k = 0;
    yb_qsort(c, (size_t)n, sizeof *c, by_path);
    for (int i = 0, j; i < n; i = j) {
        for (j = i + 1; j < n && !strcmp(c[j].path, c[i].path); j++) {}
        if (c[i].step) continue;   /* as the last commit has it: nothing to commit */
        const side head = was_of(&c[i]);
        side at = is_of(&c[i]);
        bool mine = false, others = false;
        for (int s = j - 1; s > i && !same_side(at, head); s--) {   /* back through its changes, to what was committed */
            if (!same_side(is_of(&c[s]), at)) break;   /* (it does not follow: not known further back) */
            if (c[s].step % 2) mine = true; else others = true;
            at = was_of(&c[s]);
        }
        if (mine) out[k++] = (yc_mine_file){ c[i].path, others || !same_side(at, head) };
    }
    return k;
}

char *yc_turns_mine(const char *repo, const char *prefix, const yc_turn_pair *pairs, int n, const char *now, const char *tmp, yb_buf *out) {
    char *tree = NULL, *rev[] = { "git", "rev-parse", "--verify", "--quiet", "HEAD^{tree}", NULL };
    if (yb_run(repo, rev, NULL, &tree, 256) != 0 || !tree || !*tree) {   /* no commit yet: the empty tree, by the repository's own hash */
        free(tree);
        tree = NULL;
        char *none[] = { "git", "hash-object", "-t", "tree", "--stdin", NULL };
        size_t len = 0;
        if (!yb_fs_write_file(tmp, "", 0, YB_FS_FILE_PRIVATE, NULL) || yb_run_stdin_bytes(repo, none, tmp, &tree, &len, 256) != 0 || !tree) {
            free(tree);
            return yc_t("core-git-step-failed", "rev-parse", NULL);
        }
    }
    tree[strcspn(tree, "\r\n")] = 0;
    char *first = yb_printf("%s %s\n", tree, now), *mem = NULL, from[YC_GIT_OID];
    yc_raw_change *c = NULL;
    int k = 0, there = 0, *of = NULL;
    bool many = false;
    char *err = chain(repo, prefix, pairs, n, first, now, tmp, &c, &k, &mem, &of, &there, from, &many);   /* (many: nothing is said to be its) */
    if (!err && c) {
        yc_mine_file *f = malloc(sizeof *f * (size_t)(k + 1));
        if (!f) abort();
        int m = yc_mine_fold(c, k, f);
        for (int i = 0; i < m; i++) {
            if (strpbrk(f[i].path, "\t\n")) continue;   /* (RK_CHANGES cannot list it either) */
            yb_buf_puts(out, f[i].mixed ? "m\t" : "o\t");
            yb_buf_puts(out, f[i].path);
            yb_buf_puts(out, "\n");
        }
        free(f);
    }
    free(c); free(of); free(mem); free(first); free(tree);
    return err;
}

/* the folders a file made was alone in go with it, up to the repository's top */
static void empty_folders(const char *repo, const char *path) {
    char *full = yb_printf("%s/%s", repo, path);
    size_t top = strlen(repo);
    for (char *slash; (slash = strrchr(full, '/')) && (size_t)(slash - full) > top;) {
        *slash = 0;
        if (!yb_fs_remove(full, NULL)) break;   /* (not empty) */
    }
    free(full);
}

static bool taken_by_folder(const char *repo, const char *path) {
    char *full = yb_printf("%s/%s", repo, path);
    bool is = yb_fs_kind_of(full, false) == YB_FS_DIR;
    free(full);
    return is;
}

static int by_pair(const void *a, const void *b) {
    const yc_back_file *x = a, *y = b;
    return x->pair != y->pair ? x->pair - y->pair : strcmp(x->path, y->path);
}

char *yc_back_apply(const char *repo, const char *prefix, const yc_turn_pair *pairs, yc_back_plan *p, int *done) {
    *done = 0;
    for (int i = 0; i < p->nback; i++) {   /* those made first: a folder may stand where a file is to be again */
        if (!p->back[i].made) continue;
        char *full = yb_printf("%s/%s", repo, p->back[i].path);
        if (yb_fs_remove(full, NULL)) ++*done;
        free(full);
        empty_folders(repo, p->back[i].path);
    }
    yb_qsort(p->back, (size_t)p->nback, sizeof *p->back, by_pair);
    char *err = NULL;
    for (int i = 0; i < p->nback && !err;) {
        const int pair = p->back[i].pair;
        char *ref = yc_turn_ref(prefix, pairs[pair].turn, pairs[pair].id, "a");
        char *argv[8 + PATHS_MOST + 1] = { "git", "--literal-pathspecs", "restore", "--source", ref, "--worktree", "--" };
        int n = 0;
        for (size_t bytes = 0; i < p->nback && p->back[i].pair == pair && n < PATHS_MOST && bytes < PATHS_ONE_GIT; i++) {
            if (p->back[i].made) continue;
            if (taken_by_folder(repo, p->back[i].path)) { p->left[p->nleft++] = p->back[i]; continue; }   /* (there is room: a path is in one list) */
            argv[7 + n++] = (char *)p->back[i].path;
            bytes += strlen(p->back[i].path) + 1;
        }
        argv[7 + n] = NULL;
        char *out = NULL;
        if (n && yb_run_merged(repo, argv, &out, 64u << 10) != 0) err = yc_t("core-git-op-failed", "restore", out ? out : "");
        else *done += n;
        free(out);
        free(ref);
    }
    return err;
}

void yc_back_plan_free(yc_back_plan *p) {
    free(p->back);
    free(p->left);
    free(p->mem);
    memset(p, 0, sizeof *p);
}

bool yc_refs_drop(const char *repo, const char *prefix, const char *tmp) {
    char *list = NULL, *under = yb_printf("%s/", prefix);
    char *ls[] = { "git", "for-each-ref", "--format=delete %(refname)", under, NULL };
    bool ok = yb_run(repo, ls, NULL, &list, 4u << 20) == 0;
    free(under);
    if (ok && list && *list) {
        char *upd[] = { "git", "update-ref", "--stdin", NULL }, *out = NULL;
        ok = yb_fs_write_file(tmp, list, strlen(list), YB_FS_FILE_PRIVATE, NULL) && yb_run_stdin(repo, upd, tmp, &out, 64u << 10) == 0;
        free(out);
        yb_fs_remove(tmp, NULL);
    }
    free(list);
    return ok;
}
