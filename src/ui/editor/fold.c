/* The editor's folding (editor_internal.h): the file's blocks, folds and their motion, the rows they leave and the
 * find bar's filter of rows. Split from editor.c (S1). */
#include "ui/editor/editor_internal.h"

/* ---- folding ----
 * Translated in part from Winc (https://github.com/DEEIX-AI/Winc), crates/winc-app/src/app/editor/folding.rs
 * and view/editor/area/gutter.rs, line.rs (the arrow, the folded chip), Apache-2.0.
 * Rows are the lines on screen: a folded block shows its first line only. */

int find_block(int start) {
    int lo = 0, hi = D.nblk - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (D.blk[mid].start == start) return mid;
        if (D.blk[mid].start < start) lo = mid + 1; else hi = mid - 1;
    }
    return -1;
}

/* the blocks of D's text at version v (NULL: none, a large file): folds follow them, a fold whose first line no longer
 * starts one opens */
static void set_blocks(yc_fold *blk, int nblk, unsigned long v) {
    free(D.blk);
    D.blk = blk;
    D.nblk = nblk;
    D.blk_text = D.text;
    D.blk_version = v;
    int w = 0;
    for (int i = 0; i < D.nfold; i++) {
        int b = find_block(D.fold[i].start);
        if (b >= 0) { D.fold[w] = D.fold[i]; D.fold[w++].end = D.blk[b].end; }
    }
    D.nfold = w;
}

static void set_probs(yc_problem *p, int n) {   /* with the blocks: the same version */
    free(D.probs);
    D.probs = p;
    D.nprobs = n;
}

static void set_words(ed_words *w) {   /* taken */
    ed_words_free(&D.words);
    D.words = *w;
    memset(w, 0, sizeof *w);
}

static void set_syms(yc_symbol *syms, int n, unsigned long v) {
    yc_symbols_free(D.syms, D.nsyms);
    D.syms = syms;
    D.nsyms = n;
    D.syms_ver = v;
    D.syms_text = D.text;
    D.syms_done = true;
}

static ed_doc *doc_of(uint64_t uid) {
    for (int i = 0; i < YC_EDITORS; i++) if (eds[i].text && eds[i].uid == uid) return &eds[i];
    for (int i = 0; i < nparked; i++) if (parked[i].text && parked[i].uid == uid) return &parked[i];
    return NULL;
}

/* U12: the analysis thread's results to their documents; one for a version a document moved on from, or for one that
 * went, is dropped (the document asks again) */
void ed_an_collect(void) {
    ed_an_result r;
    while (ed_an_take(&r)) {
        ed_doc *d = doc_of(r.uid);
        unsigned long v = d && d->hist ? yc_history_version(d->hist) : 0;
        if (r.has_find) {   /* U12: the find bar's matches; for its latest submission only (its text may have moved on since:
                             * kept, as the old ones were, and searched again once typing stops) */
            ed_fd_state *f = d ? &d->fd : NULL;
            if (f && f->pend_gen == r.find_gen && f->pend_text == d->text) {
                free(f->at); free(f->len); free(f->rows);
                f->at = r.at; f->len = r.len; f->rows = r.rows;
                f->n = r.nfind; f->nrows = f->rows_cap = r.nrows;
                r.at = r.len = r.rows = NULL;
                f->bad = false;
                yc_snprintf(f->last, sizeof f->last, "%s", f->pend_q);
                f->last_flags = f->pend_flags;
                f->last_version = r.ver;
                f->last_text = d->text;
                f->pend_gen = 0;
                size_t from = d->caret < d->anchor ? d->caret : d->anchor;   /* the current one: the first at or after the caret */
                f->cur = f->n ? 0 : -1;
                for (int k = 0; k < f->n; k++) if (f->at[k] >= from) { f->cur = k; break; }
            }
            ed_an_result_free(&r);
            continue;
        }
        if (!d || r.ver != v) { if (d && d->an_pending == r.ver) d->an_pending = 0; ed_an_result_free(&r); continue; }
        ed_doc *was = ed;
        ed = d;
        D.an_pending = 0;
        if (r.has_blocks) { set_blocks(r.blk, r.nblk, r.ver); r.blk = NULL; r.nblk = 0; set_probs(r.probs, r.nprobs); r.probs = NULL; r.nprobs = 0; set_words(&r.words); }
        if (r.has_syms) { set_syms(r.syms, r.nsyms, r.ver); r.syms = NULL; r.nsyms = 0; }
        ed = was;
        ed_an_result_free(&r);
    }
}

