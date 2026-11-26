/* Decoding PNG images from untrusted sources (Kitty images in terminal
 * output) with Wuffs, a decoder written to be memory safe, the same on every
 * platform. The implementation is the one inside libghostty-vt.a. */
#ifndef YC_PNG_H
#define YC_PNG_H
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

#endif
