/* Search's matching (searchmatch.c): a literal or a regular expression, line by line, and the
 * Include / Exclude globs. Pure, any thread: the core's search across a folder (core/fs/search.c),
 * the editor's find bar, the unit tests and the fuzzer all call it. The flags are also RK_SEARCH's key n. */
#ifndef YC_SEARCHMATCH_H
#define YC_SEARCHMATCH_H

#include <stdbool.h>
#include <stddef.h>

enum { YC_SEARCH_CASE = 1, YC_SEARCH_REGEX = 2, YC_SEARCH_WORD = 4,
       YC_SEARCH_NAV = 8,     /* go to definition, usages: the hits are checked (the spec's navigation) */
       YC_SEARCH_IGNORED = 16 };   /* also the files git ignores */

typedef struct yc_search_pat yc_search_pat;

/* NULL when the pattern is empty or (YC_SEARCH_REGEX) does not parse */
yc_search_pat *yc_search_pat_new(const char *query, int flags);
void yc_search_pat_free(yc_search_pat *p);

/* one hit: the line (from 0), the line's bytes, and the match in them (col,
 * len; len 0 for an empty match).
 * Return false to stop. */
typedef bool (*yc_search_hit_fn)(void *user, int line, const char *text, size_t n, size_t col, size_t len);

/* every match in buf, line by line, in order; the number of hits reported */
int yc_search_buffer(const yc_search_pat *p, const char *buf, size_t n, yc_search_hit_fn hit, void *user);

/* buf with every match replaced: repl as it is, or for a regular expression with $0..$9 the
 * groups ($$ a dollar sign); empty matches are left. malloc'd, *out_n its length, *count the
 * matches replaced; NULL when nothing matched. */
char *yc_search_replace_buffer(const yc_search_pat *p, const char *buf, size_t n, const char *repl, size_t *out_n, int *count);

/* RK_SEARCH's key path: "include \x1f exclude \x1f navigation \x1f query", the query last and whole (it may
 * hold anything), \x1f taken out of the others. NULL strings are empty. malloc'd. navigation: "d" or "u",
 * \t, the name, \t, the origin's language id: the hits checked as definitions or usages. */
char *yc_search_spec(const char *include, const char *exclude, const char *nav, const char *query);
/* its parts, malloc'd, NULL for an empty one (the query never NULL); false when it is not a spec */
bool yc_search_spec_split(const char *spec, char **include, char **exclude, char **nav, char **query);

/* The search view's Include and Exclude (RK_SEARCH's spec): each a list of
 * patterns split by commas. A pattern with no slash matches any one part of the path ("src",
 * "*.rs", "test_*"); one with a slash matches the path from its start, and what is under it
 * ("src/ui"; "docs" then "/" and "*.md"). `*` stands for any characters within a part, `?` for one, `**` for any
 * parts. A path goes in when Include is empty or one of its patterns matches, and Exclude has none
 * that matches. */
bool yc_search_path_ok(const char *path, const char *include, const char *exclude);
bool yc_glob_match(const char *pat, size_t pn, const char *s, size_t sn);   /* one pattern against one string */

#endif
