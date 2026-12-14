/* A project's tile (kit.h kit_tile; batch 14 D2, docs/design/product/project-dock.md "状态和动画"): its initials on its
 * badge color (later its picture), and what its threads are at, in three places that do not hide each other (12-11):
 * running, a crisp light going round its outline in changing colors (the composer's) and a spinner in its top corner
 * when nothing asks there (12-11: no halo, no blurred band); an ask in its top
 * corner, the error's "!" or the waiting count's badge (12-11: still, no breathing glow); to review in its bottom corner, a dot
 * (12-11: "not seen" went into it). A part coming on plays once (tilefx.c): a shake, a pop, the light fading in (waiting: nothing, 12-11).
 * Animations off, or the window not in front: the lasting ones still, and no wakeups for them. */
#include "ui/ui_internal.h"
#include "ui/kit/tilefx.h"
#include <ctype.h>
#include <math.h>
#include <string.h>

#define PI 3.14159265f
#define RING_FPS 30.0f   /* the running ring */
#define RUN_SPIN_S 1.0f  /* running: the corner spinner's turn */
#define RUN_LAP_S 4.8f   /* running: the light's lap round the outline, whatever the tile's size (the Dock's 40 at rest:
                          * about 40 points a second; divides the hour t->clock wraps at) */

static tile_book book;   /* each project's last state and its animation (TILE_KEYS) */
static int test_moving, test_asked;   /* self test: tiles prepared mid-animation, wakeups they asked for, since the last call */
void kit_tile_test(int *moving, int *asked) { *moving = test_moving; *asked = test_asked; test_moving = test_asked = 0; }

void kit_tile_forget(int64_t key) { tile_forget(&book, key); }

