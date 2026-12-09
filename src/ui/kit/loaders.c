/* Loaders and the running glow (kit.h): small drawn marks that say work is going on, and a comet of light
 * in the accent running round a box (the composer while its agent works).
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

#define GLOW_PERIOD 2.4f        /* seconds the light takes round the box */
#define GLOW_TAIL 0.30f         /* the light's tail: this much of the way round, fading */
#define GLOW_EDGE_STEP 6.0f     /* a point every this many px along a side */
#define GLOW_EDGE_MAX 96        /* at most this many segments a side (a wide box: longer ones) */
#define GLOW_CORNER 8           /* segments a corner */
#define GLOW_POINTS (4 * GLOW_EDGE_MAX + 4 * GLOW_CORNER + 1)

typedef struct { float k, radius; } glow_paint;

static int glow_full;   /* self test: frames the glow was drawn at full strength */
int kit_glow_test_full(void) { return glow_full; }

/* the light's colors: the accent at the tail, going lighter and toward violet at its head */
static yc_color glow_mix(yc_color a, yc_color b, float k) { return (yc_color){ a.r + (b.r - a.r) * k, a.g + (b.g - a.g) * k, a.b + (b.b - a.b) * k, 1 }; }

/* the rounded rect's outline from its top left corner's end, clockwise: its points and how far round each is (0..1) */
static int glow_path(cui_rect r, float rad, cui_vec2 *pt, float *at) {
    float mr = (r.w < r.h ? r.w : r.h) / 2;
    if (rad > mr) rad = mr;
    if (rad < 0) rad = 0;
    /* each side, then the corner after it: top and top right, right and bottom right, ... */
    cui_vec2 cc[4] = { { r.x + r.w - rad, r.y + rad }, { r.x + r.w - rad, r.y + r.h - rad }, { r.x + rad, r.y + r.h - rad }, { r.x + rad, r.y + rad } };
    cui_vec2 from[4] = { { r.x + rad, r.y }, { r.x + r.w, r.y + rad }, { r.x + r.w - rad, r.y + r.h }, { r.x, r.y + r.h - rad } };
    cui_vec2 to[4] = { { r.x + r.w - rad, r.y }, { r.x + r.w, r.y + r.h - rad }, { r.x + rad, r.y + r.h }, { r.x, r.y + rad } };
    float a_start[4] = { -PI_F / 2, 0, PI_F / 2, PI_F };
    int n = 0;
    for (int side = 0; side < 4; side++) {
        float dx = to[side].x - from[side].x, dy = to[side].y - from[side].y, len = sqrtf(dx * dx + dy * dy);
        int segs = (int)(len / GLOW_EDGE_STEP);
        if (segs < 1) segs = 1;
        if (segs > GLOW_EDGE_MAX) segs = GLOW_EDGE_MAX;
        for (int i = 0; i < segs; i++) {
            float f = (float)i / (float)segs;
            pt[n++] = (cui_vec2){ from[side].x + dx * f, from[side].y + dy * f };
        }
        for (int i = 0; i < GLOW_CORNER; i++) {   /* the corner after the side (from its end, a quarter turn) */
            float a = a_start[side] + (PI_F / 2) * (float)i / GLOW_CORNER;
            pt[n++] = (cui_vec2){ cc[side].x + rad * cosf(a), cc[side].y + rad * sinf(a) };
        }
    }
    pt[n] = pt[0];   /* closed */
    float total = 0;
    at[0] = 0;
    for (int i = 1; i <= n; i++) {
        float dx = pt[i].x - pt[i - 1].x, dy = pt[i].y - pt[i - 1].y;
        total += sqrtf(dx * dx + dy * dy);
        at[i] = total;
    }
    for (int i = 0; i <= n && total > 0; i++) at[i] /= total;
    return n;
}

