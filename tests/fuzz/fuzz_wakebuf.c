/* What a watched command prints (core/bot/wakebuf.c): any bytes, in any pieces, the first bytes its match and the pieces' size.
 * What is kept and given stays within its bounds, is valid UTF-8, and has no way out of its fence. */
#include "core/bot/wakebuf.h"
#include "base/util.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size < 3 || size > (256u << 10)) return 0;
    char match[4] = { 0 };
    size_t piece = data[0] + 1u, nm = data[1] % 3;
    data += 2; size -= 2;
    if (nm > size) nm = size;
    memcpy(match, data, nm);
    yc_wake w;
    memset(&w, 0, sizeof w);
    double now = 1;
    for (size_t at = 0; at < size; at += piece, now += 0.7) {
        yc_wake_feed(&w, now, (const char *)data + at, size - at < piece ? size - at : piece, match);
        if (at % 7 == 6) yc_wake_add(&w, now, match, (const char *)data, size);   /* a hook's request between */
        if (w.n > YC_WAKE_KEPT || w.cap > YC_WAKE_KEPT || (w.n && w.p[w.n - 1] != '\n')) abort();
        if (!yc_wake_due(&w, now)) continue;
        char *s = yc_wake_take(&w, now);
        if (!*s || strlen(s) > YC_WAKE_GIVEN + 64 || !yb_utf8_valid(s, strlen(s))) abort();
        free(s);
    }
    yc_wake_end(&w, now, match);
    char *s = yc_wake_take_last(&w, now), *f = yc_fence("w", s);
    if (w.n || strlen(s) > YC_WAKE_GIVEN + 64 || !yb_utf8_valid(f, strlen(f))) abort();
    const char *end = strstr(f, "</w");
    if (!end || strcmp(end, "</w>")) abort();
    free(s); free(f);
    yc_wake_free(&w);
    return 0;
}
