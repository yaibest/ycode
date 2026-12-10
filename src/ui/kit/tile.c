/* A project's tile (kit.h kit_tile; batch 14 D2, docs/design/product/project-dock.md "状态和动画"): its initials on its
 * badge color (later its picture), and what its threads are at. A state that lasts is quiet: the waiting count's
 * badge breathing every 2 s, the error's "!", a dot to review or not seen; while it runs a light going round its outline,
 * a halo in the accent pulsing behind it and a spinner in its corner (12-10: the light alone was hard to see on the plain
 * and gradient looks). A
 * change of state plays once (tilefx.c): bounces, a shake, a pop, a ripple, the light fading in. Animations off, or
 * the window not in front: the lasting ones still, and no wakeups for them. */
#include "ui/ui_internal.h"
#include "ui/kit/tilefx.h"
#include <math.h>
#include <string.h>

#define PI 3.14159265f
#define RING_FPS 30.0f   /* the running ring */
#define BREATH_FPS 15.0f /* the waiting badge's breath */
#define BREATH_S 2.0f
#define RUN_PULSE_S 1.6f /* running: the halo's pulse */
#define RUN_SPIN_S 1.0f  /* running: the corner spinner's turn */
#define RUN_LAP_S 4.8f   /* running: the light's lap round the outline, whatever the tile's size (the Dock's 40 at rest:
                          * about 40 points a second; divides the hour t->clock wraps at) */

static tile_book book;   /* each project's last state and its animation (TILE_KEYS) */
static int test_moving, test_asked;   /* self test: tiles prepared mid-animation, wakeups they asked for, since the last call */
void kit_tile_test(int *moving, int *asked) { *moving = test_moving; *asked = test_asked; test_moving = test_asked = 0; }

void kit_tile_forget(int64_t key) { tile_forget(&book, key); }

void kit_tile_prepare(cui_ctx *ui, kit_tile *t) {
    double now = cui_time(ui);
    tile_note(&book, t->key, t->state, now);
    bool motion = ui_motion_on() && cui_window_focused(ui);
    float ft = 0;
    t->fx = motion ? tile_fx_now(&book, t->key, now, &ft) : TILE_FX_NONE;
    t->fx_t = ft;
    t->clock = motion ? fmod(now, 3600.0) : 0;                    /* the running light's place round the outline */
    t->breath = motion ? (float)(0.5 - 0.5 * cos(2 * PI * fmod(now, BREATH_S) / BREATH_S)) : 0;
    if (!motion) return;
    test_moving += t->fx != TILE_FX_NONE;
    if (t->fx) { cui_request_wakeup(ui, 0); test_asked++; }
    else if (t->state == TILE_RUNNING) { cui_request_wakeup(ui, 1.0f / RING_FPS); test_asked++; }
    else if (t->state == TILE_WAITING) { cui_request_wakeup(ui, 1.0f / BREATH_FPS); test_asked++; }
}

/* the bounce: two, the second a third as high (0..1 of the way) */
static float bounce(float t) {
    if (t < 0.6f) return sinf(PI * t / 0.6f);
    return 0.35f * sinf(PI * (t - 0.6f) / 0.4f);
}

static float pop(float t) {   /* 0 to 1, past it a little and back */
    float s = 1.70158f, u = t - 1;
    return 1 + (s + 1) * u * u * u + s * u * u;
}

/* a color to hue (0..1), saturation and value, and back (the gradient look) */
static void to_hsv(yc_color c, float *h, float *s, float *v) {
    float mx = fmaxf(c.r, fmaxf(c.g, c.b)), mn = fminf(c.r, fminf(c.g, c.b)), d = mx - mn;
    *v = mx;
    *s = mx > 0 ? d / mx : 0;
    if (d <= 0) { *h = 0; return; }
    if (mx == c.r) *h = (c.g - c.b) / d / 6;
    else if (mx == c.g) *h = ((c.b - c.r) / d + 2) / 6;
    else *h = ((c.r - c.g) / d + 4) / 6;
    if (*h < 0) *h += 1;
}

