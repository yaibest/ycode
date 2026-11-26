/* The symbols of a file, for the outline and go to symbol (symbols.c): its
 * functions, methods, types, modules, top level constants and variables,
 * Markdown headings and the sections of configuration files, found line by
 * line with regular expressions (no language server), nested by indent. */
#ifndef YC_SYMBOLS_H
#define YC_SYMBOLS_H

#include "syntax/syntax.h"
#include <stddef.h>

typedef enum { YC_SYM_FUNCTION, YC_SYM_METHOD, YC_SYM_TYPE, YC_SYM_MODULE, YC_SYM_VARIABLE, YC_SYM_HEADING, YC_SYM_SECTION } yc_symbol_kind;

typedef struct {
    char *name;
    yc_symbol_kind kind;
    int line;              /* from 0 */
    int col;               /* the name's byte in its line */
    char *container;       /* the enclosing symbol's name, NULL none */
    int depth;             /* 0 at the top, one more per enclosing symbol */
    int heading;           /* a Markdown heading's level, 1 to 6; else 0 */
} yc_symbol;

/* the symbols of text[0, n) in line order; *out is malloc'd, freed with yc_symbols_free */
int yc_symbols(const char *text, size_t n, const yc_language *lang, yc_symbol **out);
void yc_symbols_free(yc_symbol *s, int n);
const char *yc_symbol_kind_name(yc_symbol_kind k);   /* "Function", "Method", ... */

#endif
