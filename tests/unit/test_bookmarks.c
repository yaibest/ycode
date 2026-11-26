/* Bookmarks following edits (text/bookmarks.c), Winc's cases (https://github.com/DEEIX-AI/Winc,
 * crates/winc-editor/src/navigation/bookmarks/tests.rs, Apache-2.0), and the formatter table. */
#include "unit.h"
#include "text/text.h"
#include "core/fs/format.h"
#include <stdlib.h>
#include <string.h>

static bool lines_are(const yc_bookmarks *b, int n, const size_t *want) {
    if (b->n != n) return false;
    for (int i = 0; i < n; i++) if (b->lines[i] != want[i]) return false;
    return true;
}

void test_bookmarks(void) {
    yc_bookmarks b = { 0 };
    CHECK(yc_bookmarks_toggle(&b, 5) && yc_bookmarks_toggle(&b, 1) && yc_bookmarks_toggle(&b, 9));
    CHECK(lines_are(&b, 3, (size_t[]){ 1, 5, 9 }));
    CHECK(!yc_bookmarks_toggle(&b, 5) && lines_are(&b, 2, (size_t[]){ 1, 9 }));
    size_t l;
    CHECK(yc_bookmarks_next(&b, 1, &l) && l == 9 && yc_bookmarks_next(&b, 9, &l) && l == 1);   /* wraps */
    CHECK(yc_bookmarks_prev(&b, 9, &l) && l == 1 && yc_bookmarks_prev(&b, 0, &l) && l == 9);
    yc_bookmarks_free(&b);

    /* through the text's listener: lines inserted above move them, removed lines take theirs */
    const char *src = "a\nb\nc\nd\ne\n";
    yc_text *t = yc_text_new(src, strlen(src), false);
    yc_text_listen(t, yc_bookmarks_follow, &b);
    yc_bookmarks_set(&b, 1, true);
    yc_bookmarks_set(&b, 3, true);
    yc_text_replace(t, 0, 0, "x\ny\n", 4);                   /* two lines above */
    CHECK(lines_are(&b, 2, (size_t[]){ 3, 5 }));
    yc_text_replace(t, yc_text_line_start(t, 3), 2, "", 0);   /* line 3 ("b\n") deleted whole */
    CHECK(lines_are(&b, 1, (size_t[]){ 4 }));
    yc_text_replace(t, yc_text_line_start(t, 4) + 1, 0, "zz", 2);   /* typing on the line keeps it */
    CHECK(lines_are(&b, 1, (size_t[]){ 4 }));
    yc_text_replace(t, yc_text_line_start(t, 2), yc_text_line_start(t, 4) + 1 - yc_text_line_start(t, 2), "q", 1);   /* joined into line 2 */
    CHECK(b.n == 0 || (b.n == 1 && b.lines[0] == 2));
    yc_text_free(t);
    yc_bookmarks_free(&b);

    /* the formatter table */
    CHECK(!strcmp(yc_format_nth("src/a.c", 0), "clang-format") && !yc_format_nth("src/a.c", 1));
    CHECK(!strcmp(yc_format_nth("x.PY", 0), "ruff") && !strcmp(yc_format_nth("x.py", 1), "black"));
    CHECK(!yc_format_nth("Makefile", 0) && !yc_format_nth("a.b/c", 0) && !yc_format_nth("x.", 0));
    char *argv[10];
    int n = yc_format_argv("/p/a.ts", "/p/node_modules/.bin/prettier", argv, 10);
    CHECK(n == 3 && !strcmp(argv[1], "--stdin-filepath") && !strcmp(argv[2], "/p/a.ts") && !argv[3]);
    for (int i = 1; i < n; i++) free(argv[i]);
}
