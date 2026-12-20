/* Mermaid diagrams of fenced code blocks (diagram/mermaid.c parses and lays them out into a scene), drawn
 * on one canvas: boxes in their shapes, lines smooth through their points with their ends, text as it
 * was measured, pie wedges; the colors are roles, the theme's. A scene is made once per source and kept
 * compact (DIAGRAMS of them, the least recently used out, never one drawn this frame). Wider than the
 * space there is, it is drawn smaller (down to MIN_SCALE), then it scrolls sideways. A kind not drawn
 * here, or a source that does not parse, is left to the code block. */
#include "ui/ui_internal.h"
#include "diagram/mermaid.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define DIAGRAMS 32   /* scenes kept (compact: their items, points and text) */
#define MIN_SCALE 0.6f

typedef struct { uint64_t key; yc_ditem *item; int n; float *pt; char *text; float w, h; int boxes; unsigned long used; bool failed; } dgm;
static dgm D_[DIAGRAMS];
static unsigned long frame_no;

/* ---- text: sizes by role, wrapped the same when measured and drawn ---- */

static float role_size(int role) { return role == YC_DT_TITLE ? KIT_FONT + 2 : role == YC_DT_SMALL ? KIT_FONT_SMALL : KIT_FONT; }
static cui_font role_font(int role) { return role == YC_DT_BOLD || role == YC_DT_TITLE ? CUI_FONT_MEDIUM : CUI_FONT_BODY; }
static float role_lh(int role) { return roundf(role_size(role) * 1.35f); }

typedef void (*line_fn)(void *u, const char *s, int n, float w);
static void wrap(cui_ctx *ui, const char *t, int len, int role, float max_w, line_fn line, void *u) {
    cui_font f = role_font(role);
    float size = role_size(role);
    int i = 0;
    while (i <= len) {
        int e = i;
        while (e < len && t[e] != '\n') e++;
        int s = i;
        if (s == e) line(u, t + s, 0, 0);   /* an empty line keeps its height */
        while (s < e) {   /* this hard line, cut at spaces past max_w */
            int best = -1, k = s;
            while (k < e) {
                int ws = k;
                while (ws < e && t[ws] != ' ') ws++;
                float w = cui_measure_text(ui, f, size, t + s, ws - s).width;
                if (max_w > 0 && w > max_w && best > s) break;
                best = ws;
                k = ws < e ? ws + 1 : e;
                if (max_w > 0 && w > max_w) break;
            }
            if (best <= s) best = e;
            line(u, t + s, best - s, cui_measure_text(ui, f, size, t + s, best - s).width);
            s = best < e ? best + 1 : e;
        }
        i = e + 1;
    }
}

typedef struct { float w; int lines; } measured;
static void count_line(void *u, const char *s, int n, float w) { (void)s; (void)n; measured *m = u; m->lines++; if (w > m->w) m->w = w; }

static void measure(void *user, const char *s, int n, int role, float max_w, float *w, float *h) {
    measured m = { 0, 0 };
    wrap(user, s, n, role, max_w, count_line, &m);
    *w = m.w;
    *h = (float)(m.lines ? m.lines : 1) * role_lh(role);
}

/* ---- the scenes kept ---- */

static uint64_t key_of(const char *code, int len) {
    uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < len; i++) h = (h ^ (uint8_t)code[i]) * 1099511628211ull;
    return h | 1;
}

static void drop(dgm *d) { free(d->item); free(d->pt); free(d->text); memset(d, 0, sizeof *d); }

