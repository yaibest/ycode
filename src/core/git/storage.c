/* Worktree step 6 (docs/design/worktree/delete-restore.md): the storage page's data and actions, and the auto clean.
 *   RK_STORAGE   the registered worktrees (store.c's JSON) and the folders where ycode puts worktrees (each project's
 *                .worktrees, or <root>/<repo>-<hash> when a root is set) that are not registered (git's own or left by
 *                hand: listed, never touched by ycode unless asked)
 *   RK_DIRSIZE   path a folder (a registered worktree's or one under the root): its bytes and files, counted on the
 *                BULK lane (DIRSIZE_ENTRIES at most: past it "at least")
 *   CMD_STORAGE  keep (not auto cleaned), delete (with its snapshot), restore (from it, in its 30 days), trash a loose folder
 *   The auto clean (setting git.worktreeCleanDays, 0 off): each hour, worktrees ready, not kept, idle that many days,
 *   their branch merged into where they started and nothing uncommitted: deleted as above (restorable 30 days). */
#include "core/core_internal.h"
#include "core/res.h"
#include "core/lanes.h"
#include "core/store.h"
#include "core/git/gitops.h"
#include "base/util.h"
#include "os/proc.h"
#include "os/trash.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <uv.h>
#include <yyjson.h>

#define LOOSE_MAX 200            /* loose folders listed */
#define DIRSIZE_ENTRIES 500000   /* entries counted for a size; past it: "at least" */
#define CLEAN_EVERY_S 3600
#define CLEAN_BATCH 16

#define PROJECTS_SCANNED 500    /* projects whose .worktrees is looked in; past it not listed */

static bool under_root(const char *path) { return yb_worktree_ours(path); }   /* where ycode puts worktrees, no ".." */

/* the folders in `parent` (one repository's worktrees) not registered, into loose */
static void scan_parent(const char *parent, yyjson_doc *rd, yyjson_mut_doc *d, yyjson_mut_val *loose, int *count) {
    uv_fs_t req;
    if (uv_fs_scandir(NULL, &req, parent, 0, NULL) < 0) { uv_fs_req_cleanup(&req); return; }
    uv_dirent_t f;
    while (uv_fs_scandir_next(&req, &f) != UV_EOF && *count < LOOSE_MAX) {
        if (f.type != UV_DIRENT_DIR && f.type != UV_DIRENT_UNKNOWN) continue;
        char *path = yb_printf("%s/%s", parent, f.name);
        bool known = false;
        size_t i, max;
        yyjson_val *w;
        yyjson_arr_foreach(yyjson_doc_get_root(rd), i, max, w) {
            const char *p = yyjson_get_str(yyjson_obj_get(w, "path"));
            if (p && !strcmp(p, path) && yyjson_get_int(yyjson_obj_get(w, "state")) != YC_WT_DELETED) known = true;
        }
        if (!known) { yyjson_mut_arr_add_strcpy(d, loose, path); (*count)++; }
        free(path);
    }
    uv_fs_req_cleanup(&req);
}

/* RK_STORAGE (the IO lane) */
char *yc_res_storage(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)root; (void)key; (void)extra;
    size_t jn = 0;
    char *rows = yc_store_storage_json(&jn);
    if (!rows) { *err = yb_strdup(YC_T("core-load-failed")); return NULL; }
    yyjson_doc *rd = yyjson_read(rows, jn, 0);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d), *loose = yyjson_mut_arr(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_val(d, o, "worktrees", yyjson_val_mut_copy(d, yyjson_doc_get_root(rd)));
    yyjson_mut_obj_add_val(d, o, "loose", loose);
    char *base = yb_worktrees_dir();   /* NULL: each project's .worktrees ("root" empty) */
    yyjson_mut_obj_add_strcpy(d, o, "root", base ? base : "");
    int count = 0;
    if (base) {   /* <root>/<repo>-<hash>/<folder> */
        uv_fs_t req;
        if (uv_fs_scandir(NULL, &req, base, 0, NULL) >= 0) {
            uv_dirent_t e;
            while (uv_fs_scandir_next(&req, &e) != UV_EOF && count < LOOSE_MAX) {
                if (e.type != UV_DIRENT_DIR && e.type != UV_DIRENT_UNKNOWN) continue;
                char *repo = yb_printf("%s/%s", base, e.name);
                scan_parent(repo, rd, d, loose, &count);
                free(repo);
            }
        }
        uv_fs_req_cleanup(&req);
    } else {   /* <project>/.worktrees/<folder> */
        char *paths = yc_store_project_paths(PROJECTS_SCANNED);
        for (char *l = paths; l && *l && count < LOOSE_MAX; ) {
            char *nl = strchr(l, '\n');
            if (nl) *nl = 0;
            char *parent = yb_worktree_parent(l);
            scan_parent(parent, rd, d, loose, &count);
            free(parent);
            l = nl ? nl + 1 : l + strlen(l);
        }
        free(paths);
    }
    free(base);
    char *out = yyjson_mut_write(d, 0, n);
    yyjson_mut_doc_free(d);
    yyjson_doc_free(rd);
    free(rows);
    return out ? out : yb_strdup("{}");
}

