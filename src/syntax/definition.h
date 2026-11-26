/* Go to definition and find usages without a language server or an index
 * (definition.c): the usual ways a name is defined (fn name, def name, class
 * Name, name = ... at a line's start, C's type-first declarations), matched
 * line by line in the open file and the project; the hits in comments and
 * strings left out by the lexer. */
#ifndef YC_DEFINITION_H
#define YC_DEFINITION_H

#include "syntax/syntax.h"
#include <stdbool.h>
#include <stddef.h>

typedef enum {
    YC_DEF_DECLARATION,   /* fn, class, const, methods, fields */
    YC_DEF_BINDING,       /* let, var, val, local, my */
    YC_DEF_ASSIGNMENT,    /* x = 1, Go's x := 1 */
    YC_DEF_PARAMETER,     /* a function's parameter: seen only in it */
} yc_def_kind;

typedef struct {
    int line;             /* from 0 */
    int col;              /* the name's byte in its line */
    yc_def_kind kind;
    bool indented;        /* inside a function, class or block */
} yc_definition;

bool yc_def_is_local(const yc_definition *d);   /* a parameter, or an indented binding or assignment */

typedef struct yc_def_finder yc_def_finder;

/* the finder of name's definitions; local: within the open file only (indented assignments too);
 * NULL when the name is empty or has blanks */
yc_def_finder *yc_def_finder_new(const char *name, bool local, bool ignore_case);
void yc_def_finder_free(yc_def_finder *f);
/* the definition in one line, without the line's context (enumerators unchecked); false none */
bool yc_def_in_line(const yc_def_finder *f, const char *line, size_t n, yc_definition *d);
/* every definition in text[0, n) in line order, those in comments and strings left out; *out malloc'd */
int yc_def_in_text(const yc_def_finder *f, const char *text, size_t n, const yc_language *lang, yc_definition **out);
/* one pattern for a project search: a line matching it may define name (checked again with the above) */
char *yc_def_query(const char *name, bool ignore_case);

/* usages: hits of a whole-word search that use the name, from a file in `origin` */
typedef struct yc_usage_filter yc_usage_filter;
yc_usage_filter *yc_usage_filter_new(const char *name, const yc_language *origin);   /* NULL: not a name there */
void yc_usage_filter_free(yc_usage_filter *u);
bool yc_usage_ignores_case(const char *name, const yc_language *l);
/* for each (line, col) of hits in text (a file in lang): a use of the name, not in a comment, not
 * in a string (but in markup and stylesheets, where class names live in attributes), not another
 * definition of it; out[i] for hit i */
void yc_usages(const yc_usage_filter *u, const yc_language *lang, const char *text, size_t n, const int *lines, const int *cols, int count,
               bool *out);
/* every place the name stands in text, comments and definitions included (local variables) */
int yc_usage_occurrences(const yc_usage_filter *u, const char *text, size_t n, int **lines, int **cols);

#endif
