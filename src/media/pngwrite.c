/* A picture as PNG bytes (F12: one too large shrunk before it goes to an agent): stb_image_write (public domain,
 * vendored with CUI in third_party/cui/third_party), its functions made static here so CUI's own copy does not clash.
 * Pure: in memory, no files. */
#include "media/image.h"
#include <stdlib.h>
#include <string.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#define STBI_WRITE_NO_STDIO
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include "stb_image_write.h"
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

typedef struct { uint8_t *p; size_t n, cap; bool failed; } png_mem;

static void put(void *ctx, void *data, int size) {
    png_mem *m = ctx;
    if (m->failed || size <= 0) return;
    if (m->n + (size_t)size > m->cap) {
        size_t cap = m->cap ? m->cap * 2 : 65536;
        while (cap < m->n + (size_t)size) cap *= 2;
        uint8_t *p = realloc(m->p, cap);
        if (!p) { m->failed = true; return; }
        m->p = p;
        m->cap = cap;
    }
    memcpy(m->p + m->n, data, (size_t)size);
    m->n += (size_t)size;
}

uint8_t *yc_png_encode(const uint8_t *rgba, uint32_t w, uint32_t h, size_t *len) {
    png_mem m = { 0 };
    *len = 0;
    if (!rgba || !w || !h || w > YC_PNG_MAX_SIDE || h > YC_PNG_MAX_SIDE) return NULL;
    if (!stbi_write_png_to_func(put, &m, (int)w, (int)h, 4, rgba, (int)w * 4) || m.failed) { free(m.p); return NULL; }
    *len = m.n;
    return m.p;
}
