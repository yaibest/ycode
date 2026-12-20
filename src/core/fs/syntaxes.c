/* Y4, Y5: the person's language files, the .json files in <data>/syntaxes (docs/design/editor/custom-syntax.md).
 * As the themes (themes.c): RK_SYNTAXES is every file's name and bytes, YC_SYN_FILES at most, each at most
 * YC_SYN_FILE_BYTES, and a watch on the folder makes a new version when a file there changes. The UI builds its own
 * set from them (ui/look/usersyntax.c). The core builds one too, for what it lexes itself (a file's problems, the
 * outline in a search, a turn's problems): the same bytes make the same set on both sides.
 *
 * The core's set is held by the tasks that use it, on any thread. cur and the retired ones, with their counts of
 * holders, are the only shared state here, under syn_lock (the loop and the pool): a few pointers and counts; nothing
 * is called, freed or allocated while it is held. A set no task holds goes when it is replaced; one still held is
 * retired and goes with its last holder. Never a project's file. */
#include "core/core_internal.h"
#include "core/res.h"
#include "core/lanes.h"
#include "base/util.h"
#include "syntax/syntax.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>

#define RETIRED_MAX 4   /* sets replaced while tasks still held them; past it a new set waits (not taken: counted, logged) */

static uv_fs_event_t watch;
static bool watching;

static char *syn_dir(void) { return CORE.data_dir ? yc_printf("%s/syntaxes", CORE.data_dir) : NULL; }

/* ---- the files ---- */

typedef struct {
    char *names[YC_SYN_FILES], *texts[YC_SYN_FILES];   /* a NULL text: too large */
    size_t lens[YC_SYN_FILES];
    int n, more;
} syn_files;

static int cmp_names(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

/* the pool: the folder's .json files, in name order */
static void read_files(syn_files *f) {
    memset(f, 0, sizeof *f);
    char *dir = syn_dir();
    if (!dir) return;
    uv_fs_t req;
    char *names[256];
    int nn = 0;
    if (uv_fs_scandir(NULL, &req, dir, 0, NULL) >= 0) {
        uv_dirent_t e;
        while (uv_fs_scandir_next(&req, &e) != UV_EOF) {
            size_t l = strlen(e.name);
            if (e.type == UV_DIRENT_DIR || l < 6 || strcmp(e.name + l - 5, ".json") || strchr(e.name, '\t') || strchr(e.name, '\n')) continue;
            if (nn < 256) names[nn++] = yc_strdup(e.name);
            else f->more++;
        }
    }
    uv_fs_req_cleanup(&req);
    yc_qsort(names, (size_t)nn, sizeof names[0], cmp_names);
    for (int i = 0; i < nn; i++) {
        if (f->n >= YC_SYN_FILES) { f->more++; free(names[i]); continue; }
        char *path = yc_printf("%s/%s", dir, names[i]);
        size_t len = 0;
        f->names[f->n] = names[i];
        f->texts[f->n] = yc_fs_read(path, YC_SYN_FILE_BYTES, &len);
        f->lens[f->n] = len;
        f->n++;
        free(path);
    }
    free(dir);
}

static void files_free(syn_files *f) {
    for (int i = 0; i < f->n; i++) { free(f->names[i]); free(f->texts[i]); }
    f->n = 0;
}

/* RK_SYNTAXES (the IO lane): "name \t length \n bytes" for each .json, in name order (length -1: too large, no bytes);
 * "more \t N \n" when some were left */
char *yc_res_syntaxes(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)root; (void)key; (void)extra; (void)err;
    syn_files f;
    read_files(&f);
    yc_buf b = { 0 };
    for (int i = 0; i < f.n; i++) {
        char head[600];
        yc_snprintf(head, sizeof head, "%s\t%lld\n", f.names[i], f.texts[i] ? (long long)f.lens[i] : -1LL);
        yc_buf_puts(&b, head);
        if (f.texts[i]) yc_buf_append(&b, f.texts[i], f.lens[i]);
    }
    if (f.more) { char m[32]; yc_snprintf(m, sizeof m, "more\t%d\n", f.more); yc_buf_puts(&b, m); }   /* ("more" has no .json: not a file's) */
    files_free(&f);
    *n = b.len;
    return b.len ? yc_buf_take(&b) : yc_strdup("");
}

/* ---- the core's own set ---- */

static uv_mutex_t syn_lock;   /* guards S.cur, S.retired (the loop and pool tasks); nothing called while held */
static bool lock_made;
static struct {
    struct { yc_syn_set *s; int refs; } cur, retired[RETIRED_MAX];
    int nretired;
    uint64_t version;    /* the loop's: sets built */
    long waited;         /* sets not taken: RETIRED_MAX still held (counted, logged) */
    int user, failed;    /* the current set's: languages from files, files that failed (RK_STATS) */
} S;

const yc_syn_set *yc_core_syn_hold(void) {
    if (!lock_made) return yc_syn_builtin();
    uv_mutex_lock(&syn_lock);
    const yc_syn_set *s = S.cur.s;
    if (s) S.cur.refs++;
    uv_mutex_unlock(&syn_lock);
    return s ? s : yc_syn_builtin();
}

void yc_core_syn_drop(const yc_syn_set *s) {
    if (!s || s == yc_syn_builtin() || !lock_made) return;
    yc_syn_set *gone = NULL;
    uv_mutex_lock(&syn_lock);
    if (s == S.cur.s) S.cur.refs--;
    else
        for (int i = 0; i < S.nretired; i++)
            if (S.retired[i].s == s && --S.retired[i].refs == 0) {
                gone = S.retired[i].s;
                S.retired[i] = S.retired[--S.nretired];
                break;
            }
    uv_mutex_unlock(&syn_lock);
    yc_syn_set_free(gone);   /* (after the lock) */
}

