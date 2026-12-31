#include "core/git/gitops.h"
#include "core/git/wtparse.h"
#include "core/parts.h"
#include "os/proc.h"
#include "base/util.h"
#include "os/fs.h"
#include <uv.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define YC_DIFF_MAX_FILE (512u * 1024u)
#define YC_DIFF_MAX_FILES 300

bool yc_git_is_repo(const char *path) {
    char *argv[] = { "git", "rev-parse", "--is-inside-work-tree", NULL };
    char *out = NULL;
    int rc = yb_run(path, argv, NULL, &out, 1024);
    bool ok = rc == 0 && out && !strncmp(out, "true", 4);
    free(out);
    return ok;
}

char *yc_git_failure(const char *repo, int rc) {
    if (rc == YB_RUN_TIMEOUT) return yb_strdup(YC_ERR_TRANSIENT YC_T("core-git-timeout"));
    if (rc == YB_RUN_CANCELLED) return yb_strdup(YC_ERR_TRANSIENT YC_T("core-git-cancelled"));
    char *argv[] = { "git", "rev-parse", "--git-dir", NULL };   /* is it one at all? */
    char *out = NULL;
    int r = yb_run(repo, argv, NULL, &out, 4096);
    free(out);
    if (r == YB_RUN_TIMEOUT || r == YB_RUN_CANCELLED) return yb_strdup(YC_ERR_TRANSIENT YC_T("core-git-timeout"));
    if (r == 128) return NULL;   /* not a repository */
    char code[16];
    yb_snprintf(code, sizeof code, "%d", rc);
    char *e = yb_printf(YC_T("core-git-failed") "\x1f%s", code);
    if (rc == YB_RUN_FAILED) { char *t = yb_printf(YC_ERR_TRANSIENT "%s", e); free(e); e = t; }   /* could not start (a moment's lack of something) */
    return e;
}

char *yc_git_branch(const char *path) {
    char *argv[] = { "git", "rev-parse", "--abbrev-ref", "HEAD", NULL };
    char *out = NULL;
    if (yb_run(path, argv, NULL, &out, 4096) != 0) { free(out); return NULL; }
    if (out) { char *nl = strchr(out, '\n'); if (nl) *nl = 0; }
    return out;
}

static bool looks_binary(const char *s, size_t n) {
    size_t k = n < 8000 ? n : 8000;
    return memchr(s, 0, k) != NULL;
}

/* the NUL terminated field at out[*at], or NULL when it runs past n; *at moves past it */
static const char *field(const char *out, size_t n, size_t *at) {
    if (*at >= n) return NULL;
    const char *f = out + *at;
    const char *nul = memchr(f, 0, n - *at);
    if (!nul) return NULL;
    *at = (size_t)(nul - out) + 1;
    return f;
}

/* one side of XY as a change, by Winc's order (crates/winc-editor/src/git.rs, Change::from_code
 * and Entry::shown, Apache-2.0): 0 none, then 1 D, 2 U, 3 A, 4 R, 5 M, 6 ! */
static int change_rank(char c) {
    switch (c) {
    case 'D': return 1;
    case '?': return 2;
    case 'A': return 3;
    case 'R': case 'C': return 4;
    case 'M': case 'T': return 5;
    case 'U': return 6;
    default: return 0;
    }
}

static char change_of(char x, char y) {
    static const char letter[] = { 'M', 'D', 'U', 'A', 'R', 'M', '!' };
    /* both sides added or deleted, or either unmerged: a conflict */
    if (x == 'U' || y == 'U' || (x == 'A' && y == 'A') || (x == 'D' && y == 'D')) return '!';
    int a = change_rank(x), b = change_rank(y);
    return letter[a > b ? a : b];   /* neither: modified, as Winc shows it */
}

int yc_git_parse_status(const char *out, size_t n, yc_git_entry *e, int max) {
    /* entries: XY<space>path\0, and renames and copies add the original path\0 */
    int count = 0;
    size_t at = 0;
    const char *f;
    while (count < max && (f = field(out, n, &at))) {
        size_t len = strlen(f);
        if (len < 4 || f[2] != ' ') continue;
        char x = f[0], y = f[1];
        if ((x == 'R' || x == 'C') && !field(out, n, &at)) break;   /* the original name, skipped */
        char status = x == '?' ? 'A' : (x != ' ' ? x : y);
        if (status == 'R') status = 'M';
        e[count++] = (yc_git_entry){ status, f + 3, change_of(x, y), x };
    }
    return count;
}

int yc_git_parse_name_status(const char *out, size_t n, yc_git_entry *e, int max) {
    /* entries: S\0path\0 */
    int count = 0;
    size_t at = 0;
    const char *st, *path;
    while (count < max && (st = field(out, n, &at)) && (path = field(out, n, &at))) {
        if (!st[0] || !path[0]) continue;
        e[count++] = (yc_git_entry){ st[0], path, st[0] };
    }
    return count;
}

static char *show(const char *repo, const char *rev, const char *path) {
    char *spec = yb_printf("%s:%s", rev, path);
    char *argv[] = { "git", "show", spec, NULL };
    char *text = NULL;
    size_t n = 0;   /* (its real length: a NUL is what makes it binary) */
    if (yb_run_bytes(repo, argv, &text, &n, YC_DIFF_MAX_FILE) != 0) { free(text); text = NULL; }
    free(spec);
    if (text && looks_binary(text, n)) { free(text); text = yb_strdup("(binary file)"); }
    return text;
}

/* ---- many files' texts in two gits instead of one a file (V8: the working tree's changes, 43 gits of ~15 ms each on 21
 * files): `cat-file --batch-check` for their sizes, then `cat-file --batch` for those up to YC_DIFF_MAX_FILE ---- */

#define BATCH_OUT_MAX (64u << 20)   /* the texts of one batch together; past it each file is read on its own (show) */

/* a unique file for a git's stdin: the system's temp folder (gitops has no data folder), this process, this call */
static char *batch_file(const void *tag) {
    char dir[1024];
    size_t n = sizeof dir;
    if (uv_os_tmpdir(dir, &n) != 0) yb_snprintf(dir, sizeof dir, "/tmp");
    return yb_printf("%s/ycode-batch-%ld-%p.txt", dir, (long)uv_os_getpid(), tag);
}

/* the specs' lines ("rev:path"), each to git's stdin; false when one cannot be one (a path with a newline) */
static bool batch_write(const char *path, char *const *specs, int n) {
    for (int i = 0; i < n; i++) if (strchr(specs[i], '\n') || strchr(specs[i], '\r')) return false;
    yb_buf b = { 0 };
    for (int i = 0; i < n; i++) { yb_buf_puts(&b, specs[i]); yb_buf_puts(&b, "\n"); }
    bool ok = yb_fs_write_file(path, b.p ? b.p : "", b.len, YB_FS_FILE_PRIVATE, NULL);
    yb_buf_free(&b);
    return ok;
}

