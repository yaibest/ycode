/* Regular expressions for search, without backtracking (written first for
 * tree-sitter queries, which are gone): literals, ., [...] classes with ranges
 * and negation, \d \w \s (and their capitals), groups with |, * + ?, and the
 * anchors ^ and $. Anything else is taken literally. The subject is bytes
 * with a length; matching is a search (anywhere in it unless anchored) and
 * runs in time linear in the subject (an NFA, no backtracking). */
#ifndef YC_REGEX_H
#define YC_REGEX_H

#include <stdbool.h>
#include <stddef.h>

typedef struct yc_regex yc_regex;

yc_regex *yc_regex_new(const char *pattern, bool lua);   /* NULL when it does not parse or is too long */
bool yc_regex_search(const yc_regex *re, const char *s, size_t n);
void yc_regex_free(yc_regex *re);

#endif
