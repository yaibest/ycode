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

double ui_editor_blocks_max;   /* the longest scan for blocks (the bench reads it, U12) */

void refresh_blocks(void) {
    unsigned long v = D.hist ? yc_history_version(D.hist) : 0;
    if (D.blk_text == (const void *)D.text && D.blk_version == v) return;
    free(D.blk);
    D.blk = NULL;
    D.nblk = 0;
    if (D.text && yc_text_len(D.text) <= (2u << 20)) {   /* the scan runs again after each edit */
        double t0 = yc_now();
        size_t n = yc_text_len(D.text);
        char *all = yc_text_dup(D.text, 0, n);
        D.nblk = yc_fold_ranges(all, n, D.lang, 4, &D.blk);
        free(all);
        double took = yc_now() - t0;
        if (took > ui_editor_blocks_max) ui_editor_blocks_max = took;
    }
    D.blk_text = D.text;
    D.blk_version = v;
    int w = 0;   /* folds follow their blocks: a fold whose first line no longer starts one opens */
    for (int i = 0; i < D.nfold; i++) {
        int b = find_block(D.fold[i].start);
        if (b >= 0) { D.fold[w] = D.fold[i]; D.fold[w++].end = D.blk[b].end; }
    }
    D.nfold = w;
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
    if (cl > (size_t)start && cl <= (size_t)D.blk[b].end) D.anchor = D.caret = line_end_at((size_t)start);
    for (int k = D.nex - 1; k >= 0; k--) {
        size_t l = yc_text_line_of(D.text, D.ex[k].caret);
        if (l > (size_t)start && l <= (size_t)D.blk[b].end) { D.ex[k] = D.ex[--D.nex]; }
    }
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
        D.fm = (struct fold_motion){ true, true, line, D.blk[b].end - line, D.ui ? cui_time(D.ui) : 0 };
    } else {
        int f = fold_at(line);
        if (f < 0) return;
        int k = D.fold[f].end - line;
        unfold_index(f);
        D.fm = (struct fold_motion){ true, false, line, k, D.ui ? cui_time(D.ui) : 0 };
    }
    if (!D.ui) fold_motion_end();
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