void kit_tile_prepare(cui_ctx *ui, kit_tile *t) {
    double now = cui_time(ui);
    tile_note(&book, t->key, t->parts, now);
    bool motion = ui_motion_on() && cui_window_focused(ui);
    float ft = 0;
    t->fx = motion ? tile_fx_now(&book, t->key, now, &ft) : TILE_FX_NONE;
    t->fx_t = ft;
    t->clock = motion ? fmod(now, 3600.0) : 0;                    /* the running light's place round the outline */
    if (!motion) return;
    test_moving += t->fx != TILE_FX_NONE;
    if (t->fx) { cui_request_wakeup(ui, 0); test_asked++; }
    else if (t->parts & TILE_BIT(TILE_RUNNING)) { cui_request_wakeup(ui, 1.0f / RING_FPS); test_asked++; }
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

/* its letters or the person's name for it (12-14: up to YC_TILE_LABEL characters, was 4), as large as fits in the
 * square's middle: on one line, or broken onto two or three, whichever lets the letters be largest (a break between two
 * letters of a word counts as a little wider, so words break where they can: at a space, a dash, between CJK
 * characters). The characters measured one by one at one size and the lines summed from them (no measuring a frame
 * per line tried): a few measurements a named tile */
#define LETTER_LINES 3
#define LETTER_MAX 48          /* characters looked at (YC_TILE_LABEL is 10); past it the rest is not drawn */
#define LETTER_PITCH 1.16f     /* a line's height, in font sizes */
#define LETTER_ROOM 0.8f       /* the share of the square the text may take, across and down */
#define LETTER_MIN 6.0f

static bool word_char(const char *s, int at) { unsigned char c = (unsigned char)s[at]; return c < 0x80 && (isalnum(c) || c == '\''); }

static void paint_letters(cui_ctx *ui, const char *s, cui_rect box, float d, cui_color col) {
    float fs0 = roundf(d * 0.36f);
    int cut[LETTER_MAX + 1], nc = 0;   /* the characters' starts, and the end */
    float cw[LETTER_MAX];
    int len = (int)strlen(s);
    for (int i = 0; i < len && nc < LETTER_MAX; nc++) {
        cut[nc] = i;
        int j = i + 1;
        while (j < len && ((unsigned char)s[j] & 0xc0) == 0x80) j++;
        cw[nc] = cui_measure_text(ui, CUI_FONT_MEDIUM, fs0, s + i, j - i).width;
        i = j;
    }
    if (nc) { int e = cut[nc - 1] + 1; while (e < len && ((unsigned char)s[e] & 0xc0) == 0x80) e++; cut[nc] = e; }
    if (!nc) return;
    /* a line [a, b) of characters: its width at fs0 without the spaces at its ends */
    #define LINE_W(a, b, out) do { int a_ = (a), b_ = (b); while (a_ < b_ && s[cut[a_]] == ' ') a_++; while (b_ > a_ && s[cut[b_ - 1]] == ' ') b_--; \
        float w_ = 0; for (int k_ = a_; k_ < b_; k_++) w_ += cw[k_]; (out) = w_; } while (0)
    /* a break before character k: in a word, a little wider (so it breaks there only when it must) */
    #define BREAK_COST(k) ((k) > 0 && (k) < nc && word_char(s, cut[(k) - 1]) && word_char(s, cut[k]) ? 1.25f : 1.0f)
    float room = d * LETTER_ROOM, best_fs = 0;
    int best_lines = 1, best_at[LETTER_LINES - 1] = { 0, 0 };
    for (int lines = 1; lines <= LETTER_LINES && lines <= nc; lines++) {
        float wide = 0;   /* the widest line of the best breaking, at fs0 */
        int at[LETTER_LINES - 1] = { 0, 0 };
        if (lines == 1) LINE_W(0, nc, wide);
        else if (lines == 2) {
            wide = -1;
            for (int k = 1; k < nc; k++) {
                float w1, w2;
                LINE_W(0, k, w1); LINE_W(k, nc, w2);
                float w = fmaxf(w1, w2) * BREAK_COST(k);
                if (wide < 0 || w < wide) { wide = w; at[0] = k; }
            }
        } else {
            wide = -1;
            for (int k = 1; k < nc - 1; k++)
                for (int k2 = k + 1; k2 < nc; k2++) {
                    float w1, w2, w3;
                    LINE_W(0, k, w1); LINE_W(k, k2, w2); LINE_W(k2, nc, w3);
                    float w = fmaxf(w1, fmaxf(w2, w3)) * fmaxf(BREAK_COST(k), BREAK_COST(k2));
                    if (wide < 0 || w < wide) { wide = w; at[0] = k; at[1] = k2; }
                }
        }
        float fs = fs0;
        if (wide > room && wide > 0) fs = fs0 * room / wide;
        float tall = room / (lines * LETTER_PITCH);
        if (lines > 1 && fs > tall) fs = tall;
        fs = floorf(fs);
        if (fs > best_fs * 1.08f) { best_fs = fs; best_lines = lines; best_at[0] = at[0]; best_at[1] = at[1]; }   /* (more lines only when clearly larger) */
    }
    #undef BREAK_COST
    float fs = fmaxf(LETTER_MIN, best_fs > 0 ? best_fs : fs0);
    int from[LETTER_LINES], to[LETTER_LINES];
    from[0] = 0;
    for (int i = 0; i < best_lines - 1; i++) { to[i] = best_at[i]; from[i + 1] = best_at[i]; }
    to[best_lines - 1] = nc;
    float pitch = best_lines > 1 ? roundf(fs * LETTER_PITCH) : d;
    float top = best_lines > 1 ? box.y + roundf((d - pitch * best_lines) / 2) : box.y;
    for (int i = 0; i < best_lines; i++) {
        int a = from[i], b = to[i];
        while (a < b && s[cut[a]] == ' ') a++;
        while (b > a && s[cut[b - 1]] == ' ') b--;
        if (a >= b) continue;
        int bytes = cut[b] - cut[a];
        float w = cui_measure_text(ui, CUI_FONT_MEDIUM, fs, s + cut[a], bytes).width;
        float cx = box.x + d / 2;
        cui_draw_text(ui, CUI_FONT_MEDIUM, fs, (cui_vec2){ roundf(cx - w / 2), ui_text_top(ui, CUI_FONT_MEDIUM, fs, top + i * pitch, pitch) }, col, s + cut[a], bytes);
    }
    #undef LINE_W
}