static const dgm *scene_for(cui_ctx *ui, const char *code, int len) {
    uint64_t key = key_of(code, len);
    for (int i = 0; i < DIAGRAMS; i++) if (D_[i].key == key) { D_[i].used = frame_no; return D_[i].failed ? NULL : &D_[i]; }
    dgm *slot = NULL;
    for (int i = 0; i < DIAGRAMS; i++) {
        if (!D_[i].key) { slot = &D_[i]; break; }
        if (D_[i].used != frame_no && (!slot || D_[i].used < slot->used)) slot = &D_[i];
    }
    if (!slot) return NULL;   /* all drawn this frame: this one waits */
    drop(slot);
    static yc_dscene work;   /* large: built here, kept compact (UI thread) */
    slot->key = key;
    slot->used = frame_no;
    if (!yc_mermaid_build(code, (size_t)len, measure, ui, &work)) { slot->failed = true; return NULL; }
    slot->item = malloc(sizeof *slot->item * (size_t)work.n);
    slot->pt = malloc(sizeof(float) * 2 * (size_t)(work.npt ? work.npt : 1));
    slot->text = malloc(work.ntext ? work.ntext : 1);
    if (!slot->item || !slot->pt || !slot->text) abort();
    memcpy(slot->item, work.item, sizeof *slot->item * (size_t)work.n);
    memcpy(slot->pt, work.pt, sizeof(float) * 2 * (size_t)work.npt);
    memcpy(slot->text, work.text, work.ntext);
    slot->n = work.n; slot->w = work.width; slot->h = work.height;
    for (int i = 0; i < work.n; i++) slot->boxes += work.item[i].kind == YC_DI_BOX;
    return slot;
}

/* ---- colors ---- */

static cui_color fill_of(const kit_palette *p, int c) {
    switch (c) {
    case YC_DC_NONE: return (cui_color){ 0, 0, 0, 0 };
    case YC_DC_NODE: return kit_c(kit_alpha(p->accent_fill, 0.12f));
    case YC_DC_CLUSTER: return kit_c(kit_alpha(p->text, 0.04f));
    case YC_DC_NOTE: return kit_c(kit_alpha(p->warning, 0.20f));
    case YC_DC_ACCENT: return kit_c(p->accent_fill);
    case YC_DC_MUTED: return kit_c(kit_alpha(p->text_dim, 0.22f));
    case YC_DC_CRIT: return kit_c(kit_alpha(p->error, 0.75f));
    case YC_DC_DONE: return kit_c(kit_alpha(p->text_dim, 0.45f));
    case YC_DC_ACTIVE: return kit_c(kit_alpha(p->accent_fill, 0.45f));
    case YC_DC_BG: return kit_c(p->editor_bg);
    case YC_DC_GRID: return kit_c(kit_alpha(p->text, 0.08f));
    case YC_DC_LINE: return kit_c(p->text_muted);
    case YC_DC_TEXT: return kit_c(p->text);
    case YC_DC_TEXT_MUTED: return kit_c(p->text_muted);
    case YC_DC_ON_ACCENT: return kit_c(p->text_on_accent);
    default:
        if (c >= YC_DC_SOLID) return kit_c(p->badges[(c - YC_DC_SOLID) % KIT_BADGE_COLORS].bg);
        return kit_c(kit_alpha(p->badges[(c - YC_DC_PAL) % KIT_BADGE_COLORS].bg, 0.20f));
    }
}

static cui_color stroke_of(const kit_palette *p, int c) {
    switch (c) {
    case YC_DC_NONE: return (cui_color){ 0, 0, 0, 0 };
    case YC_DC_ACCENT: return kit_c(p->accent);
    case YC_DC_LINE: return kit_c(p->text_muted);
    case YC_DC_GRID: return kit_c(kit_alpha(p->text, 0.22f));
    case YC_DC_TEXT: return kit_c(p->text);
    case YC_DC_TEXT_MUTED: return kit_c(p->text_muted);
    case YC_DC_NOTE: return kit_c(kit_alpha(p->warning, 0.8f));
    case YC_DC_CRIT: return kit_c(p->error);
    case YC_DC_ON_ACCENT: return kit_c(p->text_on_accent);
    case YC_DC_BG: return kit_c(p->editor_bg);
    default:
        if (c >= YC_DC_SOLID) return kit_c(p->badges[(c - YC_DC_SOLID) % KIT_BADGE_COLORS].bg);
        if (c >= YC_DC_PAL) return kit_c(p->badges[(c - YC_DC_PAL) % KIT_BADGE_COLORS].bg);
        return fill_of(p, c);
    }
}

/* ---- drawing ---- */

typedef struct { const dgm *d; float scale; } dgm_paint;
typedef struct { cui_ctx *ui; float ox, oy, s; } xf;

