/* Server-sent events (core/net/sse.c): any bytes in pieces whose sizes come from the input, a small max so the
 * limits are reached; each event's data within the max, its pointers whole. */
#include "core/net/sse.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void on_event(void *u, const char *ev, size_t nev, const char *data, size_t nd) {
    size_t max = *(size_t *)u;
    if (nd > max || nev > max) abort();
    volatile char x = 0;
    for (size_t i = 0; i < nd; i++) x ^= data[i];
    for (size_t i = 0; i < nev; i++) x ^= ev[i];
    (void)x;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (!size) return 0;
    size_t step = (size_t)(data[0] % 32) + 1;
    yc_sse s = { 0 };
    s.max = 256;
    size_t max = s.max;
    for (size_t at = 1; at < size; at += step) {
        size_t n = size - at < step ? size - at : step;
        if (yc_sse_feed(&s, (const char *)data + at, n, on_event, &max) < 0) break;
    }
    yc_sse_free(&s);
    return 0;
}
