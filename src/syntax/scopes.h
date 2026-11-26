/* The blocks of a file (scopes.c): a line whose next line with text is
 * indented deeper starts a block that runs to the last line deeper than it;
 * Markdown's are its headings' sections. For folding and sticky lines. */
#ifndef YC_SCOPES_H
#define YC_SCOPES_H

#include "syntax/syntax.h"
#include <stddef.h>

typedef struct { int start, end, level; } yc_fold;   /* lines from 0, both in; level from 1, the outermost */

/* the blocks of text[0, n) sorted by start; *out malloc'd */
int yc_fold_ranges(const char *text, size_t n, const yc_language *lang, int tab_width, yc_fold **out);

#endif
