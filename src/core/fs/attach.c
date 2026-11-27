/* Pictures pasted into the composer (research/ycode-对话页优化设计.html 10). The UI hands their bytes
 * over (CMD_ATTACH_IMAGE: the UI writes no file, R1) and they go to the data folder, named by a hash of
 * what they are (the same picture pasted twice is one file), written beside and renamed, on the IO
 * lane. EV_ATTACHED gives the path back; the message's files carry it to the agent as any other file
 * (the drivers send pictures by path). They are kept YC_ATTACH_DAYS after they were written and
 * removed at start (yc_attach_sweep): an old thread's chips may then name a file that is gone. */
#include "core/core_internal.h"
#include "core/sched.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define YC_ATTACH_DAYS 30   /* a pasted picture's life in the data folder; then it is removed at start */

typedef struct {
    char *dir, *path, *data;   /* data: the PNG, owned (taken from the message) */
    size_t n;
    int64_t thread, project;
    int seq;
    bool ok;
} attach_job;

static uint64_t fnv_bytes(const char *p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) h = (h ^ (uint8_t)p[i]) * 1099511628211ull;
    return h;
}

/* on the pool: there already (the same bytes' name and size), or written beside and renamed over */
static void attach_work(void *u) {
    attach_job *j = u;
    uv_fs_t req;
    if (uv_fs_stat(NULL, &req, j->path, NULL) == 0 && (size_t)req.statbuf.st_size == j->n) { uv_fs_req_cleanup(&req); j->ok = true; return; }
    uv_fs_req_cleanup(&req);
    uv_fs_mkdir(NULL, &req, j->dir, 0700, NULL);
    uv_fs_req_cleanup(&req);
    char *tmp = yc_printf("%s.tmp", j->path);
    FILE *f = fopen(tmp, "wb");
    bool ok = f != NULL;
    if (f) {
        ok = fwrite(j->data, 1, j->n, f) == j->n;
        ok = fclose(f) == 0 && ok;
    }
    if (ok && uv_fs_rename(NULL, &req, tmp, j->path, NULL) == 0) uv_fs_req_cleanup(&req);
    else { remove(tmp); ok = false; }
    free(tmp);
    j->ok = ok;
}

/* on the loop: the path to the composer that asked */
static void attach_done(void *u, bool ran) {
    attach_job *j = u;
    yc_msg *m = yc_msg_new(EV_ATTACHED);
    m->thread = j->thread;
    m->project = j->project;
    m->seq = j->seq;
    if (ran && j->ok) m->s1 = yc_strdup(j->path);
    else m->s2 = yc_strdup(YC_T("core-attach-failed"));
    yc_emit(m);
    free(j->dir); free(j->path); free(j->data);
    free(j);
}

void yc_attach_image(int64_t thread, int64_t project, int seq, char *data, size_t n, bool text) {
    if (!data || !n || n > YC_ATTACH_MAX || !CORE.data_dir) {
        free(data);
        yc_msg *m = yc_msg_new(EV_ATTACHED);
        m->thread = thread; m->project = project; m->seq = seq;
        m->s2 = yc_strdup(YC_T("core-attach-failed"));
        yc_emit(m);
        return;
    }
    attach_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->dir = yc_printf("%s/attachments", CORE.data_dir);
    j->path = yc_printf(text ? "%s/attachments/pasted-%016llx.txt" : "%s/attachments/%016llx.png", CORE.data_dir, (unsigned long long)fnv_bytes(data, n));
    j->data = data;
    j->n = n;
    j->thread = thread; j->project = project; j->seq = seq;
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YC_TASK_KEEP, .serial = j->path }, attach_work, attach_done, j);
}

/* ---- at start: the old ones go ---- */

typedef struct { char *dir; } sweep_job;

static void sweep_work(void *u) {
    sweep_job *j = u;
    uv_fs_t req;
    if (uv_fs_scandir(NULL, &req, j->dir, 0, NULL) < 0) { uv_fs_req_cleanup(&req); return; }
    time_t now = time(NULL);
    uv_dirent_t e;
    int seen = 0;
    while (uv_fs_scandir_next(&req, &e) != UV_EOF && seen++ < 100000) {   /* bounded, whatever is there */
        size_t len = strlen(e.name);
        if (e.type != UV_DIRENT_FILE || len < 5 || (strcmp(e.name + len - 4, ".png") && strcmp(e.name + len - 4, ".tmp"))) continue;
        char *path = yc_printf("%s/%s", j->dir, e.name);
        uv_fs_t st;
        if (uv_fs_stat(NULL, &st, path, NULL) == 0 && now - (time_t)st.statbuf.st_mtim.tv_sec > (time_t)YC_ATTACH_DAYS * 86400) remove(path);
        uv_fs_req_cleanup(&st);
        free(path);
    }
    uv_fs_req_cleanup(&req);
}

static void sweep_done(void *u, bool ran) {
    (void)ran;
    sweep_job *j = u;
    free(j->dir);
    free(j);
}

void yc_attach_sweep(void) {
    if (!CORE.data_dir) return;
    sweep_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->dir = yc_printf("%s/attachments", CORE.data_dir);
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND, .key = "attach-sweep" }, sweep_work, sweep_done, j);
}
