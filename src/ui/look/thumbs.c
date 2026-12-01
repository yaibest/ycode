/* Thumbnails of pictures attached to a message (research/ycode-竞品差距与借鉴.html 7): only pasted ones,
 * whose PNG bytes the UI holds when they are pasted (it opens no file, R1). Decoded with Wuffs
 * (media/image.c, written for untrusted input), cropped to a square from the middle and box-filtered
 * to THUMB_SIDE pixels, so the texture is small whatever the screenshot was. Kept by path once the core
 * says where the picture went; at most THUMBS, the least recently used destroyed past them.
 * Decoding is on the UI thread at the paste (a big screenshot takes tens of ms): the same exception
 * as reading the clipboard there (CLAUDE.md). */
#include "ui/ui_internal.h"
#include "media/image.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define THUMB_SIDE 64   /* pixels: drawn at 24 points, sharp at 2x */
#define THUMBS 32       /* kept; past them the least recently used goes */

typedef struct { char path[1024]; int seq; cui_texture tex; uint64_t used; } thumb;
static thumb T[THUMBS];
static uint64_t clock_;

static uint8_t *alloc_px(void *u, size_t n) { (void)u; return malloc(n); }
static void release_px(void *u, uint8_t *p, size_t n) { (void)u; (void)n; free(p); }

/* the middle square of rgba (w x h), averaged down to side x side */
static void scale(const uint8_t *rgba, uint32_t w, uint32_t h, uint8_t *out, int side) {
    uint32_t sq = w < h ? w : h, x0 = (w - sq) / 2, y0 = (h - sq) / 2;
    for (int oy = 0; oy < side; oy++)
        for (int ox = 0; ox < side; ox++) {
            uint32_t ax = x0 + (uint32_t)((uint64_t)ox * sq / (uint32_t)side), bx = x0 + (uint32_t)((uint64_t)(ox + 1) * sq / (uint32_t)side);
            uint32_t ay = y0 + (uint32_t)((uint64_t)oy * sq / (uint32_t)side), by = y0 + (uint32_t)((uint64_t)(oy + 1) * sq / (uint32_t)side);
            if (bx <= ax) bx = ax + 1;
            if (by <= ay) by = ay + 1;
            uint64_t sum[4] = { 0 }, n = 0;
            for (uint32_t y = ay; y < by && y < h; y++)
                for (uint32_t x = ax; x < bx && x < w; x++, n++)
                    for (int c = 0; c < 4; c++) sum[c] += rgba[((size_t)y * w + x) * 4 + c];
            for (int c = 0; c < 4; c++) out[((size_t)oy * side + ox) * 4 + c] = (uint8_t)(n ? sum[c] / n : 0);
        }
}

static thumb *slot(cui_ctx *ui) {
    thumb *best = &T[0];
    for (int i = 0; i < THUMBS; i++) {
        if (!T[i].tex) return &T[i];
        if (T[i].used < best->used) best = &T[i];
    }
    cui_image_destroy(ui, best->tex);
    memset(best, 0, sizeof *best);
    return best;
}

/* a pasted picture, before the core has named its file: kept under the paste's seq */
void ui_thumb_paste(cui_ctx *ui, int seq, const unsigned char *png, size_t n) {
    yc_png_alloc a = { alloc_px, release_px, NULL };
    uint32_t w = 0, h = 0;
    uint8_t *px = NULL;
    size_t len = 0;
    if (!yc_decode_png(png, n, &a, &w, &h, &px, &len)) return;   /* not a PNG we take: the file icon stays */
    uint8_t thumb_px[THUMB_SIDE * THUMB_SIDE * 4];   /* (not "small": a Windows SDK macro) */
    scale(px, w, h, thumb_px, THUMB_SIDE);
    free(px);
    thumb *t = slot(ui);
    t->seq = seq;
    t->tex = cui_image_create(ui, THUMB_SIDE, THUMB_SIDE, thumb_px);
    t->used = ++clock_;
}

/* the core's answer: the paste's thumbnail now goes by the file's path */
void ui_thumb_named(int seq, const char *path) {
    for (int i = 0; i < THUMBS; i++)
        if (T[i].tex && T[i].seq == seq && !T[i].path[0]) { snprintf(T[i].path, sizeof T[i].path, "%s", path); T[i].seq = 0; return; }
}

/* the thumbnail for an attached file, 0 none */
cui_texture ui_thumb(const char *path) {
    if (!path) return 0;
    for (int i = 0; i < THUMBS; i++)
        if (T[i].tex && T[i].path[0] && !strcmp(T[i].path, path)) { T[i].used = ++clock_; return T[i].tex; }
    return 0;
}
