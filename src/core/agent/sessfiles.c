/* The files a Claude session is started with (SC21, docs/core.md): ycode's MCP config with its token (mcp/mcp.c), its
 * library's servers (mcp/mcpstate.c), its role's background (roles.c). The driver asks for their paths while it starts
 * the CLI, on the loop, which writes no file: so they are written before, on the pool (yc_sess_files, between the
 * turn's "before" checkpoint and the agent), and the asking only gives the path when what is there is what it would
 * write. Something changed in between (a setting, the role, a bot's memory): written there and then, counted.
 * Not synced: made again at each start. */
#include "core/core_internal.h"
#include "core/lanes.h"
#include "core/mcp/mcp.h"
#include "os/fs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { char *path, *text; size_t n; uint64_t sum; bool ok; } one_file;
typedef struct {
    int64_t thread;
    one_file f[YC_SF_N];
    void (*then)(int64_t thread, void *u);
    void *u;
} files_job;

static files_job *collecting;   /* yc_sess_files asks for them: gathered, not written */
unsigned long yc_sess_files_late;
bool yc_loop_may_write;

/* FNV-1a over the path and the text; never 0 (0: none written) */
static uint64_t sum_of(const char *path, const char *text, size_t n) {
    uint64_t h = 14695981039346656037u;
    for (const char *p = path; *p; p++) h = (h ^ (unsigned char)*p) * 1099511628211u;
    for (size_t i = 0; i < n; i++) h = (h ^ (unsigned char)text[i]) * 1099511628211u;
    return h ? h : 1;
}

static bool write_one(const char *path, const char *text, size_t n) {
    char *dir = yb_strdup(path), *slash = strrchr(dir, '/');
    if (slash) { *slash = 0; yb_fs_mkdirs(dir, YB_FS_PRIVATE, NULL); }
    free(dir);
    return yb_fs_write_atomic_nosync(path, text, n, YB_FS_FILE_PRIVATE, NULL);
}

bool yc_sess_file(int64_t thread, int which, const char *path, const char *text, size_t n) {
    if (collecting) {
        one_file *f = &collecting->f[which];
        f->path = yb_strdup(path);
        f->text = yb_strndup(text, n);
        f->n = n;
        return true;
    }
    yc_thread *t = yc_thread_get(thread);
    uint64_t sum = sum_of(path, text, n);
    if (t && t->sess_files[which] == sum) return true;
    yc_sess_files_late++;
    fprintf(stderr, "ycode core: %s changed as its session starts: written again\n", path);
    yc_loop_may_write = true;
    bool ok = write_one(path, text, n);
    yc_loop_may_write = false;
    if (t) t->sess_files[which] = ok ? sum : 0;
    return ok;
}

static void files_work(void *u) {
    files_job *j = u;
    for (int i = 0; i < YC_SF_N; i++)
        if (j->f[i].path) { j->f[i].sum = sum_of(j->f[i].path, j->f[i].text, j->f[i].n); j->f[i].ok = write_one(j->f[i].path, j->f[i].text, j->f[i].n); }
}

static void files_after(void *u, bool ran) {
    (void)ran;   /* (dropped at quitting: the caller sees that itself) */
    files_job *j = u;
    yc_thread *t = yc_thread_get(j->thread);
    for (int i = 0; i < YC_SF_N; i++) {
        if (t) t->sess_files[i] = j->f[i].ok ? j->f[i].sum : 0;
        free(j->f[i].path);
        free(j->f[i].text);
    }
    j->then(j->thread, j->u);
    free(j);
}

bool yc_sess_files(yc_thread *t, void (*then)(int64_t thread, void *u), void *u) {
    if (t->drv || t->driver != &YA_DRIVER_CLAUDE) return false;
    files_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->thread = t->id;
    j->then = then;
    j->u = u;
    bool strict;
    collecting = j;
    if (yc_setting_bool("agents.ycodeTools", true)) free(yc_mcp_claude_config(t->id));
    free(yc_role_background_file(t));
    free(yc_mcp_lib_claude_config(t, &strict));
    collecting = NULL;
    bool any = false;
    for (int i = 0; i < YC_SF_N; i++) any |= j->f[i].path != NULL;
    if (!any) { free(j); return false; }
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP }, files_work, files_after, j);
    return true;
}
