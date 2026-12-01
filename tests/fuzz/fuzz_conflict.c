/* Merge conflicts (text/conflict.c): any bytes; each block found within the text, its sides inside it; resolving any
 * gives a text no longer than the input, read again without harm. */
#include "text/conflict.h"
#include <stdint.h>
#include <stdlib.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    const char *t = (const char *)data;
    yc_conflict c[YC_CONFLICTS_MAX];
    int n = yc_conflicts(t, size, c, YC_CONFLICTS_MAX);
    for (int i = 0; i < n; i++)
        if (c[i].end > size || c[i].start > c[i].ours || c[i].ours > c[i].ours_end || c[i].ours_end > c[i].theirs ||
            c[i].theirs > c[i].theirs_end || c[i].theirs_end > c[i].end) abort();
    for (int i = 0; i < n && i < 4; i++)
        for (int how = 0; how < 3; how++) {
            size_t m = 0;
            char *r = yc_conflict_take(t, size, i, how, &m);
            if (!r || m > size) abort();
            yc_conflict d[YC_CONFLICTS_MAX];
            (void)yc_conflicts(r, m, d, YC_CONFLICTS_MAX);   /* (not fewer always: what was left of a broken one may join a whole one) */
            free(r);
        }
    return 0;
}
