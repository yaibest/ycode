/* F7: a repository's recent history and a file's merge conflicts.
 *   RK_LOG      id a root: its last YC_LOG_MAX commits, a line each "oid \t short \t author \t time (Unix s) \t
 *               parents \t refs \t subject" (refs: branches and tags, not ycode's own hidden ones)
 *   RK_COMMIT   id a root, path an oid: `git show` of it (its message, the files' stat, the patch), cut at YC_COMMIT_MAX
 *   RK_CONFLICTS id a root, path a file: its conflicts (text/conflict.c), JSON [{line, ours, theirs}], each side cut
 *   CMD_CONFLICT_TAKE: one block resolved (ours, theirs, both) in the file, written whole (a temporary file renamed over
 *               it); once none is left, `git add` of it. On the GIT lane, one at a time for a folder. */
#include "core/core_internal.h"
#include "core/res.h"
#include "core/lanes.h"
#include "core/git/gitops.h"
#include "base/util.h"
#include "os/proc.h"
#include "text/conflict.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <yyjson.h>

#define YC_LOG_MAX 50
#define YC_COMMIT_MAX (512u << 10)    /* a commit's show past it: cut, "…" said at its end */
#define YC_CONFLICT_SIDE (4u << 10)   /* a side's text shown: its start */
#define YC_CONFLICT_FILE (8u << 20)   /* a larger file: not looked at for conflicts */

static bool oid_ok(const char *s) {
    size_t n = s ? strlen(s) : 0;
    if (n < 4 || n > 64) return false;
    for (size_t i = 0; i < n; i++) if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return false;
    return true;
}

static bool rel_ok(const char *p) {   /* relative, no "..", no leading "-" (git would read an option) */
    return p && *p && *p != '/' && *p != '-' && !strstr(p, "..") && !strchr(p, '\n');
}

char *yc_res_log(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)key; (void)extra;
    char count[16];
    yb_snprintf(count, sizeof count, "-%d", YC_LOG_MAX);
    char *argv[] = { "git", "log", count, "--no-color", "--decorate-refs=refs/heads", "--decorate-refs=refs/remotes", "--decorate-refs=refs/tags",
                     "--format=%H%x09%h%x09%an%x09%at%x09%P%x09%D%x09%s", NULL };
    char *out = NULL;
    int rc = yb_run(root, argv, NULL, &out, 1 << 20);
    if (rc == 128) { free(out); *n = 0; return yb_strdup(""); }   /* not a repository, or no commit yet: none */
    if (rc != 0 || !out) { free(out); *err = rc ? yc_git_failure(root, rc) : yb_strdup(YC_T("core-git-too-much")); return NULL; }
    *n = strlen(out);
    return out;
}

static bool stash_ok(const char *s) {   /* "stash@{N}" */
    if (!s || strncmp(s, "stash@{", 7)) return false;
    const char *p = s + 7;
    if (*p < '0' || *p > '9') return false;
    while (*p >= '0' && *p <= '9') p++;
    return p[0] == '}' && !p[1] && p - s < 16;
}

/* F7's stash: "stash@{N} \t time \t message" a line, the newest first, YC_STASH_MAX at most */
char *yc_res_stashes(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)key; (void)extra;
    char count[16];
    yb_snprintf(count, sizeof count, "-%d", YC_STASH_MAX);
    char *argv[] = { "git", "stash", "list", count, "--no-color", "--format=%gd%x09%ct%x09%gs", NULL };
    char *out = NULL;
    int rc = yb_run(root, argv, NULL, &out, 256u << 10);
    if (rc == 128) { free(out); *n = 0; return yb_strdup(""); }   /* not a repository: none */
    if (rc != 0 || !out) { free(out); *err = rc ? yc_git_failure(root, rc) : yb_strdup(YC_T("core-git-too-much")); return NULL; }
    *n = strlen(out);
    return out;
}

#ifndef S_ISREG   /* (MSVC) */
#define S_ISREG(m) (((m) & S_IFMT) == S_IFREG)
#endif
#define BLAME_FILE_MAX (4u << 20)   /* larger files: no blame (git's porcelain repeats a header a line: several times the file) */
#define BLAME_OUT_MAX (64u << 20)   /* its output at most; more: none */

