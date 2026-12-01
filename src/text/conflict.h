/* A file's merge conflicts (F7): blocks between "<<<<<<<" and ">>>>>>>" lines, ours before "=======", theirs after (a
 * "|||||||" base, diff3 style, between: left out of both). Resolving one keeps ours, theirs or both (ours then theirs)
 * in place of the whole block; nothing else of the text changes. Pure (test_conflict, fuzz_conflict). */
#ifndef YC_CONFLICT_H
#define YC_CONFLICT_H
#include <stdbool.h>
#include <stddef.h>

#define YC_CONFLICTS_MAX 256   /* a file's blocks past it: not listed (resolved first, the rest show after) */

typedef struct {
    size_t start, end;           /* the block: its "<<<<<<<" line's start, after its ">>>>>>>" line's newline */
    size_t ours, ours_end;       /* ours' text, its lines whole */
    size_t theirs, theirs_end;
    int line;                    /* the "<<<<<<<" line, 0-based */
} yc_conflict;

enum { YC_TAKE_OURS = 0, YC_TAKE_THEIRS, YC_TAKE_BOTH };

int yc_conflicts(const char *text, size_t n, yc_conflict *out, int cap);   /* how many (well formed only) */
/* the text with block `which` resolved, malloc'd (*out_n its length); NULL: no such block */
char *yc_conflict_take(const char *text, size_t n, int which, int how, size_t *out_n);

#endif
