/* .xz unpacked in memory (unxz.h), with XZ Embedded's stream decoder: its dictionary allocated as the stream says, up to
 * YC_UNXZ_DICT_MAX; the output grown as it comes, never past max_out. */
#include "media/unxz.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#ifndef XZ_USE_CRC64
#define XZ_USE_CRC64   /* (as ycode_xz is built: CMakeLists.txt) */
#endif
#include "xz.h"

bool yc_unxz(const void *in, size_t n, size_t max_out, char **out, size_t *nout, const char **why) {
    *out = NULL;
    *nout = 0;
    static const char *const no_mem = "out of memory";
    xz_crc32_init();
    xz_crc64_init();
    struct xz_dec *d = xz_dec_init(XZ_DYNALLOC, YC_UNXZ_DICT_MAX);
    if (!d) { *why = no_mem; return false; }
    size_t cap = n * 3 + 4096 < max_out + 1 ? n * 3 + 4096 : max_out + 1;   /* (a guess; grown as it fills) */
    char *buf = malloc(cap + 1);
    if (!buf) { xz_dec_end(d); *why = no_mem; return false; }
    struct xz_buf b = { .in = in, .in_pos = 0, .in_size = n, .out = (uint8_t *)buf, .out_pos = 0, .out_size = cap };
    bool ok = false;
    *why = "not a whole .xz";
    for (;;) {
        enum xz_ret r = xz_dec_run(d, &b);
        if (r == XZ_STREAM_END) {
            /* another stream may follow (padding allowed): xz concatenates them */
            if (b.in_pos == b.in_size) { ok = true; break; }
            size_t pad = b.in_pos;
            while (pad < b.in_size && ((const uint8_t *)in)[pad] == 0) pad++;
            if (pad == b.in_size) { ok = (pad - b.in_pos) % 4 == 0; if (!ok) *why = "bad padding after the stream"; break; }
            xz_dec_reset(d);
            b.in_pos = pad;
            continue;
        }
        if (r == XZ_OK) {
            if (b.out_pos < b.out_size) {
                if (b.in_pos == b.in_size) break;   /* (cut short: more was wanted) */
                continue;
            }
            if (b.out_size > max_out) { *why = "larger than allowed"; break; }   /* (full at max_out + 1: past it) */
            size_t grow = b.out_size * 2 < max_out + 1 ? b.out_size * 2 : max_out + 1;
            char *nb = realloc(buf, grow + 1);
            if (!nb) { *why = no_mem; break; }
            buf = nb;
            b.out = (uint8_t *)buf;
            b.out_size = grow;
            continue;
        }
        *why = r == XZ_MEM_ERROR ? no_mem : r == XZ_MEMLIMIT_ERROR ? "a dictionary larger than allowed"
             : r == XZ_FORMAT_ERROR ? "not an .xz" : r == XZ_OPTIONS_ERROR ? "a filter this build does not know"
             : r == XZ_DATA_ERROR ? "damaged" : r == XZ_BUF_ERROR ? "cut short" : "not a whole .xz";
        break;
    }
    xz_dec_end(d);
    if (ok && b.out_pos > max_out) { ok = false; *why = "larger than allowed"; }
    if (!ok) { free(buf); return false; }
    buf[b.out_pos] = 0;
    *out = buf;
    *nout = b.out_pos;
    *why = NULL;
    return true;
}
