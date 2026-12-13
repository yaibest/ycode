/* Streaming zstd for a remote connection's frames (batch 9, docs/design/remote/transport.md "压缩"): one long-lived
 * context a direction, so the keys, paths and escape sequences that come again and again cost a few bytes; each frame
 * flushed as it is written (what was sent is all there for the other side to read). The window is ZC_WINDOW_LOG
 * (256 KB) both ways; the decompressing side refuses a larger one, and what comes out is bounded by the reader
 * (YC_WIRE_MAX a frame). Bytes that do not decompress end the connection. Decoding trusts nothing (fuzz_zc). */
#ifndef YC_ZC_H
#define YC_ZC_H
#include "base/util.h"
#include <stdbool.h>
#include <stddef.h>

#define ZC_WINDOW_LOG 18
#define ZC_LEVEL 1

typedef struct yc_zc yc_zc;
yc_zc *yc_zc_compressor(void);
yc_zc *yc_zc_decompressor(void);
void yc_zc_free(yc_zc *z);
/* n bytes compressed and flushed: the output appended to out. False: zstd failed (the connection ends) */
bool yc_zc_put(yc_zc *z, const void *data, size_t n, yc_buf *out);
/* n compressed bytes: what they decompress to appended to out (at most max bytes in out). False: not zstd's, too much */
bool yc_zc_take(yc_zc *z, const void *data, size_t n, yc_buf *out, size_t max);
size_t yc_zc_memory(const yc_zc *z);   /* the context's bytes (metrics) */

#endif