double ui_editor_blocks_max;   /* the longest the UI thread spent on it in a frame (the bench reads it, U12) */
static uint64_t uid_next;

uint64_t ed_doc_uid(void) { if (!D.uid) D.uid = ++uid_next; return D.uid; }

/* D's blocks (and, asked, its symbols) for its text now: at once for a small text; else a job for the analysis thread
 * once the text has not changed for AN_SETTLE (at once when it has none yet), the last ones shown meanwhile. Blocks only
 * up to 2 MB, symbols up to 4 MB */
void ed_an_want(bool syms) {
    if (!D.text) return;
    double t0 = yc_now();
    if (!D.uid) D.uid = ++uid_next;
    unsigned long v = D.hist ? yc_history_version(D.hist) : 0;
    if (v != D.seen_ver) { D.seen_ver = v; D.edit_at = t0; }
    unsigned lint = (ui_pref(PREF_PROBLEM_HINTS) ? YC_LINT_HINTS : 0) | (ui_pref(PREF_WORD_COMPLETE) || ui_pref(PREF_SUGGEST) ? ED_WANT_WORDS : 0);
    bool blocks_due = !(D.blk_text == (const void *)D.text && D.blk_version == v && D.blk_lint == lint);
    if (blocks_due) D.blk_lint = lint;
    bool syms_due = syms && !(D.syms_done && D.syms_text == (const void *)D.text && D.syms_ver == v);
    if (!blocks_due && !syms_due) return;
    size_t n = yc_text_len(D.text);
    bool want_blocks = blocks_due && n <= (2u << 20), want_syms = syms_due && n <= (4u << 20);
    if (blocks_due && !want_blocks) { set_blocks(NULL, 0, v); set_probs(NULL, 0); }   /* too large: none */
    if (syms_due && !want_syms) set_syms(NULL, 0, v);
    if (!want_blocks && !want_syms) return;
    const yc_language *sl = D.path ? yc_syn_detect(D.path) : NULL;
    bool first = (want_blocks && D.blk_text != (const void *)D.text) || (want_syms && D.syms_text != (const void *)D.text);
    if (n > AN_INLINE) {
        if (D.an_pending == v) return;   /* its job is out */
        if (!first && t0 - D.edit_at < AN_SETTLE) { cui_request_wakeup(D.ui, (float)(AN_SETTLE - (t0 - D.edit_at)) + 0.01f); return; }
        char *all = yc_text_dup(D.text, 0, n);
        bool sent = ed_an_submit(D.uid, v, all, n, D.lang, sl, want_blocks, want_syms, D.path, lint);
        if (sent) {
            D.an_pending = v;
            double took = yc_now() - t0;
            if (took > ui_editor_blocks_max) ui_editor_blocks_max = took;
            return;
        }
    }
    char *all = yc_text_dup(D.text, 0, n);   /* small, or no thread: here */
    if (want_blocks) {
        yc_fold *blk = NULL;
        int nb = yc_fold_ranges(all, n, D.lang, 4, &blk);
        set_blocks(blk, nb, v);
        yc_problem *pr = NULL;
        int np = ed_lint(all, n, D.lang, D.path, lint, &pr);
        set_probs(pr, np);
        ed_words w = { 0 };
        if (lint & ED_WANT_WORDS) ed_words_build(all, n, &w);
        set_words(&w);
    }
    if (want_syms) { yc_symbol *s = NULL; int ns = yc_symbols(all, n, sl, &s); set_syms(s, ns, v); }
    free(all);
    double took = yc_now() - t0;
    if (took > ui_editor_blocks_max) ui_editor_blocks_max = took;
}

