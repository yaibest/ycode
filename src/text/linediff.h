/* A line diff of two texts, pure (no CUI, any thread): the core marks a file's changed lines with it
 * (RK_MARKS) and the UI's docsync can use it too. The same algorithm and result as CUI's diff view
 * (cui_diff_compute): Myers' O(ND) diff in linear space with a cost limit, then insertions slid to
 * where people read them. tests/unit/test_linediff.c compares the two on random texts. */
#ifndef YC_LINEDIFF_H
#define YC_LINEDIFF_H

#include <stdbool.h>
#include <stddef.h>

/* old lines [old_start, old_start + old_count) became new lines [new_start, ...): line indexes from 0 */
typedef struct { int old_start, old_count, new_start, new_count; } yc_hunk;

/* The change blocks of a against b, in order, at most cap into out (out may be NULL to count them).
 * ignore_eol: "\r\n" and "\n" endings are the same. Returns how many there are, -1 out of memory. */
int yc_line_diff(const char *a, size_t an, const char *b, size_t bn, bool ignore_eol, yc_hunk *out, int cap);

#endif
