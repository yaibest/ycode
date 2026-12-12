/* S6: the user's own themes, the .json files in <data>/themes (docs/design/product/custom-themes.md). The core reads them and the
 * UI parses them (ui/look/theme.c): RK_THEMES is every file's name and bytes, YC_THEME_FILES at most, each at most
 * YC_THEME_BYTES; a watch on the folder makes a new version when a file there changes, so a theme is seen as it is
 * saved. CMD_THEME_NEW writes a sample file and shows the folder. Never a project's file. */
#include "core/core_internal.h"
#include "core/res.h"
#include "core/sched.h"
#include "base/util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>

#define YC_THEME_FILES 30          /* the UI's registry holds 32 added themes */
#define YC_THEME_BYTES (64u << 10) /* a larger file: named, its length -1 (the settings say it is too large) */

static uv_fs_event_t watch;
static bool watching;

static char *themes_dir(void) { return CORE.data_dir ? yc_printf("%s/themes", CORE.data_dir) : NULL; }

static int cmp_names(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

/* RK_THEMES (the IO lane): "name \t length \n bytes" for each .json, in name order; "more \t N \n" when some were left */
char *yc_res_themes(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)root; (void)key; (void)extra; (void)err;
    yc_buf b = { 0 };
    char *dir = themes_dir();
    uv_fs_t req;
    char *names[256];
    int nn = 0, more = 0;
    if (dir && uv_fs_scandir(NULL, &req, dir, 0, NULL) >= 0) {
        uv_dirent_t e;
        while (uv_fs_scandir_next(&req, &e) != UV_EOF) {
            size_t l = strlen(e.name);
            if (e.type == UV_DIRENT_DIR || l < 6 || strcmp(e.name + l - 5, ".json") || strchr(e.name, '\t') || strchr(e.name, '\n')) continue;
            if (nn < 256) names[nn++] = yc_strdup(e.name);
        }
    }
    if (dir) uv_fs_req_cleanup(&req);
    yc_qsort(names, (size_t)nn, sizeof names[0], cmp_names);
    for (int i = 0; i < nn; i++) {
        if (i >= YC_THEME_FILES) { more++; free(names[i]); continue; }
        char *path = yc_printf("%s/%s", dir, names[i]);
        size_t len = 0;
        char *data = yc_fs_read(path, YC_THEME_BYTES, &len);
        char head[600];
        yc_snprintf(head, sizeof head, "%s\t%lld\n", names[i], data ? (long long)len : -1LL);
        yc_buf_puts(&b, head);
        if (data) yc_buf_append(&b, data, len);
        free(data);
        free(path);
        free(names[i]);
    }
    if (more) { char m[32]; yc_snprintf(m, sizeof m, "more\t%d\n", more); yc_buf_puts(&b, m); }   /* ("more" has no .json: not a file's) */
    free(dir);
    *n = b.len;
    return b.len ? yc_buf_take(&b) : yc_strdup("");
}

static void on_change(uv_fs_event_t *h, const char *file, int events, int status) {
    (void)h; (void)file; (void)events; (void)status;
    yc_res_invalidate((yc_rkey){ RK_THEMES, 0, 0, NULL });
}

typedef struct { char *dir; bool ok; } mkdir_job;
static void mkdir_work(void *u) { mkdir_job *j = u; j->ok = yc_fs_mkdirs(j->dir, YC_FS_SHARED, NULL); }
static void mkdir_after(void *u, bool ran) {
    mkdir_job *j = u;
    if (ran && j->ok && !watching && uv_fs_event_init(&CORE.loop, &watch) == 0) {
        watching = uv_fs_event_start(&watch, on_change, j->dir, 0) == 0;
        if (!watching) uv_close((uv_handle_t *)&watch, NULL);
    }
    free(j->dir);
    free(j);
}

/* at start: the folder made (the pool), then watched */
void yc_themes_start(void) {
    char *dir = themes_dir();
    if (!dir) return;
    mkdir_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->dir = dir;
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND }, mkdir_work, mkdir_after, j);
}

void yc_themes_stop(void) {
    if (watching) { uv_fs_event_stop(&watch); uv_close((uv_handle_t *)&watch, NULL); watching = false; }
}

/* CMD_THEME_NEW: a sample file (a name not taken), the folder shown */
static const char SAMPLE[] =
    "{\n"
    "  \"id\": \"my-theme\",\n"
    "  \"name\": \"My theme\",\n"
    "  \"dark\": true,\n"
    "  \"base\": \"night\",\n"
    "  \"accent\": \"#7AA2F7\",\n"
    "  \"accent_fill\": \"#3D6FC4\",\n"
    "  \"frame\": \"#15171C\",\n"
    "  \"card\": \"#1B1E24\",\n"
    "  \"popup\": \"#23272E\",\n"
    "  \"text\": \"#D4D8DF\",\n"
    "  \"syntax\": { \"keyword\": \"#BB9AF7\", \"string\": \"#9ECE6A\" },\n"
    "  \"tokens\": { \"variable\": \"#E0AF68\", \"tag\": \"#F7768E\" },\n"
    "  \"git\": { \"modified\": \"#E0AF68\" }\n"
    "}\n";

typedef struct { char *dir, *path; } new_job;
static void new_work(void *u) {
    new_job *j = u;
    yc_fs_mkdirs(j->dir, YC_FS_SHARED, NULL);
    for (int k = 1; k < 100 && !j->path; k++) {
        char *p = k == 1 ? yc_printf("%s/my-theme.json", j->dir) : yc_printf("%s/my-theme-%d.json", j->dir, k);
        if (!yc_fs_exists(p) && yc_fs_write_atomic(p, SAMPLE, sizeof SAMPLE - 1, YC_FS_FILE_SHARED, NULL)) j->path = p;
        else free(p);
    }
}
static void new_after(void *u, bool ran) {
    new_job *j = u;
    if (ran && j->path) yc_reveal_later(j->path);
    yc_res_invalidate((yc_rkey){ RK_THEMES, 0, 0, NULL });
    free(j->dir); free(j->path);
    free(j);
}

void yc_theme_new(void) {
    char *dir = themes_dir();
    if (!dir) return;
    new_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->dir = dir;
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YC_TASK_KEEP }, new_work, new_after, j);
}

void yc_themes_reveal(void) { char *dir = themes_dir(); if (dir) yc_reveal_later(dir); free(dir); }