void refresh_blocks(void) {
    ed_an_collect();
    ed_an_want(false);
}

/* the row of a line; a hidden line gives its fold's row */
/* the find bar's filter: only the lines with a match are rows (folds aside meanwhile) */
bool filtering(void) { return FD.open && FD.only && FD.nrows > 0 && !FD.bad && FD.query[0] && FD.last_text == D.text; }

static long filter_row(size_t line) {   /* the first row at or after the line */
    int lo = 0, hi = FD.nrows;
    while (lo < hi) { int mid = (lo + hi) / 2; if (FD.rows[mid] < line) lo = mid + 1; else hi = mid; }
    return lo < FD.nrows ? lo : FD.nrows - 1;
}

long row_of(size_t line) {
    if (filtering()) return filter_row(line);
    long r = (long)line;
    int cover = -1;
    for (int i = 0; i < D.nfold; i++) {
        const struct ed_fold *f = &D.fold[i];
        if (f->start <= cover) continue;   /* inside a folded block */
        if ((size_t)f->start >= line) break;
        if ((size_t)f->end < line) r -= f->end - f->start;
        else { r -= (long)line - f->start; break; }
        cover = f->end;
    }
    return r;
}

size_t line_of_row(long row) {
    if (filtering()) return FD.rows[row < 0 ? 0 : row >= FD.nrows ? FD.nrows - 1 : row];
    long line = row < 0 ? 0 : row;
    int cover = -1;
    for (int i = 0; i < D.nfold; i++) {
        const struct ed_fold *f = &D.fold[i];
        if (f->start <= cover) continue;
        if (f->start >= line) break;
        line += f->end - f->start;
        cover = f->end;
    }
    return (size_t)line;
}

size_t rows_total(void) { return filtering() ? (size_t)FD.nrows : (size_t)row_of(yc_text_lines(D.text) - 1) + 1; }

/* the fold that hides a line, -1 none */
int hiding(size_t line) {
    if (filtering()) return -1;
    for (int i = 0; i < D.nfold && (size_t)D.fold[i].start < line; i++)
        if ((size_t)D.fold[i].end >= line) return i;
    return -1;
}

int fold_at(int start) {
    for (int i = 0; i < D.nfold; i++) if (D.fold[i].start == start) return i;
    return -1;
}

static void unfold_index(int i) {
    memmove(&D.fold[i], &D.fold[i + 1], sizeof D.fold[0] * (size_t)(D.nfold - i - 1));
    D.nfold--;
}

/* every fold that hides the line opens */
void unfold_around(size_t line) {
    for (int i = D.nfold - 1; i >= 0; i--)
        if ((size_t)D.fold[i].start < line && (size_t)D.fold[i].end >= line) unfold_index(i);
}

/* the block starting on line folds; carets inside it go to its first line's end */
static bool fold_block(int start) {
    int b = find_block(start);
    if (b < 0 || fold_at(start) >= 0 || D.nfold >= MAX_FOLDS) return false;
    int at = 0;
    while (at < D.nfold && D.fold[at].start < start) at++;
    memmove(&D.fold[at + 1], &D.fold[at], sizeof D.fold[0] * (size_t)(D.nfold - at));
    D.fold[at] = (struct ed_fold){ start, D.blk[b].end };
    D.nfold++;
    size_t cl = yc_text_line_of(D.text, D.caret);
    if (cl > (size_t)start && cl <= (size_t)D.blk[b].end) {
        D.anchor = D.caret = line_end_at((size_t)start);
        if ((double)row_of((size_t)start) * UI_CODE_LINE < D.sy) D.reveal = true;
    }
    for (int k = D.nex - 1; k >= 0; k--) {
        size_t l = yc_text_line_of(D.text, D.ex[k].caret);
        if (l > (size_t)start && l <= (size_t)D.blk[b].end) { D.ex[k] = D.ex[--D.nex]; }
    }
    /* keep the fold header in place when folding near the bottom (temporary room past the last line) */
    float view_h = D.area.h > 0 ? D.area.h : 600;
    size_t rows = rows_total();
    double max_sy = (double)rows * UI_CODE_LINE - view_h;
    if (max_sy < 0) max_sy = 0;
    double limit = rows > 0 ? (double)(rows - 1) * UI_CODE_LINE : 0;
    double keep = D.sy < limit ? D.sy : limit;
    double need = keep > max_sy ? keep - max_sy : 0;
    if (need > D.sy_slack) D.sy_slack = need;
    return true;
}

