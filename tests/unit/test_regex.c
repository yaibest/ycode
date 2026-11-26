#include "text/regex.h"
#include "unit.h"
#include <stdbool.h>
#include <string.h>

static bool m(const char *p, bool lua, const char *s) {
    yc_regex *re = yc_regex_new(p, lua);
    bool r = re && yc_regex_search(re, s, strlen(s));
    yc_regex_free(re);
    return r;
}

void test_regex(void) {
    CHECK(m("a()*b", false, "ab") && m("()+x", false, "x") && !m("()?y", false, "x"));   /* fuzz: a quantifier on an empty group */
    printf("regex: the subset highlight queries use\n");
    /* patterns from the vendored highlights.scm files */
    CHECK(m("^[A-Z][A-Z\\d_]+$", 0, "MAX_SIZE") && !m("^[A-Z][A-Z\\d_]+$", 0, "Max") && !m("^[A-Z][A-Z\\d_]+$", 0, "A"));
    CHECK(m("^_?[A-Z][A-Z\\d_]+$", 0, "_FOO") && m("^_*[A-Z][A-Z\\d_]+$", 0, "__FOO_2") && !m("^_*[A-Z][A-Z\\d_]+$", 0, "x_FOO"));
    CHECK(m("^(append|cap|close|len)$", 0, "len") && !m("^(append|cap|close|len)$", 0, "lens") && !m("^(append|cap)$", 0, ""));
    CHECK(m("^__(FILE|LINE|ENCODING)__$", 0, "__LINE__") && !m("^__(FILE|LINE)__$", 0, "__LINE_"));
    CHECK(m("^[A-Z]", 0, "Foo") && !m("^[A-Z]", 0, "foo") && m("[A-Z]", 0, "fOo"));
    /* the operators */
    CHECK(m("a|b", 0, "xxb") && m("ab*c", 0, "xac") && !m("ab+c", 0, "xac") && m("ab+c", 0, "abbbc") && m("colou?r", 0, "color"));
    CHECK(m("^$", 0, "") && !m("^$", 0, "a") && m("x$", 0, "ax") && !m("x$", 0, "xa"));
    CHECK(!m("[^a-c]", 0, "abc") && m("[^a-c]", 0, "abcd") && m("\\.", 0, "a.b") && !m("\\.", 0, "ab") && m("(a(b|c))+d", 0, "abacd"));
    /* broken patterns do not compile */
    CHECK(!yc_regex_new("(", false) && !yc_regex_new("a)", false) && !yc_regex_new("[ab", false));
    /* Lua patterns */
    CHECK(m("^%d+$", 1, "123") && !m("^%d+$", 1, "12a") && m("^--", 1, "anything") && m("^%u%l*$", 1, "Hello") && !m("^%u%l*$", 1, "hello"));
    /* no backtracking: what takes exponential time elsewhere is linear here */
    static char big[20001];
    memset(big, 'a', 20000);
    CHECK(!m("(a|aa)*b", 0, big) && m("(a*)*$", 0, big));
}
