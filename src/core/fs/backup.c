/* The editor's unsaved edits, backed up (design 14): every 2 seconds the UI sends
 * each document with edits not saved (CMD_BACKUP_SAVE), and the core keeps its
 * text in the data folder, in backups/<hash of folder and path>.txt, its first
 * line "folder \t path" so a hash's collision cannot hand one file another's
 * text. A document is its folder's (its root's), not a thread's: the folder by its
 * path, as root ids are numbered again each run. Saving the document, or its edits
 * undone, removes it. When the editor opens a file it asks for its backup
 * (RK_BACKUP); one that differs from the disk is opened as an edit over the disk's
 * text: the edits come back after a crash, a kill or a quit with them unsaved. One
 * the same as the disk is removed by the UI.
 *
 * Since 2026-12-12 the first line also has a hash of the disk text the edits were made over
 * ("folder \t path \t 8 hex"; park.c's base_hash): a file changed on disk after
 * the backup is not covered silently by the old edits, the editor offers both (park.c's backup_check).
 * A backup without it is older; for that one the backup's and the file's times decide.
 *
 * Before 2026-11-26 a backup was a thread's: backups/<hash of thread id and path>.txt, first line
 * "thread \t path". Those are still read, for each thread on the folder (yc_backup_old_ids), and
 * go once the document is backed up again or saved.
 *
 * Writes go through a file beside it and a rename, so a crash mid-write keeps the
 * last whole backup. */
#include "core/core_internal.h"
#include "core/res.h"
#include "core/sched.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <uv.h>

static uint64_t fnv(uint64_t h, const char *s) {
    for (const char *p = s; *p; p++) h = (h ^ (uint8_t)*p) * 1099511628211ull;
    return h;
}

static char *backup_path(const char *folder, const char *rel) {
    uint64_t h = fnv(fnv(fnv(1469598103934665603ull, folder), "\t"), rel);
    return yc_printf("%s/backups/%016llx.txt", CORE.data_dir, (unsigned long long)h);
}

/* RK_BACKUP's task's serial key (res.c): the file's saves' own, so a read of the backup waits for a save of it asked
 * before (a document pushed out of the park area, opened again at once: its edit is in the backup being written) */
char *yc_backup_serial(const char *folder, const char *rel) { return folder && rel && CORE.data_dir ? backup_path(folder, rel) : NULL; }

static char *old_backup_path(int64_t thread, const char *rel) {   /* before 2026-11-26: by thread */
    char head[64];
    yc_snprintf(head, sizeof head, "%lld\t", (long long)thread);
    uint64_t h = fnv(fnv(1469598103934665603ull, head), rel);
    return yc_printf("%s/backups/%016llx.txt", CORE.data_dir, (unsigned long long)h);
}

#define OLD_IDS 32   /* threads on a folder whose old backups are looked for; past them, not */

/* on the loop: the threads on a folder, "id id ...", for their old backups; NULL none */
char *yc_backup_old_ids(const char *folder) {
    yc_buf b = { 0 };
    int n = 0;
    for (yc_thread *t = CORE.threads; t && folder && n < OLD_IDS; t = t->next)
        if (!strcmp(yc_thread_cwd(t), folder)) {
            char id[24];
            yc_snprintf(id, sizeof id, "%s%lld", n++ ? " " : "", (long long)t->id);
            yc_buf_puts(&b, id);
        }
    return b.len ? yc_buf_take(&b) : (yc_buf_free(&b), NULL);
}

typedef struct { char *dir, *path, *text, *head, *rel, *olds[OLD_IDS]; int nolds; int64_t root; } backup_job;

/* on the pool: the text to a file beside the backup, then renamed over it; NULL text removes it */
static void backup_work(void *u) {
    backup_job *j = u;
    for (int i = 0; i < j->nolds; i++) remove(j->olds[i]);   /* the old names go: this one is newer */
    if (!j->text) { remove(j->path); return; }
    uv_fs_t req;
    uv_fs_mkdir(NULL, &req, j->dir, 0700, NULL);
    uv_fs_req_cleanup(&req);
    char *tmp = yc_printf("%s.tmp", j->path);
    FILE *f = fopen(tmp, "wb");
    bool ok = f != NULL;
    if (f) {
        size_t hn = strlen(j->head), n = strlen(j->text);
        ok = fwrite(j->head, 1, hn, f) == hn;
        ok = fwrite(j->text, 1, n, f) == n && ok;
        ok = fclose(f) == 0 && ok;
    }
    if (ok && uv_fs_rename(NULL, &req, tmp, j->path, NULL) == 0) uv_fs_req_cleanup(&req);
    else remove(tmp);
    free(tmp);
}