/* Folding and unfolding move: what is under the fold's first line slides up behind it (the block
 * folds when it has) or down from behind it (the block was unfolded first), over 160 ms. */

void fold_motion_end(void) {
    if (!D.fm.on) return;
    D.fm.on = false;
    if (D.fm.folding) fold_block(D.fm.line);
}

static void fold_animated(int line, bool fold) {
    fold_motion_end();   /* one at a time: the one moving lands first */
    if (fold) {
        int b = find_block(line);
        if (b < 0 || fold_at(line) >= 0 || D.nfold >= MAX_FOLDS) return;
        int k = (int)(row_of((size_t)D.blk[b].end) - row_of((size_t)line));
        D.fm = (struct fold_motion){ true, true, line, k, D.ui ? cui_time(D.ui) : 0 };
        if (!D.ui || k <= 0) fold_motion_end();
    } else {
        int f = fold_at(line);
        if (f < 0) return;
        int end = D.fold[f].end;
        unfold_index(f);
        int k = (int)(row_of((size_t)end) - row_of((size_t)line));
        if (D.ui && k > 0) D.fm = (struct fold_motion){ true, false, line, k, cui_time(D.ui) };
    }
}

void toggle_fold(int line) { fold_animated(line, fold_at(line) < 0); }

/* ⌥⌘[: the innermost open block around the caret folds; ⌥⌘]: the fold on the caret's line, or around it, opens */
void fold_caret(bool fold) {
    int line = (int)yc_text_line_of(D.text, D.caret);
    if (!fold) {
        int f = fold_at(line);
        if (f < 0)
            for (int i = 0; i < D.nfold; i++) if (D.fold[i].start <= line && D.fold[i].end >= line) f = i;
        if (f >= 0) fold_animated(D.fold[f].start, false);
        return;
    }
    int best = -1;
    for (int i = 0; i < D.nblk && D.blk[i].start <= line; i++)
        if (D.blk[i].end >= line && fold_at(D.blk[i].start) < 0) best = i;
    if (best >= 0) fold_animated(D.blk[best].start, true);
}

/* an edit from line l0 to l1 (both before the edit) that adds delta lines: the folds after it move */
void folds_edited(size_t l0, size_t l1, long delta) {
    for (int i = D.nfold - 1; i >= 0; i--) {
        struct ed_fold *f = &D.fold[i];
        if ((size_t)f->end < l0) continue;
        if ((size_t)f->start > l1) { f->start += (int)delta; f->end += (int)delta; continue; }
        if ((size_t)f->start <= l0 && (size_t)f->end >= l1) { f->end += (int)delta; continue; }   /* within the block */
        unfold_index(i);   /* across its edge */
    }
}

/* lint step 2: the problems shown: the file's as the core checked it on disk (a checker's with ycode's) while the
 * document is as on disk, else the document's own (ycode's checks of its text now).
 * Not cached in D: either source is freed under a kept pointer, D.probs by the next analysis result (ed_an_collect,
 * which any pane's build or the symbols run) and RK_PROBLEMS' data by its next version; a copy kept in D from the
 * editor's build was read by the status bar after that (a use after free, 2026-12-03) */
const yc_problem *ed_problems(int *n) {
    *n = 0;
    if (!D.text || !ui_pref(PREF_PROBLEMS)) return NULL;   /* the setting: none shown */
    if (D.path && !D.map && !dirty()) {
        const ui_res *r = ui_res_use((yc_rkey){ RK_PROBLEMS, D.root, 0, D.path }, YC_PRIO_VISIBLE);
        const ui_problems *ps = r ? r->data : NULL;
        if (ps && r->state == RS_READY) { *n = ps->n; return ps->p; }
    }
    *n = D.nprobs;
    return D.probs;
}
