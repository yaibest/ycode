/* The editor's document analysis (U12, docs/design/editor/analysis-thread.md): a thread of the editor's own that works
 * out a document's folding blocks and its symbols (the outline) from a snapshot of its text, off the UI thread (a
 * 1.5 MB source file took 2.5 ms of each keystroke). It never touches CUI.
 *
 * A job is a snapshot (a blob: the UI thread does not touch it after submitting) with the document's id and history
 * version; a newer job of the same document replaces one still queued. A result comes back with the same id and
 * version, and the UI drops it when the document moved on or went. The queue and the finished list are the only shared
 * state, under one lock (an_lock); nothing is called and nothing large is allocated while it is held. */
#include "base/util.h"
#include "ui/editor/editor_internal.h"
#include "os/wake.h"
#include <uv.h>

#define AN_QUEUE 8    /* jobs waiting (a document each); past it the oldest goes (its document asks again) */
#define AN_DONE 16    /* results not taken yet; past it the oldest is dropped (freed) */

typedef struct {
    uint64_t uid;
    unsigned long ver;
    char *text;
    size_t n;
    const yc_language *lang, *sym_lang;
    bool blocks, syms;
    char *path;   /* its file's name (JSON with comments), lint's */
    unsigned lint_flags;   /* YC_LINT_*: the settings as the UI thread read them */
    yc_search_pat *pat;    /* a find job (U12): the bar's query compiled (the job's); its matches, not blocks */
    unsigned long gen;     /* the document's find submission it answers */
    const struct yc_syn_set *syn;   /* Y5: the language set lang and sym_lang are in, held until the job is done or dropped */
} an_job;

static struct {
    uv_mutex_t lock;   /* an_lock: guards queue, done, quit (the worker and the UI thread) */
    uv_cond_t wake;
    uv_thread_t th;
    bool up, quit;
    an_job queue[AN_QUEUE];
    int nqueue;
    ed_an_result done[AN_DONE];
    int ndone;
    long runs;         /* jobs worked out (the self tests and the bench read it) */
} AN;

static void result_free(ed_an_result *r) { free(r->at); free(r->len); free(r->rows); free(r->blk); free(r->probs); yc_symbols_free(r->syms, r->nsyms); ed_words_free(&r->words); memset(r, 0, sizeof *r); }

static int prob_cmp(const void *a, const void *b) {
    const yc_problem *x = a, *y = b;
    return x->line != y->line ? (x->line < y->line ? -1 : 1) : (x->col < y->col ? -1 : x->col > y->col);
}

int ed_lint(const char *text, size_t n, const yc_language *lang, const char *path, unsigned flags, yc_problem **out) {
    yc_problem *p = malloc(sizeof *p * ED_PROBLEMS);
    if (!p) abort();   /* small: fatal when it fails */
    int k = yc_lint_ex(text, n, lang, path, p, ED_PROBLEMS, flags);
    if (!k) { free(p); *out = NULL; return 0; }
    yc_qsort(p, (size_t)k, sizeof *p, prob_cmp);
    *out = p;
    return k;
}

/* a find job's matches (find.c's find_hit, on the thread): up to MAX_MATCHES, each line once in rows */
typedef struct { ed_an_result *r; const char *base; int cap, rows_cap; } an_find;

static void *grow(void *p, int *cap, size_t each) {
    *cap = *cap ? *cap * 2 : 64;
    p = realloc(p, each * (size_t)*cap);
    if (!p) abort();   /* (at most MAX_MATCHES: small) */
    return p;
}

static bool an_hit(void *user, int line, const char *text, size_t n, size_t col, size_t len) {
    (void)n;
    an_find *c = user;
    ed_an_result *r = c->r;
    if (r->nfind == MAX_MATCHES) return false;
    if (line >= 0 && (!r->nrows || r->rows[r->nrows - 1] != (size_t)line)) {
        if (r->nrows == c->rows_cap) r->rows = grow(r->rows, &c->rows_cap, sizeof *r->rows);
        r->rows[r->nrows++] = (size_t)line;
    }
    if (r->nfind == c->cap) {
        int cap = c->cap;
        r->at = grow(r->at, &cap, sizeof *r->at);
        r->len = grow(r->len, &c->cap, sizeof *r->len);
    }
    r->at[r->nfind] = (size_t)(text - c->base) + col;
    r->len[r->nfind++] = len;
    return true;
}

static void an_main(void *arg) {
    (void)arg;
    for (;;) {
        uv_mutex_lock(&AN.lock);
        while (!AN.nqueue && !AN.quit) uv_cond_wait(&AN.wake, &AN.lock);
        if (AN.quit) { uv_mutex_unlock(&AN.lock); return; }
        an_job j = AN.queue[0];
        memmove(&AN.queue[0], &AN.queue[1], sizeof AN.queue[0] * (size_t)(AN.nqueue - 1));
        AN.nqueue--;
        uv_mutex_unlock(&AN.lock);
        ed_an_result r;
        memset(&r, 0, sizeof r);
        r.uid = j.uid;
        r.ver = j.ver;
        if (j.pat) {
            r.has_find = true;
            r.find_gen = j.gen;
            an_find c = { &r, j.text, 0, 0 };
            yc_search_buffer(j.pat, j.text, j.n, an_hit, &c);
            yc_search_pat_free(j.pat);
        }
        if (j.blocks) {
            r.has_blocks = true;
            r.nblk = yc_fold_ranges(j.text, j.n, j.lang, 4, &r.blk);
            r.nprobs = ed_lint(j.text, j.n, j.lang, j.path, j.lint_flags, &r.probs);
            if (j.lint_flags & ED_WANT_WORDS) ed_words_build(j.text, j.n, &r.words);
        }
        if (j.syms) { r.has_syms = true; r.nsyms = yc_symbols(j.text, j.n, j.sym_lang, &r.syms); }
        ui_syn_drop(j.syn);   /* (its languages not used past here) */
        free(j.text);
        free(j.path);
        ed_an_result dropped;
        memset(&dropped, 0, sizeof dropped);
        uv_mutex_lock(&AN.lock);
        if (AN.ndone == AN_DONE) { dropped = AN.done[0]; memmove(&AN.done[0], &AN.done[1], sizeof AN.done[0] * (AN_DONE - 1)); AN.ndone--; }
        AN.done[AN.ndone++] = r;
        AN.runs++;
        uv_mutex_unlock(&AN.lock);
        result_free(&dropped);   /* (outside the lock) */
        yc_wake_ui();
    }
}

