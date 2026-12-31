/* Thumbnails of pictures attached to a message (research/ycode-竞品差距与借鉴.html 7): only pasted ones,
 * whose PNG bytes the UI holds when they are pasted (it opens no file, R1). Decoded with Wuffs
 * (media/image.c, written for untrusted input), cropped to a square from the middle and box-filtered
 * to THUMB_SIDE pixels, so the texture is small whatever the screenshot was. Kept by path once the core
 * says where the picture went; at most THUMBS, the least recently used destroyed past them.
 * U19: the clipboard is read on the UI thread (it belongs to it) as it is (PNG, a TIFF, a bitmap); making it PNG
 * and the thumbnail's decoding run on a thread of the paste's own (PT below), which never touches CUI's context
 * (cui_clipboard_image_png touches no window); the UI thread takes its results each frame (ui_paste_drain), makes
 * the texture and sends the PNG to the core. The queue and the results are the only shared state, under PT.lock;
 * nothing is called or allocated while it is held. */
#include "ui/ui_internal.h"
#include "media/image.h"
#include "os/fs.h"
#include "os/wake.h"
#include <cui/cui_app.h>
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>

#define THUMB_SIDE 64   /* pixels: drawn at 24 points, sharp at 2x */
#define THUMBS 32       /* kept; past them the least recently used goes */

typedef struct { char path[1024]; int seq; cui_texture tex; uint64_t used; } thumb;
static thumb T[THUMBS];
static uint64_t clock_;

static uint8_t *alloc_px(void *u, size_t n) { (void)u; return malloc(n); }
static void release_px(void *u, uint8_t *p, size_t n) { (void)u; (void)n; free(p); }

/* the middle square of rgba (w x h), averaged down to side x side */
static void scale(const uint8_t *rgba, uint32_t w, uint32_t h, uint8_t *out, int side) {
    uint32_t sq = w < h ? w : h, x0 = (w - sq) / 2, y0 = (h - sq) / 2;
    for (int oy = 0; oy < side; oy++)
        for (int ox = 0; ox < side; ox++) {
            uint32_t ax = x0 + (uint32_t)((uint64_t)ox * sq / (uint32_t)side), bx = x0 + (uint32_t)((uint64_t)(ox + 1) * sq / (uint32_t)side);
            uint32_t ay = y0 + (uint32_t)((uint64_t)oy * sq / (uint32_t)side), by = y0 + (uint32_t)((uint64_t)(oy + 1) * sq / (uint32_t)side);
            if (bx <= ax) bx = ax + 1;
            if (by <= ay) by = ay + 1;
            uint64_t sum[4] = { 0 }, n = 0;
            for (uint32_t y = ay; y < by && y < h; y++)
                for (uint32_t x = ax; x < bx && x < w; x++, n++)
                    for (int c = 0; c < 4; c++) sum[c] += rgba[((size_t)y * w + x) * 4 + c];
            for (int c = 0; c < 4; c++) out[((size_t)oy * side + ox) * 4 + c] = (uint8_t)(n ? sum[c] / n : 0);
        }
}

/* the textures put out of their slots, destroyed on the next drain: the frame that drew one may still be rendered
 * (CUI destroys at once, and the renderer's handle may be given to the next texture made) */
static cui_texture dying[THUMBS];
static int ndying;

static void destroy_dying(cui_ctx *ui) {
    for (int i = 0; i < ndying; i++) cui_image_destroy(ui, dying[i]);
    ndying = 0;
}

static thumb *slot(cui_ctx *ui) {
    thumb *best = &T[0];
    for (int i = 0; i < THUMBS; i++) {
        if (!T[i].tex) return &T[i];
        if (T[i].used < best->used) best = &T[i];
    }
    if (ndying == THUMBS) destroy_dying(ui);   /* (more than THUMBS in one drain: never, PASTE_JOBS is less) */
    dying[ndying++] = best->tex;
    memset(best, 0, sizeof *best);
    return best;
}

/* the core's answer: the paste's thumbnail now goes by the file's path */
void ui_thumb_named(int seq, const char *path) {
    for (int i = 0; i < THUMBS; i++)
        if (T[i].tex && T[i].seq == seq && !T[i].path[0]) { yb_snprintf(T[i].path, sizeof T[i].path, "%s", path); T[i].seq = 0; return; }
}

/* the thumbnail for an attached file, 0 none */
cui_texture ui_thumb(const char *path) {
    if (!path) return 0;
    for (int i = 0; i < THUMBS; i++)
        if (T[i].tex && T[i].path[0] && !strcmp(T[i].path, path)) { T[i].used = ++clock_; return T[i].tex; }
    return 0;
}

/* ---- U19: the paste's work off the UI thread ---- */
#define PASTE_JOBS 8   /* pastes being made PNG at once; past them the newest is refused (said) */

