/* syntax/scopes.c: blocks by indent (comments extend them), Markdown's sections. */
#include "unit.h"
#include "syntax/scopes.h"
#include <stdlib.h>
#include <string.h>

static int ranges(const char *file, const char *text, yc_fold **f) { return yc_fold_ranges(text, strlen(text), yc_syn_detect(file), 4, f); }

void test_scopes(void) {
    yc_fold *f;
    int n = ranges("a.py", "def f():\n    if x:\n        y()\n    # note\n    z()\n\nclass A:\n    pass\n", &f);
    /* def f: 0..4; if x: 1..2; class A: 6..7 */
    CHECK(n == 3 && f[0].start == 0 && f[0].end == 4 && f[0].level == 1 && f[1].start == 1 && f[1].end == 2 && f[1].level == 2 && f[2].start == 6 && f[2].end == 7);
    free(f);
    n = ranges("a.c", "int main(void) {\n    return 0;\n}\n", &f);
    CHECK(n == 1 && f[0].start == 0 && f[0].end == 1);   /* the closing brace is back at the block's indent */
    free(f);
    n = ranges("a.md", "# A\ntext\n## B\nmore\n```\n# not\n```\n# C\nend\n", &f);
    CHECK(n == 3 && f[0].start == 0 && f[0].end == 6 && f[1].start == 2 && f[1].end == 6 && f[1].level == 2 && f[2].start == 7 && f[2].end == 8);
    free(f);
    n = ranges("a.txt", "", &f);
    CHECK(n == 0);
    free(f);
}
