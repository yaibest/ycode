/* Diagrams of fenced code blocks: a ```mermaid mind map (diagram/mindmap.c parses it and lays it out),
 * drawn on one canvas: curved branches from the root in a color each, the nodes in their shapes, the
 * root filled with the accent. Laid out once per source (MAPS kept, the least recently used out, never
 * one drawn this frame); wider than the space there is, it is drawn smaller (down to MIN_SCALE), then it
 * scrolls sideways. Other diagrams are left to the code block. */
#include "ui/ui_internal.h"
#include "diagram/mindmap.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define MAPS 8
#define MIN_SCALE 0.6f
#define WRAP_W 200.0f      /* a node's text wraps past this */
#define GAP_X 36.0f
#define GAP_Y 10.0f

typedef struct { uint64_t key; yc_mindmap *m; unsigned long used; } map_slot;
static map_slot MAPS_[MAPS];
static unsigned long frame_no;

static float text_size(int depth) { return depth == 0 ? UI_FONT + 3 : depth == 1 ? UI_FONT : UI_FONT_SMALL; }
static cui_font text_font(int depth) { return depth <= 1 ? CUI_FONT_MEDIUM : CUI_FONT_BODY; }

/* a node's text in lines: its own breaks, then words past WRAP_W; calls line(s, n) for each */
typedef void (*line_fn)(void *u, const char *s, int n, float w);
static void wrap(cui_ctx *ui, const char *t, int len, int depth, line_fn line, void *u) {
    cui_font f = text_font(depth);
    float size = text_size(depth);
    int i = 0;
    while (i <= len) {
        int e = i;
        while (e < len && t[e] != '\n') e++;
        int s = i;   /* this hard line, cut at spaces when too wide */
        while (s < e) {
            int best = -1, k = s;
            while (k < e) {
                int ws = k;
                while (ws < e && t[ws] != ' ') ws++;
                float w = cui_measure_text(ui, f, size, t + s, ws - s).width;
                if (w > WRAP_W && best > s) break;
                best = ws;
                k = ws < e ? ws + 1 : e;
                if (w > WRAP_W) break;
            }
            if (best <= s) best = e;
            line(u, t + s, best - s, cui_measure_text(ui, f, size, t + s, best - s).width);
            s = best < e ? best + 1 : e;
        }
        if (s == e && i == e) line(u, t + s, 0, 0);   /* an empty line keeps its height */
        i = e + 1;
    }
}

typedef struct { float w; int lines; } measured;
static void count_line(void *u, const char *s, int n, float w) { (void)s; (void)n; measured *m = u; m->lines++; if (w > m->w) m->w = w; }

static void measure(void *user, const char *text, int len, int depth, float *w, float *h) {
    cui_ctx *ui = user;
    measured m = { 0, 0 };
    wrap(ui, text, len, depth, count_line, &m);
    float lh = roundf(text_size(depth) * 1.35f);
    *w = m.w > 0 ? m.w : 8;
    *h = (float)(m.lines ? m.lines : 1) * lh;
}

static uint64_t key_of(const char *code, int len) {
    uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < len; i++) h = (h ^ (uint8_t)code[i]) * 1099511628211ull;
    return h | 1;
}

/* the map of this source, laid out: kept, or made now */
static yc_mindmap *map_for(cui_ctx *ui, const char *code, int len) {
    uint64_t key = key_of(code, len);
    for (int i = 0; i < MAPS; i++) if (MAPS_[i].key == key && MAPS_[i].m) { MAPS_[i].used = frame_no; return MAPS_[i].m; }
    map_slot *slot = NULL;
    for (int i = 0; i < MAPS; i++) {
        if (!MAPS_[i].m) { slot = &MAPS_[i]; break; }
        if (MAPS_[i].used != frame_no && (!slot || MAPS_[i].used < slot->used)) slot = &MAPS_[i];
    }
    if (!slot) return NULL;   /* all drawn this frame: this one waits */
    if (!slot->m) slot->m = malloc(sizeof *slot->m);
    if (!slot->m) abort();
    if (!yc_mindmap_parse(code, (size_t)len, slot->m)) { slot->key = 0; return NULL; }
    yc_mindmap_layout(slot->m, measure, ui, GAP_X, GAP_Y);
    slot->key = key;
    slot->used = frame_no;
    return slot->m;
}

typedef struct { const yc_mindmap *m; float scale; } map_paint;
typedef struct { cui_ctx *ui; float y, lh, cx, scale; cui_font f; float size; cui_color c; int k; } draw_ctx;

static void draw_line(void *u, const char *s, int n, float w) {   /* w: measured at the full size */
    draw_ctx *d = u;
    if (n > 0) cui_draw_text(d->ui, d->f, d->size, (cui_vec2){ d->cx - w * d->scale / 2, ui_text_top(d->ui, d->f, d->size, d->y + (float)d->k * d->lh, d->lh) }, d->c, s, n);
    d->k++;
}

static cui_color branch_color(const yc_palette *p, int branch) { return ui_c(p->badges[(branch < 0 ? 0 : branch) % YC_BADGE_COLORS].bg); }

