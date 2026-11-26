/* The document text (src/text) under any sequence of edits, undos and redos:
 * the same bytes as a plain array edited the same way, consistent line
 * lookups, and undo back to the start. Each 4 bytes are one step: what, where,
 * how much to delete, what to insert. */
#include "text/text.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void check(const yc_text *t, const char *ref, size_t n) {
    if (yc_text_len(t) != n) abort();
    char *d = yc_text_dup(t, 0, n);
    if (memcmp(d, ref, n)) abort();
    free(d);
    size_t lines = 1;
    for (size_t i = 0; i < n; i++)
        if (ref[i] == '\n') {
            if (yc_text_line_end(t, lines - 1) != i || yc_text_line_start(t, lines) != i + 1 || yc_text_line_of(t, i) != lines - 1) abort();
            lines++;
        }
    if (yc_text_lines(t) != lines) abort();
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    static const char start[] = "one\ntwo\n\nthree";
    size_t cap = 4096, n = sizeof start - 1;
    char *ref = malloc(cap);
    memcpy(ref, start, n);
    yc_text *t = yc_text_new(start, n, true);
    yc_history *h = yc_history_new();
    for (size_t i = 0; i + 4 <= size; i += 4) {
        uint8_t op = data[i], where = data[i + 1], del = data[i + 2] % 16, ins = data[i + 3] % 24;
        if (op % 8 == 6) { size_t a, c; long long o; yc_history_undo(h, t, &a, &c, &o); free(ref); ref = yc_text_dup(t, 0, n = yc_text_len(t)); if (n + 64 > cap) cap = n + 64; ref = realloc(ref, cap); continue; }
        if (op % 8 == 7) { size_t a, c; long long o; yc_history_redo(h, t, &a, &c, &o); free(ref); ref = yc_text_dup(t, 0, n = yc_text_len(t)); if (n + 64 > cap) cap = n + 64; ref = realloc(ref, cap); continue; }
        size_t at = n ? where % (n + 1) : 0;
        if (del > n - at) del = (uint8_t)(n - at);
        if (n - del + ins + 1 > cap) break;
        char buf[24];
        for (int k = 0; k < ins; k++) buf[k] = (char)("ab\n\xe4\xb8\xad"[(op + k) % 5]);
        yc_history_begin(h, at, at);
        yc_history_replace(h, t, at, del, buf, ins);
        yc_history_commit(h, at + ins, at + ins, op & 1 ? YC_EDIT_TYPING : YC_EDIT_OTHER, op >> 7, (double)i);
        memmove(ref + at + ins, ref + at + del, n - at - del);
        memcpy(ref + at, buf, ins);
        n = n - del + ins;
        check(t, ref, n);
    }
    size_t a, c;
    long long o;
    while (yc_history_undo(h, t, &a, &c, &o)) {}
    check(t, start, sizeof start - 1);
    yc_history_free(h);
    int indent = yc_indent_detect(t);   /* the indent of whatever the edits left */
    if (indent < -1 || indent > 8) abort();
    yc_text_free(t);
    free(ref);
    return 0;
}