/* texts[i]: spec i's text (malloc'd; "(binary file)" for a binary one), NULL when it has none (missing, not a blob, over
 * YC_DIFF_MAX_FILE): as show() would give them, in two gits */
static void show_many(const char *repo, char *const *specs, int n, char **texts) {
    for (int i = 0; i < n; i++) texts[i] = NULL;
    if (n <= 0) return;
    char tag = 0;   /* (its address names the file) */
    char *in = batch_file(&tag);
    bool *want = calloc((size_t)n, sizeof *want);
    if (!want) abort();
    bool batched = false;
    if (batch_write(in, specs, n)) {
        /* the sizes first: "<oid> blob <size>" or "<spec> missing" a line each, in order */
        char *check[] = { "git", "cat-file", "--batch-check", NULL };
        char *sizes = NULL;
        size_t sn = 0;
        int k = 0, wanted = 0;
        if (yb_run_stdin_bytes(repo, check, in, &sizes, &sn, 4u << 20) == 0 && sizes) {
            for (char *line = sizes; k < n && line < sizes + sn;) {
                char *nl = memchr(line, '\n', (size_t)(sizes + sn - line));
                if (!nl) break;
                *nl = 0;
                char type[16] = "";
                unsigned long long size = 0;
                if (sscanf(line, "%*s %15s %llu", type, &size) == 2 && !strcmp(type, "blob") && size <= YC_DIFF_MAX_FILE) { want[k] = true; wanted++; }
                k++;
                line = nl + 1;
            }
        }
        free(sizes);
        if (k == n) {
            batched = true;
            char **fetch = malloc(sizeof *fetch * (size_t)(wanted ? wanted : 1));
            if (!fetch) abort();
            int m = 0;
            for (int i = 0; i < n; i++) if (want[i]) fetch[m++] = specs[i];
            char *out = NULL;
            size_t on = 0;
            char *cat[] = { "git", "cat-file", "--batch", NULL };
            if (m && batch_write(in, fetch, m) && yb_run_stdin_bytes(repo, cat, in, &out, &on, BATCH_OUT_MAX) == 0 && out) {
                size_t at = 0;
                for (int i = 0; i < n; i++) {
                    if (!want[i]) continue;
                    char *nl = memchr(out + at, '\n', on - at);
                    if (!nl) break;
                    *nl = 0;
                    char type[16] = "";
                    unsigned long long size = 0;
                    bool blob = sscanf(out + at, "%*s %15s %llu", type, &size) == 2 && !strcmp(type, "blob");
                    at = (size_t)(nl - out) + 1;
                    if (!blob) continue;   /* (it changed between the two gits: none) */
                    if (size > on - at) break;   /* cut short: the rest have none */
                    texts[i] = yb_strndup(out + at, (size_t)size);
                    if (looks_binary(out + at, (size_t)size)) { free(texts[i]); texts[i] = yb_strdup("(binary file)"); }
                    at += (size_t)size + (at + size < on && out[at + size] == '\n');
                }
            } else if (m) batched = false;   /* over BATCH_OUT_MAX, or git failed: a file at a time */
            free(out);
            free(fetch);
        }
    }
    yb_fs_remove(in, NULL);
    free(in);
    free(want);
    if (!batched) for (int i = 0; i < n; i++) {   /* as before: a git a file */
        const char *colon = strchr(specs[i], ':');
        char *rev = colon ? yb_strndup(specs[i], (size_t)(colon - specs[i])) : yb_strdup("");
        texts[i] = show(repo, rev, colon ? colon + 1 : specs[i]);
        free(rev);
    }
}

char *yc_git_changes(const char *repo, yc_git_file_cb cb, void *u) {
    char *argv[] = { "git", "status", "--porcelain=v1", "-z", "--untracked-files=all", NULL };
    char *out = NULL;
    size_t n = 0;
    int rc = yb_run_bytes(repo, argv, &out, &n, 8u << 20);
    if (rc != 0 || !out) {
        free(out);
        if (rc == 0) return yb_strdup(YC_T("core-git-too-much"));   /* over 8 MB of status */
        char *e = yc_git_failure(repo, rc);
        return e ? e : yb_strdup(YC_T("core-not-git"));
    }
    yc_git_entry *e = malloc(sizeof *e * YC_DIFF_MAX_FILES);
    int count = yc_git_parse_status(out, n, e, YC_DIFF_MAX_FILES);
    /* the texts asked of git, all at once: HEAD's (but for a file new to it), the staging area's where it differs from
     * HEAD (status's X; ' ' the same, '?' untracked: none) */
    char **specs = malloc(sizeof *specs * (size_t)(2 * count + 1)), **texts = malloc(sizeof *texts * (size_t)(2 * count + 1));
    int *old_at = malloc(sizeof *old_at * (size_t)(count + 1)), *index_at = malloc(sizeof *index_at * (size_t)(count + 1));
    if (!specs || !texts || !old_at || !index_at) abort();
    int ns = 0;
    for (int i = 0; i < count; i++) {
        old_at[i] = e[i].status == 'A' ? -1 : ns;   /* untracked or newly added: nothing in HEAD */
        if (old_at[i] >= 0) specs[ns++] = yb_printf("HEAD:%s", e[i].path);
        index_at[i] = e[i].index != ' ' && e[i].index != '?' ? ns : -1;
        if (index_at[i] >= 0) specs[ns++] = yb_printf(":%s", e[i].path);
    }
    show_many(repo, specs, ns, texts);
    for (int i = 0; i < count; i++) {
        char *old_text = old_at[i] >= 0 ? texts[old_at[i]] : NULL;
        char *new_text = NULL;
        if (e[i].status != 'D') {
            char *full = yb_printf("%s/%s", repo, e[i].path);
            size_t len = 0;
            new_text = yb_fs_read(full, YC_DIFF_MAX_FILE, &len);
            if (new_text && looks_binary(new_text, len)) { free(new_text); new_text = yb_strdup("(binary file)"); }
            free(full);
        }
        /* the staging area's: when status says it differs from HEAD; else it is HEAD's (none staged) */
        const char *o = old_text ? old_text : "";
        const char *x = index_at[i] >= 0 ? (texts[index_at[i]] ? texts[index_at[i]] : "") : o;
        char status = e[i].status == 'A' && e[i].change == 'U' ? '?' : e[i].status;   /* untracked: its own group in the Git view */
        cb(u, e[i].path, status, o, new_text ? new_text : "", strcmp(x, o) ? x : NULL);
        free(new_text);
    }
    for (int i = 0; i < ns; i++) { free(specs[i]); free(texts[i]); }
    free(specs);
    free(texts);
    free(old_at);
    free(index_at);
    free(e);
    free(out);
    return NULL;
}

