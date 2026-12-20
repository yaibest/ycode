/* Pictures pasted into the composer (research/ycode-对话页优化设计.html 10). The UI hands their bytes
 * over (CMD_ATTACH_IMAGE: the UI writes no file, R1) and they go to the data folder, named by a hash of
 * what they are (the same picture pasted twice is one file), written beside and renamed, on the IO
 * lane. EV_ATTACHED gives the path back; the message's files carry it to the agent as any other file
 * (the drivers send pictures by path). They are kept YC_ATTACH_DAYS after they were written and
 * removed at start (yc_attach_sweep): an old thread's chips may then name a file that is gone. */
#include "core/core_internal.h"
#include "media/image.h"
#include "core/lanes.h"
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
    j->ok = yb_fs_mkdirs(j->dir, YB_FS_PRIVATE, NULL) && yb_fs_write_atomic(j->path, j->data, j->n, YB_FS_FILE_PRIVATE, NULL);
}

/* on the loop: the path to the composer that asked */
static void attach_done(void *u, bool ran) {
    attach_job *j = u;
    yc_msg *m = yc_msg_new(EV_ATTACHED);
    m->thread = j->thread;
    m->project = j->project;
    m->seq = j->seq;
    if (ran && j->ok) m->s1 = yb_strdup(j->path);
    else m->s2 = yb_strdup(YC_T("core-attach-failed"));
    yc_emit(m);
    free(j->dir); free(j->path); free(j->data);
    free(j);
}

/* an uploaded file's name as kept: its last part, no separators, no leading dot, no control characters, at most 120 bytes */
static char *safe_name(const char *name) {
    char out[128];
    size_t k = 0;
    for (const char *p = name ? name : ""; *p && k < 120; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '/' || c == '\\') { k = 0; continue; }   /* (only the last part) */
        char ch = c < 32 || c == ':' || (c == '.' && k == 0) ? '_' : (char)c;
        out[k++] = ch;
    }
    k = yb_utf8_cut(out, k, k);
    out[k] = 0;
    return yb_strdup(k ? out : "file");
}

void yc_attach_image(int64_t thread, int64_t project, int seq, char *data, size_t n, int kind, const char *name) {
    bool text = kind == 1;
    if (!data || !n || n > YC_ATTACH_MAX || !CORE.data_dir) {
        free(data);
        yc_msg *m = yc_msg_new(EV_ATTACHED);
        m->thread = thread; m->project = project; m->seq = seq;
        m->s2 = yb_strdup(YC_T("core-attach-failed"));
        yc_emit(m);
        return;
    }
    attach_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    if (kind == 2) {   /* a file uploaded by a remote window: in a folder of its hash, by its own name (the agent sees it so) */
        char *safe = safe_name(name);
        j->dir = yb_printf("%s/attachments/%016llx", CORE.data_dir, (unsigned long long)fnv_bytes(data, n));
        j->path = yb_printf("%s/%s", j->dir, safe);
        free(safe);
    } else {
    j->dir = yb_printf("%s/attachments", CORE.data_dir);
    j->path = yb_printf(text ? "%s/attachments/pasted-%016llx.txt" : "%s/attachments/%016llx.png", CORE.data_dir, (unsigned long long)fnv_bytes(data, n));
    }
    j->data = data;
    j->n = n;
    j->thread = thread; j->project = project; j->seq = seq;
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .serial = j->path }, attach_work, attach_done, j);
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
        if (e.type == UV_DIRENT_DIR && len == 16 && strspn(e.name, "0123456789abcdef") == 16) {   /* an uploaded file's folder */
            char *path = yb_printf("%s/%s", j->dir, e.name);
            uv_fs_t st;
            if (uv_fs_stat(NULL, &st, path, NULL) == 0 && now - (time_t)st.statbuf.st_mtim.tv_sec > (time_t)YC_ATTACH_DAYS * 86400) yb_fs_rmtree(path, 1, NULL);
            uv_fs_req_cleanup(&st);
            free(path);
            continue;
        }
        if (e.type != UV_DIRENT_FILE || len < 5 || (strcmp(e.name + len - 4, ".png") && strcmp(e.name + len - 4, ".tmp"))) continue;
        char *path = yb_printf("%s/%s", j->dir, e.name);
        uv_fs_t st;
        if (uv_fs_stat(NULL, &st, path, NULL) == 0 && now - (time_t)st.statbuf.st_mtim.tv_sec > (time_t)YC_ATTACH_DAYS * 86400) yb_fs_remove(path, NULL);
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
    j->dir = yb_printf("%s/attachments", CORE.data_dir);
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND, .key = "attach-sweep" }, sweep_work, sweep_done, j);
}

/* F12: a picture too large for an agent (its longer side past YC_SEND_SIDE, or its file past YC_SEND_BYTES: Anthropic's
 * API refuses one over 8000 pixels or 5 MB and shrinks one over 1568 itself) shrunk to YC_SEND_SIDE and written again as
 * PNG beside the pasted ones (swept with them); its path, malloc'd; NULL when it goes as it is (or cannot be read). The pool */
#define YC_SEND_SIDE 1568
#define YC_SEND_BYTES (3750u << 10)

static uint8_t *dec_alloc(void *u, size_t len) { (void)u; return malloc(len); }
static void dec_release(void *u, uint8_t *p, size_t len) { (void)u; (void)len; free(p); }

char *yc_attach_shrink(const char *path) {
    if (!CORE.data_dir || !path) return NULL;
    size_t n = 0;
    char *data = yb_fs_read(path, YC_IMAGE_MAX, &n);
    if (!data) return NULL;
    uint32_t w = 0, h = 0;
    uint8_t *rgba = NULL;
    size_t rn = 0;
    yb_png_alloc a = { dec_alloc, dec_release, NULL };
    bool big = n > YC_SEND_BYTES;
    if (!yb_decode_image((const uint8_t *)data, n, &a, &w, &h, &rgba, &rn)) { free(data); return NULL; }
    uint64_t hash = fnv_bytes(data, n);
    free(data);
    if (!big && w <= YC_SEND_SIDE && h <= YC_SEND_SIDE) { free(rgba); return NULL; }
    uint32_t ow = w, oh = h;
    uint8_t *shrunk = yb_image_shrink(rgba, w, h, YC_SEND_SIDE, &ow, &oh);   /* (not "small": a macro of the Windows SDK) */
    size_t pn = 0;
    uint8_t *png = yb_png_encode(shrunk ? shrunk : rgba, ow, oh, &pn);
    free(shrunk);
    free(rgba);
    if (!png) return NULL;
    char *dir = yb_printf("%s/attach", CORE.data_dir), *out = yb_printf("%s/shrunk-%016llx.png", dir, (unsigned long long)hash);
    bool ok = yb_fs_mkdirs(dir, YB_FS_SHARED, NULL) && (yb_fs_exists(out) || yb_fs_write_atomic(out, (const char *)png, pn, YB_FS_FILE_SHARED, NULL));
    free(dir);
    free(png);
    if (!ok) { free(out); return NULL; }
    return out;
}
