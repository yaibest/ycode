/* Bookmarks: lines of a document marked to come back to, following edits.
 * Translated from Winc (https://github.com/DEEIX-AI/Winc), crates/winc-editor/src/navigation/bookmarks.rs, Apache-2.0. */
#include "text/text.h"
#include <stdlib.h>
#include <string.h>

static int find(const yc_bookmarks *b, size_t line, bool *found) {   /* where it is, or would go */
    int lo = 0, hi = b->n;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (b->lines[mid] < line) lo = mid + 1;
        else hi = mid;
    }
    *found = lo < b->n && b->lines[lo] == line;
    return lo;
}

bool yc_bookmarks_has(const yc_bookmarks *b, size_t line) {
    bool f;
    find(b, line, &f);
    return f;
}

void yc_bookmarks_set(yc_bookmarks *b, size_t line, bool on) {
    bool f;
    int at = find(b, line, &f);
    if (f == on) return;
    if (!on) {
        memmove(&b->lines[at], &b->lines[at + 1], sizeof *b->lines * (size_t)(b->n - at - 1));
        b->n--;
        return;
    }
    if (b->n == b->cap) {
        int cap = b->cap ? b->cap * 2 : 8;
        size_t *p = realloc(b->lines, sizeof *p * (size_t)cap);
        if (!p) return;
        b->lines = p;
        b->cap = cap;
    }
    memmove(&b->lines[at + 1], &b->lines[at], sizeof *b->lines * (size_t)(b->n - at));
    b->lines[at] = line;
    b->n++;
}

bool yc_bookmarks_toggle(yc_bookmarks *b, size_t line) {
    bool on = !yc_bookmarks_has(b, line);
    yc_bookmarks_set(b, line, on);
    return on;
}

bool yc_bookmarks_next(const yc_bookmarks *b, size_t line, size_t *out) {
    if (!b->n) return false;
    for (int i = 0; i < b->n; i++) if (b->lines[i] > line) { *out = b->lines[i]; return true; }
    *out = b->lines[0];
    return true;
}

bool yc_bookmarks_prev(const yc_bookmarks *b, size_t line, size_t *out) {
    if (!b->n) return false;
    for (int i = b->n - 1; i >= 0; i--) if (b->lines[i] < line) { *out = b->lines[i]; return true; }
    *out = b->lines[b->n - 1];
    return true;
}

void yc_bookmarks_edit(yc_bookmarks *b, size_t start_line, size_t end_line, long long delta, bool whole_lines) {
    if (!b->n) return;
    /* first..last are the lines removed: from the one after start_line; from start_line itself when
     * whole lines go. With whole lines end_line is the line after the range, still there. */
    size_t first = whole_lines ? start_line : start_line + 1;
    size_t last = whole_lines ? (end_line ? end_line - 1 : 0) : end_line;
    bool none = whole_lines && end_line == start_line;
    int k = 0;
    for (int i = 0; i < b->n; i++) {
        size_t l = b->lines[i];
        if (!none && l >= first && l <= last) continue;
        if (l > last || (none && l >= first)) {
            long long m = (long long)l + delta;
            l = m < 0 ? 0 : (size_t)m;
        }
        if (k && b->lines[k - 1] == l) continue;   /* dedup */
        b->lines[k++] = l;
    }
    b->n = k;
}

void yc_bookmarks_follow(void *user, const yc_text *t, size_t at, size_t del, size_t ins_lines) {
    yc_bookmarks *b = user;
    if (!b->n) return;
    size_t s = yc_text_line_of(t, at), e = yc_text_line_of(t, at + del);
    bool whole = del > 0 && at == yc_text_line_start(t, s) && at + del == yc_text_line_start(t, e) && e > s;
    long long delta = (long long)ins_lines - (long long)(e - s);
    if (!del && !ins_lines) return;
    if (!del) { yc_bookmarks_edit(b, s, s, delta, false); return; }   /* an insert: later lines move */
    yc_bookmarks_edit(b, s, e, delta, whole);
}

void yc_bookmarks_free(yc_bookmarks *b) {
    free(b->lines);
    memset(b, 0, sizeof *b);
}
