/* Regular expressions with capture groups, without backtracking (rx.c), for
 * the outline's symbols, go to definition and search positions.
 *
 * Syntax (the subset of Rust's regex crate that Winc's patterns use):
 * literals and escapes (\. \t \n \\ ...), . (any byte but \n), classes [...]
 * with ranges, negation, escapes and subtraction ([\w$--\d]), \d \w \s and
 * their capitals, \b \B, ^ $ (the subject's ends), groups ( ), (?: ),
 * (?P<name> ), alternation |, quantifiers * + ? {m} {m,} {m,n} and their lazy
 * forms with a trailing ?, and case-insensitive ASCII: a leading (?i) for all
 * of it, or (?i:...) for a group.
 *
 * Bytes, not characters: \w also takes every byte from 0x80 (so UTF-8 names
 * are words). Matching is leftmost-first like Perl and Rust (greedy and lazy
 * as written), in time linear in the subject: a Pike VM, all threads at once. */
#ifndef YC_RX_H
#define YC_RX_H

#include <stdbool.h>
#include <stddef.h>

#define YC_RX_GROUPS 48                  /* groups counted from 1; 0 is the whole match */

typedef struct yc_rx yc_rx;

typedef struct { long start[YC_RX_GROUPS], end[YC_RX_GROUPS]; } yc_rx_match;   /* -1 when a group took no part */

yc_rx *yc_rx_new(const char *pattern);   /* NULL when it does not parse, or is too large */
void yc_rx_free(yc_rx *rx);
int yc_rx_groups(const yc_rx *rx);       /* groups in the pattern, the whole match included */
int yc_rx_group(const yc_rx *rx, const char *name);   /* the number of (?P<name>...), -1 none */

/* the leftmost match in s[from, n), the subject being s[0, n) (^ and \b see what is before from) */
bool yc_rx_find(const yc_rx *rx, const char *s, size_t n, size_t from, yc_rx_match *m);

#endif
