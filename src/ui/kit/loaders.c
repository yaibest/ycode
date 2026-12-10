/* Loaders and the running glow (kit.h): small drawn marks that say work is going on, and a band of light
 * going slowly round a box (the composer while its agent works).
 *
 *   dots   three dots brightening in turn: a reply on its way (thinking, the header's "running")
 *   bars   four bars rising and falling: a job with steps (Git at work)
 *   pulse  a dot with a ring spreading from it: a long single step (compacting)
 *   orbit  an arc turning on a faint track: starting, connecting, a network wait
 *   grid   a 3x3 grid with a wave running through it: indexing, scanning many files
 *
 * They are drawn with lines, circles and rounded rects (crisp at any size, not CUI's dithered spinners), ask
 * for a frame about 30 times a second while drawn, and hold still with the Animations setting off. Nothing here
 * allocates: the glow's path is a fixed-size array on the stack. */
#include "ui/kit/kit.h"
#include "ui/ui_internal.h"
#include "ui/kit/tilefx.h"
#include <math.h>
#include <string.h>

#define PI_F 3.14159265f
#define FRAME (1.0f / 30)   /* the wakeup while one moves */

float kit_loader_width(int style, float size) {
    if (style == KIT_LOADER_DOTS) return roundf(size * 1.4f);
    return size;
}

static float wave(float x) { return 0.5f + 0.5f * sinf(x); }   /* 0..1 */

void kit_paint_loader(cui_ctx *ui, cui_rect r, int style, cui_color c, double now) {
    bool moving = ui_motion_on();
    float t = moving ? (float)fmod(now, 1000.0) : 0.35f;   /* a still frame with the Animations setting off */
    float s = r.h < r.w ? r.h : r.w;
    if (style == KIT_LOADER_DOTS) s = r.h;
    float cx = r.x + r.w / 2, cy = r.y + r.h / 2;
    float a0 = c.a;
    switch (style) {
    case KIT_LOADER_DOTS: {
        float gap = s * 0.42f, rad = s * 0.13f;
        for (int i = 0; i < 3; i++) {
            float k = wave(t * 6.0f - (float)i * 0.9f);
            cui_color d = c;
            d.a = a0 * (0.28f + 0.72f * k);
            cui_draw_circle(ui, (cui_vec2){ cx + (float)(i - 1) * gap, cy }, rad * (0.8f + 0.25f * k), d);
        }
        break;
    }
    case KIT_LOADER_BARS: {
        float bw = roundf(s * 0.14f) < 2 ? 2 : roundf(s * 0.14f), gap = s * 0.1f, total = 4 * bw + 3 * gap;
        float x = cx - total / 2;
        for (int i = 0; i < 4; i++, x += bw + gap) {
            float k = wave(t * 7.0f - (float)i * 0.8f);
            float h = s * (0.35f + 0.55f * k);
            cui_color d = c;
            d.a = a0 * (0.55f + 0.45f * k);
            cui_draw_rect(ui, (cui_rect){ x, cy - h / 2, bw, h }, CUI_CORNERS(bw / 2), d);
        }
        break;
    }
    case KIT_LOADER_PULSE: {
        float f = moving ? (float)fmod(now, 1.4) / 1.4f : 0.5f;   /* the spreading ring: 0 born, 1 gone */
        cui_color ring = c;
        ring.a = a0 * 0.3f;
        cui_draw_arc(ui, (cui_vec2){ cx, cy }, s * 0.4f, 0, 2 * PI_F, s * 0.09f, ring);
        cui_color spread = c;
        spread.a = a0 * 0.55f * (1 - f);
        cui_draw_arc(ui, (cui_vec2){ cx, cy }, s * (0.2f + 0.3f * f), 0, 2 * PI_F, s * 0.07f, spread);
        cui_draw_circle(ui, (cui_vec2){ cx, cy }, s * (0.17f + 0.03f * wave(t * 4.5f)), c);
        break;
    }
    case KIT_LOADER_ORBIT: {
        float rad = s * 0.38f, th = s * 0.11f < 1.5f ? 1.5f : s * 0.11f;
        cui_color track = c;
        track.a = a0 * 0.18f;
        cui_draw_arc(ui, (cui_vec2){ cx, cy }, rad, 0, 2 * PI_F, th, track);
        float head = t * 2 * PI_F * 1.1f, len = 0.9f + 0.9f * wave(t * 3.0f);   /* turns, its arc breathing */
        cui_draw_arc(ui, (cui_vec2){ cx, cy }, rad, head - len, head, th, c);
        break;
    }
    default: {   /* KIT_LOADER_GRID */
        float cell = s * 0.24f, gap = s * 0.1f, total = 3 * cell + 2 * gap;
        float x0 = cx - total / 2, y0 = cy - total / 2;
        for (int j = 0; j < 3; j++)
            for (int i = 0; i < 3; i++) {
                float k = wave(t * 5.0f - (float)(i + j) * 0.85f);
                cui_color d = c;
                d.a = a0 * (0.22f + 0.78f * k);
                cui_draw_rect(ui, (cui_rect){ x0 + (float)i * (cell + gap), y0 + (float)j * (cell + gap), cell, cell }, CUI_CORNERS(cell * 0.28f), d);
            }
        break;
    }
    }
    if (moving) cui_request_wakeup(ui, FRAME);
}

