/* Charts (kit.h, docs/design/product/usage.md Q10): a figure's tile, stacked bars with a rate over them, a calendar's
 * heat map, a meter. Painted in a canvas from the theme's colors; the data is the caller's, kept between frames (it
 * parses its answer once a version), and only pointed to: a chart draws as many marks as it has buckets or days,
 * never more. Heights move to new values (cui_animate) rather than jumping. */
#include "ui/kit/kit.h"
#include "ui/ui_internal.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define AXIS_H 18.0f      /* the labels under the bars */
#define PLOT_TOP 16.0f    /* room for the scale's top label */
#define BAR_GAP 0.22f     /* of a bucket's width, between bars */
#define CELL_GAP 2.0f

yc_color kit_series_color(int i) {
    const yc_palette *p = ui_pal();
    if (i < 0) return p->text_dim;   /* "other" */
    static const int ANSI[] = { 2, 3, 5, 6, 1, 10, 11, 13, 14, 9, 4, 12 };   /* green, yellow, magenta, cyan, red, their bright ones, blue last (the accent is often blue) */
    if (i == 0) return p->accent;
    return p->ansi[ANSI[(i - 1) % (int)(sizeof ANSI / sizeof ANSI[0])]];
}

static void text_at(cui_ctx *ui, float x, float y, float h, const char *s, yc_color c, bool right) {
    if (!s || !*s) return;
    float w = cui_measure_text(ui, CUI_FONT_BODY, UI_FONT_SMALL - 1, s, -1).width;
    cui_draw_text(ui, CUI_FONT_BODY, UI_FONT_SMALL - 1, (cui_vec2){ roundf(right ? x - w : x), ui_text_top(ui, CUI_FONT_BODY, UI_FONT_SMALL - 1, y, h) }, ui_c(c), s, -1);
}

/* ---- a figure ---- */

typedef struct { const float *trend; int n; yc_color c; } spark_paint;

static void paint_spark(cui_ctx *ui, cui_rect r, void *user) {
    const spark_paint *s = user;
    if (s->n < 2) return;
    float hi = 0;
    for (int i = 0; i < s->n; i++) if (s->trend[i] > hi) hi = s->trend[i];
    if (hi <= 0) return;
    cui_vec2 pts[64];
    int n = s->n > 64 ? 64 : s->n;
    for (int i = 0; i < n; i++) pts[i] = (cui_vec2){ r.x + r.w * (float)i / (float)(n - 1), r.y + r.h - 1 - (r.h - 2) * s->trend[s->n - n + i] / hi };
    cui_draw_polyline(ui, pts, n, 1.5f, ui_c(s->c), false);
}

void kit_stat_tile(cui_ctx *ui, const char *id, const char *label, const char *value, const char *note, int note_tone, const char *tip,
                   const float *trend, int ntrend, float width) {
    const yc_palette *p = ui_pal();
    cui_push_id(ui, id);
    cui_column(ui, .id = "tile", .width = width > 0 ? CUI_PX(width) : CUI_FILL, .pad = 12, .gap = 2, .min_width = 120, .bg = ui_c(p->group_bg), .radius = 8) {
        kit_text(ui, label, .small = true, .tone = KIT_TONE_MUTED, .nowrap = true);
        cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 8) {   /* the trend beside the value: the note under them has the width */
            cui_text(ui, value, .size = 20, .font = CUI_FONT_MEDIUM, .color = ui_c(p->text), .nowrap = true);
            if (trend && ntrend > 1) {   /* what room the value leaves, 52 at most */
                spark_paint s = { trend, ntrend, p->accent };
                cui_row(ui, .width = CUI_FILL, .max_width = 52, .min_width = 0) { ui_painted(ui, "trend", CUI_FILL, CUI_PX(20), paint_spark, &s, sizeof s); }
            }
        }
        kit_text(ui, note && *note ? note : " ", .small = true, .tone = note_tone, .nowrap = true);
    }
    if (tip && *tip) {   /* the tile's details while the pointer is on it */
        cui_rect r = cui_get_rect(ui, cui_make_id(ui, "tile"));
        cui_vec2 at = cui_mouse_pos(ui);
        if (r.w > 0 && at.x >= r.x && at.x < r.x + r.w && at.y >= r.y && at.y < r.y + r.h) kit_tooltip_rect(ui, tip, 0, r);
    }
    cui_pop_id(ui);
}

