/* A file's merge conflicts (text/conflict.c): found with their sides (diff3's base left out), each resolved alone to
 * ours, theirs or both; an unended one not found; markers not at a line's start not markers. */
#include "unit.h"
#include "text/conflict.h"
#include <stdlib.h>
#include <string.h>

static const char *T =
    "a\n"
    "<<<<<<< HEAD\nmine 1\nmine 2\n=======\ntheirs 1\n>>>>>>> feature\n"
    "b\n"
    "<<<<<<< ours\nx\n||||||| base\nold\n=======\ny\n>>>>>>> theirs\n"
    "c\n";

void test_conflict(void) {
    yc_conflict c[8];
    size_t n = strlen(T), m = 0;
    CHECK(yc_conflicts(T, n, c, 8) == 2 && c[0].line == 1 && c[1].line == 8);
    CHECK(!strncmp(T + c[0].ours, "mine 1\nmine 2\n", c[0].ours_end - c[0].ours) && c[0].ours_end - c[0].ours == 14);
    CHECK(!strncmp(T + c[1].ours, "x\n", 2) && c[1].ours_end - c[1].ours == 2 && c[1].theirs_end - c[1].theirs == 2);
    char *r = yc_conflict_take(T, n, 0, YC_TAKE_OURS, &m);
    CHECK(r && !strncmp(r, "a\nmine 1\nmine 2\nb\n<<<<<<< ours", 30) && yc_conflicts(r, m, c, 8) == 1);
    free(r);
    r = yc_conflict_take(T, n, 1, YC_TAKE_BOTH, &m);
    CHECK(r && strstr(r, "b\nx\ny\nc\n") && !strstr(r, "old") && yc_conflicts(r, m, c, 8) == 1);
    free(r);
    r = yc_conflict_take(T, n, 0, YC_TAKE_THEIRS, &m);
    char *r2 = r ? yc_conflict_take(r, m, 0, YC_TAKE_THEIRS, &m) : NULL;
    CHECK(r2 && !strcmp(r2, "a\ntheirs 1\nb\ny\nc\n") && yc_conflicts(r2, m, c, 8) == 0);
    free(r); free(r2);
    CHECK(!yc_conflict_take(T, n, 2, YC_TAKE_OURS, &m) && !yc_conflict_take(T, n, 0, 7, &m));
    const char *open = "<<<<<<< HEAD\nx\n=======\ny\n", *inline_ = "x <<<<<<< not\n=======\n>>>>>>> no\n";
    CHECK(yc_conflicts(open, strlen(open), c, 8) == 0 && yc_conflicts(inline_, strlen(inline_), c, 8) == 0);
    const char *crlf = "<<<<<<< HEAD\r\nx\r\n=======\r\ny\r\n>>>>>>> b\r\n";
    CHECK(yc_conflicts(crlf, strlen(crlf), c, 8) == 1);
}
