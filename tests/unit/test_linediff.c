/* The line diff (text/linediff.h) against CUI's (cui_diff_compute), which it was taken from: on random
 * texts made of few distinct lines (many equal lines: the hard case), with blank lines and CRLF, the
 * same blocks, both with the line ending ignored and not. */
#include "unit.h"
#include "text/linediff.h"
#include <cui/cui.h>
#include <stdlib.h>
#include <string.h>

static unsigned rng = 12345;
static unsigned rnd(void) { rng = rng * 1103515245u + 12345u; return (rng >> 16) & 0x7fff; }

static size_t make(char *buf, size_t cap, int lines) {
    static const char *const words[] = { "int a;", "", "return 0;", "}", "  x++;", "{", "// note", "b = c;" };
    size_t n = 0;
    for (int i = 0; i < lines; i++) {
        const char *w = words[rnd() % 8];
        size_t wl = strlen(w);
        if (n + wl + 3 >= cap) break;
        memcpy(buf + n, w, wl);
        n += wl;
        if (rnd() % 7 == 0) buf[n++] = '\r';
        if (i + 1 < lines || rnd() % 2) buf[n++] = '\n';
    }
    return n;
}

void test_linediff(void) {
    static char a[4096], b[4096];
    static yc_hunk mine[512];
    static cui_diff_hunk theirs[512];
    int same = 1, runs = 0;
    for (int round = 0; round < 3000; round++) {
        size_t an = make(a, sizeof a, (int)(rnd() % 60)), bn = make(b, sizeof b, (int)(rnd() % 60));
        if (rnd() % 3 == 0) { memcpy(b, a, an); bn = an; if (bn > 4) b[bn / 2] = 'X'; }   /* near copies */
        for (int eol = 0; eol < 2; eol++) {
            int n1 = yc_line_diff(a, an, b, bn, eol, mine, 512);
            int n2 = cui_diff_compute(a, an, b, bn, eol ? CUI_DIFF_IGNORE_EOL : 0, theirs, 512, NULL);
            runs++;
            if (n1 != n2) { same = 0; continue; }
            for (int k = 0; k < n1 && k < 512; k++)
                if (mine[k].old_start != theirs[k].old_start || mine[k].old_count != theirs[k].old_count ||
                    mine[k].new_start != theirs[k].new_start || mine[k].new_count != theirs[k].new_count) same = 0;
        }
    }
    CHECK(same && runs == 6000);
    /* plain cases */
    yc_hunk h[4];
    CHECK(yc_line_diff("a\nb\nc\n", 6, "a\nB\nc\n", 6, false, h, 4) == 1 && h[0].old_start == 1 && h[0].old_count == 1 && h[0].new_count == 1);
    CHECK(yc_line_diff("a\n", 2, "a\n", 2, false, h, 4) == 0);
    CHECK(yc_line_diff("a\r\n", 3, "a\n", 2, true, h, 4) == 0 && yc_line_diff("a\r\n", 3, "a\n", 2, false, h, 4) == 1);
    CHECK(yc_line_diff(NULL, 0, "x\ny\n", 4, false, h, 4) == 1 && h[0].new_count == 2 && h[0].old_count == 0);
}
