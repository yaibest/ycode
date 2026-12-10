/* The marks' polygons filled into a coverage mask (see brandicons.h). Scanlines: each pixel row is sampled
 * at SUB heights; at each, the edges' crossings are sorted and the spans inside (even-odd or nonzero, as the
 * mark says) add to the row, their ends by the fraction of the pixel they cover. Bounded: YC_BRAND_MAX_EDGES
 * edges, YC_BRAND_MAX_PX pixels a side; the buffers are the caller's mask and this file's statics' size. */
#include "base/util.h"
#include "ui/look/brandicons.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define SUB 8   /* sub-scanlines a pixel row */

typedef struct { float x0, y0, x1, y1; int dir; } edge;
typedef struct { float x; int dir; } crossing;

const yc_brand_icon *yc_brand_find(const char *name) {
    for (int i = 0; name && i < YC_BRAND_ICON_COUNT; i++)
        if (!strcmp(YC_BRAND_ICONS[i].name, name)) return &YC_BRAND_ICONS[i];
    return NULL;
}

static bool has(const char *s, const char *what) { return s && strstr(s, what) != NULL; }

const yc_brand_icon *yc_brand_for(const char *s) {
    if (!s || !*s) return NULL;
    if (has(s, "claude") || has(s, "anthropic") || has(s, "opus") || has(s, "sonnet") || has(s, "haiku")) return yc_brand_find("claude");
    if (has(s, "codex") || has(s, "gpt") || has(s, "openai") || (s[0] == 'o' && s[1] >= '1' && s[1] <= '9')) return yc_brand_find("openai");
    if (has(s, "antigravity") || !strcmp(s, "agy")) return yc_brand_find("antigravity");
    if (has(s, "gemini")) return yc_brand_find("gemini");
    if (has(s, "qwen")) return yc_brand_find("qwen");
    if (has(s, "cursor")) return yc_brand_find("cursor");
    if (has(s, "copilot")) return yc_brand_find("githubcopilot");
    if (has(s, "grok")) return yc_brand_find("grok");
    if (has(s, "opencode")) return yc_brand_find("opencode");
    if (has(s, "deepseek")) return yc_brand_find("deepseek");
    return NULL;
}

static int by_x(const void *a, const void *b) {
    float d = ((const crossing *)a)->x - ((const crossing *)b)->x;
    return d < 0 ? -1 : d > 0;
}

/* a span [a, b) of one sub-scanline into the row's coverage (per pixel: the length inside it) */
static void add_span(float *row, int px, float a, float b) {
    if (b <= 0 || a >= (float)px || b <= a) return;
    if (a < 0) a = 0;
    if (b > (float)px) b = (float)px;
    int ia = (int)a, ib = (int)b;
    if (ia == ib) { row[ia] += b - a; return; }
    row[ia] += (float)(ia + 1) - a;
    for (int i = ia + 1; i < ib && i < px; i++) row[i] += 1;
    if (ib < px) row[ib] += b - (float)ib;
}

bool yc_brand_mask(const yc_brand_icon *icon, int px, uint8_t *cov) {
    static edge edges[YC_BRAND_MAX_EDGES];
    static crossing xs[YC_BRAND_MAX_EDGES];
    static float row[YC_BRAND_MAX_PX];
    if (!icon || px < 1 || px > YC_BRAND_MAX_PX || !cov) return false;
    memset(cov, 0, (size_t)px * (size_t)px);
    int ne = 0, at = 0;
    float k = (float)px / 65535.0f;
    for (int c = 0; c < icon->contours; c++) {
        int n = icon->lengths[c];
        for (int i = 0; i < n; i++) {
            const uint16_t *p = &icon->points[(at + i) * 2], *q = &icon->points[(at + (i + 1) % n) * 2];
            float y0 = p[1] * k, y1 = q[1] * k;
            if (y0 == y1) continue;   /* flat: no crossing */
            if (ne == YC_BRAND_MAX_EDGES) return false;
            edge *e = &edges[ne++];
            e->dir = y1 > y0 ? 1 : -1;
            if (y1 > y0) { e->x0 = p[0] * k; e->y0 = y0; e->x1 = q[0] * k; e->y1 = y1; }
            else { e->x0 = q[0] * k; e->y0 = y1; e->x1 = p[0] * k; e->y1 = y0; }
        }
        at += n;
    }
    for (int y = 0; y < px; y++) {
        memset(row, 0, sizeof row[0] * (size_t)px);
        for (int s = 0; s < SUB; s++) {
            float sy = (float)y + ((float)s + 0.5f) / SUB;
            int nx = 0;
            for (int i = 0; i < ne; i++) {
                const edge *e = &edges[i];
                if (sy < e->y0 || sy >= e->y1) continue;
                xs[nx].x = e->x0 + (e->x1 - e->x0) * (sy - e->y0) / (e->y1 - e->y0);
                xs[nx++].dir = e->dir;
            }
            if (nx < 2) continue;
            yc_qsort(xs, (size_t)nx, sizeof xs[0], by_x);
            int wind = 0;
            for (int i = 0; i + 1 < nx; i++) {
                wind += icon->evenodd ? 1 : xs[i].dir;
                bool inside = icon->evenodd ? (wind & 1) : wind != 0;
                if (inside) add_span(row, px, xs[i].x, xs[i + 1].x);
            }
        }
        for (int x = 0; x < px; x++) {
            float v = row[x] / SUB;
            cov[(size_t)y * (size_t)px + (size_t)x] = (uint8_t)(v >= 1 ? 255 : v <= 0 ? 0 : (int)(v * 255.0f + 0.5f));
        }
    }
    return true;
}