static cui_vec2 at(const xf *t, float x, float y) { return (cui_vec2){ t->ox + x * t->s, t->oy + y * t->s }; }

static void poly(cui_ctx *ui, const cui_vec2 *v, int n, cui_color fill, cui_color edge, float th) {
    if (fill.a) cui_draw_polygon(ui, v, n, fill);
    if (edge.a) cui_draw_polyline(ui, v, n, th, edge, true);
}

static void ellipse_pts(cui_vec2 *out, int n, float cx, float cy, float rx, float ry, float a0, float a1) {
    for (int k = 0; k < n; k++) { float a = a0 + (a1 - a0) * (float)k / (float)(n - 1); out[k] = (cui_vec2){ cx + cosf(a) * rx, cy + sinf(a) * ry }; }
}

typedef struct { cui_ctx *ui; float cx, y, lh, s; cui_font f; float size; cui_color c; int k, align; float left, width; } draw_ctx;
static void draw_line_text(void *u, const char *str, int n, float w) {
    draw_ctx *d = u;
    float x = d->align == YC_DA_LEFT ? d->left : d->align == YC_DA_RIGHT ? d->left + d->width - w * d->s : d->cx - w * d->s / 2;
    if (n > 0) cui_draw_text(d->ui, d->f, d->size, (cui_vec2){ x, kit_text_top(d->ui, d->f, d->size, d->y + (float)d->k * d->lh, d->lh) }, d->c, str, n);
    d->k++;
}

/* text in a box (screen units), wrapped at `wrap` as measured, vertically centered */
static void text_in(cui_ctx *ui, const char *t, int n, int role, int align, float wrapw, cui_rect b, float s, cui_color c) {
    if (!t || n <= 0) return;
    measured m = { 0, 0 };
    wrap(ui, t, n, role, wrapw, count_line, &m);
    float lh = role_lh(role) * s, th = (float)(m.lines ? m.lines : 1) * lh;
    draw_ctx d = { ui, b.x + b.w / 2, b.y + (b.h - th) / 2, lh, s, role_font(role), role_size(role) * s, c, 0, align, b.x, b.w };
    wrap(ui, t, n, role, wrapw, draw_line_text, &d);
}

