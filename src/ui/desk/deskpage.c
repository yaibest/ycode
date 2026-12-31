/* What covers the main content while it is shown: the remote desktop's page (deskui.c) or the files and ports of the remote
 * environment (rtools.c), one at a time; and the sidebar's section with a row for each. In every build: a part that is not
 * built in never shows. */
#include <ykit/kit.h>
#include "ui/ui_internal.h"
#include "ui/desk/desk.h"
#include "ui/desk/rtools.h"
#include "base/util.h"
#include <stdio.h>
#include <stdlib.h>

bool ui_desk_shown(void) { return ui_desk_page_on() || ui_rtools_shown(); }
void ui_desk_leave(void) { ui_desk_page_off(); ui_rtools_leave(); }

void ui_desk_list(cui_ctx *ui) {
    const bool desk = ui_desk_row_on(), tools = ui_rtools_has();
    const kit_stack_section s = { .shown_id = "desk-shown", .hidden = !desk && !tools, .gap_after = 6 };   /* (folds in and out with the environment) */
    if (!kit_stack_section_shown_begin(ui, &s)) return;
    cui_gap(ui, 6);
    cui_column(ui, .width = CUI_FILL, .pad_x = 8) {   /* (in from the card's edges as the threads' rows are) */
        if (desk) ui_desk_row(ui);
        if (tools) ui_rtools_row(ui);
    }
    kit_stack_section_shown_end(ui, &s);
}

void ui_desk_split(cui_ctx *ui, kit_split_opts *o) {
    /* one above the other (a column, as the content's place was: a row let the content's own width push past the
     * card, C's panel cut at its right), the page coming down over the content as it fades; the column's height is the
     * main card's above the terminal (chrome.c) */
    float k = kit_fold_progress(ui, "desk-page-fold", ui_desk_shown());
    float total = ui_main_card_h > 0 ? ui_main_card_h : cui_viewport_size(ui).y;
    *o = (kit_split_opts){ .box = { .id = "desk-switch", .width = CUI_FILL, .height = CUI_FILL }, .vertical = true, .sized_first = true,
                          .total = total, .size = total, .k = k, .over = true, .side = { .id = "desk-page", .bg = kit_c(kit_pal()->editor_bg), .radius = KIT_RADIUS_CARD },
                          .other = { .id = "desk-content" }, .other_fill = true };
}

/* the card's corners over the page: what it draws to its edges (the bar's line, the dark stage, the picture itself) is
 * clipped to a rectangle, so the window's color is put back outside the rounded outline: a border around it, its inner
 * edge that outline, all but the corners clipped away */
static void paint_corners(cui_ctx *ui, cui_rect r, void *user) {
    (void)user;
    const float w = KIT_RADIUS_CARD;
    cui_draw_rect_border(ui, (cui_rect){ r.x - w, r.y - w, r.w + 2 * w, r.h + 2 * w }, CUI_CORNERS(KIT_RADIUS_CARD + w), CUI_RGBA(0),
                         cui_token_color(ui, CUI_TOKEN_BACKGROUND), w);
}

void ui_desk_page(cui_ctx *ui) {
    static bool tools;   /* (the one shown last, while it folds away) */
    if (ui_desk_shown()) tools = ui_rtools_shown();
    if (tools ? !ui_rtools_has() : !ui_desk_count()) return;
    /* its own area, as last laid out (a FILL box here: the split's sized part, the column's height): the page is built
     * to that size, never past it (a picture taller than its place pushed the status bar out) */
    cui_rect laid = cui_get_rect(ui, cui_make_id(ui, "desk-area"));
    float w = laid.w > 0 ? laid.w : ui_main_width(ui);
    float h = ui_main_card_h > 0 ? ui_main_card_h : 400;   /* (the column's, not this box's: it would grow to its content) */
    if (getenv("YCODE_TRACE_DESK")) { static double t; if (yb_now() - t > 0.5) { t = yb_now(); fprintf(stderr, "trace: desk area %.0fx%.0f page %.0fx%.0f\n", laid.w, laid.h, w, h); } }
    cui_box(ui, .id = "desk-area", .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_PX(h), .clip = true) {
        cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) { if (tools) ui_rtools_page(ui, w, h); else ui_desk_page_body(ui, w, h); }
        cui_canvas_ex(ui, "desk-corners", CUI_FILL, CUI_FILL, paint_corners, NULL, 0, &(cui_canvas_opts){ .no_input = true });
    }
    if (laid.w <= 0) cui_request_wakeup(ui, 0);   /* (the first frame: laid out once, the next one at its size) */
}