/* RK_DIRSIZE (the BULK lane): "bytes \t files \t 1 (cut: at least)" */
static void walk(const char *dir, long long *bytes, long long *files, long *entries, int depth) {
    uv_fs_t req;
    if (depth > 64 || *entries > DIRSIZE_ENTRIES || uv_fs_scandir(NULL, &req, dir, 0, NULL) < 0) return;
    uv_dirent_t e;
    while (uv_fs_scandir_next(&req, &e) != UV_EOF && *entries <= DIRSIZE_ENTRIES) {
        (*entries)++;
        char *p = yb_printf("%s/%s", dir, e.name);
        uv_fs_t st;
        if (uv_fs_lstat(NULL, &st, p, NULL) == 0) {
            bool is_dir = (st.statbuf.st_mode & 0170000) == 0040000;
            if (is_dir) walk(p, bytes, files, entries, depth + 1);
            else { *bytes += (long long)st.statbuf.st_size; (*files)++; }
        }
        uv_fs_req_cleanup(&st);
        free(p);
    }
    uv_fs_req_cleanup(&req);
}

char *yc_res_dirsize(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)root; (void)extra;
    if (!key.path || !under_root(key.path)) { *err = yb_strdup(YC_T("core-outside")); return NULL; }
    long long bytes = 0, files = 0;
    long entries = 0;
    walk(key.path, &bytes, &files, &entries, 0);
    char *out = yb_printf("%lld\t%lld\t%d", bytes, files, entries > DIRSIZE_ENTRIES);
    *n = strlen(out);
    return out;
}

/* ---- CMD_STORAGE ---- */
typedef struct { char *path; char err[256]; bool ok; } trash_job;
static void trash_work(void *u) { trash_job *j = u; j->ok = yb_trash(j->path, j->err, sizeof j->err) == 0; }
static void trash_after(void *u, bool ran) {
    trash_job *j = u;
    if (ran && !j->ok) yc_toast(j->err, 2);
    yc_res_invalidate((yc_rkey){ RK_STORAGE, 0, 0, NULL });
    free(j->path);
    free(j);
}

void yc_storage_command(int op, int64_t id, const char *path, int value) {
    if (op == YC_STORE_KEEP) yc_store_wt_set_keep(id, value != 0);
    else if (op == YC_STORE_DELETE) { if (!yc_wt_delete_row(id, false)) yc_toast(YC_T("core-worktree-busy"), 0); }
    else if (op == YC_STORE_RESTORE) { if (!yc_wt_restore_row(id)) yc_toast(YC_T("core-worktree-recreate-failed"), 2); }
    else if (op == YC_STORE_TRASH && path && under_root(path)) {
        trash_job *j = calloc(1, sizeof *j);
        if (!j) abort();
        j->path = yb_strdup(path);
        yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP }, trash_work, trash_after, j);
        return;
    }
    yc_res_invalidate((yc_rkey){ RK_STORAGE, 0, 0, NULL });
}

/* ---- the auto clean ---- */
typedef struct { int64_t ids[CLEAN_BATCH]; char *repos[CLEAN_BATCH], *paths[CLEAN_BATCH], *branches[CLEAN_BATCH], *bases[CLEAN_BATCH]; bool go[CLEAN_BATCH]; int n; } clean_job;

static void clean_work(void *u) {   /* each: merged into its start, nothing uncommitted */
    clean_job *j = u;
    for (int i = 0; i < j->n; i++) {
        char *st[] = { "git", "status", "--porcelain", NULL };
        char *out = NULL;
        int rc = yb_run(j->paths[i], st, NULL, &out, 4096);
        bool clean = rc == 0 && out && !*out;
        free(out);
        bool merged = false;
        if (clean && j->branches[i] && j->bases[i]) {
            char *anc[] = { "git", "merge-base", "--is-ancestor", j->branches[i], j->bases[i], NULL };
            merged = yb_run(j->repos[i], anc, NULL, NULL, 0) == 0;
        }
        j->go[i] = clean && merged;
    }
}

static void clean_after(void *u, bool ran) {
    clean_job *j = u;
    for (int i = 0; i < j->n; i++) {
        if (ran && j->go[i] && yc_wt_delete_row(j->ids[i], false)) fprintf(stderr, "ycode core: auto clean: worktree %s deleted (restorable)\n", j->paths[i]);
        free(j->repos[i]); free(j->paths[i]); free(j->branches[i]); free(j->bases[i]);
    }
    free(j);
}

void yc_storage_tick(void) {   /* each second: an hour after the last look, the auto clean's (when it is on) */
    static double last;
    static int every = 0;
    if (!every) { const char *e = getenv("YCODE_WT_CLEAN_EVERY"); every = e && atoi(e) > 0 ? atoi(e) : CLEAN_EVERY_S; }
    double now = yb_now();
    if (last && now - last < every) return;
    last = now;
    int days = yc_setting_int("git.worktreeCleanDays", 0);
    if (days <= 0) return;
    int64_t ids[CLEAN_BATCH];
    int n = yc_store_wt_idle((int64_t)time(NULL) - (int64_t)days * 86400, ids, CLEAN_BATCH);
    if (!n) return;
    clean_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    for (int i = 0; i < n; i++) {
        yc_wt_row r;
        yc_project *p;
        if (!yc_store_wt_get(ids[i], &r)) continue;
        if ((p = yc_project_get(r.project)) && r.path && r.branch && (r.base_ref || r.base_oid)) {
            j->ids[j->n] = ids[i];
            j->repos[j->n] = yb_strdup(p->path);
            j->paths[j->n] = yb_strdup(r.path);
            j->branches[j->n] = yb_strdup(r.branch);
            j->bases[j->n] = yb_strdup(r.base_ref ? r.base_ref : r.base_oid);
            j->n++;
        }
        yc_wt_row_free(&r);
    }
    if (!j->n) { free(j); return; }
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_GIT, .prio = YC_PRIO_BACKGROUND }, clean_work, clean_after, j);
}
