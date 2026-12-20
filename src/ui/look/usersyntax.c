/* Y4, Y5: the person's language files (docs/design/editor/custom-syntax.md). RK_SYNTAXES (the core reads
 * <data>/syntaxes, watched) is subscribed always, at the background's priority; each new version is built into a
 * language set (syntax/langfile.c) on a thread of the UI's own, one at a time (a newer version waits for it), and the
 * set is swapped in on the UI thread between frames (syncolor.c keeps it): every open and parked document finds its
 * language again in it and is colored again from its first line, the outline's language too, and only then the old
 * set goes (or waits for the threads still holding it). B is the UI thread's, or the build thread's while it runs. */
#include "ui/ui_internal.h"
#include "client/res.h"
#include "os/wake.h"
#include "syntax/syntax.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>

static struct {
    bool lock_made;
    uint64_t ver;                 /* the resource version built (or being built) */
    /* the build: the files' copies in, the set and its report out (the build thread's while running) */
    uv_mutex_t done_lock;         /* guards B.done (the build thread sets it) */
    uv_thread_t th;
    bool running, done, pending;  /* pending: a newer version came while one was being built */
    char *blob;
    size_t n;
    uint64_t blob_ver;
    yb_syn_set *built;
    yb_syn_report *built_rep;
    /* the current set's, for the settings page */
    yb_syn_report rep;
    int more;
    long swaps, waited;           /* sets swapped in; swaps put off (RETIRED_MAX still held) */
} B;

/* ---- building, on a thread ---- */

/* the files out of RK_SYNTAXES' blob ("name \t length \n bytes"...); the names and texts point into it (NUL
 * terminated in place: the blob is the build's copy) */
static int split_files(char *blob, size_t n, char **names, char **texts, size_t *lens, int *more) {
    int k = 0;
    char *p = blob, *end = blob + n;
    *more = 0;
    while (p < end) {
        char *nl = memchr(p, '\n', (size_t)(end - p));
        if (!nl) break;
        *nl = 0;
        char *tab = strchr(p, '\t');
        if (!tab) break;
        *tab = 0;
        long long len = atoll(tab + 1);
        if (!strcmp(p, "more")) { *more = (int)len; p = nl + 1; continue; }
        char *bytes = nl + 1;
        if (len > (long long)(end - bytes)) break;
        if (k < YB_SYN_FILES) {
            names[k] = p;
            texts[k] = len >= 0 ? bytes : NULL;
            lens[k] = len >= 0 ? (size_t)len : 0;
            k++;
        } else (*more)++;
        p = bytes + (len > 0 ? len : 0);
    }
    return k;
}

static int build_more;   /* the build thread's, read after it is joined */

static void build_main(void *arg) {
    (void)arg;
    char *names[YB_SYN_FILES], *texts[YB_SYN_FILES];
    size_t lens[YB_SYN_FILES];
    int more = 0;
    int k = split_files(B.blob, B.n, names, texts, lens, &more);
    B.built_rep = malloc(sizeof *B.built_rep);
    if (!B.built_rep) abort();   /* small: fatal when it fails */
    B.built = yb_syn_set_build((const char *const *)names, (const char *const *)texts, lens, k, B.blob_ver, B.built_rep);
    build_more = more;
    uv_mutex_lock(&B.done_lock);
    B.done = true;
    uv_mutex_unlock(&B.done_lock);
    yb_wake_ui();
}

static void build_start(const ui_res *r) {
    free(B.blob);
    B.blob = malloc(r->n + 1);
    if (!B.blob) abort();   /* at most YB_SYN_FILES * 64 KB */
    memcpy(B.blob, r->blob, r->n);
    B.blob[r->n] = 0;
    B.n = r->n;
    B.blob_ver = r->ver;
    B.done = false;
    B.running = uv_thread_create(&B.th, build_main, NULL) == 0;
    if (!B.running) { free(B.blob); B.blob = NULL; }   /* none: the built-in languages stay */
}

/* on the UI thread: s becomes the set; false when too many old ones are still held (s kept for the next frame) */
static bool swap_in(yb_syn_set *s) {
    yb_syn_set *old;
    if (!ui_syn_put(s, &old)) { B.waited++; return false; }
    /* everything that keeps a language finds it again in the new set, while the old one is still there (held) */
    kit_editor_syntax_changed();
    ui_nav_syntax_changed();
    ui_syn_drop(old);
    B.swaps++;
    return true;
}

void ui_syntaxes_frame(void) {
    if (!B.lock_made) { uv_mutex_init(&B.done_lock); B.lock_made = true; }
    const ui_res *r = ui_res_use((yc_rkey){ RK_SYNTAXES, 0, 0, NULL }, YC_PRIO_BACKGROUND);
    if (r->blob && r->ver != B.ver) { B.ver = r->ver; B.pending = true; }
    if (B.running) {
        uv_mutex_lock(&B.done_lock);
        bool done = B.done;
        uv_mutex_unlock(&B.done_lock);
        if (!done) return;
        uv_thread_join(&B.th);
        B.running = false;
        free(B.blob);
        B.blob = NULL;
    }
    if (B.built) {
        if (!swap_in(B.built)) return;   /* tried again next frame */
        B.rep = *B.built_rep;
        B.more = build_more;
        free(B.built_rep);
        B.built = NULL;
        B.built_rep = NULL;
    }
    if (B.pending && r->blob && r->ver == B.ver) { B.pending = false; build_start(r); }
}

/* the settings page's: the files and what became of each; how many were left out */
int ui_syntax_files(const yb_syn_file_result **out) { *out = B.rep.files; return B.rep.n; }
int ui_syntax_more(void) { return B.more; }
long ui_syntax_swaps(void) { return B.swaps; }