char *yc_git_worktree_add(const char *repo, const char *branch, const char *path, const char *oid) {
    char *argv[] = { "git", "-c", "checkout.workers=0", "worktree", "add", "--no-track", "-b", (char *)branch, (char *)path, (char *)oid, NULL };
    char *out = NULL;
    int rc = yb_run_merged(repo, argv, &out, 64u << 10);
    if (rc == 0) { free(out); return NULL; }
    char *e = out && *out ? yb_strdup(out) : yc_t("core-git-op-failed", "worktree add", NULL);
    free(out);
    size_t n = strlen(e);
    while (n && (e[n - 1] == '\n' || e[n - 1] == ' ')) e[--n] = 0;
    return e;
}

char *yc_git_head_oid(const char *repo, char **ref) {
    if (ref) *ref = NULL;
    char *argv[] = { "git", "rev-parse", "--verify", "--quiet", "HEAD^{commit}", NULL };
    char *out = NULL;
    if (yb_run(repo, argv, NULL, &out, 256) != 0 || !out) { free(out); return NULL; }
    out[strcspn(out, "\r\n")] = 0;
    if (strlen(out) < 40) { free(out); return NULL; }
    if (ref) *ref = yc_git_branch(repo);
    return out;
}

void yc_git_worktree_rollback(const char *repo, const char *path, const char *branch, const char *oid) {
    char *out = NULL;
    char *rm[] = { "git", "worktree", "remove", "--force", (char *)path, NULL };
    yb_run_merged(repo, rm, &out, 64u << 10);
    free(out);
    out = NULL;
    if (yb_fs_kind_of(path, false) == YB_FS_DIR) yb_fs_remove(path, NULL);   /* left empty (add stopped before checking out): it goes; with files in it, it stays */
    char *prune[] = { "git", "worktree", "prune", NULL };
    yb_run_merged(repo, prune, &out, 64u << 10);
    free(out);
    out = NULL;
    if (branch && oid) {   /* compared: a branch moved since (someone committed on it) is not ours to delete */
        char *refname = yb_printf("refs/heads/%s", branch);
        char *del[] = { "git", "update-ref", "-d", refname, (char *)oid, NULL };
        yb_run_merged(repo, del, &out, 64u << 10);
        free(out);
        free(refname);
    }
}

/* Commit. With `paths` (one a line), those files as they are now, the rest left alone: they are
 * added (new, changed or deleted) and the commit takes only them. Without, what is staged when
 * something is, else everything. `amend` rewrites the last commit (its message kept when `message`
 * is empty). */
char *yc_git_commit(const char *repo, const char *message, const char *paths, bool amend, char **summary) {
    if (summary) *summary = NULL;
    char *out = NULL;
    int npaths = 0;
    for (const char *p = paths; p && *p; p++) npaths += *p == '\n';
    if (paths && *paths && paths[strlen(paths) - 1] != '\n') npaths++;
    char **argv = calloc((size_t)npaths + 9, sizeof *argv);
    char *list = paths && *paths ? yb_strdup(paths) : NULL;
    int k = 0;
    if (list) {
        argv[k++] = "git"; argv[k++] = "--literal-pathspecs"; argv[k++] = "add"; argv[k++] = "-A"; argv[k++] = "--";   /* (a path is a path: "[id].ts" is no pattern) */
        int first = k;
        for (char *rest = list, *p; (p = yc_next_part(&rest, '\n')); ) argv[k++] = p;
        argv[k] = NULL;
        if (yb_run_merged(repo, argv, &out, 1 << 20) != 0) {
            char *e = yc_t("core-git-op-failed", "add", out ? out : "");
            free(out); free(list); free(argv);
            return e;
        }
        free(out);
        out = NULL;
        /* the commit: the same paths, after the options */
        int n = k - first;
        memmove(argv + 7, argv + first, sizeof *argv * (size_t)n);
        k = 0;
        argv[k++] = "git"; argv[k++] = "--literal-pathspecs"; argv[k++] = "commit";
        argv[k++] = amend ? "--amend" : "--quiet";
        argv[k++] = message && *message ? "-m" : "--no-edit";
        argv[k++] = message && *message ? (char *)message : "--quiet";
        argv[k++] = "--";
        k += n;
        argv[k] = NULL;
    } else {
        char *staged[] = { "git", "diff", "--cached", "--quiet", NULL };
        int any = yb_run(repo, staged, NULL, &out, 1 << 16);   /* 1: something is staged, commit just that */
        free(out);
        out = NULL;
        if (any != 1 && !amend) {
            char *add[] = { "git", "add", "-A", NULL };
            if (yb_run_merged(repo, add, &out, 1 << 20) != 0) { char *e = yc_t("core-git-op-failed", "add", out ? out : ""); free(out); free(argv); return e; }
            free(out);
            out = NULL;
        }
        argv[k++] = "git"; argv[k++] = "commit";
        if (amend) argv[k++] = "--amend";
        if (message && *message) { argv[k++] = "-m"; argv[k++] = (char *)message; }
        else argv[k++] = "--no-edit";
        argv[k] = NULL;
    }
    int rc = yb_run_merged(repo, argv, &out, 1 << 20);
    free(argv);
    free(list);
    if (rc != 0) { char *e = yc_t("core-git-op-failed", "commit", out ? out : ""); free(out); return e; }
    if (summary) {
        char *log = NULL, *one[] = { "git", "log", "-1", "--format=%h %s", NULL };
        if (yb_run(repo, one, NULL, &log, 1 << 12) == 0 && log) { size_t n = strcspn(log, "\n"); *summary = yb_strndup(log, n);   /* "abc1234 its subject": the job says it (YC_T) */ }
        free(log);
    }
    free(out);
    return NULL;
}

/* Discard a file's changes: back to HEAD, in the staging area and the working tree. A file HEAD
 * does not have (untracked, or added) is not touched here; the UI moves it to the trash. */
char *yc_git_discard(const char *repo, const char *path) {
    char *out = NULL;
    char *argv[] = { "git", "checkout", "HEAD", "--", (char *)path, NULL };
    int rc = yb_run_merged(repo, argv, &out, 1 << 16);
    char *e = rc ? yc_t("core-git-op-failed", "checkout", out ? out : "") : NULL;
    free(out);
    return e;
}

static char *trim_line(char *s);