/* a box's shape in fill and edge; where its text goes */
static cui_rect shape(cui_ctx *ui, const xf *t, const yc_ditem *it, const kit_palette *p, cui_color fill, cui_color edge) {
    cui_rect b = { t->ox + it->x * t->s, t->oy + it->y * t->s, it->w * t->s, it->h * t->s };
    float th = (it->bold_border ? 2.5f : 1.25f), s = t->s, cx = b.x + b.w / 2, cy = b.y + b.h / 2;
    cui_rect tb = b;   /* where the text goes */
    switch (it->shape) {
    case YC_DS_ROUND: cui_draw_rect_border(ui, b, CUI_CORNERS(8 * s), fill, edge, edge.a ? th : 0); break;
    case YC_DS_STADIUM: case YC_DS_CIRCLE: cui_draw_rect_border(ui, b, CUI_CORNERS((b.h < b.w ? b.h : b.w) / 2), fill, edge, edge.a ? th : 0); break;
    case YC_DS_DCIRCLE:
        cui_draw_rect_border(ui, b, CUI_CORNERS(b.h / 2), fill, edge, edge.a ? th : 0);
        cui_draw_rect_border(ui, (cui_rect){ b.x + 4 * s, b.y + 4 * s, b.w - 8 * s, b.h - 8 * s }, CUI_CORNERS(b.h / 2 - 4 * s), (cui_color){ 0, 0, 0, 0 }, edge, th);
        break;
    case YC_DS_DIAMOND: { cui_vec2 v[4] = { { cx, b.y }, { b.x + b.w, cy }, { cx, b.y + b.h }, { b.x, cy } }; poly(ui, v, 4, fill, edge, th); break; }
    case YC_DS_HEXAGON: {
        float in = b.h / 2;
        cui_vec2 v[6] = { { b.x + in, b.y }, { b.x + b.w - in, b.y }, { b.x + b.w, cy }, { b.x + b.w - in, b.y + b.h }, { b.x + in, b.y + b.h }, { b.x, cy } };
        poly(ui, v, 6, fill, edge, th);
        break;
    }
    case YC_DS_PARALLEL: case YC_DS_PARALLEL_ALT: case YC_DS_TRAPEZOID: case YC_DS_TRAPEZOID_ALT: {
        float k = b.h / 2;
        cui_vec2 v[4];
        if (it->shape == YC_DS_PARALLEL) { v[0] = (cui_vec2){ b.x + k, b.y }; v[1] = (cui_vec2){ b.x + b.w, b.y }; v[2] = (cui_vec2){ b.x + b.w - k, b.y + b.h }; v[3] = (cui_vec2){ b.x, b.y + b.h }; }
        else if (it->shape == YC_DS_PARALLEL_ALT) { v[0] = (cui_vec2){ b.x, b.y }; v[1] = (cui_vec2){ b.x + b.w - k, b.y }; v[2] = (cui_vec2){ b.x + b.w, b.y + b.h }; v[3] = (cui_vec2){ b.x + k, b.y + b.h }; }
        else if (it->shape == YC_DS_TRAPEZOID) { v[0] = (cui_vec2){ b.x + k, b.y }; v[1] = (cui_vec2){ b.x + b.w - k, b.y }; v[2] = (cui_vec2){ b.x + b.w, b.y + b.h }; v[3] = (cui_vec2){ b.x, b.y + b.h }; }
        else { v[0] = (cui_vec2){ b.x, b.y }; v[1] = (cui_vec2){ b.x + b.w, b.y }; v[2] = (cui_vec2){ b.x + b.w - k, b.y + b.h }; v[3] = (cui_vec2){ b.x + k, b.y + b.h }; }
        poly(ui, v, 4, fill, edge, th);
        break;
    }
    case YC_DS_ASYM: {
        float k = b.h / 3;
        cui_vec2 body[4] = { { b.x + k, b.y }, { b.x + b.w, b.y }, { b.x + b.w, b.y + b.h }, { b.x + k, b.y + b.h } };
        cui_vec2 t1[3] = { { b.x, b.y }, { b.x + k, b.y }, { b.x + k, cy } }, t2[3] = { { b.x + k, cy }, { b.x + k, b.y + b.h }, { b.x, b.y + b.h } };
        if (fill.a) { cui_draw_polygon(ui, body, 4, fill); cui_draw_polygon(ui, t1, 3, fill); cui_draw_polygon(ui, t2, 3, fill); }
        cui_vec2 v[5] = { { b.x, b.y }, { b.x + b.w, b.y }, { b.x + b.w, b.y + b.h }, { b.x, b.y + b.h }, { b.x + k, cy } };
        if (edge.a) cui_draw_polyline(ui, v, 5, th, edge, true);
        break;
    }
    case YC_DS_SUBROUTINE:
        cui_draw_rect_border(ui, b, CUI_CORNERS(2), fill, edge, edge.a ? th : 0);
        if (edge.a) { cui_draw_line(ui, (cui_vec2){ b.x + 8 * s, b.y }, (cui_vec2){ b.x + 8 * s, b.y + b.h }, th, edge); cui_draw_line(ui, (cui_vec2){ b.x + b.w - 8 * s, b.y }, (cui_vec2){ b.x + b.w - 8 * s, b.y + b.h }, th, edge); }
        break;
    case YC_DS_CYLINDER: {
        float e = 8 * s;
        cui_vec2 top[24], bot[13];
        if (fill.a) cui_draw_rect(ui, (cui_rect){ b.x, b.y + e, b.w, b.h - 2 * e }, CUI_CORNERS(0), fill);
        ellipse_pts(top, 24, cx, b.y + e, b.w / 2, e, 0, 6.2831853f);
        ellipse_pts(bot, 13, cx, b.y + b.h - e, b.w / 2, e, 0, 3.14159265f);
        if (fill.a) { cui_draw_polygon(ui, top, 24, fill); cui_draw_polygon(ui, bot, 13, fill); }
        if (edge.a) {
            cui_draw_polyline(ui, top, 24, th, edge, true);
            cui_draw_polyline(ui, bot, 13, th, edge, false);
            cui_draw_line(ui, (cui_vec2){ b.x, b.y + e }, (cui_vec2){ b.x, b.y + b.h - e }, th, edge);
            cui_draw_line(ui, (cui_vec2){ b.x + b.w, b.y + e }, (cui_vec2){ b.x + b.w, b.y + b.h - e }, th, edge);
        }
        tb.y += e; tb.h -= e;
        break;
    }
    case YC_DS_DOT: cui_draw_rect(ui, b, CUI_CORNERS(b.w / 2), kit_c(p->text)); break;
    case YC_DS_BULLSEYE:
        cui_draw_rect_border(ui, b, CUI_CORNERS(b.w / 2), (cui_color){ 0, 0, 0, 0 }, kit_c(p->text), 1.5f);
        cui_draw_rect(ui, (cui_rect){ b.x + 4 * s, b.y + 4 * s, b.w - 8 * s, b.h - 8 * s }, CUI_CORNERS((b.w - 8 * s) / 2), kit_c(p->text));
        break;
    case YC_DS_BAR: cui_draw_rect(ui, b, CUI_CORNERS(2), kit_c(p->text)); break;
    case YC_DS_NOTE: cui_draw_rect_border(ui, b, CUI_CORNERS(2), fill_of(p, YC_DC_NOTE), stroke_of(p, YC_DC_NOTE), 1); break;
    case YC_DS_ACTOR: {
        cui_color c = edge.a ? edge : kit_c(p->text_muted);
        float hx = cx, hy = b.y + 7 * s, r = 6 * s;
        cui_draw_rect_border(ui, (cui_rect){ hx - r, hy - r, 2 * r, 2 * r }, CUI_CORNERS(r), (cui_color){ 0, 0, 0, 0 }, c, 1.5f);
        cui_draw_line(ui, (cui_vec2){ hx, hy + r }, (cui_vec2){ hx, hy + r + 12 * s }, 1.5f, c);
        cui_draw_line(ui, (cui_vec2){ hx - 9 * s, hy + r + 5 * s }, (cui_vec2){ hx + 9 * s, hy + r + 5 * s }, 1.5f, c);
        cui_draw_line(ui, (cui_vec2){ hx, hy + r + 12 * s }, (cui_vec2){ hx - 7 * s, hy + r + 22 * s }, 1.5f, c);
        cui_draw_line(ui, (cui_vec2){ hx, hy + r + 12 * s }, (cui_vec2){ hx + 7 * s, hy + r + 22 * s }, 1.5f, c);
        tb.y = b.y + 36 * s; tb.h = b.h - 36 * s;
        break;
    }
    case YC_DS_UNDERLINE: if (edge.a) cui_draw_rect(ui, (cui_rect){ b.x, b.y + b.h - 2 * s, b.w, 2 * s }, CUI_CORNERS(1), edge); break;
    case YC_DS_PLAIN: break;
    default: cui_draw_rect_border(ui, b, CUI_CORNERS(3 * s), fill, edge, edge.a ? th : 0); break;
    }
    return tb;
}

