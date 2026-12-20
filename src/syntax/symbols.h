/* The symbols of a file, for the outline and go to symbol (symbols.c): its
 * functions, methods, types, modules, top level constants and variables,
 * Markdown headings and the sections of configuration files, found line by
 * line with regular expressions (no language server), nested by indent. */
#ifndef YB_SYMBOLS_H
#define YB_SYMBOLS_H

#include "syntax/syntax.h"
#include <stddef.h>

typedef enum { YB_SYM_FUNCTION, YB_SYM_METHOD, YB_SYM_TYPE, YB_SYM_MODULE, YB_SYM_VARIABLE, YB_SYM_HEADING, YB_SYM_SECTION } yb_symbol_kind;

typedef struct {
    char *name;
    yb_symbol_kind kind;
    int line;              /* from 0 */
    int col;               /* the name's byte in its line */
    char *container;       /* the enclosing symbol's name, NULL none */
    int depth;             /* 0 at the top, one more per enclosing symbol */
    int heading;           /* a Markdown heading's level, 1 to 6; else 0 */
} yb_symbol;

/* the symbols of text[0, n) in line order; *out is malloc'd, freed with yb_symbols_free */
int yb_symbols(const char *text, size_t n, const yb_language *lang, yb_symbol **out);
void yb_symbols_free(yb_symbol *s, int n);
const char *yb_symbol_kind_name(yb_symbol_kind k);   /* "Function", "Method", ... */

#endif
