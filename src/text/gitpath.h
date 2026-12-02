/* git's paths as it prints them: a path with a control character, a quote or a backslash in it in C-style
 * quotes (with core.quotePath=false the others as they are), and `git check-ignore`'s answer for a list of
 * paths read back against that list. Pure (test_gitpath, fuzz_gitpath). */
#ifndef YC_GITPATH_H
#define YC_GITPATH_H
#include <stdbool.h>
#include <stddef.h>

#define YC_GITPATH_MAX 4096   /* a path longer than this, unquoted, is not matched (not marked) */

/* s[0..n) one printed path, quoted or not, into out (at most cap - 1 bytes, NUL ended); its length, or -1 when it
 * is malformed (an open quote, a bad escape) or does not fit */
int yc_git_unquote(const char *s, size_t n, char *out, size_t cap);

/* out[0..n): `git check-ignore -- paths...` (a path a line, in the order given, only the ignored ones).
 * Sets ignored[i] for the paths[i] it names; returns how many. Lines that name none of them (cut short,
 * malformed) are skipped. */
int yc_git_ignored_parse(const char *out, size_t n, const char *const *paths, int count, bool *ignored);

#endif