char *yc_git_stage_text(const char *repo, const char *path, const char *text, const char *tmp_dir) {
    char *out = NULL;
    if (!text) {
        char *rm[] = { "git", "rm", "--cached", "-q", "--", (char *)path, NULL };
        int rc = yb_run_merged(repo, rm, &out, 1 << 16);
        char *e = rc ? yc_t("core-git-op-failed", "rm --cached", out ? out : "") : NULL;
        free(out);
        return e;
    }
    static unsigned counter;
    char *tmp = yb_printf("%s/stage-%u-%u.tmp", tmp_dir, (unsigned)time(NULL), counter++);
    int we = 0;
    bool ok = yb_fs_write_file(tmp, text, strlen(text), YB_FS_FILE_PRIVATE, &we);
    char *err = NULL;
    if (ok) {
        char *hash[] = { "git", "hash-object", "-w", "--no-filters", "--", tmp, NULL };
        if (yb_run(repo, hash, NULL, &out, 1 << 10) != 0 || !out) err = yc_t("core-git-step-failed", "hash-object", NULL);
    } else err = yc_t("core-write-failed-why", tmp, yb_fs_err_text(we));
    yb_fs_remove(tmp, NULL);
    free(tmp);
    if (err) { free(out); return err; }
    char *sha = trim_line(out);
    /* the mode the staging area has, else the file's own (executable or not) */
    char *mode = yb_strdup("100644"), *ls_out = NULL;
    char *ls[] = { "git", "ls-files", "-s", "--", (char *)path, NULL };
    if (yb_run(repo, ls, NULL, &ls_out, 1 << 12) == 0 && ls_out && strlen(ls_out) >= 6) { free(mode); mode = yb_strndup(ls_out, 6); }
    else {
        char *full = yb_printf("%s/%s", repo, path);
        struct stat st;
        if (stat(full, &st) == 0 && (st.st_mode & 0111)) { free(mode); mode = yb_strdup("100755"); }
        free(full);
    }
    free(ls_out);
    char *info = yb_printf("%s,%s,%s", mode, sha, path);
    char *update[] = { "git", "update-index", "--add", "--cacheinfo", info, NULL };
    char *uo = NULL;
    int rc = yb_run_merged(repo, update, &uo, 1 << 16);
    if (rc) err = yc_t("core-git-op-failed", "update-index", uo ? uo : "");
    free(uo);
    free(info);
    free(mode);
    free(out);
    return err;
}

char *yc_git_push(const char *repo) {
    char *argv[] = { "git", "push", "-u", "origin", "HEAD", NULL };
    char *out = NULL;
    int rc = yb_run_merged(repo, argv, &out, 1 << 20);
    if (rc != 0) { char *e = yc_t("core-git-op-failed", "push", out ? out : ""); free(out); return e; }
    free(out);
    return NULL;
}

/* ---- branches (the status bar's branch card) ---- */

/* every branch and tag, a line each: "l" local, "r" remote, "t" tag, a tab, the name, a tab, "*" on
 * the one checked out. Remote HEAD aliases ("origin/HEAD") are left out. NULL: not a repository. */
char *yc_git_branches(const char *repo, char **err) {
    char *argv[] = { "git", "for-each-ref", "--format=%(HEAD)%09%(refname)", "refs/heads", "refs/remotes", "refs/tags", NULL };
    char *out = NULL;
    *err = NULL;
    int rc = yb_run(repo, argv, NULL, &out, 4 << 20);
    if (rc != 0 || !out) { free(out); *err = rc ? yc_git_failure(repo, rc) : yb_strdup(YC_T("core-git-too-much")); return NULL; }
    yb_buf b = { 0 };
    for (char *line = out; line && *line;) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        char *tab = strchr(line, '\t');
        if (tab) {
            bool head = line[0] == '*';
            const char *ref = tab + 1, *kind = NULL, *name = NULL;
            if (!strncmp(ref, "refs/heads/", 11)) { kind = "l"; name = ref + 11; }
            else if (!strncmp(ref, "refs/remotes/", 13)) { kind = "r"; name = ref + 13; }
            else if (!strncmp(ref, "refs/tags/", 10)) { kind = "t"; name = ref + 10; }
            size_t nn = name ? strlen(name) : 0;
            if (kind && !(kind[0] == 'r' && nn >= 5 && !strcmp(name + nn - 5, "/HEAD"))) {
                yb_buf_puts(&b, kind);
                yb_buf_puts(&b, "\t");
                yb_buf_puts(&b, name);
                yb_buf_puts(&b, head ? "\t*\n" : "\t\n");
            }
        }
        if (!nl) break;
        line = nl + 1;
    }
    free(out);
    return b.p ? yb_buf_take(&b) : yb_strdup("");
}

/* check out a branch (a remote one: a local branch tracking it), a tag (detached), or a new branch
 * from HEAD (`create`) */
char *yc_git_switch(const char *repo, const char *name, int how) {
    char *out = NULL;
    char *argv[6] = { "git", "switch", NULL, NULL, NULL, NULL };
    if (how == YC_SWITCH_CREATE) { argv[2] = "-c"; argv[3] = (char *)name; }
    else if (how == YC_SWITCH_DETACH) { argv[2] = "--detach"; argv[3] = (char *)name; }
    else if (how == YC_SWITCH_TRACK) { argv[2] = "--track"; argv[3] = (char *)name; }
    else argv[2] = (char *)name;
    int rc = yb_run_merged(repo, argv, &out, 1 << 20);
    char *e = rc ? yc_t("core-git-op-failed", "switch", out ? out : "") : NULL;
    free(out);
    return e;
}

char *yc_git_pull(const char *repo) {
    char *argv[] = { "git", "pull", "--ff-only", NULL };
    char *out = NULL;
    int rc = yb_run_merged(repo, argv, &out, 1 << 20);
    char *e = rc ? yc_t("core-git-op-failed", "pull", out ? out : "") : NULL;
    free(out);
    return e;
}

char *yc_git_fetch(const char *repo) {
    char *argv[] = { "git", "fetch", "--all", "--prune", NULL };
    char *out = NULL;
    int rc = yb_run_merged(repo, argv, &out, 1 << 20);
    char *e = rc ? yc_t("core-git-op-failed", "fetch", out ? out : "") : NULL;
    free(out);
    return e;
}

/* ---- checkpoints ---- */

static char *trim_line(char *s) {
    if (!s) return s;
    size_t n = strcspn(s, "\r\n");
    s[n] = 0;
    return s;
}

bool yc_git_ref_exists(const char *repo, const char *ref) {
    char *argv[] = { "git", "rev-parse", "--verify", "--quiet", (char *)ref, NULL };
    char *out = NULL;
    int rc = yb_run(repo, argv, NULL, &out, 4096);
    free(out);
    return rc == 0;
}

/* the repository's own index (.git/index, or a worktree's): copied as a long-lived checkpoint index's start. With its time, as
 * it was before it was read: git reads a file again that is as new as the index. A copy as new as now had one changed in the
 * second it was committed in, its size the same, taken for unchanged: not in the checkpoint */