static void box(cui_ctx *ui, const xf *t, const dgm *dg, const yc_ditem *it, const kit_palette *p) {
    cui_color fill = fill_of(p, it->fill), edge = stroke_of(p, it->stroke), none = { 0, 0, 0, 0 };
    /* a see-through tint (a node's, a hue's) over the page first, so lines behind it do not show through;
     * a cluster's stays see-through (one inside another is darker) */
    bool tint = fill.a > 0 && fill.a < 250 && it->fill != YC_DC_CLUSTER && it->fill != YC_DC_GRID && it->shape != YC_DS_DOT &&
                it->shape != YC_DS_BULLSEYE && it->shape != YC_DS_BAR && it->shape != YC_DS_ACTOR;
    if (tint) shape(ui, t, it, p, kit_c(p->editor_bg), none);
    cui_rect tb = shape(ui, t, it, p, fill, edge);
    float s = t->s;
    if (it->text >= 0) {
        cui_color tc = it->tcolor ? stroke_of(p, it->tcolor) : kit_c(p->text);
        text_in(ui, dg->text + it->text, it->len, it->role, YC_DA_CENTER, it->wrap, tb, s, tc);
    }
}

/* a line end: its marker at P, pointing along (dx, dy); how far back the line stops */
static float end_mark(cui_ctx *ui, int kind, cui_vec2 P, float dx, float dy, float s, cui_color c, cui_color bg, float th) {
    float nx = -dy, ny = dx, L;
#define PT(a, b) ((cui_vec2){ P.x - dx * (a) * s + nx * (b) * s, P.y - dy * (a) * s + ny * (b) * s })
    switch (kind) {
    case YC_DE_ARROW: { cui_vec2 v[3] = { P, PT(9, 4.5f), PT(9, -4.5f) }; cui_draw_polygon(ui, v, 3, c); return 8 * s; }
    case YC_DE_OPEN: cui_draw_line(ui, P, PT(9, 4.5f), th, c); cui_draw_line(ui, P, PT(9, -4.5f), th, c); return 0;
    case YC_DE_HALF: cui_draw_line(ui, P, PT(9, 4.5f), th, c); return 0;
    case YC_DE_TRIANGLE: { cui_vec2 v[3] = { P, PT(12, 6), PT(12, -6) }; cui_draw_polygon(ui, v, 3, bg); cui_draw_polyline(ui, v, 3, th, c, true); return 12 * s; }
    case YC_DE_DIAMOND: case YC_DE_DIAMOND_O: {
        cui_vec2 v[4] = { P, PT(8, 4.5f), PT(16, 0), PT(8, -4.5f) };
        cui_draw_polygon(ui, v, 4, kind == YC_DE_DIAMOND ? c : bg);
        cui_draw_polyline(ui, v, 4, th, c, true);
        return 16 * s;
    }
    case YC_DE_CIRCLE: { cui_vec2 m = PT(4, 0); cui_draw_rect(ui, (cui_rect){ m.x - 4 * s, m.y - 4 * s, 8 * s, 8 * s }, CUI_CORNERS(4 * s), c); return 8 * s; }
    case YC_DE_CROSS: { cui_draw_line(ui, PT(1, 4), PT(9, -4), th + 0.5f, c); cui_draw_line(ui, PT(1, -4), PT(9, 4), th + 0.5f, c); return 4 * s; }
    case YC_DE_ER_ONE: cui_draw_line(ui, PT(6, 6), PT(6, -6), th, c); cui_draw_line(ui, PT(11, 6), PT(11, -6), th, c); return 0;
    case YC_DE_ER_ZERO_ONE: {
        cui_draw_line(ui, PT(6, 6), PT(6, -6), th, c);
        cui_vec2 m = PT(15, 0);
        cui_draw_rect_border(ui, (cui_rect){ m.x - 4 * s, m.y - 4 * s, 8 * s, 8 * s }, CUI_CORNERS(4 * s), bg, c, th);
        return 0;
    }
    case YC_DE_ER_MANY: case YC_DE_ER_ZERO_MANY:
        cui_draw_line(ui, PT(0, 7), PT(11, 0), th, c);
        cui_draw_line(ui, PT(0, -7), PT(11, 0), th, c);
        cui_draw_line(ui, P, PT(11, 0), th, c);
        if (kind == YC_DE_ER_MANY) cui_draw_line(ui, PT(14, 6), PT(14, -6), th, c);
        else { cui_vec2 m = PT(18, 0); cui_draw_rect_border(ui, (cui_rect){ m.x - 4 * s, m.y - 4 * s, 8 * s, 8 * s }, CUI_CORNERS(4 * s), bg, c, th); }
        return 0;
    default: (void)L; return 0;
    }
#undef PT
}