typedef struct {
    int seq, format;
    int64_t thread, project;
    unsigned char *raw, *png;     /* raw: the clipboard's bytes (handed over); png: the result */
    size_t nraw, npng;
    char *file;                   /* a file of this computer's to upload (a remote environment's composer): its path, owned */
    bool too_large;               /* (the file: over YC_ATTACH_MAX) */
    char *md;                     /* a picture pasted into this Markdown file (thread its root): to the core as CMD_PICTURE, no thumbnail */
    char *save;                   /* a remote file's bytes (png, npng) to write here and open: its name; then its path here */
    uint8_t px[THUMB_SIDE * THUMB_SIDE * 4];
    bool has_px, done;
} paste_job;

static struct {
    uv_mutex_t lock;   /* PT.lock: guards jobs, n, quit (the worker and the UI thread) */
    uv_cond_t wake;
    uv_thread_t th;
    bool up, quit;
    paste_job *jobs[PASTE_JOBS];
    int n;
    long made;         /* pastes made PNG off the UI thread (the self tests read it) */
} PT;

static void paste_work(paste_job *j) {   /* (the worker's: no CUI context) */
    if (j->save) {   /* a remote file to open here: <data>/open/<n>/<name> (the folder emptied at the first of a run) */
        static bool swept;
        char *d = yb_data_dir(), *dir = yb_printf("%s/open", d), *sub = yb_printf("%s/%d", dir, j->seq), *path = yb_printf("%s/%s", sub, j->save);
        if (!swept) { yb_fs_rmtree(dir, 3, NULL); swept = true; }
        bool ok = yb_fs_mkdirs(sub, 0700, NULL) && yb_fs_write_atomic(path, j->png, j->npng, 0600, NULL);
        free(j->png); j->png = NULL;
        free(j->save);
        j->save = ok ? path : NULL;
        if (!ok) free(path);
        free(sub); free(dir); free(d);
        return;
    }
    if (j->file) {   /* this computer's file, its bytes for the remote core (R1: the client's own file, not the project's) */
        int err = 0;
        size_t n = 0;
        j->png = (unsigned char *)yb_fs_read_err(j->file, YC_ATTACH_MAX, &n, &err);
        j->npng = n;
        j->too_large = !j->png && err == UV_EFBIG;
        if (!j->png || n < 8 || memcmp(j->png, "\x89PNG\r\n\x1a\n", 8)) return;   /* a picture: its thumbnail as a pasted one's */
        j->raw = NULL;
    } else {
        j->png = j->format == CUI_CLIP_PNG ? j->raw : cui_clipboard_image_png(j->format, j->raw, j->nraw, YC_ATTACH_MAX, &j->npng);
        if (j->format == CUI_CLIP_PNG) { j->npng = j->nraw; j->raw = NULL; }
        free(j->raw);
        j->raw = NULL;
        if (!j->png || j->md) return;
    }
    yb_png_alloc a = { alloc_px, release_px, NULL };
    uint32_t w = 0, h = 0;
    uint8_t *px = NULL;
    size_t len = 0;
    if (yb_decode_png(j->png, j->npng, &a, &w, &h, &px, &len)) { scale(px, w, h, j->px, THUMB_SIDE); j->has_px = true; }
    free(px);
}

static void paste_main(void *u) {
    (void)u;
    for (;;) {
        uv_mutex_lock(&PT.lock);
        paste_job *j = NULL;
        while (!PT.quit) {
            for (int i = 0; i < PT.n && !j; i++) if (!PT.jobs[i]->done && (PT.jobs[i]->raw || PT.jobs[i]->file || PT.jobs[i]->save)) j = PT.jobs[i];
            if (j) break;
            uv_cond_wait(&PT.wake, &PT.lock);
        }
        if (PT.quit) { uv_mutex_unlock(&PT.lock); return; }
        uv_mutex_unlock(&PT.lock);
        paste_work(j);   /* (the job stays in the list: only this thread touches it until done; the thread runs as long as the window) */
        uv_mutex_lock(&PT.lock);
        j->done = true;
        PT.made++;
        uv_mutex_unlock(&PT.lock);
        yb_wake_ui();
    }
}

/* the clipboard's bytes (handed over) to be made PNG and a thumbnail; false: too many on their way (raw freed) */
static bool submit(paste_job *j) {   /* (j handed over: freed with what it owns when there is no room) */
    if (!PT.up) {
        uv_mutex_init(&PT.lock);
        uv_cond_init(&PT.wake);
        PT.up = uv_thread_create(&PT.th, paste_main, NULL) == 0;
        if (!PT.up) { uv_mutex_destroy(&PT.lock); uv_cond_destroy(&PT.wake); }
    }
    bool room = false;
    if (PT.up) {
        uv_mutex_lock(&PT.lock);
        room = PT.n < PASTE_JOBS;
        if (room) PT.jobs[PT.n++] = j;
        uv_cond_signal(&PT.wake);
        uv_mutex_unlock(&PT.lock);
    }
    if (!room) { free(j->raw); free(j->file); free(j->md); free(j->save); free(j->png); free(j); }
    return room;
}

