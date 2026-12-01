/* Decoding pictures from untrusted sources (Kitty images in terminal output, pictures in a Markdown
 * file, pasted screenshots) with Wuffs, a decoder written to be memory safe, the same on every
 * platform. The implementation is the one inside libghostty-vt.a (PNG and JPEG are built there).
 * A pure library (media layer): no files, no threads; the core and the UI both use it. */
#ifndef YC_MEDIA_IMAGE_H
#define YC_MEDIA_IMAGE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define YC_PNG_MAX_SIDE 8192             /* larger images are refused rather than decoded */
#define YC_PNG_MAX_BYTES (64u << 20)     /* decoded RGBA */

typedef struct {
    uint8_t *(*alloc)(void *u, size_t len);           /* the buffer the caller keeps */
    void (*release)(void *u, uint8_t *p, size_t len); /* gives it back when decoding fails */
    void *u;
} yc_png_alloc;

/* RGBA8 with straight alpha, rows top to bottom, no padding. */
bool yc_decode_png(const uint8_t *data, size_t len, const yc_png_alloc *a, uint32_t *w, uint32_t *h, uint8_t **out, size_t *out_len);
/* PNG or JPEG, told by their first bytes; false for anything else, a broken one or one too large */
bool yc_decode_image(const uint8_t *data, size_t len, const yc_png_alloc *a, uint32_t *w, uint32_t *h, uint8_t **out, size_t *out_len);
bool yc_image_known(const uint8_t *data, size_t len);   /* a PNG or a JPEG by its first bytes */

/* rgba (w x h) averaged down so its longer side is at most max_side, the shape kept: malloc'd, its size
 * in *ow, *oh; NULL when it is that small already */
uint8_t *yc_image_shrink(const uint8_t *rgba, uint32_t w, uint32_t h, uint32_t max_side, uint32_t *ow, uint32_t *oh);

/* pngwrite.c (F12): RGBA8 (w x h, no padding) as PNG bytes, malloc'd, *len their count; NULL on failure */
uint8_t *yc_png_encode(const uint8_t *rgba, uint32_t w, uint32_t h, size_t *len);

#endif