#define LINE_SAMPLES 512
static void line(cui_ctx *ui, const xf *t, const dgm *dg, const yc_ditem *it, const kit_palette *p) {
    static cui_vec2 v[LINE_SAMPLES];
    int nv = 0, np = it->npts;
    const float *P = dg->pt + it->pts * 2;
    if (it->curve == 2 && np == 4) {   /* a cubic Bezier: its control points */
        for (int k = 0; k <= 24; k++) {
            float u = (float)k / 24, w = 1 - u;
            float x = w * w * w * P[0] + 3 * w * w * u * P[2] + 3 * w * u * u * P[4] + u * u * u * P[6];
            float y = w * w * w * P[1] + 3 * w * w * u * P[3] + 3 * w * u * u * P[5] + u * u * u * P[7];
            v[nv++] = at(t, x, y);
        }
    } else if (it->curve && np >= 3) {   /* Catmull-Rom through the points, as Bezier curves */
        for (int i = 0; i + 1 < np && nv < LINE_SAMPLES - 9; i++) {
            float x0 = P[(i > 0 ? i - 1 : i) * 2], y0 = P[(i > 0 ? i - 1 : i) * 2 + 1], x1 = P[i * 2], y1 = P[i * 2 + 1];
            float x2 = P[(i + 1) * 2], y2 = P[(i + 1) * 2 + 1], x3 = P[(i + 2 < np ? i + 2 : i + 1) * 2], y3 = P[(i + 2 < np ? i + 2 : i + 1) * 2 + 1];
            float c1x = x1 + (x2 - x0) / 6, c1y = y1 + (y2 - y0) / 6, c2x = x2 - (x3 - x1) / 6, c2y = y2 - (y3 - y1) / 6;
            for (int k = i ? 1 : 0; k <= 8; k++) {
                float u = (float)k / 8, w = 1 - u;
                float x = w * w * w * x1 + 3 * w * w * u * c1x + 3 * w * u * u * c2x + u * u * u * x2;
                float y = w * w * w * y1 + 3 * w * w * u * c1y + 3 * w * u * u * c2y + u * u * u * y2;
                v[nv++] = at(t, x, y);
            }
        }
    } else for (int i = 0; i < np && nv < LINE_SAMPLES; i++) v[nv++] = at(t, P[i * 2], P[i * 2 + 1]);
    if (nv < 2) return;
    cui_color c = stroke_of(p, it->stroke), bg = kit_c(p->editor_bg);
    float th = (it->thick ? 2.5f : 1.3f) * (t->s < 1 ? (t->s > 0.75f ? t->s : 0.75f) : 1);
    /* the ends first: the line stops where a filled marker starts */
    float ex = v[nv - 1].x - v[nv - 2].x, ey = v[nv - 1].y - v[nv - 2].y, el = sqrtf(ex * ex + ey * ey);
    float sx = v[0].x - v[1].x, sy = v[0].y - v[1].y, sl = sqrtf(sx * sx + sy * sy);
    cui_vec2 tip1 = v[nv - 1], tip0 = v[0];
    float back1 = el > 0 && it->end1 ? end_mark(ui, it->end1, tip1, ex / el, ey / el, t->s, c, bg, th) : 0;
    float back0 = sl > 0 && it->end0 ? end_mark(ui, it->end0, tip0, sx / sl, sy / sl, t->s, c, bg, th) : 0;
    if (back1 > 0 && el > back1) { v[nv - 1].x -= ex / el * back1; v[nv - 1].y -= ey / el * back1; }
    if (back0 > 0 && sl > back0) { v[0].x -= sx / sl * back0; v[0].y -= sy / sl * back0; }
    if (!it->dashed) { cui_draw_polyline(ui, v, nv, th, c, false); return; }
    float on = 5 * t->s, off = 4 * t->s, phase = 0;   /* dashes along the whole length */
    bool drawing = true;
    for (int i = 0; i + 1 < nv; i++) {
        float x = v[i].x, y = v[i].y, dx = v[i + 1].x - x, dy = v[i + 1].y - y, len = sqrtf(dx * dx + dy * dy), done = 0;
        if (len <= 0) continue;
        dx /= len; dy /= len;
        while (done < len) {
            float step = (drawing ? on : off) - phase, rest = len - done;
            if (step > rest) { if (drawing) cui_draw_line(ui, (cui_vec2){ x + dx * done, y + dy * done }, (cui_vec2){ x + dx * len, y + dy * len }, th, c); phase += rest; break; }
            if (drawing) cui_draw_line(ui, (cui_vec2){ x + dx * done, y + dy * done }, (cui_vec2){ x + dx * (done + step), y + dy * (done + step) }, th, c);
            done += step;
            phase = 0;
            drawing = !drawing;
        }
    }
}

