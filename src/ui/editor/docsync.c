/* A document and its file changing on disk (an agent writing it): the change
 * becomes one undoable transaction on the open text, so the caret, the
 * scroll and the undo history stay; with unsaved edits too, a three-way merge
 * against the text as last loaded or saved takes in what does not touch them.
 *
 * Winc's rules (https://github.com/DEEIX-AI/Winc, crates/winc-editor/src/document.rs,
 * DiskChange, Apache-2.0) reload a clean document and keep a dirty one on a
 * conflict; merging the changes that do not overlap is ycode's addition. */
#include "text/text.h"
#include "ui/ui_internal.h"
#include <stdlib.h>
#include <string.h>

#define MAX_HUNKS 4096

/* byte offset of each line start, and one more for the end */
static size_t *line_starts(const char *s, size_t n, size_t *count) {
    size_t lines = 1;
    for (size_t i = 0; i < n; i++) lines += s[i] == '\n';
    size_t *at = malloc(sizeof *at * (lines + 1));
    size_t k = 0;
    at[k++] = 0;
    for (size_t i = 0; i < n; i++) if (s[i] == '\n') at[k++] = i + 1;
    at[k] = n;
    *count = lines;
    return at;
}

static size_t start_of(const size_t *starts, size_t lines, int line) {
    return (size_t)line >= lines ? starts[lines] : starts[line];
}

/* the edits that turn old into new, as byte ranges: from the last to the first */
typedef struct { size_t at, del; const char *ins; size_t n; } byte_edit;

static int diff_edits(const char *old, size_t no, const char *new_text, size_t nn, byte_edit *out, int cap) {
    static cui_diff_hunk h[MAX_HUNKS];
    int k = cui_diff_compute(old, no, new_text, nn, 0, h, MAX_HUNKS, NULL);
    if (k < 0 || k > MAX_HUNKS) return -1;   /* too many: the caller reloads whole */
    size_t lo, ln;
    size_t *so = line_starts(old, no, &lo), *sn = line_starts(new_text, nn, &ln);
    int n = 0;
    for (int i = k - 1; i >= 0 && n < cap; i--) {
        size_t a = start_of(so, lo, h[i].old_start), b = start_of(so, lo, h[i].old_start + h[i].old_count);
        size_t c = start_of(sn, ln, h[i].new_start), d = start_of(sn, ln, h[i].new_start + h[i].new_count);
        out[n++] = (byte_edit){ a, b - a, new_text + c, d - c };
    }
    free(so);
    free(sn);
    return n;
}

static size_t shift(size_t pos, const byte_edit *e) {
    if (pos <= e->at) return pos;
    if (pos >= e->at + e->del) return pos - e->del + e->n;
    return e->at + e->n;   /* inside what was replaced: to its end */
}

bool yc_sync_apply(yc_text *t, yc_history *h, const char *new_text, size_t nn, long long origin, double now, size_t *anchor, size_t *caret,
                   size_t *first_line, size_t *last_line) {
    size_t no = yc_text_len(t);
    char *old = yc_text_dup(t, 0, no);
    static byte_edit e[MAX_HUNKS];
    int n = diff_edits(old, no, new_text, nn, e, MAX_HUNKS);
    if (n < 0) { e[0] = (byte_edit){ 0, no, new_text, nn }; n = 1; }   /* too different: replace it all, still one step */
    if (n == 0) { free(old); return false; }
    yc_history_begin(h, *anchor, *caret);
    for (int i = 0; i < n; i++) {   /* last to first: the earlier offsets stay right */
        yc_history_replace(h, t, e[i].at, e[i].del, e[i].ins, e[i].n);
        *anchor = shift(*anchor, &e[i]);
        *caret = shift(*caret, &e[i]);
    }
    yc_history_commit(h, *anchor, *caret, YC_EDIT_OTHER, origin, now);
    /* the lines that changed, in the new text: from the first edit to the end of the last */
    size_t lo_at = e[n - 1].at, hi_at = e[0].at;   /* e[0] is the last edit: the others before it moved it */
    long delta = 0;
    for (int i = n - 1; i > 0; i--) delta += (long)e[i].n - (long)e[i].del;
    *first_line = yc_text_line_of(t, lo_at);
    *last_line = yc_text_line_of(t, (size_t)((long)hi_at + delta + (long)e[0].n));
    free(old);
    return true;
}

/* base lines [a, a + n) of one side's hunk; an insertion (n 0) touches the line it goes before */
static bool overlaps(const cui_diff_hunk *x, const cui_diff_hunk *y) {
    int xa = x->old_start, xb = x->old_start + x->old_count, ya = y->old_start, yb = y->old_start + y->old_count;
    if (x->old_count == 0 && y->old_count == 0) return xa == ya;
    if (x->old_count == 0) return xa >= ya && xa <= yb;
    if (y->old_count == 0) return ya >= xa && ya <= xb;
    return xa < yb && ya < xb;
}

int yc_sync_merge(yc_text *t, yc_history *h, const char *base, size_t nb, const char *theirs, size_t nt, long long origin, double now,
                  size_t *anchor, size_t *caret) {
    size_t nm = yc_text_len(t);
    char *mine = yc_text_dup(t, 0, nm);
    static cui_diff_hunk ht[MAX_HUNKS], hm[MAX_HUNKS];
    int kt = cui_diff_compute(base, nb, theirs, nt, 0, ht, MAX_HUNKS, NULL);
    int km = cui_diff_compute(base, nb, mine, nm, 0, hm, MAX_HUNKS, NULL);
    if (kt < 0 || km < 0 || kt > MAX_HUNKS || km > MAX_HUNKS) { free(mine); return -1; }
    if (kt == 0) { free(mine); return 0; }   /* nothing new on disk */
    for (int i = 0; i < kt; i++)
        for (int j = 0; j < km; j++)
            if (overlaps(&ht[i], &hm[j])) { free(mine); return -1; }
    size_t lm, lt;
    size_t *sm = line_starts(mine, nm, &lm), *st = line_starts(theirs, nt, &lt);
    yc_history_begin(h, *anchor, *caret);
    for (int i = kt - 1; i >= 0; i--) {
        /* where the base line lands in mine: moved by my hunks before it */
        long line = ht[i].old_start;
        for (int j = 0; j < km; j++)
            if (hm[j].old_start + hm[j].old_count <= ht[i].old_start && !(hm[j].old_count == 0 && hm[j].old_start == ht[i].old_start))
                line += hm[j].new_count - hm[j].old_count;
        size_t a = start_of(sm, lm, (int)line), b = start_of(sm, lm, (int)line + ht[i].old_count);
        size_t c = start_of(st, lt, ht[i].new_start), d = start_of(st, lt, ht[i].new_start + ht[i].new_count);
        byte_edit e = { a, b - a, theirs + c, d - c };
        yc_history_replace(h, t, e.at, e.del, e.ins, e.n);
        *anchor = shift(*anchor, &e);
        *caret = shift(*caret, &e);
    }
    yc_history_commit(h, *anchor, *caret, YC_EDIT_OTHER, origin, now);
    free(sm);
    free(st);
    free(mine);
    return 1;
}
