/* The system's permissions for what the core and the programs it starts touch (RK_PERMS, os/perms.h): the core is
 * what reads the folders, and on macOS its agents, shells and git get what it gets, so it is the core that looks.
 *
 * RK_PERMS asks nothing: Full Disk Access (one file opened), whose permissions they are, and for each folder what
 * its last probe found. A probe (CMD_PERMS_PROBE) lists the folder, which the first time may show the system's
 * prompt and then waits for the answer: on BULK, one at a time, never on the loop. What the probes found is kept
 * on the loop for this run (YC_PERM_FOLDERS); asked again, a folder answered before reads without a prompt.
 * YCODE_PERMS_HOME: the folders a test's (its Desktop, Documents, Downloads; no volumes), so a test shows no prompt. */
#include "core/core_internal.h"
#include "core/res.h"
#include "core/sched.h"
#include "os/perms.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct { char path[1024]; int state; } found[YC_PERM_FOLDERS];   /* the loop's */
static int nfound;

static void bprintf(yc_buf *b, const char *fmt, ...) {   /* a line, at most one path long */
    char line[1200];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (n > 0) yc_buf_append(b, line, (size_t)n < sizeof line ? (size_t)n : sizeof line - 1);
}

static const char *test_home(void) {
    const char *h = getenv("YCODE_PERMS_HOME");
    return h && *h ? h : NULL;
}

/* "state \t path" a line each */
char *yc_perms_snapshot(void) {
    yc_buf b = { 0 };
    for (int i = 0; i < nfound; i++) bprintf(&b, "%d\t%s\n", found[i].state, found[i].path);
    return yc_buf_take(&b);
}

static int found_in(const char *extra, const char *path) {
    size_t n = strlen(path);
    for (const char *l = extra; l && *l;) {
        const char *tab = strchr(l, '\t'), *nl = strchr(l, '\n');
        if (!tab || !nl) break;
        if ((size_t)(nl - tab - 1) == n && !strncmp(tab + 1, path, n)) return atoi(l);
        l = nl + 1;
    }
    return YC_PERM_UNKNOWN;
}

char *yc_res_perms(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)root; (void)key; (void)err;
    yc_buf b = { 0 };
#if defined(__APPLE__)
    bprintf(&b, "system\tmac\n");
#elif defined(_WIN32)
    bprintf(&b, "system\twindows\n");
#else
    bprintf(&b, "system\tlinux\n");
#endif
    char owner[256] = "";
    yc_perm_owner(owner, sizeof owner);
    int full = yc_perm_full_disk();
    bprintf(&b, "owner\t%s\nfull\t%d\n", owner, full);
    yc_perm_folder f[YC_PERM_FOLDERS];
    int nf = yc_perm_folders(test_home(), f, YC_PERM_FOLDERS);
    for (int i = 0; i < nf; i++) {
        int st = found_in(extra, f[i].path);
        if (st == YC_PERM_UNKNOWN && full == YC_PERM_GRANTED && !test_home()) st = YC_PERM_GRANTED;   /* Full Disk Access opens them all */
        bprintf(&b, "dir\t%d\t%d\t%s\n", f[i].kind, st, f[i].path);
    }
    *n = b.len;
    return yc_buf_take(&b);
}

/* ---- a probe ---- */

typedef struct {
    char *path;                                   /* NULL: every folder */
    int n;
    char paths[YC_PERM_FOLDERS][1024];
    int states[YC_PERM_FOLDERS];
} probe_job;

static void probe_work(void *u) {
    probe_job *j = u;
    yc_perm_folder f[YC_PERM_FOLDERS];
    int nf = yc_perm_folders(test_home(), f, YC_PERM_FOLDERS);
    for (int i = 0; i < nf && j->n < YC_PERM_FOLDERS; i++) {
        if (j->path && strcmp(j->path, f[i].path)) continue;   /* only the folders it lists: not any path a client names */
        snprintf(j->paths[j->n], sizeof j->paths[0], "%s", f[i].path);
        j->states[j->n++] = yc_perm_probe(f[i].path);
    }
}

static void probe_done(void *u, bool ran) {
    probe_job *j = u;
    for (int k = 0; ran && k < j->n; k++) {
        int i = 0;
        while (i < nfound && strcmp(found[i].path, j->paths[k])) i++;
        if (i == nfound) {
            if (nfound == YC_PERM_FOLDERS) continue;   /* as many as the folders listed: room for each */
            nfound++;
        }
        snprintf(found[i].path, sizeof found[i].path, "%s", j->paths[k]);
        found[i].state = j->states[k];
    }
    if (ran) yc_res_invalidate((yc_rkey){ RK_PERMS, 0, 0, NULL });
    free(j->path);
    free(j);
}

void yc_perms_probe(const char *path) {
    probe_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->path = path && *path ? yc_strdup(path) : NULL;
    /* BULK: a prompt can keep it minutes, and it must not hold the reads of files up; one at a time */
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_BULK, .prio = YC_PRIO_VISIBLE, .serial = "perms" }, probe_work, probe_done, j);
}