/* on the loop: s becomes the current set; false when it cannot (too many still held: s freed) */
static bool install(yc_syn_set *s) {
    yc_syn_set *gone = NULL;
    bool ok = true;
    uv_mutex_lock(&syn_lock);
    if (S.cur.s && S.cur.refs > 0) {
        if (S.nretired < RETIRED_MAX) { S.retired[S.nretired].s = S.cur.s; S.retired[S.nretired++].refs = S.cur.refs; }
        else ok = false;
    } else gone = S.cur.s;
    if (ok) { S.cur.s = s; S.cur.refs = 0; }
    uv_mutex_unlock(&syn_lock);
    if (!ok) {
        S.waited++;
        fprintf(stderr, "ycode core: a new language set waits: %d older ones still in use\n", RETIRED_MAX);
        yc_syn_set_free(s);
    }
    yc_syn_set_free(gone);
    return ok;
}

typedef struct { yc_syn_set *set; int user, failed; } load_job;

static void load_work(void *u) {
    load_job *j = u;
    syn_files f;
    read_files(&f);
    yc_syn_report *rep = malloc(sizeof *rep);
    if (!rep) abort();   /* small: fatal when it fails */
    j->set = yc_syn_set_build((const char *const *)f.names, (const char *const *)f.texts, f.lens, f.n, 0, rep);
    for (int i = 0; i < rep->n; i++) {
        if (rep->files[i].code == YC_SYNF_OK) j->user++;
        else j->failed++;
    }
    free(rep);
    files_free(&f);
}

static void load_after(void *u, bool ran) {
    load_job *j = u;
    if (ran && j->set) {
        if (install(j->set)) { S.version++; S.user = j->user; S.failed = j->failed; }
    } else yc_syn_set_free(j->set);
    free(j);
}

/* the core's set built again (the BULK lane; one queued at a time) */
static void reload(void) {
    load_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_BULK, .prio = YC_PRIO_BACKGROUND, .key = "syntaxes:load" }, load_work, load_after, j);
}

static void on_change(uv_fs_event_t *h, const char *file, int events, int status) {
    (void)h; (void)file; (void)events; (void)status;
    yc_res_invalidate((yc_rkey){ RK_SYNTAXES, 0, 0, NULL });
    reload();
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
    reload();
}

/* at start: the folder made (the pool), then watched; the core's set built */
void yc_syntaxes_start(void) {
    if (!lock_made) { uv_mutex_init(&syn_lock); lock_made = true; }
    char *dir = syn_dir();
    if (!dir) return;
    mkdir_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->dir = dir;
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND }, mkdir_work, mkdir_after, j);
}

/* at the end: the watch, so the loop can end (the sets go with the process) */
void yc_syntaxes_stop(void) {
    if (watching) { uv_fs_event_stop(&watch); uv_close((uv_handle_t *)&watch, NULL); watching = false; }
}

/* RK_STATS: "syntaxes \t sets built \t languages from files \t files that failed \t retired \t waited" */
void yc_syntaxes_stats(yc_buf *b) {
    int retired = 0;
    if (lock_made) { uv_mutex_lock(&syn_lock); retired = S.nretired; uv_mutex_unlock(&syn_lock); }
    char line[160];
    yc_snprintf(line, sizeof line, "syntaxes\t%llu\t%d\t%d\t%d\t%ld\n", (unsigned long long)S.version, S.user, S.failed, retired, S.waited);
    yc_buf_puts(b, line);
}

/* ---- CMD_SYNTAX: a sample file (a name and an id not taken), or the folder shown ---- */

static const char SAMPLE[] =
    "// A language of your own: saved, it is used at once. Its fields are listed in ycode's\n"
    "// docs/language-files.md. \"merge\": true with a built-in language's id changes that one instead,\n"
    "// e.g. { \"id\": \"html\", \"merge\": true, \"extensions\": [\"+\", \"tpl\"] }.\n"
    "{\n"
    "  \"id\": \"%s\",\n"
    "  \"name\": \"My language\",\n"
    "  \"base\": \"lua\",\n"
    "  \"extensions\": [\"%s\"],\n"
    "  \"keywords\": [\"rule\", \"when\", \"then\", \"end\"],\n"
    "  \"builtins\": [\"emit\", \"log\"],\n"
    "  \"line_comments\": [\"--\", \"//\"],\n"
    "  \"block_comments\": [[\"/*\", \"*/\"]]\n"
    "}\n";

typedef struct { char *dir, *path; } new_job;
static void new_work(void *u) {
    new_job *j = u;
    yc_fs_mkdirs(j->dir, YC_FS_SHARED, NULL);
    for (int k = 1; k < 100 && !j->path; k++) {
        char id[32];
        yc_snprintf(id, sizeof id, k == 1 ? "my-language" : "my-language-%d", k);
        char *p = yc_printf("%s/%s.json", j->dir, id);
        char *text = yc_printf(SAMPLE, id, id);
        if (!yc_fs_exists(p) && yc_fs_write_atomic(p, text, strlen(text), YC_FS_FILE_SHARED, NULL)) j->path = p;
        else free(p);
        free(text);
    }
}
static void new_after(void *u, bool ran) {
    new_job *j = u;
    if (ran && j->path) yc_reveal_later(j->path);
    yc_res_invalidate((yc_rkey){ RK_SYNTAXES, 0, 0, NULL });
    reload();
    free(j->dir); free(j->path);
    free(j);
}

void yc_syntax_cmd(int op) {
    char *dir = syn_dir();
    if (!dir) return;
    if (op != YC_SYNTAX_NEW) { yc_reveal_later(dir); free(dir); return; }
    new_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->dir = dir;
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YC_TASK_KEEP }, new_work, new_after, j);
}
