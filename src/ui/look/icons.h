/* Line icons drawn in code, and the stroke rasterizer under them.
 *
 * Translated from Winc (https://github.com/DEEIX-AI/Winc), crates/winc-render/src/draw/canvas.rs
 * (Stroke, StrokeRaster: coverage from each pixel center's distance to the
 * nearest shape, `clamp(half + 0.5 - d) * 255`), crates/winc-render/src/cache.rs
 * (masks kept per shape set) and crates/winc-app/src/icons.rs (the icons),
 * Apache-2.0. The coverage is computed the same way, so the icons match
 * Winc's pixels. */
#ifndef YC_ICONS_H
#define YC_ICONS_H

#include <stdbool.h>
#include <stdint.h>

typedef enum { YC_STROKE_LINE, YC_STROKE_CIRCLE, YC_STROKE_ARC } yc_stroke_kind;

/* Line: x0 y0 x1 y1 (round ends). Circle: cx cy r. Arc: cx cy r from to
 * (radians, from < to, 0 points right, y grows down; round ends). Logical points. */
typedef struct { yc_stroke_kind kind; float v[5]; } yc_stroke;

typedef struct { int x0, y0, x1, y1; } yc_irect;   /* physical pixels, right and bottom exclusive */

/* The pixels a stroke set may cover at `width` (logical) and `scale`. False when n is 0. */
bool yc_stroke_area(const yc_stroke *s, int n, float width, float scale, yc_irect *out);
/* Coverage 0..255 of every pixel of `area`, row by row (w * h bytes). */
void yc_stroke_mask(const yc_stroke *s, int n, float width, float scale, yc_irect area, uint8_t *out);

/* Winc's stroke widths */
#define YC_STROKE_W 1.25f        /* every line icon: no gaps in round ends at 1x and 2x */
#define YC_CHEVRON_W 1.2f        /* arrows have two strokes and look heavier */

#endif
