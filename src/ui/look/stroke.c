/* The stroke rasterizer under the line icons. See icons.h.
 *
 * Translated from Winc (https://github.com/DEEIX-AI/Winc), crates/winc-render/src/draw/canvas.rs
 * (Stroke, Prepared::distance, StrokeRaster), Apache-2.0. Modified: C; every
 * pixel of the area is measured (Winc skips those no shape can reach, with the
 * same result). No CUI here, so the unit tests use it. */
#include "ui/look/icons.h"
#include <math.h>
#include <stdlib.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define TAU_F ((float)(2 * M_PI))

static void shape_bounds(const yc_stroke *s, float *l, float *t, float *r, float *b) {
    if (s->kind == YC_STROKE_LINE) {
        *l = fminf(s->v[0], s->v[2]); *t = fminf(s->v[1], s->v[3]);
        *r = fmaxf(s->v[0], s->v[2]); *b = fmaxf(s->v[1], s->v[3]);
    } else {
        *l = s->v[0] - s->v[2]; *t = s->v[1] - s->v[2];
        *r = s->v[0] + s->v[2]; *b = s->v[1] + s->v[2];
    }
}

static yc_irect pixel_area(const yc_stroke *s, float half, float scale) {
    float l, t, r, b;
    shape_bounds(s, &l, &t, &r, &b);
    yc_irect a = { (int)floorf(l * scale - half - 1.0f), (int)floorf(t * scale - half - 1.0f),
                   (int)ceilf(r * scale + half + 1.0f), (int)ceilf(b * scale + half + 1.0f) };
    return a;
}

bool yc_stroke_area(const yc_stroke *s, int n, float width, float scale, yc_irect *out) {
    if (n <= 0) return false;
    float half = width * scale / 2.0f;
    yc_irect a = pixel_area(&s[0], half, scale);
    for (int i = 1; i < n; i++) {
        yc_irect b = pixel_area(&s[i], half, scale);
        if (b.x0 < a.x0) a.x0 = b.x0;
        if (b.y0 < a.y0) a.y0 = b.y0;
        if (b.x1 > a.x1) a.x1 = b.x1;
        if (b.y1 > a.y1) a.y1 = b.y1;
    }
    *out = a;
    return true;
}

/* distance from (px, py) to the shape's center line, logical points */
static float shape_distance(const yc_stroke *s, float px, float py) {
    const float *v = s->v;
    switch (s->kind) {
    case YC_STROKE_LINE: {
        float dx = v[2] - v[0], dy = v[3] - v[1], len2 = dx * dx + dy * dy;
        float t = len2 > 0 ? ((px - v[0]) * dx + (py - v[1]) * dy) / len2 : 0;
        t = t < 0 ? 0 : t > 1 ? 1 : t;
        return hypotf(px - v[0] - t * dx, py - v[1] - t * dy);
    }
    case YC_STROKE_CIRCLE: return fabsf(hypotf(px - v[0], py - v[1]) - v[2]);
    case YC_STROKE_ARC: {
        float a = atan2f(py - v[1], px - v[0]), from = v[3], to = v[4];
        /* atan2 is in -pi..pi and the arc may reach past it (0 to 1.75 pi): try a turn either way */
        bool on = (a - TAU_F >= from && a - TAU_F <= to) || (a >= from && a <= to) || (a + TAU_F >= from && a + TAU_F <= to);
        if (on) return fabsf(hypotf(px - v[0], py - v[1]) - v[2]);
        float e0 = hypotf(px - v[0] - v[2] * cosf(from), py - v[1] - v[2] * sinf(from));
        float e1 = hypotf(px - v[0] - v[2] * cosf(to), py - v[1] - v[2] * sinf(to));
        return fminf(e0, e1);
    }
    }
    return 1e9f;
}

void yc_stroke_mask(const yc_stroke *s, int n, float width, float scale, yc_irect area, uint8_t *out) {
    float half = width * scale / 2.0f;
    yc_irect *areas = malloc(sizeof *areas * (size_t)(n > 0 ? n : 1));
    for (int i = 0; i < n; i++) areas[i] = pixel_area(&s[i], half, scale);
    int w = area.x1 - area.x0;
    for (int y = area.y0; y < area.y1; y++) {
        float py = ((float)y + 0.5f) / scale;
        for (int x = area.x0; x < area.x1; x++) {
            float px = ((float)x + 0.5f) / scale, d = 3.4e38f;
            /* only the shapes whose area holds the pixel: the others are farther than a half width and a pixel */
            for (int i = 0; i < n; i++) {
                const yc_irect *a = &areas[i];
                if (y < a->y0 || y >= a->y1 || x < a->x0 || x >= a->x1) continue;
                float di = shape_distance(&s[i], px, py);
                if (di < d) d = di;
            }
            float c = half + 0.5f - d * scale;
            c = c < 0 ? 0 : c > 1 ? 1 : c;
            out[(size_t)(y - area.y0) * (size_t)w + (size_t)(x - area.x0)] = (uint8_t)(uint32_t)(c * 255.0f);
        }
    }
    free(areas);
}

