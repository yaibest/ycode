/* split.h: two parts, one sized, its open, close, maximize and cover motions and its divider, in one place
 * (batch 14 L2). Replaces what threadpage.c (the page and the panel; the drawer), botpage.c (the conversation
 * and the bot's panel) and chrome.c (the sidebar; the terminal under the content) each did on its own. */
#include "ui/ui_internal.h"
#include "ui/layout/split.h"
#include <assert.h>
#include <math.h>
#include <string.h>

#define DEPTH 16       /* splits inside splits, built at once (the layout tree's, then a bot page, then its conversation's sub-agent panel); past it the
                        * deeper ones share a spare frame (their sizes may be off; the outer ones and the count stay right) */
#define GRIP 5.0f      /* UI_DIV_GRIP's length */
#define DRAGS 8        /* dividers dragged or probed, by id; past it a new one is not remembered (not dragged, not probed) */

typedef struct {
    ui_split_opts o;
    ui_split_info i;
    float inner;         /* the divider inside the sized part (LINE 1, GRIP 5, else 0) */
    float gap_len;       /* the gap between the parts now */
    bool settled;        /* open, not maximizing, not whole: the divider is dragged */
    float rest;          /* the other part's content length while squeezed */
    float fade;          /* its opacity then */
    int part;            /* the part being built, -1 none */
} frame;

static frame stack[DEPTH + 1];   /* [DEPTH]: the spare, shared past DEPTH */
static int depth;                 /* splits open; may pass DEPTH */
static frame *top(void) { return &stack[depth - 1 < DEPTH ? depth - 1 : DEPTH]; }

static struct { char id[32]; bool held; float m0, from; int squeezed; float lo, hi; } slots[DRAGS];   /* by the divider's or the side's id */

static int slot(const char *id, bool make) {
    if (!id || !*id) return -1;
    for (int i = 0; i < DRAGS; i++) if (slots[i].id[0] && !strcmp(slots[i].id, id)) return i;
    if (!make) return -1;
    for (int i = 0; i < DRAGS; i++)
        if (!slots[i].id[0]) {
            yc_snprintf(slots[i].id, sizeof slots[i].id, "%s", id);
            slots[i].lo = 1e9f; slots[i].hi = -1e9f;
            return i;
        }
    return -1;
}

int ui_split_test_squeezed(const char *side_id) {
    int s = slot(side_id, false);
    if (s < 0) return 0;
    int n = slots[s].squeezed;
    slots[s].squeezed = 0;
    return n;
}

float ui_split_test_span(const char *side_id) {
    int s = slot(side_id, false);
    if (s < 0) return 0;
    float v = slots[s].hi > slots[s].lo ? slots[s].hi - slots[s].lo : 0;
    slots[s].lo = 1e9f; slots[s].hi = -1e9f;
    return v;
}

/* the 5 pt divider: 1 pt in the separator's color; the accent, 2 pt, while hovered or held */
static void paint_grip(cui_ctx *ui, cui_rect r, void *user) {
    const bool *u = user;
    bool lit = u[0], vertical = u[1];
    const yc_palette *p = ui_pal();
    float w = lit ? 2 : 1;
    cui_rect line = vertical ? (cui_rect){ r.x, roundf(r.y + r.h / 2 - w / 2), r.w, w } : (cui_rect){ roundf(r.x + r.w / 2 - w / 2), r.y, w, r.h };
    cui_draw_rect(ui, line, CUI_CORNERS(0), ui_c(lit ? p->accent : p->separator));
}

/* the gap between two cards: an accent line, 2 pt, kept off the cards' rounded corners, while hovered or held */
static void paint_gap(cui_ctx *ui, cui_rect r, void *user) {
    const bool *u = user;
    bool lit = u[0], vertical = u[1];
    if (!lit) return;
    cui_rect line = vertical ? (cui_rect){ r.x + UI_RADIUS_CARD, roundf(r.y + r.h / 2 - 1), r.w - 2 * UI_RADIUS_CARD, 2 }
                             : (cui_rect){ roundf(r.x + r.w / 2 - 1), r.y + UI_RADIUS_CARD, 2, r.h - 2 * UI_RADIUS_CARD };
    cui_draw_rect(ui, line, CUI_CORNERS(1), ui_c(ui_pal()->accent));
}

static void set_len(const frame *f, cui_box *b, cui_size len) {
    if (f->o.vertical) { b->height = len; if (!b->width.kind) b->width = CUI_FILL; }
    else { b->width = len; if (!b->height.kind) b->height = CUI_FILL; }
}

