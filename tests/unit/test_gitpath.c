/* git's printed paths (text/gitpath.c): quoted ones unquoted (escapes, octal bytes), malformed ones refused; a
 * check-ignore answer read back against the paths asked, in their order, a line cut short not taken. */
#include "unit.h"
#include "text/gitpath.h"
#include <string.h>

void test_gitpath(void) {
    char b[32];
    CHECK(yc_git_unquote("src/a.c", 7, b, sizeof b) == 7 && !strcmp(b, "src/a.c"));
    const char *q = "\"a\\tb\\\\c\\\"\"";
    CHECK(yc_git_unquote(q, strlen(q), b, sizeof b) == 6 && !strcmp(b, "a\tb\\c\""));
    CHECK(yc_git_unquote("\"\\303\\251\"", 10, b, sizeof b) == 2 && !strcmp(b, "\xc3\xa9"));
    CHECK(yc_git_unquote("\"open", 5, b, sizeof b) < 0 && yc_git_unquote("\"a\\\"", 4, b, sizeof b) < 0);
    CHECK(yc_git_unquote("\"\\000\"", 6, b, sizeof b) < 0 && yc_git_unquote("\"\\9\"", 4, b, sizeof b) < 0);
    CHECK(yc_git_unquote("abcdef", 6, b, 4) < 0);   /* does not fit */
    const char *paths[] = { "build", "src", "tmp/x y", "a\tb", ".DS_Store" };
    bool ign[5] = { 0 };
    const char *out = "build\ntmp/x y\n\"a\\tb\"\n.DS_Sto";   /* the last line cut short */
    CHECK(yc_git_ignored_parse(out, strlen(out), paths, 5, ign) == 3);
    CHECK(ign[0] && !ign[1] && ign[2] && ign[3] && !ign[4]);
    bool none[5] = { 0 };
    CHECK(yc_git_ignored_parse("", 0, paths, 5, none) == 0 && yc_git_ignored_parse("zzz\n", 4, paths, 5, none) == 0);
}
