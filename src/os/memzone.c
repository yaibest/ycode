/* memzone.h: a block's header says how it was taken (mapped or malloc'd) and how big it is */
#include "os/memzone.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define MAGIC_MAP 0x6d617070u
#define MAGIC_HEAP 0x68656170u

typedef struct { size_t size, total; uint32_t magic, pad; uint64_t align; } head;   /* 32 bytes: blocks stay 16 aligned */

struct yc_mzone { size_t mapped; };

yc_mzone *yc_mzone_new(void) {
    yc_mzone *z = calloc(1, sizeof *z);
    if (!z) abort();
    return z;
}

void *yc_mzone_alloc(yc_mzone *z, size_t n) {
    if (n > SIZE_MAX - sizeof(head) - 65536) return NULL;
    head *h;
    if (n >= YC_MZONE_BIG) {
        size_t total = (n + sizeof(head) + 4095) & ~(size_t)4095;
        h = yc_mzone_map(total);
        if (!h) return NULL;
        h->magic = MAGIC_MAP;
        h->total = total;
        z->mapped += total;
    } else {
        h = malloc(sizeof(head) + (n ? n : 1));
        if (!h) return NULL;
        h->magic = MAGIC_HEAP;
        h->total = 0;
    }
    h->size = n;
    return h + 1;
}

void yc_mzone_free(yc_mzone *z, void *p) {
    if (!p) return;
    head *h = (head *)p - 1;
    if (h->magic == MAGIC_MAP) {
        z->mapped -= h->total;
        yc_mzone_unmap(h, h->total);
    } else free(h);
}

void *yc_mzone_realloc(yc_mzone *z, void *p, size_t n) {
    if (!p) return yc_mzone_alloc(z, n);
    head *h = (head *)p - 1;
    if (h->magic == MAGIC_HEAP && n < YC_MZONE_BIG) {   /* stays small */
        head *g = realloc(h, sizeof(head) + (n ? n : 1));
        if (!g) return NULL;
        g->size = n;
        return g + 1;
    }
    if (h->magic == MAGIC_MAP && n >= YC_MZONE_BIG && n + sizeof(head) <= h->total) { h->size = n; return p; }   /* fits its pages */
    void *q = yc_mzone_alloc(z, n);
    if (!q) return NULL;
    memcpy(q, p, h->size < n ? h->size : n);
    yc_mzone_free(z, p);
    return q;
}

size_t yc_mzone_mapped(const yc_mzone *z) { return z ? z->mapped : 0; }

void yc_mzone_destroy(yc_mzone *z) {
    free(z);
    yc_mem_trim();
}
