/* The head line of a message to a bot (proto/evhead.c): any bytes; what it points at is in the text, in order. */
#include "proto/evhead.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void in(const char *t, size_t n, const char *s, size_t k) { if (s && (s < t || k > n || (size_t)(s - t) > n - k)) abort(); }

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    char *t = malloc(size ? size : 1);   /* (exact: a byte past it is caught) */
    if (!t) abort();
    if (size) memcpy(t, data, size);
    yc_evhead h;
    int kind = yc_evhead_read(t, size, &h);
    if (kind != h.kind || h.body > size) abort();
    in(t, size, h.what, h.nwhat); in(t, size, h.who, h.nwho); in(t, size, h.when, h.nwhen);
    if (kind && !h.what) abort();
    free(t);
    return 0;
}