/* the divider: dragged once settled, else a plain box of its length now */
static void divider(cui_ctx *ui, frame *f, bool gap) {
    const ui_split_opts *o = &f->o;
    float len = gap ? f->gap_len : f->inner;
    if (len <= 0) return;
    if (!gap && o->div == UI_DIV_LINE) {
        cui_box b = { .bg = ui_c(ui_pal()->separator) };
        set_len(f, &b, CUI_PX(len));
        cui_box_begin(ui, &b);
        cui_box_end(ui);
        return;
    }
    if (!f->settled || !o->div_id) {
        cui_box b = { 0 };
        set_len(f, &b, CUI_PX(len));
        cui_box_begin(ui, &b);
        cui_box_end(ui);
        return;
    }
    int s = slot(o->div_id, true);
    bool held = s >= 0 && slots[s].held;
    bool u[2] = { ui_hovering(ui, o->div_id) || held, o->vertical };
    cui_canvas_result r = o->vertical ? ui_painted(ui, o->div_id, CUI_FILL, CUI_PX(len), gap ? paint_gap : paint_grip, u, sizeof u)
                                      : ui_painted(ui, o->div_id, CUI_PX(len), CUI_FILL, gap ? paint_gap : paint_grip, u, sizeof u);
    if (s >= 0 && o->drag) {
        cui_vec2 mp = cui_mouse_pos(ui);
        float m = o->vertical ? mp.y : mp.x;
        if (r.pressed && !slots[s].held) { slots[s].held = true; slots[s].m0 = m; slots[s].from = o->drag_from; }
        if (slots[s].held) {
            if (!cui_mouse_down(ui, CUI_MOUSE_LEFT)) slots[s].held = false;
            else {
                float v = slots[s].from + (o->drag_back ? slots[s].m0 - m : m - slots[s].m0);
                if (v > o->drag_max) v = o->drag_max;
                if (v < o->drag_min) v = o->drag_min;
                if (o->drag_round) v = (float)(int)(v + 0.5f);
                *o->drag = v;
            }
        }
    }
    if (u[0]) cui_set_cursor(ui, o->vertical ? CUI_CURSOR_RESIZE_NS : CUI_CURSOR_RESIZE_EW);
}

void ui_split_begin(cui_ctx *ui, const ui_split_opts *o, ui_split_info *info) {
    assert(depth < DEPTH);
    depth++;
    frame *f = top();
    memset(f, 0, sizeof *f);
    f->o = *o;
    f->part = -1;
    ui_split_info *i = &f->i;
    float k = o->k < 0 ? 0 : o->k > 1 ? 1 : o->k, km = o->kmax < 0 ? 0 : o->kmax > 1 ? 1 : o->kmax;
    i->side_drawn = k > 0.002f;
    bool over = o->over && !o->whole;
    f->inner = (o->whole || over) ? 0 : o->div == UI_DIV_LINE ? 1 : o->div == UI_DIV_GRIP ? GRIP : 0;
    f->settled = k >= 0.998f && km <= 0.002f && !o->whole && !over;
    bool maxing = i->side_drawn && !o->whole && !over && km > 0.002f;
    if (o->whole) {
        i->len = o->total;
        i->shown = o->total;
        f->gap_len = 0;
        i->other_drawn = false;
    } else if (over) {
        i->len = o->total;
        i->shown = roundf(o->total * k);
        f->gap_len = 0;
        i->other_drawn = k < 0.998f;
        i->squeezed = i->side_drawn && i->other_drawn;
        f->rest = o->total;
        f->fade = kit_squeeze_opacity(k);
    } else {
        i->len = maxing ? roundf(o->size + (o->total - f->inner - o->size) * km) : o->size;
        i->shown = roundf((i->len + f->inner) * k);
        f->gap_len = o->div == UI_DIV_GAP ? roundf(o->gap * k * (1 - km)) : 0;
        i->other_drawn = true;
        i->squeezed = maxing;
        f->rest = o->total - roundf(o->gap * (o->div == UI_DIV_GAP) * k) - roundf((o->size + f->inner) * k);
        f->fade = kit_squeeze_opacity(km);
    }
    if (!i->side_drawn) { i->shown = 0; f->gap_len = 0; }
    /* narrow: the first part floats over the other, which keeps the whole length (a click outside it closes it) */
    i->floating = i->side_drawn && o->sized_first && o->float_below > 0 && o->total < o->float_below && !o->whole && !over;
    if (i->floating) {
        f->gap_len = 0;
        f->settled = false;   /* (not dragged while it floats) */
        i->squeezed = false;
    }
    i->other_len = !i->other_drawn ? 0
                 : i->floating ? (o->other_px ? o->total : 0)
                 : i->squeezed || o->other_px || (i->side_drawn && !o->other_fill) ? fmaxf(0, o->total - i->shown - f->gap_len) : 0;
    if (i->squeezed && o->side.id) {
        int s = slot(o->side.id, true);
        if (s >= 0) {
            slots[s].squeezed++;
            cui_rect r = cui_get_rect(ui, cui_make_id(ui, o->side.id));
            float e = o->vertical ? r.y : r.x;
            slots[s].lo = fminf(slots[s].lo, e); slots[s].hi = fmaxf(slots[s].hi, e);
        }
    }
    if (i->floating && o->float_open && cui_mouse_clicked(ui, CUI_MOUSE_LEFT) && o->side.id) {   /* a click outside it: closed */
        cui_rect r = cui_get_rect(ui, cui_make_id(ui, o->side.id));
        cui_vec2 m = cui_mouse_pos(ui);
        if (r.w > 0 && (m.x < r.x || m.x >= r.x + r.w || m.y < r.y || m.y >= r.y + r.h)) *o->float_open = false;
    }
    cui_box b = o->box;
    b.dir = i->floating ? CUI_STACK : o->vertical ? CUI_COLUMN : CUI_ROW;
    if (!b.align) b.align = CUI_ALIGN_STRETCH;
    if (!b.width.kind) b.width = CUI_FILL;
    if (!b.height.kind) b.height = CUI_FILL;
    cui_box_begin(ui, &b);
    if (info) *info = *i;
}