static yc_color from_hsv(float h, float s, float v) {
    h = (h - floorf(h)) * 6;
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

void kit_tile_paint(cui_ctx *ui, const kit_tile *t, cui_rect r) {
    const yc_palette *p = ui_pal();
    float d = fminf(r.w, r.h);
    cui_rect box = { r.x + (r.w - d) / 2, r.y + (r.h - d) / 2, d, d };
    if (t->fx == TILE_FX_BOUNCE) {   /* up (sideways in the rail: away from the window's edge) */
        float o = d * 0.38f * bounce(t->fx_t);
        if (t->sideways) box.x += o; else box.y -= o;
    } else if (t->fx == TILE_FX_SHAKE) {
        box.x += d * 0.08f * sinf(t->fx_t * 4 * 2 * PI) * (1 - t->fx_t);
    }
    float press = 1 - 0.14f * t->press;
    if (press < 1) { float n = d * press; box = (cui_rect){ box.x + (d - n) / 2, box.y + (d - n) / 2, n, n }; d = n; }
    cui_vec2 c = { box.x + d / 2, box.y + d / 2 };
    float rad = d * 0.28f;
    const yc_badge *bc = &p->badges[(t->color < 0 ? 0 : t->color) % YC_BADGE_COLORS];
    cui_color surface = t->under.a ? t->under : ui_c(p->frame_bg);   /* the outlines: what it sits on */
    if (t->fx == TILE_FX_RIPPLE) {   /* a ring going out and fading */
        cui_color rc = ui_c(p->accent);
        rc.a = (uint8_t)(rc.a * 0.6f * (1 - t->fx_t));
        cui_draw_arc(ui, c, d / 2 + d * 0.3f * t->fx_t, 0, 2 * PI, 2, rc);
    }
    /* the current project: a ring round it; close in on small tiles (the Dock's 24 sit 4 apart). Running: a band of light
     * going slowly round the same rounded outline (the composer's glow), over the ring when both */
    float o = d >= 30 ? 3.5f : 1.5f;
    cui_rect around = { box.x - o, box.y - o, d + 2 * o, d + 2 * o };
    bool running = t->state == TILE_RUNNING;
    float run_k = running ? (t->fx == TILE_FX_RING_IN ? t->fx_t : 1) : 0;
    if (running) {   /* the halo behind it, pulsing (still when motion is off) */
        float pulse = (float)(0.5 - 0.5 * cos(2 * PI * fmod(t->clock, RUN_PULSE_S) / RUN_PULSE_S));
        cui_color hc = ui_c(p->accent);
        hc.a = (uint8_t)(hc.a * run_k * (0.30f + 0.35f * pulse));
        cui_draw_shadow(ui, box, CUI_CORNERS(rad), d * (0.22f + 0.12f * pulse), 1 + 2 * pulse, (cui_vec2){ 0, 0 }, hc);
    }
    if (t->active) cui_draw_rect_border(ui, around, CUI_CORNERS(rad + o), (cui_color){ 0 }, ui_c(p->text), d >= 30 ? 1.5f : 1.2f);
    if (running) {   /* the light going round, two passes a point apart: a band, not a hairline (at the same share of
                      * the way round, so they stay together) */
        kit_glow_paint(ui, around, rad + o, &(kit_glow_look){ .k = run_k, .lap = RUN_LAP_S, .reach = 30.0f, .t = t->clock });
        cui_rect out = { around.x - 1, around.y - 1, around.w + 2, around.h + 2 };
        kit_glow_paint(ui, out, rad + o + 1, &(kit_glow_look){ .k = run_k, .lap = RUN_LAP_S, .reach = 30.0f, .t = t->clock });
    }
    yc_color letters = bc->fg;
    if (t->has_picture) cui_draw_image(ui, t->picture, box, (cui_rect){ 0, 0, 1, 1 }, CUI_CORNERS(rad), (cui_color){ 255, 255, 255, 255 });
    else if (t->look == KIT_TILE_PLAIN) {   /* the interface's grey, the letters in the project's color (deeper on a light ground) */
        cui_draw_rect_border(ui, box, CUI_CORNERS(rad), ui_c(p->group_bg), ui_c(p->separator), 1);
        letters = p->dark ? bc->bg : yc_mix((yc_color){ 0, 0, 0, 1 }, bc->bg, 0.45f);
    } else if (t->look == KIT_TILE_GRADIENT) {   /* its color's hue alone (the same in both looks), soft at the top, deeper
                                                  * and a little round the hues at the bottom; white letters */
        float h, s, v;
        to_hsv(bc->bg, &h, &s, &v);
        (void)s; (void)v;
        cui_draw_rect_gradient(ui, box, CUI_CORNERS(rad), ui_c(from_hsv(h, 0.5f, 0.88f)), ui_c(from_hsv(h + 0.07f, 0.68f, 0.68f)));
        letters = (yc_color){ 1, 1, 1, 1 };
    } else cui_draw_rect(ui, box, CUI_CORNERS(rad), ui_c(bc->bg));
    if (t->hovered) cui_draw_rect(ui, box, CUI_CORNERS(rad), ui_c(p->hover));
    if (!t->has_picture) {   /* its initials */
    float fs = roundf(d * 0.36f);
    const char *s = t->initials[0] ? t->initials : "#";
    float w = cui_measure_text(ui, CUI_FONT_MEDIUM, fs, s, -1).width;
    if (w > d * 0.8f && w > 0) {   /* a name of the person's, longer than two letters: smaller, to fit */
        fs = fmaxf(7, floorf(fs * d * 0.8f / w));
        w = cui_measure_text(ui, CUI_FONT_MEDIUM, fs, s, -1).width;
    }
    cui_draw_text(ui, CUI_FONT_MEDIUM, fs, (cui_vec2){ roundf(c.x - w / 2), ui_text_top(ui, CUI_FONT_MEDIUM, fs, box.y, d) }, ui_c(letters), s, -1);
    }
    /* the corner: a count to answer, an error's "!", or a dot */
    cui_vec2 at = { box.x + d - 2, box.y + 2 };
    if (t->state == TILE_WAITING || t->state == TILE_ERROR) {
        char n[8];
        if (t->state == TILE_ERROR) yc_snprintf(n, sizeof n, "!");
        else if (t->count > 99) yc_snprintf(n, sizeof n, "99+");
        else yc_snprintf(n, sizeof n, "%d", t->count > 0 ? t->count : 1);
        float bfs = 10.5f, tw = cui_measure_text(ui, CUI_FONT_MEDIUM, bfs, n, -1).width, bh = 17, bw = fmaxf(bh, tw + 8);
        cui_rect b = { at.x - bw / 2 + 2, at.y - bh / 2 - 1, bw, bh };
        cui_color col = ui_c(t->state == TILE_ERROR ? p->error : p->warning);
        if (t->state == TILE_WAITING && t->breath > 0) {   /* the breath: a glow round it, the badge the same size */
            cui_color g = col;
            g.a = (uint8_t)(g.a * 0.35f * t->breath);
            float e = 4 * t->breath;
            cui_draw_rect(ui, (cui_rect){ b.x - 2 - e, b.y - 2 - e, b.w + 4 + 2 * e, b.h + 4 + 2 * e }, CUI_CORNERS(bh / 2 + 2 + e), g);
        }
        cui_draw_rect_border(ui, b, CUI_CORNERS(bh / 2), col, surface, 2);
        cui_draw_text(ui, CUI_FONT_MEDIUM, bfs, (cui_vec2){ roundf(b.x + (b.w - tw) / 2), ui_text_top(ui, CUI_FONT_MEDIUM, bfs, b.y, b.h) },
                      (cui_color){ 255, 255, 255, 255 }, n, -1);
    } else if (running) {   /* a spinner in the corner: an arc going round on a disc of what it sits on */
        float rr = d >= 30 ? 5.5f : 4.5f, a0 = 2 * PI * (float)(fmod(t->clock, RUN_SPIN_S) / RUN_SPIN_S);
        cui_color ac = ui_c(p->accent);
        ac.a = (uint8_t)(ac.a * run_k);
        cui_color sc = surface;
        sc.a = (uint8_t)(sc.a * run_k);
        cui_draw_circle(ui, at, rr + 2, sc);
        cui_color track = ac;
        track.a = (uint8_t)(track.a * 0.25f);
        cui_draw_arc(ui, at, rr - 1, 0, 2 * PI, 2, track);
        cui_draw_arc(ui, at, rr - 1, a0, a0 + 1.4f * PI, 2, ac);
    } else if (t->state == TILE_REVIEW || t->state == TILE_UNSEEN) {
        float k = t->fx == TILE_FX_POP ? pop(t->fx_t) : 1, rr = 5 * k;
        if (rr > 0.3f) {
            cui_draw_circle(ui, at, rr + 2, surface);
            cui_draw_circle(ui, at, rr, ui_c(t->state == TILE_REVIEW ? p->git[YC_GIT_ADDED] : p->accent));
        }
    }
}
