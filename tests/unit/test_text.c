/* The text of a document (src/text): random edits compared with a plain byte
 * array, line lookups, clones that do not see later edits, undo and redo. */
#include "text/text.h"
#include "unit.h"
#include <stdlib.h>
#include <string.h>

static unsigned long seed = 12345;
static unsigned r(unsigned n) { seed = seed * 6364136223846793005ull + 1442695040888963407ull; return (unsigned)(seed >> 33) % n; }

static bool same(const yc_text *t, const char *s, size_t n) {
    if (yc_text_len(t) != n) return false;
    char *d = yc_text_dup(t, 0, n);
    bool ok = !memcmp(d, s, n);
    free(d);
    return ok;
}

static bool lines_ok(const yc_text *t, const char *s, size_t n) {
    size_t line = 0, start = 0;
    for (size_t i = 0; i <= n; i++) {
        if (i == n || s[i] == '\n') {
            if (yc_text_line_start(t, line) != start || yc_text_line_end(t, line) != i) return false;
            if (i < n && yc_text_line_of(t, i) != line) return false;
            if (start < n && yc_text_line_of(t, start) != line) return false;
            line++;
            start = i + 1;
        }
    }
    return yc_text_lines(t) == line;
}

static void random_edits(void) {
    size_t cap = 1 << 20, n = 0;
    char *ref = malloc(cap);
    const char *seed_text = "first line\nsecond\n\nfourth line here\nlast";
    n = strlen(seed_text);
    memcpy(ref, seed_text, n);
    yc_text *t = yc_text_new(seed_text, n, true);
    bool ok = true;
    for (int step = 0; step < 4000 && ok; step++) {
        size_t at = n ? r((unsigned)n + 1) : 0, del = r(8) ? r(6) : r(200);
        if (del > n - at) del = n - at;
        char ins[300];
        size_t k = r(5) ? r(12) : r(300);
        for (size_t i = 0; i < k; i++) ins[i] = r(6) == 0 ? '\n' : (char)('a' + r(26));
        if (n - del + k >= cap) break;
        yc_text_replace(t, at, del, ins, k);
        memmove(ref + at + k, ref + at + del, n - at - del);
        memcpy(ref + at, ins, k);
        n = n - del + k;
        if (step % 97 == 0) ok = same(t, ref, n) && lines_ok(t, ref, n);
    }
    CHECK(ok);
    CHECK(same(t, ref, n));
    CHECK(lines_ok(t, ref, n));

    /* a clone keeps what it saw */
    yc_text *c = yc_text_clone(t);
    char *before = yc_text_dup(c, 0, yc_text_len(c));
    yc_text_replace(t, 0, yc_text_len(t) / 2, "x", 1);
    CHECK(same(c, before, strlen(before)));
    yc_text_free(c);
    free(before);
    yc_text_free(t);
    free(ref);
}

static void big_pieces(void) {
    /* longer than a piece: lines across the cuts */
    size_t n = 300000;
    char *s = malloc(n);
    for (size_t i = 0; i < n; i++) s[i] = i % 37 == 36 ? '\n' : 'x';
    yc_text *t = yc_text_new(s, n, false);
    CHECK(lines_ok(t, s, n));
    CHECK(yc_text_byte(t, n - 1) == (unsigned char)s[n - 1] && yc_text_byte(t, n) == -1);
    yc_text_free(t);
    free(s);
}

static void undo_redo(void) {
    yc_text *t = yc_text_new("hello", 5, false);
    yc_history *h = yc_history_new();
    /* three keys typed in a row: one step */
    for (int i = 0; i < 3; i++) {
        yc_history_begin(h, 5 + (size_t)i, 5 + (size_t)i);
        yc_history_replace(h, t, 5 + (size_t)i, 0, "!", 1);
        yc_history_commit(h, 6 + (size_t)i, 6 + (size_t)i, YC_EDIT_TYPING, 0, 10.0 + i * 0.2);
    }
    CHECK(same(t, "hello!!!", 8));
    /* an agent's edit is its own step */
    yc_history_begin(h, 0, 0);
    yc_history_replace(h, t, 0, 5, "howdy", 5);
    yc_history_commit(h, 0, 0, YC_EDIT_OTHER, 42, 10.5);
    CHECK(same(t, "howdy!!!", 8));
    size_t a, c;
    long long origin = -1;
    CHECK(yc_history_undo(h, t, &a, &c, &origin) && origin == 42 && same(t, "hello!!!", 8));
    CHECK(yc_history_undo(h, t, &a, &c, &origin) && origin == 0 && same(t, "hello", 5) && c == 5);
    CHECK(!yc_history_undo(h, t, &a, &c, &origin));
    CHECK(yc_history_redo(h, t, &a, &c, &origin) && same(t, "hello!!!", 8) && c == 8);
    CHECK(yc_history_redo(h, t, &a, &c, &origin) && same(t, "howdy!!!", 8));
    CHECK(!yc_history_can_redo(h));
    /* a new edit after an undo drops what could be redone */
    yc_history_undo(h, t, &a, &c, &origin);
    yc_history_begin(h, 0, 0);
    yc_history_replace(h, t, 0, 0, ">", 1);
    yc_history_commit(h, 1, 1, YC_EDIT_TYPING, 0, 20.0);
    CHECK(!yc_history_can_redo(h) && same(t, ">hello!!!", 9));
    yc_history_free(h);
    yc_text_free(t);
}

void test_text(void) {
    random_edits();
    big_pieces();
    undo_redo();
}