/* ---- stacked bars ---- */

/* shown: each bucket's height, 0..1, as animated. The labels copied: painting comes after the caller returns (its
 * buffers gone); the arrays are the caller's data, kept between frames */
typedef struct { kit_bars b; float shown[KIT_BARS_MAX]; int hover; char lab[2][32]; } bars_paint;   /* lab: the scales' tops */

static cui_rect plot_of(cui_rect r) { return (cui_rect){ r.x + 4, r.y + PLOT_TOP, r.w - 8, r.h - PLOT_TOP - AXIS_H }; }

static void paint_bars(cui_ctx *ui, cui_rect r, void *user) {
    const bars_paint *d = user;
    const kit_bars *b = &d->b;
    const yc_palette *p = ui_pal();
    cui_rect pl = plot_of(r);
    for (int k = 0; k <= 2; k++) {   /* the scale's lines: the base, a half, the top */
        float y = roundf(pl.y + pl.h * (1 - k / 2.0f)) + 0.5f;
        cui_draw_line(ui, (cui_vec2){ pl.x, y }, (cui_vec2){ pl.x + pl.w, y }, 1, ui_c(yc_alpha(p->border, k ? 0.5f : 1)));
    }
    text_at(ui, pl.x, r.y, PLOT_TOP - 2, d->lab[0], p->text_dim, false);
    if (b->line) text_at(ui, pl.x + pl.w, r.y, PLOT_TOP - 2, d->lab[1], p->text_dim, true);
    if (b->buckets <= 0) return;
    float bw = pl.w / (float)b->buckets, gap = b->buckets > 1 ? fmaxf(1, bw * BAR_GAP) : 0;
    if (b->now > 0 && b->now < b->buckets)   /* the part still to come, shaded */
        cui_draw_rect(ui, (cui_rect){ pl.x + bw * b->now, pl.y, pl.w - bw * b->now, pl.h }, CUI_CORNERS(3), ui_c(yc_alpha(p->text, 0.035f)));
    for (int i = 0; i < b->buckets && i < KIT_BARS_MAX; i++) {
        int64_t sum = 0;
        for (int g = 0; g < b->groups; g++) sum += b->v[i * b->groups + g];
        if (sum <= 0) continue;
        float x = pl.x + bw * i + gap / 2, w = fmaxf(1, bw - gap), h = pl.h * d->shown[i], y = pl.y + pl.h;
        for (int g = 0; g < b->groups; g++) {   /* the groups stacked, the first at the bottom */
            int64_t v = b->v[i * b->groups + g];
            if (v <= 0) continue;
            float part = h * (float)((double)v / (double)sum);
            yc_color c = kit_series_color(g == b->groups - 1 && b->last_other ? -1 : g);
            if (d->hover >= 0 && d->hover != i) c = yc_alpha(c, 0.45f);
            cui_draw_rect(ui, (cui_rect){ x, y - part, w, part }, CUI_CORNERS(0), ui_c(c));
            y -= part;
        }
    }
    if (b->line) {   /* the rate over the bars, its scale line_lo..1 at the right */
        cui_vec2 pts[KIT_BARS_MAX];
        int n = 0;
        float lo = b->line_lo > 0 && b->line_lo < 1 ? b->line_lo : 0;
        for (int i = 0; i < b->buckets && i < KIT_BARS_MAX; i++) {
            if (b->line[i] < 0) continue;
            float k = (b->line[i] - lo) / (1 - lo);
            pts[n++] = (cui_vec2){ pl.x + bw * (i + 0.5f), pl.y + pl.h * (1 - (k < 0 ? 0 : k > 1 ? 1 : k)) };
        }
        if (n > 1) cui_draw_polyline(ui, pts, n, 1.5f, ui_c(p->warning), false);
        for (int i = 0; i < n && n <= 60; i++) cui_draw_circle(ui, pts[i], 2, ui_c(p->warning));
    }
    if (!b->x_labels || b->x_label_w <= 0) return;
    /* the buckets' labels, as many as fit: every step-th, centered under its bar (kept inside the plot) */
    float ly = pl.y + pl.h + 2, lw = 0;
    for (int i = 0; i < b->buckets; i += b->buckets > 1 ? b->buckets - 1 : 1) {   /* (the first's and the last's widths: one format) */
        float w = cui_measure_text(ui, CUI_FONT_BODY, UI_FONT_SMALL - 1, b->x_labels + (size_t)i * (size_t)b->x_label_w, -1).width;
        if (w > lw) lw = w;
    }
    int step = (int)ceilf((lw + 14) / fmaxf(bw, 1));
    if (step < 1) step = 1;
    static const int NICE[] = { 1, 2, 3, 4, 6, 7, 12, 14, 24, 28, 52 };   /* hours, days, weeks, months read well in these */
    for (int k = 0; k < (int)(sizeof NICE / sizeof NICE[0]); k++) if (NICE[k] >= step) { step = NICE[k]; break; }
    for (int i = 0; i < b->buckets && i < KIT_BARS_MAX; i += step) {
        const char *t = b->x_labels + (size_t)i * (size_t)b->x_label_w;
        float w = cui_measure_text(ui, CUI_FONT_BODY, UI_FONT_SMALL - 1, t, -1).width;
        float x = pl.x + bw * (i + 0.5f) - w / 2;
        if (x < pl.x) x = pl.x;
        if (x + w > pl.x + pl.w) x = pl.x + pl.w - w;
        text_at(ui, x, ly, AXIS_H - 2, t, p->text_dim, false);
    }
}

