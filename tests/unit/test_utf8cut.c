/* Cutting text by a byte count never splits a UTF-8 character (base/util.c): yc_utf8_cut, yc_utf8_ceil, yc_utf8_trim
 * and yc_snprintf, which takes an unfinished character off the end of what it wrote (2026-12-07: a thread's title cut at
 * 60 bytes ended in half a "，" and drew as U+FFFD). */
#include "unit.h"
#include "base/util.h"
#include <string.h>

void test_utf8cut(void) {
    /* the title of the report: 59 bytes, then a 3-byte character */
    const char *t = "\xe6\x88\x91\xe8\xae\xb0\xe5\xbe\x97\xe6\x9c\x89\xe4\xb8\x80\xe4\xbb\xbd\xe8\xae\xbe\xe8\xae\xa1\xef\xbc\x8c"
                    "\xe5\x85\xb3\xe4\xba\x8e\xe5\xa4\x9a" "agent" "\xe7\x9a\x84\xe6\x89\xa9\xe5\xb1\x95\xe8\xae\xbe\xe8\xae\xa1\xef\xbc\x8c"
                    "\xe8\xbf\x99";
    size_t n = strlen(t);
    CHECK(n == 62);
    CHECK(yc_utf8_cut(t, n, 60) == 59 && yc_utf8_cut(t, n, 61) == 59 && yc_utf8_cut(t, n, 62) == 62 && yc_utf8_cut(t, n, 100) == 62);
    CHECK(yc_utf8_cut(t, n, 59) == 59 && yc_utf8_cut(t, n, 1) == 0 && yc_utf8_cut(t, n, 0) == 0);
    CHECK(yc_utf8_cut("ab", 2, 1) == 1);
    CHECK(yc_utf8_ceil(t, n, 60) == 62 && yc_utf8_ceil(t, n, 59) == 59 && yc_utf8_ceil(t, n, 1) == 3);
    /* the end: unfinished 2, 3 and 4-byte characters off, whole ones and ASCII kept, other bad bytes left */
    CHECK(yc_utf8_trim(t, 60) == 59 && yc_utf8_trim(t, 61) == 59 && yc_utf8_trim(t, 62) == 62 && yc_utf8_trim(t, 0) == 0);
    CHECK(yc_utf8_trim("a\xc3", 2) == 1 && yc_utf8_trim("a\xc3\xa9", 3) == 3);
    CHECK(yc_utf8_trim("a\xf0\x9f\x98", 4) == 1 && yc_utf8_trim("a\xf0\x9f\x98\x80", 5) == 5);
    CHECK(yc_utf8_trim("a\x80", 2) == 2 && yc_utf8_trim("\x80\x80\x80\x80", 4) == 4);
    /* yc_snprintf: the buffer full, and a "%.*s" cut short; the count the shorter one when it fitted */
    char b[61];
    int r = yc_snprintf(b, sizeof b, "%s", t);
    CHECK(r == 62 && strlen(b) == 59 && !memcmp(b, t, 59));
    r = yc_snprintf(b, sizeof b, "%.*s", 60, t);
    CHECK(r == 59 && strlen(b) == 59);
    char w[32], *p = w;
    p += yc_snprintf(p, 8, "%.*s", 4, "\xe4\xb8\x80\xe4\xba\x8c");   /* "一" and a byte of "二" */
    p += yc_snprintf(p, 8, "x");
    CHECK(!strcmp(w, "\xe4\xb8\x80x"));
    CHECK(yc_snprintf(b, sizeof b, "%d", 42) == 2 && !strcmp(b, "42"));
    CHECK(yc_snprintf(NULL, 0, "%s", t) == 62);
    /* yc_clean_line: a terminal title as one line: controls as spaces, cut at a character by max and by cap */
    char l[8];
    CHECK(yc_clean_line(l, sizeof l, "a\tb\x1b\x7f", 5, 100) == 5 && !strcmp(l, "a b  "));
    CHECK(yc_clean_line(l, sizeof l, "\xe4\xb8\x80\xe4\xba\x8c\xe4\xb8\x89", 9, 100) == 6 && !strcmp(l, "\xe4\xb8\x80\xe4\xba\x8c"));   /* cap 8: two */
    CHECK(yc_clean_line(l, sizeof l, "\xe4\xb8\x80\xe4\xba\x8c", 6, 4) == 3);   /* max 4: one */
    CHECK(yc_clean_line(l, sizeof l, NULL, 5, 100) == 0 && !l[0]);
}
