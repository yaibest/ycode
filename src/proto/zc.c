/* zc.h */
#include "proto/zc.h"
#include <stdlib.h>
#include <string.h>
#define ZSTD_STATIC_LINKING_ONLY
#include <zstd.h>

struct yc_zc { ZSTD_CCtx *c; ZSTD_DCtx *d; };

yc_zc *yc_zc_compressor(void) {
    yc_zc *z = calloc(1, sizeof *z);
    if (!z) abort();
    z->c = ZSTD_createCCtx();
    if (!z->c) abort();
    ZSTD_CCtx_setParameter(z->c, ZSTD_c_compressionLevel, ZC_LEVEL);
    ZSTD_CCtx_setParameter(z->c, ZSTD_c_windowLog, ZC_WINDOW_LOG);
    ZSTD_CCtx_setParameter(z->c, ZSTD_c_checksumFlag, 0);
    return z;
}

yc_zc *yc_zc_decompressor(void) {
    yc_zc *z = calloc(1, sizeof *z);
    if (!z) abort();
    z->d = ZSTD_createDCtx();
    if (!z->d) abort();
    ZSTD_DCtx_setParameter(z->d, ZSTD_d_windowLogMax, ZC_WINDOW_LOG);
    return z;
}

void yc_zc_free(yc_zc *z) {
    if (!z) return;
    ZSTD_freeCCtx(z->c);
    ZSTD_freeDCtx(z->d);
    free(z);
}

bool yc_zc_put(yc_zc *z, const void *data, size_t n, yc_buf *out) {
    ZSTD_inBuffer in = { data, n, 0 };
    char tmp[16384];
    for (;;) {
        ZSTD_outBuffer o = { tmp, sizeof tmp, 0 };
        size_t left = ZSTD_compressStream2(z->c, &o, &in, ZSTD_e_flush);
        if (ZSTD_isError(left)) return false;
        if (o.pos) yc_buf_append(out, tmp, o.pos);
        if (left == 0 && in.pos == in.size) return true;
    }
}

bool yc_zc_take(yc_zc *z, const void *data, size_t n, yc_buf *out, size_t max) {
    ZSTD_inBuffer in = { data, n, 0 };
    char tmp[65536];
    while (in.pos < in.size) {
        ZSTD_outBuffer o = { tmp, sizeof tmp, 0 };
        size_t r = ZSTD_decompressStream(z->d, &o, &in);
        if (ZSTD_isError(r)) return false;
        if (out->len + o.pos > max) return false;
        if (o.pos) yc_buf_append(out, tmp, o.pos);
        if (o.pos == sizeof tmp) continue;   /* (more may come out of what is in) */
    }
    for (;;) {   /* what the last input still holds */
        ZSTD_outBuffer o = { tmp, sizeof tmp, 0 };
        size_t r = ZSTD_decompressStream(z->d, &o, &in);
        if (ZSTD_isError(r)) return false;
        if (out->len + o.pos > max) return false;
        if (o.pos) yc_buf_append(out, tmp, o.pos);
        if (o.pos < sizeof tmp) return true;
    }
}

size_t yc_zc_memory(const yc_zc *z) { return z->c ? ZSTD_sizeof_CCtx(z->c) : ZSTD_sizeof_DCtx(z->d); }
