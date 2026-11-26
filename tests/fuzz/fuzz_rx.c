/* text/rx.c over any pattern and subject: byte 0 the start offset, then the
 * pattern up to a NUL, then the subject. A match lies inside the subject and
 * after the start; every group that took part lies inside the whole match. */
#include "text/rx.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    if (n < 2) return 0;
    const char *rest = (const char *)d + 1;
    size_t left = n - 1;
    const char *nul = memchr(rest, 0, left < 256 ? left : 256);
    if (!nul) return 0;
    size_t np = (size_t)(nul - rest);
    char *pat = malloc(np + 1);
    memcpy(pat, rest, np);
    pat[np] = 0;
    size_t ns = left - np - 1;
    char *s = malloc(ns ? ns : 1);
    memcpy(s, nul + 1, ns);
    size_t from = ns ? d[0] % (ns + 1) : 0;
    yc_rx *rx = yc_rx_new(pat);
    yc_rx_match m;
    if (rx && yc_rx_find(rx, s, ns, from, &m)) {
        if (m.start[0] < (long)from || m.end[0] < m.start[0] || m.end[0] > (long)ns) abort();
        for (int g = 1; g < yc_rx_groups(rx); g++)
            if (m.start[g] >= 0 && (m.start[g] < m.start[0] || m.end[g] > m.end[0] || m.end[g] < m.start[g])) abort();
    }
    yc_rx_free(rx);
    free(s);
    free(pat);
    return 0;
}
