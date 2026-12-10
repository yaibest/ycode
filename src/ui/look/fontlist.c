/* The font families installed here, for the editor's and the terminal's font settings (settingsview.c):
 * the system's and the user's font folders walked on a thread of the window's own, each face read
 * for its family, style and pitch (fontface.c), one face a family kept: the one nearest a regular
 * upright weight. The same walk on every platform, so the list is what CUI can draw: a family whose
 * faces are all color bitmaps or Apple's private outlines is not in it.
 *
 * Scanned when the list is first asked for and again when it is asked for a minute after the last
 * scan; the old list stays shown meanwhile. The thread hands its list over whole (one owner at a
 * time); a flag under the lock stops it at the next file when the window closes. */
#include "base/util.h"
#include "os/filemap.h"
#include "os/wake.h"
#include "ui/look/fontface.h"
#include "ui/ui_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <uv.h>

#define FONT_FILES_MAX 8000        /* font files read in one scan; past this the rest are left out */
#define FONT_FACES_MAX 30000       /* faces kept before they are grouped; past this the rest are left out */
#define FONT_DIR_DEPTH 6           /* folders below a font folder walked into */
#define FONT_RESCAN_AFTER 60.0     /* seconds: asked for again after this, it scans again */

typedef struct { char *name, *path; int face, score; bool mono; } face_entry;

typedef struct {
    ui_font_family *fam;
    int n;
} family_list;

static struct {
    uv_mutex_t mu;                 /* guards done, stop and running (shared with the scan thread) */
    bool mu_ready, running, stop;
    uv_thread_t th;
    family_list *done;             /* the scan's list, handed over; NULL none yet */
    family_list cur;               /* the UI thread's */
    bool have;                     /* a scan has ended at least once */
    double finished;
} L;

/* ---- the scan (its own thread) ---- */

typedef struct {
    face_entry *e;
    int n, cap, files;
} scan_state;

static bool stopped(void) {
    uv_mutex_lock(&L.mu);
    bool s = L.stop;
    uv_mutex_unlock(&L.mu);
    return s;
}

static bool font_ext(const char *name) {
    const char *dot = strrchr(name, '.');
    if (!dot) return false;
    char e[8];
    size_t i = 0;
    for (const char *p = dot + 1; *p && i < sizeof e - 1; p++) e[i++] = (char)(*p >= 'A' && *p <= 'Z' ? *p + 32 : *p);
    e[i] = 0;
    return !strcmp(e, "ttf") || !strcmp(e, "otf") || !strcmp(e, "ttc") || !strcmp(e, "otc");
}

static void read_file(scan_state *s, const char *path) {
    size_t size;
    const unsigned char *d = yc_file_map(path, &size);
    if (!d) return;
    s->files++;
    int n = yc_font_face_count(d, size);
    for (int i = 0; i < n && s->n < FONT_FACES_MAX; i++) {
        yc_face_info fi;
        if (!yc_font_face_info(d, size, i, &fi) || fi.family[0] == '.' || fi.family[0] == '#') continue;   /* "." : the system's hidden ones */
        if (s->n == s->cap) {
            s->cap = s->cap ? s->cap * 2 : 512;
            s->e = realloc(s->e, sizeof *s->e * (size_t)s->cap);
            if (!s->e) abort();
        }
        int w = fi.weight - 400;
        s->e[s->n++] = (face_entry){ yc_strdup(fi.family), yc_strdup(path), i, (w < 0 ? -w : w) + (fi.italic ? 1000 : 0), fi.mono != 0 };
    }
    yc_file_unmap(d, size);
}

static void walk(scan_state *s, const char *dir, int depth) {
    if (depth > FONT_DIR_DEPTH || s->files >= FONT_FILES_MAX || stopped()) return;
    uv_fs_t req;
    if (uv_fs_scandir(NULL, &req, dir, 0, NULL) < 0) { uv_fs_req_cleanup(&req); return; }
    uv_dirent_t ent;
    char path[2048];
    while (uv_fs_scandir_next(&req, &ent) != UV_EOF && s->files < FONT_FILES_MAX) {
        if (ent.name[0] == '.') continue;
        yc_snprintf(path, sizeof path, "%s/%s", dir, ent.name);
        uv_dirent_type_t t = ent.type;
        if (t == UV_DIRENT_UNKNOWN || t == UV_DIRENT_LINK) {   /* what it points at */
            uv_fs_t st;
            if (uv_fs_stat(NULL, &st, path, NULL) == 0) t = (st.statbuf.st_mode & S_IFMT) == S_IFDIR ? UV_DIRENT_DIR : UV_DIRENT_FILE;
            uv_fs_req_cleanup(&st);
        }
        if (t == UV_DIRENT_DIR) walk(s, path, depth + 1);
        else if (t == UV_DIRENT_FILE && font_ext(ent.name)) {
            if (stopped()) break;
            read_file(s, path);
        }
    }
    uv_fs_req_cleanup(&req);
}