/* RK_BLAME: git blame of the file as it is on disk, parsed (gitops.c); "" when git cannot (not tracked, not a repository,
 * too large): the editor then shows no blame, with no message (it is a hint, not something asked for) */
char *yc_res_blame(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)extra; (void)err;
    const char *rel = key.path;
    *n = 0;
    if (!rel_ok(rel)) return yb_strdup("");
    char *path = yb_printf("%s/%s", root, rel);
    struct stat st;
    bool fits = stat(path, &st) == 0 && S_ISREG(st.st_mode) && (uint64_t)st.st_size <= BLAME_FILE_MAX;
    free(path);
    if (!fits) return yb_strdup("");
    char *argv[] = { "git", "blame", "--porcelain", "--no-textconv", "--", (char *)rel, NULL };
    char *out = NULL;
    size_t len = 0;
    int rc = yb_run_bytes(root, argv, &out, &len, BLAME_OUT_MAX);
    if (rc != 0 || !out) { free(out); return yb_strdup(""); }
    yb_buf b = { 0 };
    yc_git_parse_blame(out, len, &b);
    free(out);
    *n = b.len;
    return b.len ? yb_buf_take(&b) : yb_strdup("");
}

char *yc_res_commit(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)extra;
    bool stash = stash_ok(key.path);
    if (!stash && !oid_ok(key.path)) { *err = yb_strdup(YC_T("core-load-failed")); return NULL; }
    char *show[] = { "git", "show", "--no-color", "--stat", "--patch", "--format=fuller", (char *)key.path, "--", NULL };
    char *stash_show[] = { "git", "stash", "show", "--no-color", "--stat", "--patch", "--include-untracked", (char *)key.path, NULL };
    char **argv = stash ? stash_show : show;
    char *out = NULL;
    bool cut = false;
    size_t len = 0;
    int rc = yb_run_bytes_head(root, argv, &out, &len, YC_COMMIT_MAX, &cut);
    if (rc != 0 && !cut) { free(out); *err = yc_git_failure(root, rc); return NULL; }
    if (cut && out) {   /* at a line's end, then a mark */
        while (len && out[len - 1] != '\n') len--;
        char *more = realloc(out, len + 8);
        if (!more) { free(out); *err = yb_strdup(YC_T("core-load-failed")); return NULL; }
        out = more;
        memcpy(out + len, "\xe2\x80\xa6\n", 4);
        len += 4;
        out[len] = 0;
    }
    for (size_t i = 0; out && i < len; i++) if (!out[i]) out[i] = ' ';   /* (a binary's NUL: shown as text) */
    *n = len;
    return out ? out : yb_strdup("");
}

char *yc_res_conflicts(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)extra; (void)err;
    yb_buf out = { 0 };
    yb_buf_puts(&out, "[]");
    if (!rel_ok(key.path)) { *n = out.len; return yb_buf_take(&out); }
    char *path = yb_printf("%s/%s", root, key.path);
    size_t len = 0;
    char *text = yb_fs_read(path, YC_CONFLICT_FILE, &len);
    free(path);
    if (!text) { *n = out.len; return yb_buf_take(&out); }
    yb_conflict *c = malloc(sizeof *c * YB_CONFLICTS_MAX);
    if (!c) abort();
    int k = yb_conflicts(text, len, c, YB_CONFLICTS_MAX);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    yyjson_mut_doc_set_root(d, arr);
    for (int i = 0; i < k; i++) {
        yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, arr);
        yyjson_mut_obj_add_int(d, o, "line", c[i].line);
        size_t on = c[i].ours_end - c[i].ours, tn = c[i].theirs_end - c[i].theirs;
        yyjson_mut_obj_add_strncpy(d, o, "ours", text + c[i].ours, yb_utf8_cut(text + c[i].ours, on, YC_CONFLICT_SIDE));
        yyjson_mut_obj_add_strncpy(d, o, "theirs", text + c[i].theirs, yb_utf8_cut(text + c[i].theirs, tn, YC_CONFLICT_SIDE));
    }
    char *json = yyjson_mut_write(d, YYJSON_WRITE_ALLOW_INVALID_UNICODE, n);
    yyjson_mut_doc_free(d);
    free(c);
    free(text);
    yb_buf_free(&out);
    return json ? json : yb_strdup("[]");
}