static bool copy_git_index(const char *repo, const char *to) {
    char *argv[] = { "git", "rev-parse", "--git-path", "index", NULL };
    char *out = NULL;
    if (yb_run(repo, argv, NULL, &out, 4096) != 0 || !out) { free(out); return false; }
    char *rel = trim_line(out);
    char *from = rel[0] == '/' ? yb_strdup(rel) : yb_printf("%s/%s", repo, rel);
    size_t n = 0;
    uv_fs_t rq;
    const bool there = uv_fs_stat(NULL, &rq, from, NULL) == 0;
    const int64_t at = there ? (int64_t)rq.statbuf.st_mtim.tv_sec : 0;
    uv_fs_req_cleanup(&rq);
    char *data = there ? yb_fs_read(from, 512u << 20, &n) : NULL;
    bool ok = data && yb_fs_write_atomic(to, data, n, YB_FS_FILE_SHARED, NULL);
    if (ok && !yb_fs_set_mtime(to, at, NULL)) { yb_fs_remove(to, NULL); ok = false; }   /* (from nothing then: slower, and right) */
    free(data);
    free(from);
    free(out);
    return ok;
}

/* kept checkpoint indexes made again from nothing (unreadable): every file hashed again then (2.5 s on 50,000 files).
 * Shared by the pool's threads (GITW runs two checkpoints at once): under its own lock */
static unsigned long rebuilds;
static uv_mutex_t rebuilds_lock;
static uv_once_t rebuilds_once = UV_ONCE_INIT;
static void rebuilds_init(void) { uv_mutex_init(&rebuilds_lock); }

static void rebuilt(void) {
    uv_once(&rebuilds_once, rebuilds_init);
    uv_mutex_lock(&rebuilds_lock);
    rebuilds++;
    uv_mutex_unlock(&rebuilds_lock);
}

unsigned long yc_git_checkpoint_rebuilds(void) {
    uv_once(&rebuilds_once, rebuilds_init);
    uv_mutex_lock(&rebuilds_lock);
    unsigned long n = rebuilds;
    uv_mutex_unlock(&rebuilds_lock);
    return n;
}

/* The repository's other worktrees whose folders are inside this one (an agent's, .claude/worktrees/x), as pathspecs that
 * leave them out: git add would record each as a repository in it, a change of the turn that made it, or that committed in
 * it (plan 25; ycode's own are in info/exclude). Asked only when it has worktrees at all. Past NESTED_MAX: the rest are recorded so */
#define NESTED_MAX 128
static int nested_trees(const char *repo, char **specs, int max) {
    char *dot = yb_printf("%s/.git", repo), *at = yb_printf("%s/.git/worktrees", repo);
    bool none = yb_fs_kind_of(dot, true) == YB_FS_DIR && !yb_fs_exists(at);
    free(dot);
    free(at);
    if (none) return 0;
    char *argv[] = { "git", "worktree", "list", "--porcelain", NULL }, *out = NULL;
    size_t len = 0;
    uv_fs_t rq;
    int n = 0;
    char *real = uv_fs_realpath(NULL, &rq, repo, NULL) == 0 && rq.ptr ? yb_path_fwd_dup(rq.ptr) : yb_strdup(repo);
    uv_fs_req_cleanup(&rq);
    yc_wt_listed *e = malloc(sizeof *e * YC_WT_LISTED);
    if (!e) abort();
    if (yb_run_bytes(repo, argv, &out, &len, YC_WT_LIST_MAX) == 0 && out)
        for (int i = 0, k = yc_wt_parse_list(out, len, e, YC_WT_LISTED); i < k && n < max; i++) {
            size_t rn = strlen(real);
            if (yc_wt_within(e[i].path, real) && e[i].path[rn] == '/') specs[n++] = yb_printf(":(exclude,literal)%s", e[i].path + rn + 1);
        }
    free(e);
    free(out);
    free(real);
    return n;
}

char *yc_git_tree_now(const char *repo, const char *index_path, bool keep, char *tree, size_t cap) {
    if (keep && !yb_fs_exists(index_path)) copy_git_index(repo, index_path);   /* its stat data from the start */
    char *idx = yb_printf("GIT_INDEX_FILE=%s", index_path);
    char *env[] = { idx, NULL };
    char *out = NULL, *err = NULL;
    char *rt_head[] = { "git", "read-tree", "HEAD", NULL };
    /* K2: the kept index's entries keep their stat data. --reset, not -m: -m refuses ("not uptodate") whenever a file that
     * differs from HEAD changed again since the last checkpoint, an agent editing one file turn after turn, and the
     * fallback below then hashed every file again: 1.6 s a checkpoint on 50,000 files instead of 0.15 s (V13, 12-04) */
    char *rt_keep[] = { "git", "read-tree", "--reset", "HEAD", NULL };
    char *rt_empty[] = { "git", "read-tree", "--empty", NULL };
    char **rt = !yc_git_ref_exists(repo, "HEAD") ? rt_empty : keep && yb_fs_exists(index_path) ? rt_keep : rt_head;
    if (yb_run(repo, rt, env, NULL, 0) != 0) {
        if (rt != rt_keep) { err = yc_t("core-git-step-failed", "read-tree", NULL); goto done; }
        yb_fs_remove(index_path, NULL);   /* the kept one unreadable (another git's version, broken): from nothing, as before */
        rebuilt();
        if (yb_run(repo, rt_head, env, NULL, 0) != 0) { err = yc_t("core-git-step-failed", "read-tree", NULL); goto done; }
    }
    char *add[5 + NESTED_MAX + 1] = { "git", "add", "-A", "--", "." };
    int nested = nested_trees(repo, add + 5, NESTED_MAX);
    int added = yb_run(repo, add, env, NULL, 0);
    while (nested) free(add[5 + --nested]);
    if (added != 0) { err = yc_t("core-git-step-failed", "add", NULL); goto done; }
    char *wt[] = { "git", "write-tree", NULL };
    if (yb_run(repo, wt, env, &out, 4096) != 0 || !out) err = yc_t("core-git-step-failed", "write-tree", NULL);
    else yb_snprintf(tree, cap, "%s", trim_line(out));
done:
    free(out);
    if (!keep || err) yb_fs_remove(index_path, NULL);   /* a kept one that failed: made again next time */
    free(idx);
    return err;
}

char *yc_git_ref_tree(const char *repo, const char *ref, const char *tree, const char *parent) {
    /* commits need an identity even when the user has none configured */
    char *env[] = { "GIT_AUTHOR_NAME=ycode", "GIT_AUTHOR_EMAIL=ycode@localhost", "GIT_COMMITTER_NAME=ycode",
                    "GIT_COMMITTER_EMAIL=ycode@localhost", NULL };
    char *ct[] = { "git", "commit-tree", (char *)tree, "-m", "ycode checkpoint", parent ? "-p" : NULL, (char *)parent, NULL };
    char *commit = NULL, *err = NULL;
    if (yb_run(repo, ct, env, &commit, 4096) != 0 || !commit) err = yc_t("core-git-step-failed", "commit-tree", NULL);
    else {
        char *ur[] = { "git", "update-ref", (char *)ref, trim_line(commit), NULL };
        if (yb_run(repo, ur, NULL, NULL, 0) != 0) err = yc_t("core-git-step-failed", "update-ref", NULL);
    }
    free(commit);
    return err;
}

