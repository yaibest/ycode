#include "diagram/scene.h"
#include <math.h>
#include <string.h>

void yc_ds_init(yc_dscene *s) { s->n = 0; s->npt = 0; s->ntext = 0; s->width = s->height = 0; s->cut = false; }

int yc_ds_text_keep(yc_dscene *s, const char *t, int n) {
    if (!t || n <= 0) return -1;
    if (s->ntext + (size_t)n > YC_DS_TEXT) { s->cut = true; return -1; }
    memcpy(s->text + s->ntext, t, (size_t)n);
    int at = (int)s->ntext;
    s->ntext += (size_t)n;
    return at;
}

static yc_ditem *add(yc_dscene *s, int kind) {
    if (s->n == YC_DS_ITEMS) { s->cut = true; return NULL; }
    yc_ditem *it = &s->item[s->n++];
    memset(it, 0, sizeof *it);
    it->kind = (uint8_t)kind;
    it->text = -1;
    it->pts = -1;
    return it;
}

static float fin(float v) { return isfinite(v) ? v : 0; }

int yc_ds_box(yc_dscene *s, int shape, float x, float y, float w, float h, int fill, int stroke, const char *t, int n, int role, float wrap) {
    yc_ditem *it = add(s, YC_DI_BOX);
    if (!it) return -1;
    it->shape = (uint8_t)shape; it->fill = (uint8_t)fill; it->stroke = (uint8_t)stroke; it->role = (uint8_t)role; it->align = YC_DA_CENTER;
    it->x = fin(x); it->y = fin(y); it->w = fin(w) > 0 ? fin(w) : 0; it->h = fin(h) > 0 ? fin(h) : 0;
    it->wrap = wrap;
    it->text = yc_ds_text_keep(s, t, n);
    it->len = it->text >= 0 ? n : 0;
    return (int)(it - s->item);
}

int yc_ds_text(yc_dscene *s, float x, float y, float w, float h, const char *t, int n, int role, int align, int color) {
    if (!t || n <= 0) return -1;
    yc_ditem *it = add(s, YC_DI_TEXT);
    if (!it) return -1;
    it->x = fin(x); it->y = fin(y); it->w = fin(w) > 0 ? fin(w) : 0; it->h = fin(h) > 0 ? fin(h) : 0;
    it->role = (uint8_t)role; it->align = (uint8_t)align; it->stroke = (uint8_t)color;
    it->text = yc_ds_text_keep(s, t, n);
    it->len = it->text >= 0 ? n : 0;
    return (int)(it - s->item);
}

int yc_ds_line(yc_dscene *s, const float *xy, int npts, int color, bool dashed, bool thick, int end0, int end1, int curve) {
    if (npts < 2) return -1;
    if (s->npt + npts > YC_DS_POINTS) { s->cut = true; return -1; }
    yc_ditem *it = add(s, YC_DI_LINE);
    if (!it) return -1;
    it->stroke = (uint8_t)color; it->dashed = dashed; it->thick = thick; it->end0 = (uint8_t)end0; it->end1 = (uint8_t)end1; it->curve = (uint8_t)(curve == 2 && npts != 4 ? 1 : curve);
    it->pts = s->npt;
    it->npts = npts;
    for (int k = 0; k < npts * 2; k++) s->pt[s->npt * 2 + k] = fin(xy[k]);
    s->npt += npts;
    return (int)(it - s->item);
}

int yc_ds_wedge(yc_dscene *s, float cx, float cy, float r, float a0, float a1, int fill) {
    yc_ditem *it = add(s, YC_DI_WEDGE);
    if (!it) return -1;
    it->x = fin(cx); it->y = fin(cy); it->w = fin(r) > 0 ? fin(r) : 0; it->a0 = fin(a0); it->a1 = fin(a1); it->fill = (uint8_t)fill;
    return (int)(it - s->item);
}

void yc_ds_finish(yc_dscene *s, float margin) {
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
#define GROW(ax, ay, bx, by) do { if ((ax) < x0) x0 = (ax); if ((ay) < y0) y0 = (ay); if ((bx) > x1) x1 = (bx); if ((by) > y1) y1 = (by); } while (0)
    for (int i = 0; i < s->n; i++) {
        const yc_ditem *it = &s->item[i];
        if (it->kind == YC_DI_LINE) for (int k = 0; k < it->npts; k++) { float px = s->pt[(it->pts + k) * 2], py = s->pt[(it->pts + k) * 2 + 1]; GROW(px - 8, py - 8, px + 8, py + 8); }
        else if (it->kind == YC_DI_WEDGE) GROW(it->x - it->w, it->y - it->w, it->x + it->w, it->y + it->w);
        else GROW(it->x, it->y, it->x + it->w, it->y + it->h);
    }
#undef GROW
    if (x0 > x1) { s->width = s->height = 0; return; }
    float dx = margin - x0, dy = margin - y0;
    for (int i = 0; i < s->n; i++) { s->item[i].x += dx; s->item[i].y += dy; }
    for (int k = 0; k < s->npt; k++) { s->pt[k * 2] += dx; s->pt[k * 2 + 1] += dy; }
    s->width = x1 - x0 + 2 * margin;
    s->height = y1 - y0 + 2 * margin;
}
