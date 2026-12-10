/* Folder watches (watch.h). A few roots, a few folders each: lists, scanned. */
#include "core/fs/watch.h"
#include "core/core_internal.h"
#include "core/res.h"
#include <stdlib.h>
#include <string.h>

#if defined(__APPLE__) || defined(_WIN32)
#define RECURSIVE 1
#else
#define RECURSIVE 0
#endif

bool yc_watch_recursive(void) { return RECURSIVE; }

/* A folder asked for. Kept while it has refs even when its watch could not start (the folder not there yet: a new
 * worktree's while git makes it), so yc_watch_retry can start it later and the refs still balance */
typedef struct handle {
    uv_fs_event_t *ev;         /* NULL: not watching (could not start); its data the handle */
    struct root *owner;
    char *dir;                 /* the folder it watches, relative ("" the root) */
    int refs;
    struct handle *next;
} handle;

typedef struct root {
    int64_t id;
    handle *handles;           /* recursive: one, for ""; else one per folder asked for */
    int refs;                  /* recursive: every ref of every folder */
    char *pending[WATCH_PATHS_MAX];
    int npending;
    bool everything;           /* more than WATCH_PATHS_MAX, or a change without its path */
    uv_timer_t timer;
    struct root *next;
} root;

static root *roots;

static root *root_of(int64_t id, bool make) {
    for (root *r = roots; r; r = r->next) if (r->id == id) return r;
    if (!make) return NULL;
    root *r = calloc(1, sizeof *r);
    if (!r) abort();
    r->id = id;
    uv_timer_init(&CORE.loop, &r->timer);
    r->timer.data = r;
    r->next = roots;
    roots = r;
    return r;
}

/* the paths of the moment, to the resources on them */
static void flush(uv_timer_t *t) {
    root *r = t->data;
    char *paths[WATCH_PATHS_MAX];
    int n = r->npending;
    bool all = r->everything;
    memcpy(paths, r->pending, sizeof(char *) * (size_t)n);
    r->npending = 0;
    r->everything = false;
    yc_res_paths_changed(r->id, (const char *const *)paths, n, all);
    for (int i = 0; i < n; i++) free(paths[i]);
}

/* what in .git counts: the branch, the staging area, the refs */
static bool git_path_counts(const char *rel) {
    const char *g = rel + 5;   /* after ".git/" */
    return !strcmp(g, "HEAD") || !strcmp(g, "index") || !strcmp(g, "packed-refs") || !strncmp(g, "refs/", 5);
}

static void note(root *r, const char *rel) {
    size_t n = rel ? strlen(rel) : 0;
    if (rel && (!strcmp(rel, ".git") || !strncmp(rel, ".git/", 5)) && (n <= 5 || !git_path_counts(rel))) return;
    if (rel && n > 11 && !strcmp(rel + n - 11, ".ycode-save")) return;   /* our own save, renamed over the file right after */
    if (rel && !strncmp(rel, YC_WORKTREES_SUBDIR, 10) && (!rel[10] || rel[10] == '/')) return;   /* the threads' worktrees: their own roots */
    if (!r->npending && !r->everything) uv_timer_start(&r->timer, flush, WATCH_DELAY_MS, 0);
    if (r->everything) return;
    if (!rel) { r->everything = true; return; }
    for (int i = 0; i < r->npending; i++) if (!strcmp(r->pending[i], rel)) return;
    if (r->npending == WATCH_PATHS_MAX) { r->everything = true; return; }
    r->pending[r->npending++] = yc_strdup(rel);
}

static void on_event(uv_fs_event_t *ev, const char *filename, int events, int status) {
    (void)events;
    handle *h = ev->data;
    if (status < 0) { note(h->owner, NULL); return; }
    if (!filename) { note(h->owner, NULL); return; }
    char *rel = *h->dir ? yc_printf("%s/%s", h->dir, filename) : yc_strdup(filename);
    for (char *p = rel; *p; p++) if (*p == '\\') *p = '/';   /* Windows */
    note(h->owner, rel);
    free(rel);
}

static void ev_closed(uv_handle_t *uh) { free(uh); }   /* (no callback comes after uv_close: the handle may be gone already) */

/* its watch started if it can be; false: the folder not there (yet), a file system without events */
static bool start_handle(handle *h) {
    if (h->ev) return true;
    const char *base = yc_root_path(h->owner->id);
    if (!base) return false;
    uv_fs_event_t *ev = malloc(sizeof *ev);
    if (!ev) abort();
    char *path = *h->dir ? yc_printf("%s/%s", base, h->dir) : yc_strdup(base);
    uv_fs_event_init(&CORE.loop, ev);
    ev->data = h;
    int rc = uv_fs_event_start(ev, on_event, path, RECURSIVE ? UV_FS_EVENT_RECURSIVE : 0);
    free(path);
    if (rc != 0) { uv_close((uv_handle_t *)ev, ev_closed); return false; }
    h->ev = ev;
    return true;
}

static void stop_handle(handle *h) {
    if (!h->ev) return;
    uv_fs_event_stop(h->ev);
    uv_close((uv_handle_t *)h->ev, ev_closed);
    h->ev = NULL;
}

static void free_handle(handle *h) {
    stop_handle(h);
    free(h->dir);
    free(h);
}

/* a folder asked for: watched if it can be (the resources still work unwatched; yc_watch_retry tries again) */
static handle *open_handle(root *r, const char *dir) {
    handle *h = calloc(1, sizeof *h);
    if (!h) abort();
    h->owner = r;
    h->dir = yc_strdup(dir);
    start_handle(h);
    h->next = r->handles;
    r->handles = h;
    return h;
}

void yc_watch_ref(int64_t id, const char *dir) {
    if (!dir) dir = "";
    root *r = root_of(id, true);
    r->refs++;
    const char *want = RECURSIVE ? "" : dir;
    for (handle *h = r->handles; h; h = h->next) if (!strcmp(h->dir, want)) { h->refs++; return; }
    open_handle(r, want)->refs = 1;
}

void yc_watch_unref(int64_t id, const char *dir) {
    if (!dir) dir = "";
    root *r = root_of(id, false);
    if (!r) return;
    if (r->refs > 0) r->refs--;
    const char *want = RECURSIVE ? "" : dir;
    for (handle **pp = &r->handles; *pp; pp = &(*pp)->next)
        if (!strcmp((*pp)->dir, want)) {
            handle *h = *pp;
            if (--h->refs > 0) return;
            *pp = h->next;
            free_handle(h);
            return;
        }
}

int yc_watch_retry(int64_t id) {
    root *r = root_of(id, false);
    int n = 0;
    for (handle *h = r ? r->handles : NULL; h; h = h->next) if (!h->ev && start_handle(h)) n++;
    return n;
}

static void root_closed(uv_handle_t *t) { free(t->data); }   /* the root, once its timer is closed */

void yc_watch_shutdown(void) {
    for (root *r = roots, *n; r; r = n) {
        n = r->next;
        for (handle *h = r->handles, *hn; h; h = hn) {
            hn = h->next;
            free_handle(h);
        }
        for (int i = 0; i < r->npending; i++) free(r->pending[i]);
        uv_timer_stop(&r->timer);
        uv_close((uv_handle_t *)&r->timer, root_closed);
    }
    roots = NULL;
}
