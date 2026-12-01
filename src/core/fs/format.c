/* Formatting a document (CMD_FORMAT): the editor's text through the formatter installed for its
 * language, on the thread pool. The text goes in on stdin (from a temporary file in the data
 * directory, so nothing is written into the project) and the formatter is told the file's real path,
 * so it finds the project's own settings (.clang-format, .prettierrc, rustfmt.toml...). The first
 * formatter of the list found on PATH wins; a project's own node_modules/.bin/prettier comes before
 * one on PATH. The answer is EV_FORMATTED. */
#include "core/core_internal.h"
#include "core/sched.h"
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
    char *abs = yc_printf("%s/%s", j->root, j->rel);
    char *dir = yc_strdup(abs);
    char *slash = strrchr(dir, '/');
    if (slash) *slash = 0;
    char *exe = NULL;    /* the formatter's name, as its arguments are chosen by (yc_format_argv) */
    char **head = NULL;  /* what runs it (os/env.h yc_env_command: node and the script of an npm .cmd on Windows) */
    const char *name = NULL;
    for (int i = 0; !head && yc_format_nth(j->rel, i); i++) {
        const char *f = yc_format_nth(j->rel, i);
        if (!name) name = f;
        if (!strcmp(f, "prettier")) {   /* the project's own first */
#ifdef _WIN32
            char *local = yc_printf("%s/node_modules/.bin/prettier.cmd", j->root);   /* (npm's shim there) */
#else
            char *local = yc_printf("%s/node_modules/.bin/prettier", j->root);
#endif
            if (yc_file_exists(local)) head = yc_env_command(local);
            free(local);
        }
        if (!head) head = yc_env_command(f);
        if (head) exe = yc_strdup(f);
    }
    if (!name) { j->err = yc_strdup(YC_T("core-no-formatter")); goto out; }
    if (!exe) { j->err = yc_t("core-no-formatter-installed", name, NULL); goto out; }
    char *in = yc_printf("%s/format-%d.in", CORE.data_dir, j->seq);
    FILE *f = fopen(in, "wb");
    if (!f) { j->err = yc_strdup(YC_T("core-format-write-failed")); free(in); goto out; }
    size_t n = strlen(j->text);
    bool wrote = fwrite(j->text, 1, n, f) == n;
    fclose(f);
    if (wrote) {
        char *fa[10], *argv[12];
        int argc = yc_format_argv(abs, exe, fa, 10), n = 0;
        for (int k = 0; head[k] && n < 2; k++) argv[n++] = head[k];
        for (int k = 1; k < argc; k++) argv[n++] = fa[k];
        argv[n] = NULL;
        int rc = yc_run_stdin(dir, argv, in, &j->out, 64u << 20);
        for (int k = 1; k < argc; k++) free(fa[k]);
        const char *base = strrchr(exe, '/');
        if (rc != 0 || !j->out) {
            free(j->out);
            j->out = NULL;
            j->err = yc_printf("%s could not format this file", base ? base + 1 : exe);
        }
    } else j->err = yc_strdup(YC_T("core-format-write-failed"));

    remove(in);
    free(in);
out:
    yc_env_free_list(head);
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
    j->root = yc_strdup(folder);
    j->rel = yc_strdup(rel);
    j->text = yc_strdup(text);
    char *key = yc_printf("format:%s/%s", j->root, j->rel);
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .key = key }, format_work, format_done, j);
    free(key);
}
