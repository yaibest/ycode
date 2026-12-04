/* git's paths as it prints them: a path with a control character, a quote or a backslash in it in C-style
 * quotes (with core.quotePath=false the others as they are), and `git check-ignore`'s answer for a list of
 * paths read back against that list, and `git ls-files --ignored`'s for a folder's entries. Pure (test_gitpath, fuzz_gitpath). */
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

/* out[0..n): `git ls-files -z --others --ignored --exclude-standard --directory -- rel` (a path a NUL, relative to where it
 * ran; a folder all ignored ends in '/'), read for the folder rel ("" where it ran) and its entries names[0..count): sets
 * ignored[i] for an entry listed itself (a file, or a folder with '/'); a path deeper in an entry (an ignored file in a
 * folder that is not) marks nothing. *whole: the folder itself, or one above it, is listed (all it holds is ignored).
 * Returns how many it marked. A last path without its NUL (cut short) is not read; names may repeat or be NULL. */
int yc_git_ignored_list(const char *out, size_t n, const char *rel, const char *const *names, int count, bool *ignored, bool *whole);

#endif