static int lower_cmp(const char *a, const char *b) {
    for (;; a++, b++) {
        int x = *a >= 'A' && *a <= 'Z' ? *a + 32 : (unsigned char)*a, y = *b >= 'A' && *b <= 'Z' ? *b + 32 : (unsigned char)*b;
        if (x != y || !x) return x - y;
    }
}

static int by_name(const void *a, const void *b) {
    const face_entry *x = a, *y = b;
    int c = lower_cmp(x->name, y->name);
    return c ? c : x->score - y->score;   /* the most regular face of a family first */
}

static void scan_main(void *arg) {
    (void)arg;
    scan_state s = { 0 };
    char dir[1024];
    const char *home = yc_home_dir();
#if defined(__APPLE__)
    walk(&s, "/System/Library/Fonts", 0);
    walk(&s, "/Library/Fonts", 0);
    if (home) { yc_snprintf(dir, sizeof dir, "%s/Library/Fonts", home); walk(&s, dir, 0); }
#elif defined(_WIN32)
    const char *win = getenv("WINDIR"), *local = getenv("LOCALAPPDATA");
    (void)home;
    if (win) { yc_snprintf(dir, sizeof dir, "%s/Fonts", win); walk(&s, dir, 0); }
    if (local) { yc_snprintf(dir, sizeof dir, "%s/Microsoft/Windows/Fonts", local); walk(&s, dir, 0); }
#else
    walk(&s, "/usr/share/fonts", 0);
    walk(&s, "/usr/local/share/fonts", 0);
    const char *xdg = getenv("XDG_DATA_HOME");
    if (xdg && *xdg) { yc_snprintf(dir, sizeof dir, "%s/fonts", xdg); walk(&s, dir, 0); }
    else if (home) { yc_snprintf(dir, sizeof dir, "%s/.local/share/fonts", home); walk(&s, dir, 0); }
    if (home) { yc_snprintf(dir, sizeof dir, "%s/.fonts", home); walk(&s, dir, 0); }
#endif
    if (s.n) yc_qsort(s.e, (size_t)s.n, sizeof *s.e, by_name);
    family_list *out = calloc(1, sizeof *out);
    if (!out) abort();
    out->fam = malloc(sizeof *out->fam * (size_t)(s.n ? s.n : 1));
    if (!out->fam) abort();
    for (int i = 0; i < s.n; i++) {
        face_entry *e = &s.e[i];
        if (out->n && !lower_cmp(out->fam[out->n - 1].name, e->name)) { free(e->name); free(e->path); continue; }   /* a family's other faces */
        out->fam[out->n++] = (ui_font_family){ e->name, e->path, e->face, e->mono };
    }
    free(s.e);
    uv_mutex_lock(&L.mu);
    L.done = out;
    L.running = false;
    uv_mutex_unlock(&L.mu);
    yc_wake_ui();
}

/* ---- the UI thread ---- */

static void list_free(family_list *l) {
    for (int i = 0; i < l->n; i++) { free((char *)l->fam[i].name); free((char *)l->fam[i].path); }
    free(l->fam);
    l->fam = NULL;
    l->n = 0;
}

/* a finished scan's list taken in; true when one was */
static bool take_done(void) {
    if (!L.mu_ready) return false;
    uv_mutex_lock(&L.mu);
    family_list *d = L.done;
    L.done = NULL;
    uv_mutex_unlock(&L.mu);
    if (!d) return false;
    uv_thread_join(&L.th);
    list_free(&L.cur);
    L.cur = *d;
    free(d);
    L.have = true;
    L.finished = yc_now();
    return true;
}

static bool scanning(void) {
    if (!L.mu_ready) return false;
    uv_mutex_lock(&L.mu);
    bool r = L.running;
    uv_mutex_unlock(&L.mu);
    return r;
}

void ui_font_families_scan(void) {
    if (!L.mu_ready) { uv_mutex_init(&L.mu); L.mu_ready = true; }
    take_done();
    if (scanning() || (L.have && yc_now() - L.finished < FONT_RESCAN_AFTER)) return;
    uv_mutex_lock(&L.mu);
    L.running = true;
    L.stop = false;
    uv_mutex_unlock(&L.mu);
    if (uv_thread_create(&L.th, scan_main, NULL) != 0) {
        uv_mutex_lock(&L.mu);
        L.running = false;
        uv_mutex_unlock(&L.mu);
    }
}

const ui_font_family *ui_font_families(int *n, bool *busy) {
    take_done();
    if (busy) *busy = scanning();
    *n = L.cur.n;
    return L.have ? L.cur.fam : NULL;
}

const ui_font_family *ui_font_family_find(const char *name) {
    take_done();
    if (!name || !*name) return NULL;
    for (int i = 0; i < L.cur.n; i++) if (!lower_cmp(L.cur.fam[i].name, name)) return &L.cur.fam[i];
    return NULL;
}

void ui_font_families_release(void) {
    if (!L.mu_ready) return;
    uv_mutex_lock(&L.mu);
    L.stop = true;
    bool running = L.running;
    uv_mutex_unlock(&L.mu);
    if (running) {   /* it stops at its next file */
        while (scanning()) uv_sleep(5);
    }
    take_done();
    list_free(&L.cur);
    L.have = false;
}