typedef struct { int style; cui_color c; } loader_paint;

static void paint_loader(cui_ctx *ui, cui_rect r, void *user) {
    const loader_paint *l = user;
    kit_paint_loader(ui, r, l->style, l->c, cui_time(ui));
}

void kit_loader_ex(cui_ctx *ui, int style, float size, const kit_loader_opts *o) {
    if (size <= 0) size = 14;
    loader_paint l = { style, o && o->color.a > 0 ? o->color : ui_c(ui_pal()->text_muted) };
    cui_canvas_ex(ui, "kit-loader", CUI_PX(kit_loader_width(style, size)), CUI_PX(size), paint_loader, &l, sizeof l, &(cui_canvas_opts){ .no_input = true });
}

/* ---- the running glow ---- */

#define GLOW_LAP 12.0f          /* seconds a lap round the box (about 140 points a second on a long composer; divides
                                 * the hour the clock wraps at, so no leap then) */
#define GLOW_REACH 70.0f        /* the lit stretch fades out this far from the light */
#define GLOW_HUE_S 12.0         /* seconds its color takes round the hues */

typedef struct { float k, radius; } glow_paint;

static int glow_full;   /* self test: frames the glow was drawn at full strength */
int kit_glow_test_full(void) { return glow_full; }

/* hue (0..1, wrapping), saturation and value to a color */
static yc_color hsv(float h, float s, float v) {
    h = (h - floorf(h)) * 6.0f;
    int i = (int)h;
    float f = h - (float)i, p = v * (1 - s), q = v * (1 - s * f), u = v * (1 - s * (1 - f));
    switch (i % 6) {
    case 0: return (yc_color){ v, u, p, 1 };
    case 1: return (yc_color){ q, v, p, 1 };
    case 2: return (yc_color){ p, v, u, 1 };
    case 3: return (yc_color){ p, q, v, 1 };
    case 4: return (yc_color){ u, p, v, 1 };
    default: return (yc_color){ v, p, q, 1 };
    }
}

void kit_glow_paint(cui_ctx *ui, cui_rect r, float radius, const kit_glow_look *g) {
    if (g->k <= 0.004f || r.w < 4 || r.h < 4) return;
    /* CUI's spotlight beam: the border lit near a point going slowly round it, fading out within reach, crisp (no
     * halo); its color going round the hues as it runs (GLOW_HUE_S a turn), softer on a dark ground, deeper on a light */
    bool dark = ui_pal()->dark;
    cui_color c = ui_c(hsv((float)(g->t / GLOW_HUE_S), dark ? 0.6f : 0.8f, dark ? 1.0f : 0.85f));
    c.a = (uint8_t)(255 * g->k);
    float lap = g->lap > 0 ? g->lap : GLOW_LAP, reach = g->reach > 0 ? g->reach : GLOW_REACH;
    cui_draw_border_beam(ui, r, CUI_CORNERS(radius), tile_beam_along(g->t, lap, 2 * (r.w + r.h)), reach, c);   /* (CUI's perimeter) */
}

static void paint_glow(cui_ctx *ui, cui_rect r, void *user) {
    const glow_paint *g = user;
    if (g->k <= 0.004f || r.w < 8 || r.h < 8) return;
    if (g->k >= 0.999f) glow_full++;
    double t = ui_motion_on() ? fmod(cui_time(ui), 3600.0) : 0;
    kit_glow_paint(ui, r, g->radius, &(kit_glow_look){ .k = g->k, .t = t });   /* over the box's own border (drawn inside r) */
    if (ui_motion_on()) cui_request_wakeup(ui, FRAME);
}

void kit_glow_begin(cui_ctx *ui) { cui_box_begin(ui, &(cui_box){ .dir = CUI_STACK, .width = CUI_FILL }); }

void kit_glow_end(cui_ctx *ui, const char *id, float k, float radius) {
    glow_paint g = { k, radius };
    /* over the box built inside (a stack's later child paints on top); the pointer goes through to that box */
    cui_canvas_ex(ui, id, CUI_FILL, CUI_FILL, k > 0.004f ? paint_glow : NULL, &g, sizeof g, &(cui_canvas_opts){ .no_input = true, .unclipped = true });
    cui_box_end(ui);
}
