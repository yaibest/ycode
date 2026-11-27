/* Mermaid mind maps from untrusted Markdown (diagram/mindmap.c): any bytes parse within the bounds,
 * every node's parent comes before it and is one level up, texts stay in the map's own text, and the
 * layout's boxes are inside the map and do not overlap. */
#include "diagram/mindmap.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void measure(void *u, const char *t, int len, int depth, float *w, float *h) {
    (void)u;
    int lines = 1, cur = 0, widest = 0;
    for (int i = 0; i < len; i++) { if (t[i] == '\n') { lines++; cur = 0; } else if (++cur > widest) widest = cur; }
    *w = (float)(widest % 64) * (depth == 0 ? 9 : 7);   /* bounded, so a long text does not make huge numbers */
    *h = (float)(lines % 16 + 1) * 17;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    static yc_mindmap m;
    if (!yc_mindmap_parse((const char *)data, size, &m)) return 0;
    if (m.count < 1 || m.count > YC_MM_NODES || m.used > YC_MM_TEXT) abort();
    for (int i = 0; i < m.count; i++) {
        const yc_mm_node *n = &m.n[i];
        if (i == 0 ? n->parent != -1 : (n->parent < 0 || n->parent >= i)) abort();
        if (i && n->depth != m.n[n->parent].depth + 1) abort();
        if (n->depth > YC_MM_DEPTH || n->len < 0) abort();
        if (n->len && (n->text < m.text || n->text + n->len > m.text + m.used)) abort();
    }
    yc_mindmap_layout(&m, measure, NULL, 36, 10);
    for (int i = 0; i < m.count; i++) {
        const yc_mm_node *a = &m.n[i];
        if (a->x < -0.5f || a->y < -0.5f || a->x + a->w > m.width + 0.5f || a->y + a->h > m.height + 0.5f) abort();
        for (int j = i + 1; j < m.count; j++) {
            const yc_mm_node *b = &m.n[j];
            if (a->x < b->x + b->w - 0.5f && b->x < a->x + a->w - 0.5f && a->y < b->y + b->h - 0.5f && b->y < a->y + a->h - 0.5f) abort();
        }
    }
    return 0;
}