static void wedge(cui_ctx *ui, const xf *t, const yc_ditem *it, const kit_palette *p) {
    cui_color c = stroke_of(p, it->fill);
    cui_vec2 ctr = at(t, it->x, it->y);
    float r = it->w * t->s, a0 = it->a0, a1 = it->a1;
    for (float a = a0; a < a1 - 1e-4f;) {   /* convex pieces of at most a quarter */
        float b = a + 1.5707963f < a1 ? a + 1.5707963f : a1, b2 = b < a1 ? b + 0.02f : b;   /* pieces overlap a little: no seam between them */
        cui_vec2 v[12];
        v[0] = ctr;
        for (int k = 0; k <= 10; k++) { float ang = a + (b2 - a) * (float)k / 10; v[k + 1] = (cui_vec2){ ctr.x + sinf(ang) * r, ctr.y - cosf(ang) * r }; }
        cui_draw_polygon(ui, v, 12, c);
        a = b;
    }
    cui_vec2 e0 = { ctr.x + sinf(a0) * r, ctr.y - cosf(a0) * r };
    cui_draw_line(ui, ctr, e0, 1.5f, kit_c(p->editor_bg));   /* the cut between slices */
}

static void paint_diagram(cui_ctx *ui, cui_rect r, void *user) {
    const dgm_paint *dp = user;
    const dgm *dg = dp->d;
    const kit_palette *p = kit_pal();
    xf t = { ui, r.x, r.y, dp->scale };
    for (int i = 0; i < dg->n; i++) {
        const yc_ditem *it = &dg->item[i];
        if (it->kind == YC_DI_BOX) box(ui, &t, dg, it, p);
        else if (it->kind == YC_DI_LINE) line(ui, &t, dg, it, p);
        else if (it->kind == YC_DI_WEDGE) wedge(ui, &t, it, p);
        else if (it->kind == YC_DI_TEXT && it->text >= 0) {
            cui_rect b = { t.ox + it->x * t.s, t.oy + it->y * t.s, it->w * t.s, it->h * t.s };
            text_in(ui, dg->text + it->text, it->len, it->role, it->align, it->w, b, t.s, stroke_of(p, it->stroke ? it->stroke : YC_DC_TEXT));
        }
    }
}