kit_chart_hit kit_bar_chart(cui_ctx *ui, const char *id, const kit_bars *b, float height) {
    cui_push_id(ui, id);
    bars_paint d;
    d.b = *b;
    d.hover = -1;
    yc_snprintf(d.lab[0], sizeof d.lab[0], "%s", b->y_max ? b->y_max : "");
    yc_snprintf(d.lab[1], sizeof d.lab[1], "%s", b->line_label ? b->line_label : "");
    d.b.y_max = d.b.line_label = NULL;   /* (the paint uses lab[]) */
    int64_t top = 0;
    for (int i = 0; i < b->buckets && i < KIT_BARS_MAX; i++) {
        int64_t s = 0;
        for (int g = 0; g < b->groups; g++) s += b->v[i * b->groups + g];
        if (s > top) top = s;
    }
    for (int i = 0; i < b->buckets && i < KIT_BARS_MAX; i++) {   /* each bar grows or shrinks to its new height */
        int64_t s = 0;
        for (int g = 0; g < b->groups; g++) s += b->v[i * b->groups + g];
        char key[24];
        yc_snprintf(key, sizeof key, "bar%d", i);
        d.shown[i] = cui_animate_ease(ui, cui_make_id(ui, key), top > 0 ? (float)((double)s / (double)top) : 0, 0.22f);
    }
    /* the hovered bucket from last frame's rectangle, so this frame's paint dims the others */
    cui_rect was = plot_of(cui_get_rect(ui, cui_make_id(ui, "bars")));
    cui_vec2 at = cui_mouse_pos(ui);
    if (b->buckets > 0 && was.w > 0 && at.x >= was.x && at.x < was.x + was.w && at.y >= was.y && at.y < was.y + was.h) d.hover = (int)((at.x - was.x) / (was.w / (float)b->buckets));
    kit_chart_hit hit = { -1, { 0 }, false };
    cui_canvas_result res = ui_painted(ui, "bars", CUI_FILL, CUI_PX(height), paint_bars, &d, sizeof d);
    cui_rect pl = plot_of(res.rect);
    if (!res.hovered) d.hover = -1;
    if (res.hovered && b->buckets > 0 && res.mouse.x >= pl.x && res.mouse.x < pl.x + pl.w) {
        int i = (int)((res.mouse.x - pl.x) / (pl.w / (float)b->buckets));
        if (i >= 0 && i < b->buckets) {
            hit.hovered = i;
            float bw = pl.w / (float)b->buckets;
            hit.rect = (cui_rect){ pl.x + bw * i, pl.y, fmaxf(bw, 1), pl.h };
            hit.clicked = res.clicked;
        }
    }
    cui_pop_id(ui);
    return hit;
}

/* ---- the heat map ---- */

typedef struct { kit_heat h; int hover; float cell; } heat_paint;

static void cell_rect(const heat_paint *d, cui_rect r, int i, cui_rect *out) {
    int pos = i + d->h.first_wday, col = pos / 7, row = pos % 7;
    *out = (cui_rect){ r.x + col * (d->cell + CELL_GAP), r.y + PLOT_TOP + row * (d->cell + CELL_GAP), d->cell, d->cell };
}

