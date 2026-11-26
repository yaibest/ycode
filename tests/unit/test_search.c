/* Search's matching (text/searchmatch.c): literal, case, whole word, regex, lines. */
#include "unit.h"
#include "text/searchmatch.h"
#include <stdlib.h>
#include <string.h>

typedef struct { int n, line[16]; size_t col[16], len[16]; } hits;

static bool keep(void *user, int line, const char *text, size_t n, size_t col, size_t len) {
    (void)text; (void)n;
    hits *h = user;
    if (h->n < 16) { h->line[h->n] = line; h->col[h->n] = col; h->len[h->n] = len; }
    h->n++;
    return true;
}

static hits run(const char *q, int flags, const char *buf) {
    hits h;
    memset(&h, 0, sizeof h);
    yc_search_pat *p = yc_search_pat_new(q, flags);
    yc_search_buffer(p, buf, strlen(buf), keep, &h);
    yc_search_pat_free(p);
    return h;
}

void test_search(void) {
    const char *src = "int main(void) {\r\n    return Main(0);\n}\nmainly main_x";
    hits h = run("main", 0, src);
    CHECK(h.n == 4 && h.line[0] == 0 && h.col[0] == 4 && h.line[1] == 1 && h.col[1] == 11 && h.line[2] == 3 && h.col[3] == 7);
    CHECK(run("main", YC_SEARCH_CASE, src).n == 3);
    h = run("main", YC_SEARCH_WORD, src);
    CHECK(h.n == 2 && h.line[0] == 0 && h.line[1] == 1);   /* not mainly, not main_x */
    h = run("re.urn", YC_SEARCH_REGEX, src);
    CHECK(h.n == 1 && h.line[0] == 1 && h.col[0] == 4 && h.len[0] == 6);   /* the regex's match, where it is */
    h = run("main|Main", YC_SEARCH_REGEX | YC_SEARCH_CASE, src);
    CHECK(h.n == 4);                                                          /* every match in a line */
    CHECK(run("MAIN", YC_SEARCH_REGEX, src).n == 4 && run("MAIN", YC_SEARCH_REGEX | YC_SEARCH_CASE, src).n == 0);   /* folded unless Match case */
    CHECK(run("^$", YC_SEARCH_REGEX, "a\n\nb").n == 1 && run("x*", YC_SEARCH_REGEX, "ab").n == 1);   /* empty matches: once a line */
    CHECK(yc_search_pat_new("", 0) == NULL);
    CHECK(run("aa", 0, "aaaa").n == 2);                     /* no overlaps */
    CHECK(run("x", 0, "").n == 0 && run("\n", 0, "a\nb").n == 0);
    CHECK(run("}", 0, src).n == 1 && run("{", 0, src).line[0] == 0);
}

static bool replaced(const char *q, int flags, const char *text, const char *repl, const char *want, int want_count) {
    yc_search_pat *p = yc_search_pat_new(q, flags);
    size_t n = 0;
    int count = -1;
    char *out = yc_search_replace_buffer(p, text, strlen(text), repl, &n, &count);
    bool ok = count == want_count && (want ? out && n == strlen(want) && !memcmp(out, want, n) : out == NULL);
    free(out);
    yc_search_pat_free(p);
    return ok;
}

void test_search_replace(void) {
    CHECK(replaced("foo", 0, "foo bar FOO\nfoofoo\n", "x", "x bar x\nxx\n", 4));                        /* any case */
    CHECK(replaced("foo", YC_SEARCH_CASE, "foo bar FOO\n", "x", "x bar FOO\n", 1));
    CHECK(replaced("foo", YC_SEARCH_WORD, "foo food foo\n", "x", "x food x\n", 2));                     /* whole words */
    CHECK(replaced("(\\w+)@(\\w+)", YC_SEARCH_REGEX, "a@b c@d\r\n", "$2@$1 $$", "b@a $ d@c $\r\n", 2));   /* groups, $$, CRLF kept */
    CHECK(replaced("x*", YC_SEARCH_REGEX, "abc\n", "y", NULL, 0));                                     /* empty matches are left */
    CHECK(replaced("zzz", 0, "abc", "y", NULL, 0));
    CHECK(replaced("b", 0, "abc", "", "ac", 1));                                                        /* to nothing */
}

