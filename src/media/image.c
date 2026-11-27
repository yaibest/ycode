#include "media/image.h"
#include <stdlib.h>
#include <string.h>

/* the modules libghostty-vt builds (its pkg/wuffs/build.zig), declarations only */
#define WUFFS_CONFIG__MODULES
#define WUFFS_CONFIG__MODULE__AUX__BASE
#define WUFFS_CONFIG__MODULE__AUX__IMAGE
#define WUFFS_CONFIG__MODULE__BASE
#define WUFFS_CONFIG__MODULE__ADLER32
#define WUFFS_CONFIG__MODULE__CRC32
#define WUFFS_CONFIG__MODULE__DEFLATE
#define WUFFS_CONFIG__MODULE__JPEG
#define WUFFS_CONFIG__MODULE__PNG
#define WUFFS_CONFIG__MODULE__ZLIB
#include "wuffs-v0.4.c"

/* one decoder's way through Wuffs: PNG's and JPEG's have the same calls */
#define YC_DECODE(name, kind)                                                                                                     \
    static bool name(const uint8_t *data, size_t len, const yc_png_alloc *a, uint32_t *w, uint32_t *h, uint8_t **out, size_t *out_len) { \
        size_t dsize = sizeof__wuffs_##kind##__decoder();                                                                         \
        wuffs_##kind##__decoder *dec = malloc(dsize);                                                                             \
        if (!dec) return false;                                                                                                   \
        bool ok = false;                                                                                                          \
        uint8_t *px = NULL, *work = NULL;                                                                                         \
        size_t n = 0;                                                                                                             \
        wuffs_base__status st = wuffs_##kind##__decoder__initialize(dec, dsize, WUFFS_VERSION, WUFFS_INITIALIZE__LEAVE_INTERNAL_BUFFERS_UNINITIALIZED); \
        if (!wuffs_base__status__is_ok(&st)) goto done;                                                                           \
        wuffs_base__io_buffer src = wuffs_base__ptr_u8__reader((uint8_t *)data, len, true);                                       \
        wuffs_base__image_config ic;                                                                                              \
        st = wuffs_##kind##__decoder__decode_image_config(dec, &ic, &src);                                                        \
        if (!wuffs_base__status__is_ok(&st)) goto done;                                                                           \
        uint32_t iw = wuffs_base__pixel_config__width(&ic.pixcfg), ih = wuffs_base__pixel_config__height(&ic.pixcfg);             \
        if (!iw || !ih || iw > YC_PNG_MAX_SIDE || ih > YC_PNG_MAX_SIDE || (uint64_t)iw * ih * 4 > YC_PNG_MAX_BYTES) goto done;     \
        wuffs_base__pixel_config__set(&ic.pixcfg, WUFFS_BASE__PIXEL_FORMAT__RGBA_NONPREMUL, WUFFS_BASE__PIXEL_SUBSAMPLING__NONE, iw, ih); \
        n = (size_t)iw * ih * 4;                                                                                                  \
        uint64_t wlen = wuffs_##kind##__decoder__workbuf_len(dec).max_incl;                                                       \
        if (wlen > YC_PNG_MAX_BYTES * 2u) goto done;                                                                              \
        work = malloc(wlen ? (size_t)wlen : 1);                                                                                   \
        px = a->alloc(a->u, n);                                                                                                   \
        if (!work || !px) goto done;                                                                                              \
        wuffs_base__pixel_buffer pb;                                                                                              \
        st = wuffs_base__pixel_buffer__set_from_slice(&pb, &ic.pixcfg, wuffs_base__make_slice_u8(px, n));                         \
        if (!wuffs_base__status__is_ok(&st)) goto done;                                                                           \
        st = wuffs_##kind##__decoder__decode_frame(dec, &pb, &src, WUFFS_BASE__PIXEL_BLEND__SRC, wuffs_base__make_slice_u8(work, (size_t)wlen), NULL); \
        if (!wuffs_base__status__is_ok(&st)) goto done;                                                                           \
        *w = iw; *h = ih; *out = px; *out_len = n;                                                                                \
        px = NULL; /* the caller's now */                                                                                         \
        ok = true;                                                                                                                \
    done:                                                                                                                         \
        if (px) a->release(a->u, px, n);                                                                                          \
        free(work);                                                                                                               \
        free(dec);                                                                                                                \
        return ok;                                                                                                                \
    }

YC_DECODE(decode_png, png)
YC_DECODE(decode_jpeg, jpeg)

bool yc_decode_png(const uint8_t *data, size_t len, const yc_png_alloc *a, uint32_t *w, uint32_t *h, uint8_t **out, size_t *out_len) {
    return decode_png(data, len, a, w, h, out, out_len);
}

static bool is_png(const uint8_t *d, size_t n) { return n >= 8 && !memcmp(d, "\x89PNG\r\n\x1a\n", 8); }
static bool is_jpeg(const uint8_t *d, size_t n) { return n >= 3 && d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF; }
bool yc_image_known(const uint8_t *data, size_t len) { return data && (is_png(data, len) || is_jpeg(data, len)); }

bool yc_decode_image(const uint8_t *data, size_t len, const yc_png_alloc *a, uint32_t *w, uint32_t *h, uint8_t **out, size_t *out_len) {
    if (!data) return false;
    if (is_png(data, len)) return decode_png(data, len, a, w, h, out, out_len);
    if (is_jpeg(data, len)) return decode_jpeg(data, len, a, w, h, out, out_len);
    return false;
}

uint8_t *yc_image_shrink(const uint8_t *rgba, uint32_t w, uint32_t h, uint32_t max_side, uint32_t *ow, uint32_t *oh) {
    if (!rgba || !w || !h || !max_side || (w <= max_side && h <= max_side)) return NULL;
    uint32_t nw = w >= h ? max_side : (uint32_t)((uint64_t)w * max_side / h), nh = w >= h ? (uint32_t)((uint64_t)h * max_side / w) : max_side;
    if (!nw) nw = 1;
    if (!nh) nh = 1;
    uint8_t *o = malloc((size_t)nw * nh * 4);
    if (!o) return NULL;
    for (uint32_t oy = 0; oy < nh; oy++) {   /* each output pixel: the mean of the input pixels it covers */
        uint32_t ay = (uint32_t)((uint64_t)oy * h / nh), by = (uint32_t)((uint64_t)(oy + 1) * h / nh);
        if (by <= ay) by = ay + 1;
        for (uint32_t ox = 0; ox < nw; ox++) {
            uint32_t ax = (uint32_t)((uint64_t)ox * w / nw), bx = (uint32_t)((uint64_t)(ox + 1) * w / nw);
            if (bx <= ax) bx = ax + 1;
            uint64_t sum[4] = { 0 }, cnt = 0;
            for (uint32_t y = ay; y < by && y < h; y++)
                for (uint32_t x = ax; x < bx && x < w; x++, cnt++) {
                    const uint8_t *p = rgba + ((size_t)y * w + x) * 4;
                    sum[0] += p[0]; sum[1] += p[1]; sum[2] += p[2]; sum[3] += p[3];
                }
            uint8_t *q = o + ((size_t)oy * nw + ox) * 4;
            for (int c = 0; c < 4; c++) q[c] = (uint8_t)(cnt ? sum[c] / cnt : 0);
        }
    }
    *ow = nw;
    *oh = nh;
    return o;
}