char *yc_git_checkpoint(const char *repo, const char *ref, const char *index_path, bool keep) {
    char tree[YC_GIT_OID] = "";
    char *err = yc_git_tree_now(repo, index_path, keep, tree, sizeof tree);
    return err ? err : yc_git_ref_tree(repo, ref, tree, yc_git_ref_exists(repo, "HEAD") ? "HEAD" : NULL);
}

char *yc_git_changes_between(const char *repo, const char *a, const char *b, yc_git_file_cb cb, void *u) {
    char *argv[] = { "git", "diff", "--name-status", "-z", "--no-renames", (char *)a, (char *)b, NULL };
    char *out = NULL;
    size_t n = 0;
    if (yb_run_bytes(repo, argv, &out, &n, 8u << 20) != 0 || !out) { free(out); return yc_t("core-git-step-failed", "diff", NULL); }
    yc_git_entry *e = malloc(sizeof *e * YC_DIFF_MAX_FILES);
    int count = yc_git_parse_name_status(out, n, e, YC_DIFF_MAX_FILES);
    /* both sides of every file, in two gits (show_many) */
    char **specs = malloc(sizeof *specs * (size_t)(2 * count + 1)), **texts = malloc(sizeof *texts * (size_t)(2 * count + 1));
    if (!specs || !texts) abort();
    for (int i = 0; i < count; i++) {
        specs[2 * i] = yb_printf("%s:%s", a, e[i].path);
        specs[2 * i + 1] = yb_printf("%s:%s", b, e[i].path);
    }
    show_many(repo, specs, 2 * count, texts);
    for (int i = 0; i < count; i++) {
        const char *old_text = e[i].status != 'A' ? texts[2 * i] : NULL, *new_text = e[i].status != 'D' ? texts[2 * i + 1] : NULL;
        cb(u, e[i].path, e[i].status, old_text ? old_text : "", new_text ? new_text : "", NULL);
    }
    for (int i = 0; i < 2 * count; i++) { free(specs[i]); free(texts[i]); }
    free(specs);
    free(texts);
    free(e);
    free(out);
    return NULL;
}

char *yc_git_restore(const char *repo, const char *ref) {
    char *restore[] = { "git", "restore", "--source", (char *)ref, "--worktree", "--", ".", NULL };
    char *out = NULL;
    if (yb_run_merged(repo, restore, &out, 1 << 20) != 0) { char *e = yc_t("core-git-op-failed", "restore", out ? out : ""); free(out); return e; }
    free(out);
    /* files the snapshot does not have go too (ignored files stay) */
    char *ls[] = { "git", "diff", "--name-only", "-z", "--diff-filter=A", (char *)ref, NULL };
    char *added = NULL;
    yb_run(repo, ls, NULL, &added, 8u << 20);
    char *untracked[] = { "git", "ls-files", "-z", "--others", "--exclude-standard", NULL };
    char *others = NULL;
    yb_run(repo, untracked, NULL, &others, 8u << 20);
    for (char *lists[2] = { added, others }, **l = lists; l < lists + 2; l++)
        for (char *p = *l; p && *p; p += strlen(p) + 1) {
            char *spec = yb_printf("%s:%s", ref, p);
            char *cat[] = { "git", "cat-file", "-e", spec, NULL };
            if (yb_run(repo, cat, NULL, NULL, 0) != 0) {   /* not in the snapshot */
                char *full = yb_printf("%s/%s", repo, p);
                yb_fs_remove(full, NULL);
                free(full);
            }
            free(spec);
        }
    free(added);
    free(others);
    return NULL;
}

/* the working tree's file as text (malloc'd; "(binary file)" for a binary one); NULL: not there, or over YC_DIFF_MAX_FILE */
static char *file_text(const char *repo, const char *path) {
    char *full = yb_printf("%s/%s", repo, path);
    size_t len = 0;
    char *s = yb_fs_read(full, YC_DIFF_MAX_FILE, &len);
    if (s && looks_binary(s, len)) { free(s); s = yb_strdup("(binary file)"); }
    free(full);
    return s;
}

/* git status, untracked files each: its entries (malloc'd) into *e, pointing into *out (malloc'd too). An error text or NULL */
static char *status_of(const char *repo, char **out, yc_git_entry **e, int *count) {
    char *argv[] = { "git", "status", "--porcelain=v1", "-z", "--untracked-files=all", NULL };
    size_t n = 0;
    *out = NULL;
    *e = NULL;
    int rc = yb_run_bytes(repo, argv, out, &n, 8u << 20);
    if (rc != 0 || !*out) {
        free(*out);
        *out = NULL;
        if (rc == 0) return yb_strdup(YC_T("core-git-too-much"));
        char *why = yc_git_failure(repo, rc);
        return why ? why : yb_strdup(YC_T("core-not-git"));
    }
    *e = malloc(sizeof **e * YC_DIFF_MAX_FILES);
    if (!*e) abort();
    *count = yc_git_parse_status(*out, n, *e, YC_DIFF_MAX_FILES);
    return NULL;
}

char *yc_git_count_since(const char *repo, const char *base, int *files, int *uncommitted) {
    char *st = NULL, *out = NULL;
    yc_git_entry *e = NULL;
    int count = 0;
    char *err = status_of(repo, &st, &e, &count);
    if (err) return err;
    *uncommitted = *files = count;
    if (base) {   /* the tracked ones against the commit, and the untracked ones */
        int untracked = 0;
        for (int i = 0; i < count; i++) untracked += e[i].change == 'U';
        char *argv[] = { "git", "diff", "--name-only", "-z", "--no-renames", (char *)base, "--", NULL };
        size_t n = 0;
        if (yb_run_bytes(repo, argv, &out, &n, 8u << 20) == 0 && out) {
            *files = untracked;
            for (size_t i = 0; i < n; i++) *files += !out[i];
        }
        free(out);
    }
    free(e);
    free(st);
    return NULL;
}

