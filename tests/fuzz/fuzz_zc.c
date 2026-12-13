/* A remote connection's compressed bytes (proto/zc.h): any bytes decompressed within a bound, nothing past it; and what a
 * compressor writes, flushed in pieces the input picks, decompresses to the same bytes. */
#include "proto/zc.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    yc_zc *z = yc_zc_decompressor();
    yc_buf out = { 0 };
    if (yc_zc_take(z, d, n, &out, 1u << 20) && out.len > (1u << 20)) abort();
    yc_buf_free(&out);
    yc_zc_free(z);

    yc_zc *c = yc_zc_compressor(), *dz = yc_zc_decompressor();
    yc_buf zbytes = { 0 }, back = { 0 };
    size_t step = n ? (size_t)(d[0] % 61) + 1 : 1;
    for (size_t at = 0; at < n; at += step) if (!yc_zc_put(c, d + at, n - at < step ? n - at : step, &zbytes)) abort();
    if (!yc_zc_take(dz, zbytes.p, zbytes.len, &back, n + 1)) abort();
    if (back.len != n || (n && memcmp(back.p, d, n))) abort();
    yc_buf_free(&zbytes); yc_buf_free(&back);
    yc_zc_free(c); yc_zc_free(dz);
    return 0;
}
