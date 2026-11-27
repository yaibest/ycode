#include "ui/term/png.h"
#include <stdlib.h>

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

bool yc_decode_png(const uint8_t *data, size_t len, const yc_png_alloc *a, uint32_t *w, uint32_t *h, uint8_t **out, size_t *out_len) {
    size_t dsize = sizeof__wuffs_png__decoder();
    wuffs_png__decoder *dec = malloc(dsize);
    if (!dec) return false;
    bool ok = false;
    uint8_t *px = NULL, *work = NULL;
    size_t n = 0;
    wuffs_base__status st = wuffs_png__decoder__initialize(dec, dsize, WUFFS_VERSION, WUFFS_INITIALIZE__LEAVE_INTERNAL_BUFFERS_UNINITIALIZED);
    if (!wuffs_base__status__is_ok(&st)) goto done;
    wuffs_base__io_buffer src = wuffs_base__ptr_u8__reader((uint8_t *)data, len, true);
    wuffs_base__image_config ic;
    st = wuffs_png__decoder__decode_image_config(dec, &ic, &src);
    if (!wuffs_base__status__is_ok(&st)) goto done;
    uint32_t iw = wuffs_base__pixel_config__width(&ic.pixcfg), ih = wuffs_base__pixel_config__height(&ic.pixcfg);
    if (!iw || !ih || iw > YC_PNG_MAX_SIDE || ih > YC_PNG_MAX_SIDE || (uint64_t)iw * ih * 4 > YC_PNG_MAX_BYTES) goto done;
    wuffs_base__pixel_config__set(&ic.pixcfg, WUFFS_BASE__PIXEL_FORMAT__RGBA_NONPREMUL, WUFFS_BASE__PIXEL_SUBSAMPLING__NONE, iw, ih);
    n = (size_t)iw * ih * 4;
    uint64_t wlen = wuffs_png__decoder__workbuf_len(dec).max_incl;
    if (wlen > YC_PNG_MAX_BYTES * 2u) goto done;
    work = malloc(wlen ? (size_t)wlen : 1);
    px = a->alloc(a->u, n);
    if (!work || !px) goto done;
    wuffs_base__pixel_buffer pb;
    st = wuffs_base__pixel_buffer__set_from_slice(&pb, &ic.pixcfg, wuffs_base__make_slice_u8(px, n));
    if (!wuffs_base__status__is_ok(&st)) goto done;
    st = wuffs_png__decoder__decode_frame(dec, &pb, &src, WUFFS_BASE__PIXEL_BLEND__SRC, wuffs_base__make_slice_u8(work, (size_t)wlen), NULL);
    if (!wuffs_base__status__is_ok(&st)) goto done;
    *w = iw; *h = ih; *out = px; *out_len = n;
    px = NULL;   /* the caller's now */
    ok = true;
done:
    if (px) a->release(a->u, px, n);
    free(work);
    free(dec);
    return ok;
}
