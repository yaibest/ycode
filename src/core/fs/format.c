/* Formatting a document (CMD_FORMAT): the editor's text through the formatter installed for its
 * language, on the thread pool. The text goes in on stdin (from a temporary file in the data
 * directory, so nothing is written into the project) and the formatter is told the file's real path,
 * so it finds the project's own settings (.clang-format, .prettierrc, rustfmt.toml...). The first
 * formatter of the list found on PATH wins; a project's own node_modules/.bin/prettier comes before
 * one on PATH. The answer is EV_FORMATTED. */
#include "core/core_internal.h"
#include "core/lanes.h"
#include "os/env.h"
#include "os/proc.h"
#include "core/fs/format.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int64_t thread;
    int seq;
    char *root, *rel, *text, *out, *err;
} format_job;

/* a path inside the folder: relative, no ".." part */
static bool inside(const char *rel) {
    if (!rel || !*rel || rel[0] == '/' || rel[0] == '\\' || strchr(rel, ':')) return false;
    for (const char *p = rel; *p;) {
        const char *e = p;
        while (*e && *e != '/' && *e != '\\') e++;
        if (e - p == 2 && p[0] == '.' && p[1] == '.') return false;
        p = *e ? e + 1 : e;
    }
    return true;
}

static void format_work(void *u) {
    format_job *j = u;
    char *abs = yb_printf("%s/%s", j->root, j->rel);
    char *dir = yb_strdup(abs);
    char *slash = strrchr(dir, '/');
    if (slash) *slash = 0;
    char *exe = NULL;    /* the formatter's name, as its arguments are chosen by (yc_format_argv) */
    char **head = NULL;  /* what runs it (os/env.h yb_env_command: node and the script of an npm .cmd on Windows) */
    const char *name = NULL;
    for (int i = 0; !head && yc_format_nth(j->rel, i); i++) {
        const char *f = yc_format_nth(j->rel, i);
        if (!name) name = f;
        if (!strcmp(f, "prettier")) {   /* the project's own first */
#ifdef _WIN32
            char *local = yb_printf("%s/node_modules/.bin/prettier.cmd", j->root);   /* (npm's shim there) */
#else
            char *local = yb_printf("%s/node_modules/.bin/prettier", j->root);
#endif
            if (yb_fs_exists(local)) head = yb_env_command(local);
            free(local);
        }
        if (!head) head = yb_env_command(f);
        if (head) exe = yb_strdup(f);
    }
    if (!name) { j->err = yb_strdup(YC_T("core-no-formatter")); goto out; }
    if (!exe) { j->err = yc_t("core-no-formatter-installed", name, NULL); goto out; }
    char *in = yb_printf("%s/format-%d.in", CORE.data_dir, j->seq);
    if (yb_fs_write_file(in, j->text, strlen(j->text), YB_FS_FILE_PRIVATE, NULL)) {
        char *fa[10], *argv[12];
        int argc = yc_format_argv(abs, exe, fa, 10), n = 0;
        for (int k = 0; head[k] && n < 2; k++) argv[n++] = head[k];
        for (int k = 1; k < argc; k++) argv[n++] = fa[k];
        argv[n] = NULL;
        int rc = yb_run_stdin(dir, argv, in, &j->out, 64u << 20);
        for (int k = 1; k < argc; k++) free(fa[k]);
        if (rc != 0 || !j->out) {
            free(j->out);
            j->out = NULL;
            j->err = yb_printf("%s could not format this file", yb_basename(exe));
        }
    } else j->err = yb_strdup(YC_T("core-format-write-failed"));

    yb_fs_remove(in, NULL);
    free(in);
out:
    yb_env_free_list(head);
    free(exe);
    free(abs);
    free(dir);
}

static void format_done(void *u, bool ran) {
    format_job *j = u;
    if (!ran) { free(j->root); free(j->rel); free(j->text); free(j); return; }   /* a newer format of the file replaced it */
    yc_msg *m = yc_msg_new(EV_FORMATTED);
    m->thread = j->thread;
    m->seq = j->seq;
    m->s1 = j->rel;
    m->s2 = j->out;
    m->s3 = j->err;
    yc_emit(m);
    free(j->root);
    free(j->text);
    free(j);
}

void yc_format(int64_t root, int seq, const char *rel, const char *text) {
    const char *folder = yc_root_path(root);
    if (!folder || !text || !inside(rel)) return;
    format_job *j = calloc(1, sizeof *j);
    j->thread = root;   /* EV_FORMATTED goes back to the root */
    j->seq = seq;
    j->root = yb_strdup(folder);
    j->rel = yb_strdup(rel);
    j->text = yb_strdup(text);
    char *key = yb_printf("format:%s/%s", j->root, j->rel);
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_RUN, .prio = YC_PRIO_VISIBLE, .key = key }, format_work, format_done, j);
    free(key);
}
