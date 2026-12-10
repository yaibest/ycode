/* stack.h: a column's sections, their two headers and three heights (batch 14 L3). The FOLD header is the one
 * A's sidebar had for its threads and Bots panels (sidebar.c), the TITLE one C's sidebar's (threadpage.c). */
#include "ui/ui_internal.h"
#include "ui/layout/stack.h"
#include <string.h>

#define GAP 2.0f                                    /* above and below the FOLD header's row */
#define HEAD (1.0f + GAP + UI_TREE_ROW + GAP)       /* the FOLD header: the line, the row */
#define DEPTH 8                                     /* sections open at once (one column's: one) */
#define GRIPS 4                                     /* dragged edges remembered; past it a new one is not dragged */

typedef struct { bool hovered, lit, folds; float turn; int waiting, running, review; const char *name; } head_paint;

static void paint_head(cui_ctx *ui, cui_rect r, void *user) {
    const head_paint *h = user;
    const yc_palette *p = ui_pal();
    cui_draw_rect(ui, (cui_rect){ r.x, r.y, r.w, 1 }, CUI_CORNERS(0), ui_c(h->lit ? p->accent : p->separator));
    cui_rect band = { r.x + 8, r.y + 1 + GAP, r.w - 16, UI_TREE_ROW };
    if (h->hovered) cui_draw_rect(ui, (cui_rect){ band.x, band.y + 1, band.w, band.h - 2 }, CUI_CORNERS(UI_RADIUS_ROW), ui_c(p->hover));
    float cy = band.y + band.h / 2, ty = ui_text_top(ui, CUI_FONT_BODY, UI_FONT_SMALL, band.y, band.h);
    float x = band.x + 8;
    if (h->folds) { ui_icon_chevron(ui, band.x + 10, cy, 6, h->turn * 1.57079633f, ui_c(p->text_dim)); x = band.x + 20; }
    cui_draw_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, (cui_vec2){ x, ty }, ui_c(p->text_muted), h->name, -1);
    x += cui_measure_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, h->name, -1).width + 10;
    char n[48];
    if (h->waiting) {   /* a dot and the count in the warning color */
        cui_draw_circle(ui, (cui_vec2){ x + 3, cy }, 3, ui_c(p->warning));
        TRF(n, sizeof n, threads_waiting_count, TN("n", h->waiting));
        cui_draw_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, (cui_vec2){ x + 10, ty }, ui_c(p->warning), n, -1);
        x += 10 + cui_measure_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, n, -1).width + 8;
    }
    bool any = h->waiting;
    if (h->review) {   /* then the turns waiting for review, in the added color */
        TRF(n, sizeof n, threads_review_count, TN("n", h->review));
        if (any) { cui_draw_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, (cui_vec2){ x - 4, ty }, ui_c(p->text_dim), "\xc2\xb7", -1); x += 6; }
        cui_draw_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, (cui_vec2){ x, ty }, ui_c(p->git[YC_GIT_ADDED]), n, -1);
        x += cui_measure_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, n, -1).width + 8;
        any = true;
    }
    if (h->running) {
        TRF(n, sizeof n, sidebar_running, TN("n", h->running));
        if (any) { cui_draw_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, (cui_vec2){ x - 4, ty }, ui_c(p->text_dim), "\xc2\xb7", -1); x += 6; }
        cui_draw_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, (cui_vec2){ x, ty }, ui_c(p->text_dim), n, -1);
    }
}

static struct { char id[32]; bool held; float y0, h0; } grips[GRIPS];
typedef struct { bool fold; int foot; float h; const char *grip_id; } open_section;   /* foot: a grip_foot's grip, -1 none */
static open_section stack[DEPTH];

#define FOOT 5.0f   /* the foot's grip: its line in the middle */

typedef struct { bool lit; } foot_paint;

static void paint_foot(cui_ctx *ui, cui_rect r, void *user) {
    const foot_paint *f = user;
    const yc_palette *p = ui_pal();
    cui_draw_rect(ui, (cui_rect){ r.x, r.y + (r.h - 1) / 2, r.w, 1 }, CUI_CORNERS(0), ui_c(f->lit ? p->accent : p->separator));
}
static int depth;

static int grip(const char *id) {
    for (int i = 0; i < GRIPS; i++) if (grips[i].id[0] && !strcmp(grips[i].id, id)) return i;
    for (int i = 0; i < GRIPS; i++) if (!grips[i].id[0]) { yc_snprintf(grips[i].id, sizeof grips[i].id, "%s", id); return i; }
    return -1;
}

#define SHOWN 4   /* sections that may be absent, their last full height remembered; past it, a guess */
static struct { const char *id; float h; } shown[SHOWN];

static float *shown_h(const char *id) {
    for (int i = 0; i < SHOWN; i++) {
        if (shown[i].id && !strcmp(shown[i].id, id)) return &shown[i].h;
        if (!shown[i].id) { shown[i].id = id; shown[i].h = 0; return &shown[i].h; }
    }
    static float spare;
    return &spare;
}

bool ui_section_shown_begin(cui_ctx *ui, const ui_section *s) {
    if (!s->shown_id) { if (s->hidden) return false; cui_column_begin(ui, &(cui_box){ .width = CUI_FILL }); return true; }
    float *h = shown_h(s->shown_id);
    cui_rect r = cui_get_rect(ui, cui_make_id(ui, s->shown_id));
    if (r.h > 0) *h = r.h;   /* (its full height as last laid out) */
    float p = kit_fold_progress(ui, s->shown_id, !s->hidden);
    if (!kit_fold_begin(ui, p, !s->hidden, *h > 0 ? *h : HEAD + 80)) return false;
    cui_column_begin(ui, &(cui_box){ .id = s->shown_id, .width = CUI_FILL });
    return true;
}