bool ui_split_part(cui_ctx *ui, int which) {
    if (depth <= 0) { assert(0); return false; }   /* no split open: nothing to build in */
    frame *f = top();
    const ui_split_opts *o = &f->o;
    bool sized = (which == 0) == o->sized_first;
    if (sized ? !f->i.side_drawn : !f->i.other_drawn) return false;
    f->part = which;
    if (sized) {
        if (!o->sized_first) divider(ui, f, true);   /* a gap before the sized part when it comes second */
        cui_box b = o->side;
        b.dir = o->vertical ? CUI_COLUMN : CUI_ROW;
        b.clip = true;
        set_len(f, &b, o->whole ? CUI_FILL : CUI_PX(f->i.shown));
        if (o->side_keep && !o->vertical) b.min_width = f->i.shown;
        if (f->i.floating) b.elevation = CUI_ELEVATION_FLOATING;
        cui_box_begin(ui, &b);
        cui_box in = { .dir = o->vertical ? CUI_COLUMN : CUI_ROW, .align = CUI_ALIGN_STRETCH };
        set_len(f, &in, CUI_PX(f->i.len + f->inner));
        cui_box_begin(ui, &in);
        if (!o->sized_first) divider(ui, f, false);
        cui_box c = { 0 };
        set_len(f, &c, CUI_PX(f->i.len));
        cui_box_begin(ui, &c);
    } else {
        cui_box b = o->other;
        b.dir = CUI_COLUMN;
        if (f->i.side_drawn && !o->other_px && !f->i.floating) b.clip = true;   /* the content cut where the sized part begins (a part of fixed points needs none) */
        set_len(f, &b, f->i.other_len > 0 || f->i.squeezed ? CUI_PX(f->i.other_len) : CUI_FILL);
        cui_box_begin(ui, &b);
        if (f->i.squeezed) {   /* at its length at rest, fading */
            cui_box in = { .opacity = f->fade };
            set_len(f, &in, CUI_PX(f->rest));
            cui_column_begin(ui, &in);
        }
    }
    return true;
}

void ui_split_part_end(cui_ctx *ui) {
    if (depth <= 0) { assert(0); return; }
    frame *f = top();
    const ui_split_opts *o = &f->o;
    bool sized = (f->part == 0) == o->sized_first;
    if (sized) {
        cui_box_end(ui);   /* the content */
        if (o->sized_first) divider(ui, f, false);
        cui_box_end(ui);   /* its length at rest */
        cui_box_end(ui);   /* the part's box */
        if (o->sized_first) divider(ui, f, true);   /* a gap after it */
    } else {
        if (f->i.squeezed) cui_box_end(ui);
        cui_box_end(ui);
    }
    f->part = -1;
}

const ui_split_info *ui_split_now(void) { return depth > 0 ? &top()->i : NULL; }

void ui_split_end(cui_ctx *ui) {
    cui_box_end(ui);
    if (depth > 0) depth--;
}