char *yc_git_changes_since(const char *repo, const char *base, yc_git_file_cb cb, void *u) {
    char *st = NULL, *out = NULL;
    yc_git_entry *e = NULL, *d = malloc(sizeof *d * YC_DIFF_MAX_FILES);
    if (!d) abort();
    int count = 0, nd = 0;
    char *err = status_of(repo, &st, &e, &count);
    if (err) { free(d); return err; }
    char *argv[] = { "git", "diff", "--name-status", "-z", "--no-renames", (char *)base, "--", NULL };
    size_t n = 0;
    if (yb_run_bytes(repo, argv, &out, &n, 8u << 20) != 0 || !out) { free(out); free(e); free(st); free(d); return yc_t("core-git-step-failed", "diff", NULL); }
    nd = yc_git_parse_name_status(out, n, d, YC_DIFF_MAX_FILES);
    char **specs = malloc(sizeof *specs * (size_t)(nd + 1)), **texts = malloc(sizeof *texts * (size_t)(nd + 1));
    if (!specs || !texts) abort();
    for (int i = 0; i < nd; i++) specs[i] = yb_printf("%s:%s", base, d[i].path);
    show_many(repo, specs, nd, texts);
    for (int i = 0; i < nd; i++) {
        char *now = d[i].status != 'D' ? file_text(repo, d[i].path) : NULL;
        cb(u, d[i].path, d[i].status, texts[i] ? texts[i] : "", now ? now : "", NULL);
        free(now);
        free(specs[i]);
        free(texts[i]);
    }
    for (int i = 0, left = YC_DIFF_MAX_FILES - nd; i < count && left > 0; i++) {   /* the files git does not know: whole, new */
        if (e[i].change != 'U') continue;
        char *now = file_text(repo, e[i].path);
        cb(u, e[i].path, '?', "", now ? now : "", NULL);
        free(now);
        left--;
    }
    free(specs);
    free(texts);
    free(out);
    free(e);
    free(st);
    free(d);
    return NULL;
}

/* One file's texts, as yc_git_changes and yc_git_changes_between give each: a and b NULL, HEAD
 * against the working tree (and the staging area's when it differs from HEAD); else ref a against
 * ref b. A side without the file is NULL; a binary one is "(binary file)". */
void yc_git_file(const char *repo, const char *a, const char *b, const char *path, char **old_text, char **new_text, char **index_text) {
    *old_text = *new_text = *index_text = NULL;
    if (a && b) {
        *old_text = show(repo, a, path);
        *new_text = show(repo, b, path);
        return;
    }
    *old_text = show(repo, a ? a : "HEAD", path);
    *new_text = file_text(repo, path);
    if (a) return;   /* (since a commit: nothing is staged against it) */
    char *index = show(repo, "", path);
    if (index && (!*old_text || strcmp(index, *old_text))) *index_text = index;
    else free(index);
}

uint8_t *yc_git_bytes(const char *repo, const char *rev, const char *path, size_t max, size_t *n, int *why) {
    char *out = NULL;
    *n = 0;
    *why = YC_BYTES_OK;
    if (!rev) {
        char *full = yb_printf("%s/%s", repo, path);
        int e = 0;
        out = yb_fs_read_err(full, max, n, &e);
        free(full);
        if (!out) *why = e == UV_EFBIG ? YC_BYTES_LARGE : e == UV_ENOENT || e == UV_ENOTDIR ? YC_BYTES_NONE : YC_BYTES_FAILED;
        return (uint8_t *)out;
    }
    char *spec = yb_printf("%s:%s", rev, path);
    char *argv[] = { "git", "cat-file", "blob", spec, NULL };
    int rc = yb_run_bytes(repo, argv, &out, n, max);
    free(spec);
    if (rc != 0) { free(out); out = NULL; *n = 0; *why = rc < 0 ? YC_BYTES_FAILED : YC_BYTES_NONE; }
    else if (!out) *why = YC_BYTES_LARGE;
    return (uint8_t *)out;
}

/* ---- a worktree's start, its carried changes, its ignored files (worktree step 3) ---- */

static yb_run_limits limit_to(double seconds) {   /* this thread's commands' deadline for a while, its cancel kept */
    yb_run_limits was = yb_run_limit(seconds, NULL);
    yb_run_limit(seconds, was.cancel);
    return was;
}

char *yc_git_resolve_commit(const char *repo, const char *spec) {
    if (!spec || !*spec || spec[0] == '-') return NULL;   /* not an option */
    char *full = yb_printf("%s^{commit}", spec);
    char *argv[] = { "git", "rev-parse", "--verify", "--quiet", "--end-of-options", full, NULL };
    char *out = NULL;
    int rc = yb_run(repo, argv, NULL, &out, 256);
    free(full);
    if (rc != 0 || !out || strlen(trim_line(out)) < 40) { free(out); return NULL; }
    return out;
}

char *yc_git_remote_start(const char *repo, char **oid, char **branch, char **note) {
    *oid = *note = NULL;
    *branch = NULL;
    char *sym[] = { "git", "ls-remote", "--symref", "origin", "HEAD", NULL };
    char *out = NULL;
    yb_run_limits was = limit_to(YC_GIT_FETCH_SECONDS);
    int rc = yb_run(repo, sym, NULL, &out, 64u << 10);
    if (rc == 0 && out) {   /* "ref: refs/heads/main\tHEAD" */
        const char *r = strstr(out, "ref: refs/heads/");
        if (r) { r += 16; *branch = yb_strndup(r, strcspn(r, "\t\r\n")); }
    }
    free(out);
    out = NULL;
    if (!*branch) {   /* not reachable: the branch origin/HEAD names locally */
        char *loc[] = { "git", "symbolic-ref", "--quiet", "--short", "refs/remotes/origin/HEAD", NULL };
        if (yb_run(repo, loc, NULL, &out, 256) == 0 && out && !strncmp(trim_line(out), "origin/", 7)) *branch = yb_strdup(out + 7);
        free(out);
        out = NULL;
    }
    if (!*branch) { yb_run_limit_restore(was); return yb_strdup(YC_T("core-worktree-no-remote")); }
    char *spec = yb_printf("refs/heads/%s:refs/remotes/origin/%s", *branch, *branch);
    char *fetch[] = { "git", "fetch", "--no-tags", "origin", spec, NULL };
    rc = yb_run_merged(repo, fetch, &out, 64u << 10);
    free(spec);
    free(out);
    out = NULL;
    yb_run_limit_restore(was);
    char *remote_ref = yb_printf("refs/remotes/origin/%s", *branch), *local_ref = yb_printf("refs/heads/%s", *branch);
    char *remote = yc_git_resolve_commit(repo, remote_ref), *local = yc_git_resolve_commit(repo, local_ref);
    if (rc != 0 && remote) {   /* not fetched: the remote ref as it was, and how old it is said */
        char *log[] = { "git", "log", "-1", "--format=%ct", remote_ref, NULL };
        long long when = 0;
        if (yb_run(repo, log, NULL, &out, 64) == 0 && out) when = atoll(out);
        free(out);
        long long days = when ? ((long long)time(NULL) - when) / 86400 : 0;
        char d[24];
        yb_snprintf(d, sizeof d, "%lld", days);
        *note = yc_t("core-worktree-not-fetched", *branch, d);
    }
    /* the remote's unless the local branch is ahead of it (its own commits not pushed) */
    if (remote && local && strcmp(remote, local)) {
        char *anc[] = { "git", "merge-base", "--is-ancestor", remote, local, NULL };
        if (yb_run(repo, anc, NULL, NULL, 0) == 0) { free(remote); remote = local; local = NULL; }
    }
    *oid = remote ? remote : local;
    if (remote) free(local);
    free(remote_ref);
    free(local_ref);
    return *oid ? NULL : yb_strdup(YC_T("core-worktree-no-remote"));
}

