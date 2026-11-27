/* Pictures from untrusted files (media/image.c: Wuffs's PNG and JPEG, then scaled down, as the core's
 * RK_IMAGE does) and a Markdown file's links to them (base/util.c yc_path_resolve). Byte 0 picks: even,
 * the rest is a picture; odd, it is "dir \n link". A decoded picture has the size it says; a scaled one
 * is within the side asked; a resolved link stays in the folder (no "..", no leading /, no NUL). */
#include "media/image.h"
#include "base/util.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static uint8_t *px_alloc(void *u, size_t n) { (void)u; return malloc(n); }
static void px_release(void *u, uint8_t *p, size_t n) { (void)u; (void)n; free(p); }

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size < 1) return 0;
    if (!(data[0] & 1)) {
        yc_png_alloc a = { px_alloc, px_release, NULL };
        uint32_t w = 0, h = 0;
        uint8_t *px = NULL;
        size_t len = 0;
        if (yc_decode_image(data + 1, size - 1, &a, &w, &h, &px, &len)) {
            if (!px || len != (size_t)w * h * 4 || !w || !h) abort();
            uint32_t sw = 0, sh = 0, side = 1 + data[0] / 2;
            uint8_t *small = yc_image_shrink(px, w, h, side, &sw, &sh);
            if (small && (sw > side || sh > side || !sw || !sh)) abort();
            free(small);
            free(px);
        } else if (px) abort();
        return 0;
    }
    const uint8_t *nl = memchr(data + 1, '\n', size - 1);
    size_t dn = nl ? (size_t)(nl - (data + 1)) : 0;
    char dir[256];
    if (dn >= sizeof dir) return 0;
    memcpy(dir, data + 1, dn);
    dir[dn] = 0;
    if (memchr(dir, 0, dn)) return 0;
    const char *src = nl ? (const char *)nl + 1 : (const char *)data + 1;
    size_t sn = size - (size_t)((const uint8_t *)src - data);
    char out[512];
    if (yc_path_resolve(dir, src, sn, out, sizeof out)) {
        size_t on = strlen(out);
        if (!on || out[0] == '/' || on >= sizeof out) abort();
        for (const char *p = out; *p; p++)
            if (p[0] == '.' && p[1] == '.' && (p == out || p[-1] == '/') && (p[2] == '/' || !p[2])) abort();   /* never up and out */
    }
    return 0;
}
