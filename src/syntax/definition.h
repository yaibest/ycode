/* Go to definition and find usages without a language server or an index
 * (definition.c): the usual ways a name is defined (fn name, def name, class
 * Name, name = ... at a line's start, C's type-first declarations), matched
 * line by line in the open file and the project; the hits in comments and
 * strings left out by the lexer. */
#ifndef YB_DEFINITION_H
#define YB_DEFINITION_H

#include "syntax/syntax.h"
#include <stdbool.h>
#include <stddef.h>

typedef enum {
    YB_DEF_DECLARATION,   /* fn, class, const, methods, fields */
    YB_DEF_BINDING,       /* let, var, val, local, my */
    YB_DEF_ASSIGNMENT,    /* x = 1, Go's x := 1 */
    YB_DEF_PARAMETER,     /* a function's parameter: seen only in it */
} yb_def_kind;

typedef struct {
    int line;             /* from 0 */
    int col;              /* the name's byte in its line */
    yb_def_kind kind;
    bool indented;        /* inside a function, class or block */
} yb_definition;

bool yb_def_is_local(const yb_definition *d);   /* a parameter, or an indented binding or assignment */

typedef struct yb_def_finder yb_def_finder;

/* the finder of name's definitions; local: within the open file only (indented assignments too);
 * NULL when the name is empty or has blanks */
yb_def_finder *yb_def_finder_new(const char *name, bool local, bool ignore_case);
void yb_def_finder_free(yb_def_finder *f);
/* the definition in one line, without the line's context (enumerators unchecked); false none */
bool yb_def_in_line(const yb_def_finder *f, const char *line, size_t n, yb_definition *d);
/* every definition in text[0, n) in line order, those in comments and strings left out; *out malloc'd */
int yb_def_in_text(const yb_def_finder *f, const char *text, size_t n, const yb_language *lang, yb_definition **out);
/* one pattern for a project search: a line matching it may define name (checked again with the above) */
char *yb_def_query(const char *name, bool ignore_case);

/* usages: hits of a whole-word search that use the name, from a file in `origin` */
typedef struct yb_usage_filter yb_usage_filter;
yb_usage_filter *yb_usage_filter_new(const char *name, const yb_language *origin);   /* NULL: not a name there */
void yb_usage_filter_free(yb_usage_filter *u);
bool yb_usage_ignores_case(const char *name, const yb_language *l);
/* for each (line, col) of hits in text (a file in lang): a use of the name, not in a comment, not
 * in a string (but in markup and stylesheets, where class names live in attributes), not another
 * definition of it; out[i] for hit i */
void yb_usages(const yb_usage_filter *u, const yb_language *lang, const char *text, size_t n, const int *lines, const int *cols, int count,
               bool *out);
/* every place the name stands in text, comments and definitions included (local variables) */
int yb_usage_occurrences(const yb_usage_filter *u, const char *text, size_t n, int **lines, int **cols);

#endif