/* ---- one block resolved ---- */
typedef struct { int64_t root; char *folder, *rel, *err; int which, how; bool staged; } take_job;

static void take_work(void *u) {
    take_job *j = u;
    char *path = yb_printf("%s/%s", j->folder, j->rel);
    size_t len = 0, m = 0;
    char *text = yb_fs_read(path, YC_CONFLICT_FILE, &len);
    char *r = text ? yb_conflict_take(text, len, j->which, j->how, &m) : NULL;
    if (!r) j->err = yb_strdup(YC_T("core-conflict-gone"));
    else if (!yb_fs_write_atomic(path, r, m, YB_FS_FILE_SHARED, NULL)) j->err = yc_t("core-write-failed", path, NULL);
    else {
        yb_conflict c[1];
        if (yb_conflicts(r, m, c, 1) == 0) {   /* none left: marked resolved */
            char *argv[] = { "git", "add", "--", j->rel, NULL };
            char *out = NULL;
            int rc = yb_run(j->folder, argv, NULL, &out, 4096);
            if (rc) j->err = yc_git_failure(j->folder, rc);
            else j->staged = true;
            free(out);
        }
    }
    free(r);
    free(text);
    free(path);
}

static void take_after(void *u, bool ran) {
    take_job *j = u;
    if (ran && j->err) yc_toast(j->err, 2);
    yc_res_invalidate((yc_rkey){ RK_CONFLICTS, j->root, 0, j->rel });
    if (j->staged) yc_res_invalidate_root(RK_GITSTATUS, j->root);
    free(j->folder); free(j->rel); free(j->err);
    free(j);
}

void yc_conflict_take_cmd(int64_t root, const char *rel, int which, int how) {
    const char *folder = yc_root_path(root);
    if (!folder || !rel_ok(rel)) return;
    take_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->root = root;
    j->folder = yb_strdup(folder);
    j->rel = yb_strdup(rel);
    j->which = which;
    j->how = how;
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_GIT, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .serial = folder }, take_work, take_after, j);
}

/* ---- F7's stash: pushed, applied, popped, dropped (a modifying job: kept, in order per folder) ---- */
typedef struct { int64_t root; char *folder, *arg, *err; int op; } stash_job;

static void stash_work(void *u) {
    stash_job *j = u;
    char *argv[10];
    int a = 0;
    argv[a++] = "git"; argv[a++] = "stash";
    if (j->op == YC_STASH_PUSH) {
        argv[a++] = "push"; argv[a++] = "--include-untracked";
        if (j->arg && *j->arg) { argv[a++] = "-m"; argv[a++] = j->arg; }
    } else {
        argv[a++] = j->op == YC_STASH_APPLY ? "apply" : j->op == YC_STASH_POP ? "pop" : "drop";
        argv[a++] = j->arg;
    }
    argv[a] = NULL;
    char *out = NULL;
    int rc = yb_run_merged(j->folder, argv, &out, 64u << 10);
    if (rc != 0) j->err = out && *out ? yc_t("core-git-op-failed", "stash", out) : yc_git_failure(j->folder, rc);
    else if (j->op == YC_STASH_PUSH && out && strstr(out, "No local changes")) j->err = yb_strdup(YC_T("core-stash-nothing"));
    free(out);
}

static void stash_after(void *u, bool ran) {
    stash_job *j = u;
    if (ran && j->err) yc_toast(j->err, 2);
    yc_res_invalidate_root(RK_STASHES, j->root);
    yc_res_invalidate_root(RK_GITSTATUS, j->root);
    free(j->folder); free(j->arg); free(j->err);
    free(j);
}

void yc_stash_cmd(int64_t root, int op, const char *s1) {
    const char *folder = yc_root_path(root);
    if (!folder || op < YC_STASH_PUSH || op > YC_STASH_DROP) return;
    if (op != YC_STASH_PUSH && !stash_ok(s1)) return;
    if (op == YC_STASH_PUSH && s1 && (strlen(s1) > 200 || s1[0] == '-')) return;   /* (a message, not an option) */
    stash_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->root = root;
    j->folder = yb_strdup(folder);
    j->arg = s1 ? yb_strdup(s1) : NULL;
    j->op = op;
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_GIT, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .serial = folder }, stash_work, stash_after, j);
}