static void paint_map(cui_ctx *ui, cui_rect r, void *user) {
    const map_paint *mp = user;
    const yc_mindmap *m = mp->m;
    const yc_palette *p = ui_pal();
    float s = mp->scale, ox = r.x, oy = r.y;
    for (int i = 1; i < m->count; i++) {   /* the branches first, under the nodes: a curve from the parent's side */
        const yc_mm_node *n = &m->n[i], *pa = &m->n[n->parent < 0 ? 0 : n->parent];
        float px = pa->side == 0 ? (n->side > 0 ? pa->x + pa->w : pa->x) : (n->side > 0 ? pa->x + pa->w : pa->x);
        float py = pa->shape == YC_MM_PLAIN && n->parent > 0 ? pa->y + pa->h : pa->y + pa->h / 2, cx = n->side > 0 ? n->x : n->x + n->w, cy = n->y + n->h / 2;   /* a plain node's line is where it goes on */
        if (n->shape == YC_MM_PLAIN) cy = n->y + n->h;   /* a plain node's line is its bottom */
        cui_vec2 pts[17];
        for (int k = 0; k <= 16; k++) {
            float t = (float)k / 16, u = 1 - t, mx = (px + cx) / 2;
            float x = u * u * u * px + 3 * u * u * t * mx + 3 * u * t * t * mx + t * t * t * cx;
            float y = u * u * u * py + 3 * u * u * t * py + 3 * u * t * t * cy + t * t * t * cy;
            pts[k] = (cui_vec2){ ox + x * s, oy + y * s };
        }
        float th = (n->depth == 1 ? 2.5f : n->depth == 2 ? 1.75f : 1.25f) * (s < 1 ? s : 1);
        cui_draw_polyline(ui, pts, 17, th, cui_alpha(branch_color(p, n->branch), 0.85f), false);
    }
    for (int i = 0; i < m->count; i++) {
        const yc_mm_node *n = &m->n[i];
        cui_rect b = { ox + n->x * s, oy + n->y * s, n->w * s, n->h * s };
        cui_color c = branch_color(p, n->branch), fill = i == 0 ? ui_c(p->accent_fill) : cui_alpha(c, 0.16f);
        switch (i == 0 && n->shape == YC_MM_PLAIN ? YC_MM_ROUNDED : n->shape) {
        case YC_MM_PLAIN:
            cui_draw_rect(ui, (cui_rect){ b.x, b.y + b.h - 2 * s, b.w, 2 * s }, CUI_CORNERS(1), c);
            break;
        case YC_MM_SQUARE: cui_draw_rect_border(ui, b, CUI_CORNERS(2), fill, c, 1.25f); break;
        case YC_MM_ROUNDED: cui_draw_rect_border(ui, b, CUI_CORNERS(8 * s), fill, i == 0 ? fill : c, 1.25f); break;
        case YC_MM_CIRCLE: case YC_MM_BANG: case YC_MM_CLOUD:
            cui_draw_rect_border(ui, b, CUI_CORNERS(b.h / 2), fill, i == 0 ? fill : c, n->shape == YC_MM_BANG ? 2.5f : 1.25f);
            break;
        case YC_MM_HEXAGON: {
            float in = b.h / 2;
            cui_vec2 hx[6] = { { b.x + in, b.y }, { b.x + b.w - in, b.y }, { b.x + b.w, b.y + b.h / 2 }, { b.x + b.w - in, b.y + b.h }, { b.x + in, b.y + b.h }, { b.x, b.y + b.h / 2 } };
            cui_draw_polygon(ui, hx, 6, fill);
            cui_draw_polyline(ui, hx, 6, 1.25f, c, true);
            break;
        }
        }
        float size = text_size(n->depth) * s, lh = roundf(text_size(n->depth) * 1.35f) * s;
        measured mm = { 0, 0 };
        wrap(ui, n->text, n->len, n->depth, count_line, &mm);
        float th = (float)(mm.lines ? mm.lines : 1) * lh;
        draw_ctx d = { ui, b.y + (b.h - th) / 2 - (n->shape == YC_MM_PLAIN ? 1 : 0), lh, b.x + b.w / 2, s, text_font(n->depth), size,
                       i == 0 ? ui_c(p->text_on_accent) : ui_c(p->text), 0 };
        wrap(ui, n->text, n->len, n->depth, draw_line, &d);   /* the lines as measured, drawn at the scale */
    }
}

bool ui_mindmap_view(cui_ctx *ui, const char *id, const char *code, int len, float max_w) {
    if (!yc_mindmap_is(code, (size_t)len)) return false;
    yc_mindmap *m = map_for(ui, code, len);
    if (!m || m->width <= 0) return false;   /* nothing to draw: the source as code */
    float avail = max_w > 0 ? max_w : 600, scale = m->width > avail ? avail / m->width : 1;
    if (scale < MIN_SCALE) scale = MIN_SCALE;
    float w = ceilf(m->width * scale) + 2, h = ceilf(m->height * scale) + 2;
    map_paint mp = { m, scale };
    cui_push_id(ui, id);
    cui_box(ui, .id = "map", .dir = CUI_ROW, .scroll_x = w > avail, .width = CUI_FILL, .pad_top = 8, .pad_bottom = 8,
            .justify = w > avail ? CUI_JUSTIFY_START : CUI_JUSTIFY_CENTER) {   /* too wide even smaller: it scrolls sideways */
        cui_canvas(ui, "mindmap", CUI_PX(w), CUI_PX(h), paint_map, &mp, sizeof mp);
    }
    cui_pop_id(ui);
    return true;
}

void ui_diagrams_frame(void) { frame_no++; }

/* self test: the maps drawn last frame, and the nodes of the largest */
int ui_diagrams_test(int *nodes) {
    int n = 0;
    *nodes = 0;
    for (int i = 0; i < MAPS; i++)
        if (MAPS_[i].m && MAPS_[i].key && MAPS_[i].used + 1 >= frame_no) { n++; if (MAPS_[i].m->count > *nodes) *nodes = MAPS_[i].m->count; }
    return n;
}