void ui_section_shown_end(cui_ctx *ui, const ui_section *s) {
    if (s->gap_after > 0) cui_gap(ui, s->gap_after);
    cui_box_end(ui);
    if (s->shown_id) kit_fold_end(ui);
}

bool ui_section_begin(cui_ctx *ui, const ui_section *s) {
    if (s->look == UI_SEC_TITLE) {
        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(UI_SIDEBAR_HEADER), .align = CUI_ALIGN_CENTER, .pad_left = 18, .pad_right = 8, .gap = UI_BUTTON_GAP) {
            kit_text(ui, s->title, .medium = true, .fill = true, .nowrap = true);
            if (s->tools) s->tools(ui, s->user);
        }
        if (depth < DEPTH) stack[depth].fold = false;
        depth++;
        if (s->height == UI_SEC_FILL) cui_column_begin(ui, &(cui_box){ .width = CUI_FILL, .height = CUI_FILL });
        else if (s->h > 0) cui_box_begin(ui, &(cui_box){ .width = CUI_FILL, .height = CUI_PX(s->h) });
        else cui_box_begin(ui, &(cui_box){ .width = CUI_FILL });   /* as high as its content */
        return true;
    }
    bool folds = s->open || s->closed;
    bool open = s->open ? *s->open : s->closed ? !*s->closed : true;
    float fold = folds ? kit_fold_progress(ui, s->fold_id, open) : 1;
    float h = s->h;
    int g = s->height == UI_SEC_DRAG && s->grip_id ? grip(s->grip_id) : -1;
    int foot = s->grip_foot ? g : -1;
    if (foot >= 0) g = -1;   /* (the header's top edge then does not drag) */
    head_paint hp;
    memset(&hp, 0, sizeof hp);
    hp.name = s->title;
    hp.folds = folds;
    hp.hovered = folds && ui_hovering(ui, s->head_id);
    hp.lit = g >= 0 && (grips[g].held || ui_hovering(ui, s->grip_id));
    hp.turn = fold;
    hp.waiting = s->waiting; hp.review = s->review; hp.running = s->running;
    cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_PX(HEAD)) {
        if (ui_painted(ui, s->head_id, CUI_FILL, CUI_PX(HEAD), paint_head, &hp, sizeof hp).clicked && folds) {
            if (s->open) *s->open = !open;
            else if (s->closed) *s->closed = open;
        }
        cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .justify = CUI_JUSTIFY_END, .align = CUI_ALIGN_CENTER, .pad_right = 10, .pad_top = 1) {
            if (s->tools) s->tools(ui, s->user);
        }
        if (g >= 0 && open && fold >= 0.998f) {   /* the top edge: dragged, the body's height */
            cui_canvas_result r = ui_painted(ui, s->grip_id, CUI_FILL, CUI_PX(4), NULL, NULL, 0);
            cui_vec2 m = cui_mouse_pos(ui);
            if (r.pressed && !grips[g].held) { grips[g].held = true; grips[g].y0 = m.y; grips[g].h0 = h; }
            if (grips[g].held) {
                if (!cui_mouse_down(ui, CUI_MOUSE_LEFT)) grips[g].held = false;
                else {
                    float nh = grips[g].h0 - (m.y - grips[g].y0);
                    h = nh < s->min ? s->min : nh > s->most ? s->most : nh;
                    if (s->drag) *s->drag = h;
                }
            }
            if (hp.lit) cui_set_cursor(ui, CUI_CURSOR_RESIZE_NS);
        }
    }
    if (foot >= 0 && grips[foot].held) {   /* the foot dragged (last frame's press): the body's height now */
        cui_vec2 m = cui_mouse_pos(ui);
        if (!cui_mouse_down(ui, CUI_MOUSE_LEFT)) grips[foot].held = false;
        else {
            float nh = grips[foot].h0 + (m.y - grips[foot].y0);
            h = nh > s->most ? s->most : nh;
            if (h < s->min) h = s->min;
            if (s->drag) *s->drag = h;
        }
    }
    if (!kit_fold_begin(ui, fold, open, h)) return false;
    if (depth < DEPTH) stack[depth] = (open_section){ .fold = true, .foot = open ? foot : -1, .h = h, .grip_id = s->grip_id };
    depth++;
    cui_box_begin(ui, &(cui_box){ .width = CUI_FILL, .height = CUI_PX(h) });
    return true;
}

void ui_section_end(cui_ctx *ui) {
    if (depth <= 0) return;
    depth--;
    bool fold = depth < DEPTH && stack[depth].fold;
    int foot = depth < DEPTH && fold ? stack[depth].foot : -1;
    cui_box_end(ui);
    if (fold) kit_fold_end(ui);
    if (foot >= 0) {   /* the edge under the body: a line, dragged down for more */
        foot_paint fp = { grips[foot].held || ui_hovering(ui, stack[depth].grip_id) };
        cui_canvas_result r = ui_painted(ui, stack[depth].grip_id, CUI_FILL, CUI_PX(FOOT), paint_foot, &fp, sizeof fp);
        if (r.pressed && !grips[foot].held) { grips[foot].held = true; grips[foot].y0 = cui_mouse_pos(ui).y; grips[foot].h0 = stack[depth].h; }
        if (fp.lit) cui_set_cursor(ui, CUI_CURSOR_RESIZE_NS);
    }
}
