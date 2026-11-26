/* Quick open's ranking (text/fuzzy.c): cases from Winc's own picker tests
 * (https://github.com/DEEIX-AI/Winc, crates/winc-editor/src/workspace/picker/tests.rs,
 * Apache-2.0). */
#include "unit.h"
#include "text/fuzzy.h"
#include <stdbool.h>
#include <stddef.h>
#include <string.h>


static long score(const char *q, const char *path) {
    char n[256];
    size_t k = yc_fuzzy_normalize(q, n, sizeof n);
    return yc_fuzzy_score(n, k, path, NULL);
}

/* the first of two paths wins for q */
static bool beats(const char *q, const char *a, const char *b) { return score(q, a) > score(q, b); }

static bool matched(const char *q, const char *path, const size_t *want, size_t n) {
    char nq[256];
    size_t k = yc_fuzzy_normalize(q, nq, sizeof nq);
    size_t got[128];
    if (yc_fuzzy_score(nq, k, path, got) < 0) return n == 0;
    for (size_t i = 0; i < n; i++) if (got[i] != want[i]) return false;
    return true;
}

void test_fuzzy(void) {
    CHECK(score("abc", "src/bcd/other.rs") < 0 && score("abc", "src/abc.rs") >= 0);
    size_t button[] = { 7, 8, 9, 10, 11, 12 }, src[] = { 0, 1, 2 }, lib[] = { 4, 5, 6 }, doc[] = { 3, 4 };
    CHECK(matched("button", "button/button.ts", button, 6));
    CHECK(matched("src", "src/lib.rs", src, 3));
    CHECK(matched("Lib", "src/lib.rs", lib, 3));
    CHECK(matched("\xe8\xaf\xb4\xe6\x98\x8e", "\xe6\x96\x87\xe6\xa1\xa3/\xe8\xaf\xb4\xe6\x98\x8e.md", doc, 2));   /* 说明 in 文档/说明.md */
    CHECK(score("zzz", "src/main.rs") < 0 && score("mian", "src/main.rs") < 0 && score("nim", "src/lib.rs") < 0);
    CHECK(beats("main", "src/main.rs", "src/m_a_i_n.rs"));
    CHECK(beats("mat", "src/my_awesome_thing.rs", "src/xxmxxaxxiyxxn.rs"));
    CHECK(beats("file", "file.rs", "a/very/deep/nested/path/to/file.rs"));
    CHECK(score("main", "src/Main.rs") >= 0 && score("MAIN", "src/Main.rs") >= 0 && score("MaIn", "src/Main.rs") >= 0);
    CHECK(score("\xe8\xae\xbe\xe8\xae\xa1", "\xe6\x96\x87\xe6\xa1\xa3/\xe8\xae\xbe\xe8\xae\xa1\xe7\xa8\xbf\xe8\xaf\xb4\xe6\x98\x8e.md") >= 0);   /* 设计 */
    CHECK(score("   ", "b.rs") == 0);
    /* 很长的中文目录名/b/a.rs over 很长的中文目录名/a/b.rs: the name bonus counts characters */
    CHECK(beats("a", "\xe5\xbe\x88\xe9\x95\xbf\xe7\x9a\x84\xe4\xb8\xad\xe6\x96\x87\xe7\x9b\xae\xe5\xbd\x95\xe5\x90\x8d/b/a.rs",
                "\xe5\xbe\x88\xe9\x95\xbf\xe7\x9a\x84\xe4\xb8\xad\xe6\x96\x87\xe7\x9b\xae\xe5\xbd\x95\xe5\x90\x8d/a/b.rs"));
    CHECK(beats("button", "components/button/button.ts", "components/button/index.ts"));
    CHECK(beats("src", "src/lib/rs.c", "lib/x/s/r/c.rs"));
    CHECK(beats("pb", "src/PickerBar.rs", "src/pxxb.rs"));
}
