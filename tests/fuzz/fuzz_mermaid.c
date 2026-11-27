/* Mermaid diagrams from untrusted Markdown (diagram/mermaid.c and every kind): byte 0 picks a kind's
 * header put before the rest (or none: the input's own), and whatever it is the scene stays within its
 * pools, every number is finite, every box is inside the scene and every line's points are its own. */
#include "diagram/mermaid.h"
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void measure(void *u, const char *t, int len, int role, float wrap, float *w, float *h) {
    (void)u; (void)role;
    int lines = 1, cur = 0, widest = 0;
    for (int i = 0; i < len; i++) { if (t[i] == '\n') { lines++; cur = 0; } else if (++cur > widest) widest = cur; }
    *w = (float)(widest % 300) * 7;
    if (wrap > 0 && *w > wrap) *w = wrap;
    *h = (float)(lines % 40 + 1) * 17;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    static yc_dscene s;
    static char buf[1 << 17];
    static const char *const HEAD[] = { "", "flowchart TD\n", "graph LR\n", "sequenceDiagram\n", "classDiagram\n", "stateDiagram-v2\n", "erDiagram\n",
                                        "gantt\n", "pie\n", "journey\n", "timeline\n", "gitGraph\n", "mindmap\n", "flowchart BT\n", "flowchart RL\n" };
    if (size < 1) return 0;
    const char *h = HEAD[data[0] % (sizeof HEAD / sizeof HEAD[0])];
    size_t hn = strlen(h), n = size - 1 < sizeof buf - hn ? size - 1 : sizeof buf - hn;
    memcpy(buf, h, hn);
    memcpy(buf + hn, data + 1, n);
    if (!yc_mermaid_build(buf, hn + n, measure, NULL, &s)) return 0;
    if (s.n < 0 || s.n > YC_DS_ITEMS || s.npt < 0 || s.npt > YC_DS_POINTS || s.ntext > YC_DS_TEXT) abort();
    if (!isfinite(s.width) || !isfinite(s.height) || s.width <= 0) abort();
    for (int i = 0; i < s.n; i++) {
        const yc_ditem *it = &s.item[i];
        if (!isfinite(it->x) || !isfinite(it->y) || !isfinite(it->w) || !isfinite(it->h) || it->w < 0 || it->h < 0) abort();
        if (it->text >= 0 && (it->len < 0 || (size_t)it->text + (size_t)it->len > s.ntext)) abort();
        if (it->kind == YC_DI_BOX && (it->x < -1 || it->y < -1 || it->x + it->w > s.width + 1 || it->y + it->h > s.height + 1)) abort();
        if (it->kind == YC_DI_LINE) {
            if (it->pts < 0 || it->npts < 2 || it->pts + it->npts > s.npt) abort();
            for (int k = 0; k < it->npts * 2; k++) if (!isfinite(s.pt[(it->pts) * 2 + k])) abort();
        }
    }
    return 0;
}
