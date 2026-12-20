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
    yb_conflict c[8];
    size_t n = strlen(T), m = 0;
    CHECK(yb_conflicts(T, n, c, 8) == 2 && c[0].line == 1 && c[1].line == 8);
    CHECK(!strncmp(T + c[0].ours, "mine 1\nmine 2\n", c[0].ours_end - c[0].ours) && c[0].ours_end - c[0].ours == 14);
    CHECK(!strncmp(T + c[1].ours, "x\n", 2) && c[1].ours_end - c[1].ours == 2 && c[1].theirs_end - c[1].theirs == 2);
    char *r = yb_conflict_take(T, n, 0, YB_TAKE_OURS, &m);
    CHECK(r && !strncmp(r, "a\nmine 1\nmine 2\nb\n<<<<<<< ours", 30) && yb_conflicts(r, m, c, 8) == 1);
    free(r);
    r = yb_conflict_take(T, n, 1, YB_TAKE_BOTH, &m);
    CHECK(r && strstr(r, "b\nx\ny\nc\n") && !strstr(r, "old") && yb_conflicts(r, m, c, 8) == 1);
    free(r);
    r = yb_conflict_take(T, n, 0, YB_TAKE_THEIRS, &m);
    char *r2 = r ? yb_conflict_take(r, m, 0, YB_TAKE_THEIRS, &m) : NULL;
    CHECK(r2 && !strcmp(r2, "a\ntheirs 1\nb\ny\nc\n") && yb_conflicts(r2, m, c, 8) == 0);
    free(r); free(r2);
    CHECK(!yb_conflict_take(T, n, 2, YB_TAKE_OURS, &m) && !yb_conflict_take(T, n, 0, 7, &m));
    const char *open = "<<<<<<< HEAD\nx\n=======\ny\n", *inline_ = "x <<<<<<< not\n=======\n>>>>>>> no\n";
    CHECK(yb_conflicts(open, strlen(open), c, 8) == 0 && yb_conflicts(inline_, strlen(inline_), c, 8) == 0);
    const char *crlf = "<<<<<<< HEAD\r\nx\r\n=======\r\ny\r\n>>>>>>> b\r\n";
    CHECK(yb_conflicts(crlf, strlen(crlf), c, 8) == 1);
}
