/* Per document line start states. See syntax.h.
 *
 * Translated from Winc (https://github.com/DEEIX-AI/Winc), crates/winc-syntax/src/lib.rs
 * (Highlighter: state_at, invalidate_from, state_near, scan), Apache-2.0.
 * Modified: C; lines are read through a callback as UTF-8. */
#include "syntax/syntax.h"
#include <stdlib.h>
#include <string.h>

struct yc_highlighter {
    const yc_language *lang;
    yc_line_state *states;      /* states[i]: the start of line i; at least one (line 0, NORMAL) */
    size_t n, cap;
    yc_line_state *near;        /* a run worked out from NORMAL at near_from (state_near) */
    size_t nnear, capnear, near_from;
    uint32_t *chars;            /* reused for decoding */
    size_t chars_cap;
};

yc_highlighter *yc_highlighter_new(const yc_language *l) {
    yc_highlighter *h = calloc(1, sizeof *h);
    h->lang = l ? l : yc_syn_plain();
    h->cap = 64;
    h->states = malloc(sizeof *h->states * h->cap);
    memset(&h->states[0], 0, sizeof h->states[0]);
    h->n = 1;
    return h;
}

void yc_highlighter_free(yc_highlighter *h) {
    if (!h) return;
    free(h->states);
    free(h->near);
    free(h->chars);
    free(h);
}

const yc_language *yc_highlighter_language(const yc_highlighter *h) { return h->lang; }

void yc_highlighter_invalidate_from(yc_highlighter *h, size_t line) {
    if (h->n > line + 1) h->n = line + 1;
    if (line >= h->near_from) { if (h->nnear > line - h->near_from + 1) h->nnear = line - h->near_from + 1; }
    else h->nnear = 0;
}

/* The state after a line: lines longer than the limit keep the state they
 * start in, so a cut in a string does not color the rest of the file. */
static yc_line_state next_state(yc_highlighter *h, const char *bytes, size_t len, yc_line_state st) {
    size_t want = len < YC_SYN_MAX_LINE_CHARS + 1 ? len : YC_SYN_MAX_LINE_CHARS + 1;
    if (want > h->chars_cap) {
        h->chars_cap = want + 64;
        h->chars = realloc(h->chars, sizeof *h->chars * h->chars_cap);
    }
    size_t n = yc_syn_decode(bytes, len, h->chars, NULL, want);
    if (n > YC_SYN_MAX_LINE_CHARS) return st;
    return yc_syn_scan(h->lang, h->chars, n, st);
}

bool yc_highlighter_state_at(yc_highlighter *h, yc_syn_line_fn read, void *user, size_t nlines, size_t line, size_t budget,
                             yc_line_state *out) {
    size_t target = nlines ? (line < nlines - 1 ? line : nlines - 1) : 0;
    size_t start = h->n - 1;
    size_t end = start + (target > start ? (target - start < budget ? target - start : budget) : 0);
    for (size_t i = start; i < end; i++) {
        const char *b;
        size_t len;
        yc_line_state st = h->states[h->n - 1];
        if (read(user, i, &b, &len)) st = next_state(h, b, len, st);
        if (h->n == h->cap) { h->cap *= 2; h->states = realloc(h->states, sizeof *h->states * h->cap); }
        h->states[h->n++] = st;
    }
    if (target < h->n) { *out = h->states[target]; return true; }
    memset(out, 0, sizeof *out);
    return false;
}

yc_line_state yc_highlighter_state_near(yc_highlighter *h, yc_syn_line_fn read, void *user, size_t line, size_t lookback) {
    size_t end = h->near_from + h->nnear;
    if (!h->nnear || line < h->near_from || line > end + lookback) {
        h->near_from = line > lookback ? line - lookback : 0;
        if (!h->capnear) { h->capnear = 256; h->near = malloc(sizeof *h->near * h->capnear); }
        memset(&h->near[0], 0, sizeof h->near[0]);
        h->nnear = 1;
    }
    while (h->near_from + h->nnear <= line) {
        size_t i = h->near_from + h->nnear - 1;
        const char *b;
        size_t len;
        yc_line_state st = h->near[h->nnear - 1];
        if (read(user, i, &b, &len)) st = next_state(h, b, len, st);
        if (h->nnear == h->capnear) { h->capnear *= 2; h->near = realloc(h->near, sizeof *h->near * h->capnear); }
        h->near[h->nnear++] = st;
    }
    return h->near[line - h->near_from];
}
