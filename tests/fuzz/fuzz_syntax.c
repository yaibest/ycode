/* The syntax lexer (src/syntax) on any bytes in any of its languages: tokens
 * stay inside their line and their kinds are known, and the highlighter
 * works out the same states as yc_syn_scan line by line. Two things Winc's
 * lexer, which this one follows exactly, does not keep, so neither is checked:
 * the state-only scan and the full lex can disagree after an interpolation
 * left open on its line (seed winc-scan-differs: Winc's own Highlighter and
 * highlight_line disagree on it the same way), and tokens are not always sorted:
 * Winc's lexer, which this one follows exactly, sometimes goes back over an
 * interpolation it first took for unclosed (seed winc-out-of-order); the
 * spans for CUI (ui/look/syncolor.c) drop what overlaps.
 * The highlighter's states come out the same as lexing the lines in order.
 * Byte 0 picks the language. */
#include "syntax/syntax.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct { const char *text; size_t len; size_t *starts; size_t nlines; } doc;

static bool read_line(void *user, size_t i, const char **bytes, size_t *len) {
    doc *d = user;
    if (i >= d->nlines) return false;
    size_t s = d->starts[i], e = i + 1 < d->nlines ? d->starts[i + 1] - 1 : d->len;
    *bytes = d->text + s;
    *len = e - s;
    return true;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size < 1) return 0;
    const yc_language *l = yc_syn_language_at(data[0] % yc_syn_language_count());
    const char *text = (const char *)data + 1;
    size_t n = size - 1;
    static uint32_t chars[YC_SYN_MAX_LINE_CHARS + 2];
    static yc_token toks[1024];
    size_t *starts = malloc(sizeof *starts * (n + 2)), nlines = 0;
    yc_line_state *states = malloc(sizeof *states * (n + 2));
    yc_line_state st = { 0, 0, 0 };
    for (size_t at = 0;;) {
        starts[nlines] = at;
        states[nlines++] = st;
        const char *nl = memchr(text + at, '\n', n - at);
        size_t end = nl ? (size_t)(nl - text) : n;
        size_t nc = yc_syn_decode(text + at, end - at, chars, NULL, YC_SYN_MAX_LINE_CHARS + 1);
        if (nc <= YC_SYN_MAX_LINE_CHARS) {
            size_t count = 0;
            yc_line_state next = yc_syn_line(l, chars, nc, st, toks, 1024, &count);
            (void)yc_syn_scan(l, chars, nc, st);
            for (size_t k = 0; k < count; k++) {
                if (toks[k].start >= toks[k].end || toks[k].end > nc || toks[k].kind >= YC_TOK_COUNT) abort();
            }
            (void)next;
            st = yc_syn_scan(l, chars, nc, st);
        }
        if (!nl) break;
        at = end + 1;
    }
    doc d = { text, n, starts, nlines };
    yc_highlighter *h = yc_highlighter_new(l);
    for (size_t i = 0; i < nlines; i++) {
        yc_line_state got;
        if (yc_highlighter_state_at(h, read_line, &d, nlines, i, nlines + 1, &got) && !yc_syn_state_eq(got, states[i])) {
            /* lines over the limit keep their state in both, so the two agree */
            abort();
        }
    }
    yc_highlighter_free(h);
    free(starts);
    free(states);
    return 0;
}
