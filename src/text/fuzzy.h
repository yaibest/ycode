/* Fuzzy matching for quick open, the command palette and the branch card (fuzzy.c,
 * translated from Winc). Pure: no allocation, any thread. */
#ifndef YC_FUZZY_H
#define YC_FUZZY_H

#include <stddef.h>

/* the query as it is matched (UTF-8): no white space, \ as /, ASCII in lower case; its length */
size_t yc_fuzzy_normalize(const char *query, char *out, size_t cap);
/* the score of path for the normalized query, or -1 when it does not match; matched (may be NULL,
 * room for the query's characters) gets the code point positions of the best alignment */
void yc_topk_add(long *best, int *items, int *n, int cap, long score, int item);   /* the cap best, best first */
long yc_fuzzy_score(const char *needle, size_t nq, const char *path, size_t *matched);

#endif