bool ui_mermaid_view(cui_ctx *ui, const char *id, const char *code, int len, float max_w) {
    if (!yc_mermaid_kind(code, (size_t)len)) return false;
    const dgm *dg = scene_for(ui, code, len);
    if (!dg || dg->w <= 0) return false;   /* nothing to draw: the source as code */
    float avail = max_w > 0 ? max_w : 600, scale = dg->w > avail ? avail / dg->w : 1;
    if (scale < MIN_SCALE) scale = MIN_SCALE;
    float w = ceilf(dg->w * scale) + 2, h = ceilf(dg->h * scale) + 2;
    dgm_paint dp = { dg, scale };
    cui_push_id(ui, id);
    cui_box(ui, .id = "diagram", .dir = CUI_ROW, .scroll_x = w > avail, .width = CUI_FILL, .pad_top = 8, .pad_bottom = 8,
            .justify = w > avail ? CUI_JUSTIFY_START : CUI_JUSTIFY_CENTER) {   /* too wide even smaller: it scrolls sideways */
        cui_canvas(ui, "picture", CUI_PX(w), CUI_PX(h), paint_diagram, &dp, sizeof dp);
    }
    cui_pop_id(ui);
    return true;
}

void ui_diagrams_frame(void) { frame_no++; }

/* self test: the diagrams drawn last frame, and the boxes of the largest */
int ui_diagrams_test(int *boxes) {
    int n = 0;
    *boxes = 0;
    for (int i = 0; i < DIAGRAMS; i++)
        if (D_[i].key && !D_[i].failed && D_[i].used + 1 >= frame_no) { n++; if (D_[i].boxes > *boxes) *boxes = D_[i].boxes; }
    return n;
}
