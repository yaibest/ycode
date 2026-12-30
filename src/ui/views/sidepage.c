/* A page with a panel beside its conversation (sidepage.h). */
#include "ui/ui_internal.h"
#include "ui/views/sidepage.h"
#include <ykit/split.h>
#include <math.h>

#define EDGE 5.0f   /* KIT_DIV_GRIP's, between the two */

static bool bench(void) { return ui_lay()->thread_page && M.panel_open; }   /* C's workbench is open (its state the root's, session.c) */

bool ui_side_open(const ui_side *s) { return !s->shut && !bench(); }

void ui_side_show(ui_side *s) {
    s->shut = false;
    if (bench()) { M.panel_open = false; M.panel_max = false; }
    s->bench_was = false;   /* (closed for it: not "closed", which leaves the place empty) */
}

void ui_side_toggle(ui_side *s) {
    if (ui_side_open(s)) s->shut = true;
    else ui_side_show(s);
}

void ui_side_picked(ui_side *s) { if (s->covering) s->shut = true; }

bool ui_side_come(cui_ctx *ui, ui_side *s, int64_t of) {
    const uint64_t frame = cui_frame_count(ui);
    const bool another = s->of != of;
    if (another || frame > s->frame + 1) s->fresh = true;   /* (a frame without the page between: it is come to afresh) */
    s->of = of;
    s->frame = frame;
    return another;
}

void ui_side_page(cui_ctx *ui, ui_side *s, const char *id, float *width, ui_side_part conversation, ui_side_part panel, void *user) {
    /* its width from the card (a FILL row grows to what its children ask: the first frame's guess would stick); a
     * pane narrower than the card (A split): that pane's */
    float w = ui_main_width(ui);
    const cui_rect was = cui_get_rect(ui, cui_make_id(ui, id));
    if (was.w > 0 && was.w < w) w = was.w;
    const bool on_bench = bench(), narrow = w < UI_SIDE_NARROW;
    if (s->fresh) { s->fresh = false; s->shut = narrow && !s->want; s->want = false; s->bench_was = on_bench; }   /* narrow: the conversation first, the panel on asking */
    if (s->bench_was && !on_bench) s->shut = true;
    s->bench_was = on_bench;
    const bool open = !s->shut && !on_bench;
    s->covering = open && narrow;
    s->drew = s->covering ? 'c' : open ? 'p' : 'o';
    /* opening and closing: 160 ms, as C's panel (CLAUDE.md: every open, close and switch is animated): the panel laid
     * out at its full width and revealed as it grows; covering, the conversation under it fades out as it comes */
    char fold[48];
    yb_snprintf(fold, sizeof fold, "%s-fold", id);
    const float k = kit_fold_progress(ui, fold, open);
    if (k > 0.002f && k < 0.998f) s->moving++;
    const float most = fmaxf(UI_SIDE_PANEL_MIN, w - UI_SIDE_CONV_MIN - EDGE);   /* (dragged wide in a wide window: here as wide as it can be) */
    s->panel_w = fmaxf(UI_SIDE_PANEL_MIN, fminf(*width > 0 ? *width : UI_SIDE_PANEL_W, most));
    s->conv_w = narrow ? w : w - (s->panel_w + EDGE) * k;
    char edge[48];
    yb_snprintf(edge, sizeof edge, "%s-edge", id);
    kit_split_begin(ui, &(kit_split_opts){ .box = { .id = id }, .total = w, .size = s->panel_w, .k = k, .over = narrow, .div = KIT_DIV_GRIP,
                                         .div_id = edge, .drag = width, .drag_from = s->panel_w, .drag_min = UI_SIDE_PANEL_MIN, .drag_max = most,
                                         .drag_back = true, .drag_round = true, .other = { .clip = true } }, NULL);
    if (kit_split_part(ui, 0)) { conversation(ui, user); kit_split_part_end(ui); }
    if (kit_split_part(ui, 1)) { panel(ui, user); kit_split_part_end(ui); }
    kit_split_end(ui);
}