static void paint_heat(cui_ctx *ui, cui_rect r, void *user) {
    const heat_paint *d = user;
    const yc_palette *p = ui_pal();
    for (int m = 0; m < d->h.nmonths; m++)
        text_at(ui, r.x + d->h.month_col[m] * (d->cell + CELL_GAP), r.y, PLOT_TOP - 2, d->h.month[m], p->text_dim, false);
    for (int i = 0; i < d->h.n && i < KIT_HEAT_MAX; i++) {
        double v = d->h.v[i];
        int level = v <= 0 ? 0 : v <= d->h.q[0] ? 1 : v <= d->h.q[1] ? 2 : v <= d->h.q[2] ? 3 : 4;
        static const float A[] = { 0, 0.22f, 0.45f, 0.7f, 1.0f };
        yc_color c = level ? yc_alpha(p->accent, A[level]) : yc_alpha(p->border, 0.6f);
        cui_rect cr;
        cell_rect(d, r, i, &cr);
        cui_draw_rect(ui, cr, CUI_CORNERS(2), ui_c(c));
        if (i == d->hover) cui_draw_rect_border(ui, cr, CUI_CORNERS(2), (cui_color){ 0 }, ui_c(p->text), 1);
    }
}

kit_chart_hit kit_heatmap(cui_ctx *ui, const char *id, const kit_heat *h) {
    cui_push_id(ui, id);
    heat_paint d = { *h, -1, 10 };
    int cols = (h->n + h->first_wday + 6) / 7;
    cui_rect was = cui_get_rect(ui, cui_make_id(ui, "heat"));   /* the cell fills the width it had (53 weeks across) */
    if (was.w > 0 && cols > 0) d.cell = fmaxf(6, fminf(14, (was.w - CELL_GAP * (cols - 1)) / cols));
    float hgt = PLOT_TOP + 7 * (d.cell + CELL_GAP);
    kit_chart_hit hit = { -1, { 0 }, false };
    cui_vec2 at = cui_mouse_pos(ui);   /* the hovered day from last frame's rectangle, outlined in this frame's paint */
    for (int i = 0; was.w > 0 && i < h->n && i < KIT_HEAT_MAX; i++) {
        cui_rect cr;
        cell_rect(&d, was, i, &cr);
        if (at.x >= cr.x && at.x < cr.x + cr.w + CELL_GAP && at.y >= cr.y && at.y < cr.y + cr.h + CELL_GAP) { d.hover = i; break; }
    }
    cui_canvas_result res = ui_painted(ui, "heat", CUI_FILL, CUI_PX(hgt), paint_heat, &d, sizeof d);
    if (res.hovered) {
        for (int i = 0; i < h->n && i < KIT_HEAT_MAX; i++) {
            cui_rect cr;
            cell_rect(&d, res.rect, i, &cr);
            if (res.mouse.x >= cr.x && res.mouse.x < cr.x + cr.w + CELL_GAP && res.mouse.y >= cr.y && res.mouse.y < cr.y + cr.h + CELL_GAP) { hit.hovered = i; hit.rect = cr; hit.clicked = res.clicked; break; }
        }
    }
    cui_pop_id(ui);
    return hit;
}

/* ---- a meter ---- */

typedef struct { float used; bool warn; } meter_paint;

static void paint_meter(cui_ctx *ui, cui_rect r, void *user) {
    const meter_paint *m = user;
    const yc_palette *p = ui_pal();
    cui_rect track = { r.x, r.y + r.h / 2 - 3, r.w, 6 };
    cui_draw_rect(ui, track, CUI_CORNERS(3), ui_c(p->border));
    float w = r.w * (m->used < 0 ? 0 : m->used > 1 ? 1 : m->used);
    if (w > 0) cui_draw_rect(ui, (cui_rect){ track.x, track.y, w < 6 ? 6 : w, 6 }, CUI_CORNERS(3), ui_c(m->warn ? p->warning : p->accent));
}

void kit_meter(cui_ctx *ui, const char *id, float used, float width) {
    meter_paint m = { cui_animate_ease(ui, cui_make_id(ui, id), used, 0.22f), used >= KIT_METER_WARN };
    ui_painted(ui, id, CUI_PX(width), CUI_PX(16), paint_meter, &m, sizeof m);
}