bool ui_paste_submit(int seq, int64_t thread, int64_t project, unsigned char *raw, size_t n, int format) {
    paste_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->seq = seq; j->format = format; j->thread = thread; j->project = project; j->raw = raw; j->nraw = n;
    return submit(j);
}

bool ui_picture_submit(int seq, int64_t root, const char *md, unsigned char *raw, size_t n, int format) {
    paste_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->seq = seq; j->format = format; j->thread = root; j->raw = raw; j->nraw = n; j->md = yb_strdup(md);
    return submit(j);
}

/* a file of this computer's (dropped on, or pasted into, a remote environment's composer): read on the paste's thread
 * (at most YC_ATTACH_MAX), its bytes to the core, which keeps it in its attachments folder by its name; false: too many */
bool ui_upload_submit(int seq, int64_t thread, int64_t project, const char *path) {
    paste_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->seq = seq; j->thread = thread; j->project = project; j->file = yb_strdup(path);
    return submit(j);
}

/* a remote file's bytes (EV_FETCHED, handed over) written here off the UI thread, then opened with the system's app */
static long opened;
static char opened_path[1024];   /* the last one (the self test reads it) */
bool ui_open_fetched(int seq, const char *name, char *data, size_t n) {
    paste_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->seq = seq; j->png = (unsigned char *)data; j->npng = n;
    const char *base = name && *name ? name : "file";   /* (the core's name: only its last part, no leading dot) */
    for (const char *p = base; *p; p++) if (*p == '/' || *p == '\\') base = p + 1;
    while (*base == '.') base++;
    j->save = yb_strdup(*base ? base : "file");
    j->format = -1;   /* (an open's: told apart from a paste when its write failed) */
    return submit(j);
}
long ui_open_fetched_count(const char **last) { if (last) *last = opened_path; return opened; }

/* each frame, on the UI thread: the pastes made PNG: their thumbnails, their bytes to the core */
void ui_paste_drain(cui_ctx *ui) {
    destroy_dying(ui);   /* last drain's: not drawn since */
    if (!PT.up) return;
    paste_job *ready[PASTE_JOBS];
    int nr = 0;
    uv_mutex_lock(&PT.lock);
    for (int i = 0; i < PT.n;) {
        if (PT.jobs[i]->done) { ready[nr++] = PT.jobs[i]; PT.jobs[i] = PT.jobs[--PT.n]; }
        else i++;
    }
    uv_mutex_unlock(&PT.lock);
    for (int i = 0; i < nr; i++) {
        paste_job *j = ready[i];
        if (j->has_px) {
            thumb *t = slot(ui);
            t->seq = j->seq;
            t->tex = cui_image_create(ui, THUMB_SIDE, THUMB_SIDE, j->px);
            t->used = ++clock_;
        }
        if (j->save || (!j->png && !j->file && !j->raw && j->format == -1)) {   /* a remote file written here: opened */
            if (j->save) { char *url = yb_file_url(j->save); if (!ui_kept_back("a picture in its app")) cui_app_open_url(url); free(url); opened++; yb_snprintf(opened_path, sizeof opened_path, "%s", j->save); }
            else { yb_replace(&M.toast_text, TR(files_open_failed)); M.toast_tone = 2; }
            free(j->save);
            free(j);
            continue;
        }
        if (j->md) {
            if (j->png) {
                yc_msg *m = yc_msg_new(CMD_PICTURE);
                m->thread = j->thread; m->seq = j->seq;
                m->s1 = j->md;
                m->blob = (char *)j->png; m->nblob = j->npng;   /* handed over */
                yc_core_send(m);
            } else { ui_md_pictured(j->seq, NULL); free(j->md); }
            free(j);
            continue;
        }
        if (j->png && j->file) {   /* an upload: its name with it (the core's file is named so) */
            const char *base = j->file + strlen(j->file);
            while (base > j->file && base[-1] != '/' && base[-1] != '\\') base--;
            yc_msg *m = yc_msg_new(CMD_ATTACH_IMAGE);
            m->project = j->project; m->thread = j->thread; m->seq = j->seq; m->i1 = 2;
            m->s1 = yb_strdup(base);
            m->blob = (char *)j->png; m->nblob = j->npng;   /* handed over */
            yc_core_send(m);
        } else if (j->png) ui_cmd_blob(CMD_ATTACH_IMAGE, j->project, j->thread, j->seq, (char *)j->png, j->npng);   /* handed over */
        else if (j->file) ui_upload_failed(j->seq, j->too_large);
        else ui_paste_failed(j->seq);
        free(j->file);
        free(j);
    }
}

long ui_paste_made(void) { if (!PT.up) return 0; uv_mutex_lock(&PT.lock); long n = PT.made; uv_mutex_unlock(&PT.lock); return n; }