void test_search_paths(void) {
    CHECK(yc_search_path_ok("src/ui/view.c", "", ""));
    CHECK(yc_search_path_ok("src/ui/view.c", NULL, NULL));
    /* a pattern with no slash: any one part */
    CHECK(yc_search_path_ok("src/ui/view.c", "src", ""));
    CHECK(yc_search_path_ok("src/ui/view.c", "ui", ""));
    CHECK(!yc_search_path_ok("docs/view.md", "src", ""));
    CHECK(yc_search_path_ok("src/ui/view.c", "*.c", ""));
    CHECK(!yc_search_path_ok("src/ui/view.h", "*.c", ""));
    CHECK(yc_search_path_ok("a/test_x.c", "test_*", ""));
    CHECK(yc_search_path_ok("a/b.c", "?.c", ""));
    CHECK(!yc_search_path_ok("a/bb.c", "?.c", ""));
    /* several, spaces around them */
    CHECK(yc_search_path_ok("lib/x.rs", "src, *.rs", ""));
    CHECK(yc_search_path_ok("src/x.c", " src ,*.rs ", ""));
    CHECK(!yc_search_path_ok("lib/x.c", "src, *.rs", ""));
    CHECK(yc_search_path_ok("lib/x.c", " , ", ""));   /* no pattern at all: everything */
    /* with a slash: from the start, the path or a folder above it */
    CHECK(yc_search_path_ok("src/ui/view.c", "src/ui", ""));
    CHECK(yc_search_path_ok("src/ui/view.c", "./src/ui/", ""));
    CHECK(!yc_search_path_ok("lib/src/ui/view.c", "src/ui", ""));
    CHECK(yc_search_path_ok("docs/a.md", "docs/*.md", ""));
    CHECK(!yc_search_path_ok("docs/x/a.md", "docs/*.md", ""));
    CHECK(yc_search_path_ok("docs/x/a.md", "docs/**/*.md", ""));
    CHECK(yc_search_path_ok("docs/a.md", "docs/**/*.md", ""));
    /* exclude wins */
    CHECK(!yc_search_path_ok("src/a.min.js", "src", "*.min.js"));
    CHECK(!yc_search_path_ok("docs/a.md", "", "docs"));
    CHECK(yc_search_path_ok("src/a.js", "", "*.min.js, docs"));
    /* stars never take long */
    CHECK(!yc_glob_match("*a*a*a*a*a*a*a*a*a*a*b", 22, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", 52));
}

/* RK_SEARCH's key path: the parts back as they went, \x1f taken out of all but the query */
void test_search_spec(void) {
    char *sp = yc_search_spec("src, *.c", "do\x1f" "cs", NULL, "a\x1f" "b\tc");
    char *inc, *exc, *nav, *q;
    CHECK(yc_search_spec_split(sp, &inc, &exc, &nav, &q));
    CHECK(inc && !strcmp(inc, "src, *.c") && exc && !strcmp(exc, "docs") && !nav && !strcmp(q, "a\x1f" "b\tc"));
    free(sp); free(inc); free(exc); free(nav); free(q);
    sp = yc_search_spec(NULL, NULL, "d\tcount\tc", "");
    CHECK(yc_search_spec_split(sp, &inc, &exc, &nav, &q) && !inc && !exc && nav && !strcmp(nav, "d\tcount\tc") && q && !*q);
    free(sp); free(inc); free(exc); free(nav); free(q);
    CHECK(!yc_search_spec_split("no separators", &inc, &exc, &nav, &q) && !inc && !q);
    CHECK(!yc_search_spec_split(NULL, &inc, &exc, &nav, &q));
}