char *yc_git_carry(const char *wt, const char *snapshot) {
    char *out = NULL;
    char *pick[] = { "git", "-c", "user.name=ycode", "-c", "user.email=ycode@localhost", "cherry-pick", "--no-commit", (char *)snapshot, NULL };
    int rc = yb_run_merged(wt, pick, &out, 64u << 10);
    if (rc != 0) {
        char *e = yc_t("core-worktree-carry-failed", out ? out : "", NULL);
        free(out);
        char *abort_[] = { "git", "cherry-pick", "--abort", NULL };
        yb_run(wt, abort_, NULL, NULL, 0);
        return e;
    }
    free(out);
    char *reset[] = { "git", "reset", "-q", NULL };   /* unstaged, as they were */
    yb_run(wt, reset, NULL, NULL, 0);
    return NULL;
}

char *yc_git_ignored(const char *dir, size_t *n, bool *cut) {
    char *argv[] = { "git", "ls-files", "--others", "--ignored", "--exclude-standard", "-z", NULL };
    char *out = NULL;
    *n = 0;
    *cut = false;
    if (yb_run_bytes_head(dir, argv, &out, n, YC_GIT_IGNORED_MAX, cut) != 0) { free(out); *n = 0; return NULL; }
    if (*cut) while (*n && out[*n - 1]) (*n)--;   /* the name cut in two left out */
    return out;
}

/* ---- git blame --porcelain (RK_BLAME) ----
 * Each line of the file comes as a header "oid orig final [count]", its commit's fields the first time the commit is
 * seen ("author X", "author-time N", "summary S", ...), then the line itself after a tab. Out: the commits, then the
 * runs of lines of one commit. A table of oids (open addressing) finds a commit seen before. */
typedef struct { char oid[41]; long long time; char author[128], summary[256]; } blame_commit;

static bool hex40(const char *s, size_t n) {
    if (n < 40) return false;
    for (int i = 0; i < 40; i++) if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return false;
    return n == 40 || s[40] == ' ';
}

static long long num_at(const char *p, const char *e) {   /* a number in [p, e): bounded (out need not end in NUL) */
    long long v = 0;
    while (p < e && *p == ' ') p++;
    for (; p < e && *p >= '0' && *p <= '9' && v < (1LL << 50); p++) v = v * 10 + (*p - '0');
    return v;
}

static void blame_field(char *dst, size_t cap, const char *s, size_t n) {   /* tabs and controls as spaces: one field of a line */
    size_t k = 0;
    for (size_t i = 0; i < n && k + 1 < cap; i++) dst[k++] = (unsigned char)s[i] < 0x20 ? ' ' : s[i];
    dst[k] = 0;
}

int yc_git_parse_blame(const char *out, size_t n, yb_buf *b) {
    enum { SLOTS = 8192 };   /* above YC_BLAME_COMMITS, a power of two */
    blame_commit *c = calloc(YC_BLAME_COMMITS, sizeof *c);
    int *slot = malloc(sizeof *slot * SLOTS);
    if (!c || !slot) abort();   /* small: fatal when it fails */
    for (int i = 0; i < SLOTS; i++) slot[i] = -1;
    yb_buf runs = { 0 };
    int nc = 0, cur = -1, lines = 0;
    long run_first = -1, run_count = 0;
    int run_commit = -1;
    long last_final = -2;
    for (size_t at = 0; at < n;) {
        const char *ls = out + at, *nl = memchr(ls, '\n', n - at);
        size_t len = nl ? (size_t)(nl - ls) : n - at;
        at += len + 1;
        if (hex40(ls, len)) {   /* a line's header */
            long fin = -1;
            const char *p = ls + 41, *e = ls + len;
            while (p < e && *p != ' ') p++;   /* (orig) */
            if (p < e) fin = (long)num_at(p + 1, e) - 1;   /* final, from 1 */
            uint32_t h = 2166136261u;
            for (int i = 0; i < 40; i++) h = (h ^ (unsigned char)ls[i]) * 16777619u;
            cur = -1;
            for (uint32_t s = h & (SLOTS - 1);; s = (s + 1) & (SLOTS - 1)) {
                if (slot[s] < 0) {
                    if (nc < YC_BLAME_COMMITS) { memcpy(c[nc].oid, ls, 40); c[nc].oid[40] = 0; slot[s] = nc; cur = nc++; }
                    break;
                }
                if (!memcmp(c[slot[s]].oid, ls, 40)) { cur = slot[s]; break; }
            }
            if (fin < 0 || fin >= YC_BLAME_LINES || cur < 0) continue;
            lines++;
            if (cur == run_commit && fin == last_final + 1) run_count++;
            else {
                if (run_commit >= 0) { char r[64]; yb_snprintf(r, sizeof r, "r\t%ld\t%ld\t%d\n", run_first, run_count, run_commit); yb_buf_puts(&runs, r); }
                run_first = fin;
                run_count = 1;
                run_commit = cur;
            }
            last_final = fin;
            continue;
        }
        if (cur < 0 || !len || ls[0] == '\t') continue;   /* the line itself */
        if (len > 7 && !memcmp(ls, "author ", 7)) blame_field(c[cur].author, sizeof c[cur].author, ls + 7, len - 7);
        else if (len > 12 && !memcmp(ls, "author-time ", 12)) c[cur].time = num_at(ls + 12, ls + len);
        else if (len > 8 && !memcmp(ls, "summary ", 8)) blame_field(c[cur].summary, sizeof c[cur].summary, ls + 8, len - 8);
    }
    if (run_commit >= 0) { char r[64]; yb_snprintf(r, sizeof r, "r\t%ld\t%ld\t%d\n", run_first, run_count, run_commit); yb_buf_puts(&runs, r); }
    for (int i = 0; i < nc; i++) {
        char *line = yb_printf("c\t%s\t%lld\t%s\t%s\n", c[i].oid, c[i].time, c[i].author, c[i].summary);
        yb_buf_puts(b, line);
        free(line);
    }
    if (runs.len) yb_buf_append(b, runs.p, runs.len);
    yb_buf_free(&runs);
    free(c);
    free(slot);
    return lines;
}