void kit_glow_paint(cui_ctx *ui, cui_rect r, float radius, const kit_glow_look *g) {
    if (g->k <= 0.004f || r.w < 4 || r.h < 4) return;
    const yc_palette *p = ui_pal();
    /* a comet: only the light and its tail are drawn, the box's own border stays as it is. Its own blue going to violet,
     * not the accent (a neutral accent made it grey). Dark: brighter colors, the head going pale, a stronger halo (a light
     * on a dark ground); light: deeper colors, the head going vivid, a fainter halo (a wide one only greys a white
     * ground) and a thicker line, so it reads as a line */
    bool dark = p->dark;
    yc_color tail_c = dark ? (yc_color){ 0.30f, 0.55f, 1.00f, 1 } : (yc_color){ 0.16f, 0.42f, 1.00f, 1 };   /* #4c8cff / #296bff */
    yc_color head_c = dark ? (yc_color){ 0.66f, 0.58f, 1.00f, 1 } : (yc_color){ 0.45f, 0.25f, 1.00f, 1 };   /* #a894ff / #7340ff */
    float wide_a = dark ? 0.16f : 0.08f, halo_a = dark ? 0.32f : 0.18f, line_w = g->line_w * (dark ? 1.0f : 1.25f);
    float t = (float)g->t, period = g->period > 0 ? g->period : GLOW_PERIOD;
    cui_vec2 pt[GLOW_POINTS + 1];
    float at[GLOW_POINTS + 1];
    int n = glow_path(r, radius, pt, at);
    float head = t / period - floorf(t / period);   /* where the light is */
    cui_color wide[GLOW_POINTS + 1], halo[GLOW_POINTS + 1], line[GLOW_POINTS + 1];
    for (int i = 0; i < n; i++) {
        float behind = head - at[i];
        behind -= floorf(behind);   /* 0 at the light, growing along its tail */
        float lit = behind < GLOW_TAIL ? powf(1 - behind / GLOW_TAIL, 1.2f) : 0;
        yc_color c = glow_mix(tail_c, head_c, lit), l = glow_mix(tail_c, head_c, lit * lit);
        c.a = wide_a * lit * g->k; wide[i] = ui_c(c);
        c.a = halo_a * lit * g->k; halo[i] = ui_c(c);
        l.a = lit * g->k; line[i] = ui_c(l);
    }
    cui_draw_polyline_colors(ui, pt, wide, n, g->halo_w, true);          /* a soft halo under the light, in two widths */
    cui_draw_polyline_colors(ui, pt, halo, n, g->halo_w * 0.5f, true);
    cui_draw_polyline_colors(ui, pt, line, n, line_w, true);
}

static void paint_glow(cui_ctx *ui, cui_rect r, void *user) {
    const glow_paint *g = user;
    if (g->k <= 0.004f || r.w < 8 || r.h < 8) return;
    if (g->k >= 0.999f) glow_full++;
    double t = ui_motion_on() ? fmod(cui_time(ui), 3600.0) : 0;
    /* the line over the box's own 1 px border, its middle on the border's */
    kit_glow_paint(ui, (cui_rect){ r.x + 0.5f, r.y + 0.5f, r.w - 1.0f, r.h - 1.0f }, g->radius - 0.5f,
                   &(kit_glow_look){ .k = g->k, .line_w = 1.6f, .halo_w = 12.0f, .t = t });
    if (ui_motion_on()) cui_request_wakeup(ui, FRAME);
}

void kit_glow_begin(cui_ctx *ui) { cui_box_begin(ui, &(cui_box){ .dir = CUI_STACK, .width = CUI_FILL }); }

void kit_glow_end(cui_ctx *ui, const char *id, float k, float radius) {
    glow_paint g = { k, radius };
    /* over the box built inside (a stack's later child paints on top); the pointer goes through to that box */
    cui_canvas_ex(ui, id, CUI_FILL, CUI_FILL, k > 0.004f ? paint_glow : NULL, &g, sizeof g, &(cui_canvas_opts){ .no_input = true, .unclipped = true });
    cui_box_end(ui);
}