void kit_tile_paint(cui_ctx *ui, const kit_tile *t, cui_rect r) {
    const yc_palette *p = ui_pal();
    float d = fminf(r.w, r.h);
    cui_rect box = { r.x + (r.w - d) / 2, r.y + (r.h - d) / 2, d, d };
    if (t->fx == TILE_FX_SHAKE) {
        box.x += d * 0.08f * sinf(t->fx_t * 4 * 2 * PI) * (1 - t->fx_t);
    }
    float press = 1 - 0.14f * t->press;
    if (press < 1) { float n = d * press; box = (cui_rect){ box.x + (d - n) / 2, box.y + (d - n) / 2, n, n }; d = n; }
    cui_vec2 c = { box.x + d / 2, box.y + d / 2 };
    float rad = d * 0.28f;
    const yc_badge *bc = &p->badges[(t->color < 0 ? 0 : t->color) % YC_BADGE_COLORS];
    cui_color surface = t->under.a ? t->under : ui_c(p->frame_bg);   /* the outlines: what it sits on */
    /* the current project: a ring round it; close in on small tiles (the Dock's 24 sit 4 apart). Running: the composer's
     * light going slowly round the same rounded outline, a crisp line in changing colors, over the ring when both (12-11:
     * no halo behind it, no second pass making a blurred band) */
    float o = d >= 30 ? 3.5f : 1.5f;
    cui_rect around = { box.x - o, box.y - o, d + 2 * o, d + 2 * o };
    bool running = t->parts & TILE_BIT(TILE_RUNNING);
    int ask = tile_top(t->parts & TILE_ASKS), result = tile_top(t->parts & TILE_RESULTS);
    float run_k = running ? (t->fx == TILE_FX_RING_IN ? t->fx_t : 1) : 0;
    /* the bottom Dock (12-14): a short bar under it, in the room under the tiles (its scrolling row of small tiles clips
     * there: the ring, as the rail's) */
    bool bar = t->active && t->bar && d >= 30;
    if (t->active && !bar) cui_draw_rect_border(ui, around, CUI_CORNERS(rad + o), (cui_color){ 0 }, ui_c(p->text), d >= 30 ? 1.5f : 1.2f);
    if (bar) {
        float bw = roundf(d * 0.36f);
        cui_draw_rect(ui, (cui_rect){ roundf(c.x - bw / 2), box.y + d + 4, bw, 3 }, CUI_CORNERS(1.5f), ui_c(p->text));
    }
    if (running) kit_glow_paint(ui, around, rad + o, &(kit_glow_look){ .k = run_k, .lap = RUN_LAP_S, .reach = 60.0f, .t = t->clock });   /* (a third of the way round lit) */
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
    if (!t->has_picture) paint_letters(ui, t->initials[0] ? t->initials : "#", box, d, ui_c(letters));   /* its initials or its name */
    /* the bottom corner: a dot to review */
    if (result) {
        bool small = d < 30;   /* (the Dock's scrolling row of 24s clips at the tile's edge: smaller, and inside it) */
        float k = t->fx == TILE_FX_POP ? pop(t->fx_t) : 1, rr = (small ? 3.5f : 5) * k;
        cui_vec2 low = small ? (cui_vec2){ box.x + d - 5.5f, box.y + d - 5.5f } : (cui_vec2){ box.x + d - 2, box.y + d - 2 };
        if (rr > 0.3f) {
            cui_draw_circle(ui, low, rr + 2, surface);
            cui_draw_circle(ui, low, rr, ui_c(p->git[YC_GIT_ADDED]));
        }
    }
    /* the top corner: a count to answer, an error's "!"; else, running, the spinner */
    cui_vec2 at = d < 30 ? (cui_vec2){ box.x + d - 6.5f, box.y + 6.5f } : (cui_vec2){ box.x + d - 2, box.y + 2 };   /* (small: inside) */
    if (ask) {
        char n[8];
        if (ask == TILE_ERROR) yc_snprintf(n, sizeof n, "!");
        else if (t->count > 99) yc_snprintf(n, sizeof n, "99+");
        else yc_snprintf(n, sizeof n, "%d", t->count > 0 ? t->count : 1);
        bool small = d < 30;
        float bfs = small ? 9 : 10.5f, tw = cui_measure_text(ui, CUI_FONT_MEDIUM, bfs, n, -1).width, bh = small ? 13 : 17, bw = fmaxf(bh, tw + (small ? 6 : 8));
        cui_rect b = small ? (cui_rect){ box.x + d - bw, box.y, bw, bh } : (cui_rect){ at.x - bw / 2 + 2, at.y - bh / 2 - 1, bw, bh };
        cui_color col = ui_c(ask == TILE_ERROR ? p->error : p->warning);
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
    }
}