static void an_start(void) {
    if (AN.up) return;
    AN.up = true;
    yc_symbol *none = NULL;
    yc_symbols("", 0, NULL, &none);   /* its patterns compiled here, on the UI thread, not first by the worker */
    uv_mutex_init(&AN.lock);
    uv_cond_init(&AN.wake);
    if (uv_thread_create(&AN.th, an_main, NULL) != 0) AN.up = false;   /* none: worked out inline (ed_an_submit says) */
}

bool ed_an_submit(uint64_t uid, unsigned long ver, char *text, size_t n, const yc_language *lang, const yc_language *sym_lang,
                  bool blocks, bool syms, const char *path, unsigned lint_flags) {
    an_start();
    if (!AN.up) { free(text); return false; }   /* (path is the caller's) */
    char *gone = NULL, *gone_path = NULL, *mine = path ? yc_strdup(path) : NULL;   /* (copied before the lock) */
    yc_search_pat *gone_pat = NULL;
    const struct yc_syn_set *syn = ui_syn_hold(), *gone_syn = NULL;   /* Y5: lang's (the documents' languages are the current set's) */
    uv_mutex_lock(&AN.lock);
    int at = -1;
    for (int i = 0; i < AN.nqueue; i++) if (AN.queue[i].uid == uid && !AN.queue[i].pat) at = i;
    if (at >= 0) {   /* still waiting: the newer text, and what either asked for */
        gone = AN.queue[at].text;
        gone_path = AN.queue[at].path;
        gone_syn = AN.queue[at].syn;
        blocks |= AN.queue[at].blocks;
        syms |= AN.queue[at].syms;
    } else if (AN.nqueue == AN_QUEUE) {   /* the oldest goes: its document submits again when it looks */
        gone = AN.queue[0].text;
        gone_path = AN.queue[0].path;
        gone_pat = AN.queue[0].pat;
        gone_syn = AN.queue[0].syn;
        memmove(&AN.queue[0], &AN.queue[1], sizeof AN.queue[0] * (AN_QUEUE - 1));
        at = --AN.nqueue;
        AN.nqueue++;
    } else at = AN.nqueue++;
    AN.queue[at] = (an_job){ uid, ver, text, n, lang, sym_lang, blocks, syms, mine, lint_flags, NULL, 0, syn };
    uv_cond_signal(&AN.wake);
    uv_mutex_unlock(&AN.lock);
    free(gone);
    free(gone_path);
    yc_search_pat_free(gone_pat);
    ui_syn_drop(gone_syn);
    return true;
}

/* U12: a document's find (the bar's query over a snapshot of its text): one queued for the same document is replaced */
bool ed_an_find(uint64_t uid, unsigned long ver, char *text, size_t n, yc_search_pat *pat, unsigned long gen) {
    an_start();
    if (!AN.up) { free(text); yc_search_pat_free(pat); return false; }
    char *gone = NULL, *gone_path = NULL;
    yc_search_pat *gone_pat = NULL;
    const struct yc_syn_set *gone_syn = NULL;
    uv_mutex_lock(&AN.lock);
    int at = -1;
    for (int i = 0; i < AN.nqueue; i++) if (AN.queue[i].uid == uid && AN.queue[i].pat) at = i;
    if (at >= 0) { gone = AN.queue[at].text; gone_pat = AN.queue[at].pat; }
    else if (AN.nqueue == AN_QUEUE) {   /* the oldest goes (its document asks again) */
        gone = AN.queue[0].text;
        gone_path = AN.queue[0].path;
        gone_pat = AN.queue[0].pat;
        gone_syn = AN.queue[0].syn;
        memmove(&AN.queue[0], &AN.queue[1], sizeof AN.queue[0] * (AN_QUEUE - 1));
        at = AN_QUEUE - 1;
    } else at = AN.nqueue++;
    AN.queue[at] = (an_job){ uid, ver, text, n, NULL, NULL, false, false, NULL, 0, pat, gen, NULL };
    uv_cond_signal(&AN.wake);
    uv_mutex_unlock(&AN.lock);
    free(gone);
    free(gone_path);
    yc_search_pat_free(gone_pat);
    ui_syn_drop(gone_syn);
    return true;
}

bool ed_an_take(ed_an_result *out) {
    if (!AN.up) return false;
    uv_mutex_lock(&AN.lock);
    bool got = AN.ndone > 0;
    if (got) { *out = AN.done[0]; memmove(&AN.done[0], &AN.done[1], sizeof AN.done[0] * (size_t)(AN.ndone - 1)); AN.ndone--; }
    uv_mutex_unlock(&AN.lock);
    return got;
}

long ed_an_runs(void) {
    if (!AN.up) return 0;
    uv_mutex_lock(&AN.lock);
    long n = AN.runs;
    uv_mutex_unlock(&AN.lock);
    return n;
}

void ed_an_result_free(ed_an_result *r) { result_free(r); }