static void backup_done(void *u, bool ran) {
    /* ran false: not run, a newer backup of the document replaced it */
    backup_job *j = u;
    /* the document's RK_BACKUP, if still known, is stale now: one opened again soon after it was pushed out of the park
     * area must not be given the "no backup" of its first opening */
    if (ran) yc_res_invalidate((yc_rkey){ RK_BACKUP, j->root, 0, j->rel });
    free(j->dir); free(j->path); free(j->text); free(j->head); free(j->rel);
    for (int i = 0; i < j->nolds; i++) free(j->olds[i]);
    free(j);
}

/* Written on the pool, not the loop (a large document is megabytes): kept at quit, and a newer
 * backup of the same document replaces one still waiting (its text is newer); one at a time per file. */
void yc_backup_save(int64_t root, const char *rel, const char *text, uint32_t base_hash) {
    const char *folder = yc_root_path(root);
    if (!rel || !folder || !CORE.data_dir) return;
    backup_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->dir = yc_printf("%s/backups", CORE.data_dir);
    j->path = backup_path(folder, rel);
    j->text = text ? yc_strdup(text) : NULL;
    j->head = base_hash ? yc_printf("%s\t%s\t%08x\n", folder, rel, (unsigned)base_hash) : yc_printf("%s\t%s\n", folder, rel);
    j->rel = yc_strdup(rel);
    j->root = root;
    for (yc_thread *t = CORE.threads; t && j->nolds < OLD_IDS; t = t->next)
        if (!strcmp(yc_thread_cwd(t), folder)) j->olds[j->nolds++] = old_backup_path(t->id, rel);
    char *key = yc_printf("backup:%s", j->path);
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND, .flags = YC_TASK_KEEP, .key = key, .serial = j->path },
             backup_work, backup_done, j);
    free(key);
}

/* a backup file's text when its first line is "key \t rel" or "key \t rel \t 8 hex" (another file's under the
 * same hash is not); *hash the hex, 0 none (an older backup) */
static char *read_backup(const char *path, const char *key, const char *rel, size_t max, uint32_t *hash) {
    size_t n = 0;
    char *all = yc_read_file(path, max, &n);
    if (!all) return NULL;
    size_t kn = strlen(key), rn = strlen(rel), at = kn + 1 + rn;
    if (n < at + 1 || memcmp(all, key, kn) || all[kn] != '\t' || memcmp(all + kn + 1, rel, rn)) {
        free(all);
        return NULL;
    }
    *hash = 0;
    if (all[at] == '\t' && n >= at + 10 && all[at + 9] == '\n') {
        uint32_t h = 0;
        bool hex = true;
        for (size_t i = at + 1; i < at + 9 && hex; i++) {
            char c = all[i];
            int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            if (d < 0) hex = false;
            else h = h << 4 | (uint32_t)d;
        }
        if (!hex) { free(all); return NULL; }
        *hash = h;
        at += 9;
    } else if (all[at] != '\n') {
        free(all);
        return NULL;
    }
    char *text = yc_strdup(all + at + 1);
    free(all);
    return text;
}

static double mtime_of(const char *path) {
    uv_fs_t req;
    double t = -1;
    if (uv_fs_stat(NULL, &req, path, NULL) == 0) t = (double)req.statbuf.st_mtim.tv_sec + req.statbuf.st_mtim.tv_nsec / 1e9;
    uv_fs_req_cleanup(&req);
    return t;
}

/* any thread: the backup of a folder's file, else one an old thread of it kept (old_ids:
 * yc_backup_old_ids'), NULL none. *mark: "8 hex" the hash of the disk text it was made over; for an
 * older backup without it "!" when the file on disk is newer than the backup, else "-" */
char *yc_backup_read(const char *folder, const char *rel, const char *old_ids, size_t max, char mark[9]) {
    strcpy(mark, "-");
    if (!rel || !folder || !CORE.data_dir) return NULL;
    uint32_t hash = 0;
    char *path = backup_path(folder, rel);
    char *text = read_backup(path, folder, rel, max, &hash), *from = text ? path : NULL;
    for (const char *p = old_ids; !text && p && *p;) {
        char *end;
        long long id = strtoll(p, &end, 10);
        if (end == p) break;
        char *op = old_backup_path(id, rel), key[24];
        yc_snprintf(key, sizeof key, "%lld", id);
        text = read_backup(op, key, rel, max, &hash);
        if (text) { free(path); path = op; from = op; }
        else free(op);
        p = end;
        while (*p == ' ') p++;
    }
    if (text && hash) yc_snprintf(mark, 9, "%08x", (unsigned)hash);
    else if (text) {
        char *disk = yc_printf("%s/%s", folder, rel);
        double dt = mtime_of(disk), bt = mtime_of(from);
        if (dt >= 0 && bt >= 0 && dt > bt) strcpy(mark, "!");
        free(disk);
    }
    free(path);
    return text;
}
