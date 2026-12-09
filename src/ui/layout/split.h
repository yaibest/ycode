/* split: two parts side by side or one above the other, one of them sized (a sidebar, a panel, a drawer, the
 * terminal) and the other taking the rest (docs/design/product/layout-composition.md, batch 14 L2). It is where
 * the window's open, close, maximize and cover motions live, once:
 *
 *   - the sized part opens and closes with the caller's progress k (kit_fold_progress): laid out at its full
 *     length, revealed as its box grows, never reflowed on the way;
 *   - maximizing (kmax, kit_ease_progress) grows its content to the whole while the other part keeps its length
 *     at rest, clipped and fading out (kit_squeeze_opacity), at the end not built; the lengths on the way are
 *     points, never FILL (a FILL part does not get smaller than its content laid out at rest);
 *   - whole: the sized part takes the whole at once, the other not built (C's panel in a narrow card, a
 *     maximized panel or terminal settled); over: the same revealed with k over the other, which fades;
 *   - the divider: a 1 pt line or a 5 pt dragged line inside the sized part (UI_DIV_LINE, UI_DIV_GRIP), or a gap
 *     between the parts (UI_DIV_GAP, dragged once settled, an accent line while hovered or held);
 *   - self tests: frames the other part was squeezed, and how far the sized part's leading edge moved meanwhile.
 *
 *     ui_split_begin(ui, &opts, &info);
 *     if (ui_split_part(ui, 0)) { ...the first part's content...; ui_split_part_end(ui); }
 *     if (ui_split_part(ui, 1)) { ...the second's...; ui_split_part_end(ui); }
 *     ui_split_end(ui);
 *
 * The content is built inside a box of the part's length at rest (info.len for the sized part), FILL across. */
#ifndef YC_UI_SPLIT_H
#define YC_UI_SPLIT_H

#include <cui/cui.h>

typedef enum { UI_DIV_NONE = 0, UI_DIV_LINE, UI_DIV_GRIP, UI_DIV_GAP } ui_div;

typedef struct ui_split_opts {
    cui_box box;             /* the two parts' box (id, padding, its size); its direction is set here */
    bool vertical;           /* one above the other, else side by side */
    bool sized_first;        /* the sized part comes first */
    float total;             /* the length the parts share, as laid out (the box's inside) */
    float size;              /* the sized part's content at rest (its divider not counted) */
    float k;                 /* the sized part opened, 0..1 */
    float kmax;              /* it maximized, 0..1 */
    bool whole;              /* it takes the whole at once, the other not built */
    bool over;               /* it takes the whole, revealed with k over the other, which fades as it comes */
    ui_div div;
    float gap;               /* UI_DIV_GAP's length */
    const char *div_id;      /* the divider's id: dragged, hovered (NULL: a plain divider, not dragged) */
    float *drag;             /* where a drag puts its length */
    float drag_from;         /* that length now */
    float drag_min, drag_max;   /* (the least wins when they cross) */
    bool drag_back;          /* the length grows as the pointer goes left (up) */
    bool drag_round;         /* to whole points */
    cui_box side;            /* the sized part's box: id, background, radius (it clips; its length set here) */
    bool side_keep;          /* the parts beside do not squeeze it (its least length is its length) */
    cui_box other;           /* the other part's box (id, background, radius, clip); its length set here */
    bool other_fill;         /* the other part FILL unless squeezed (else points while the sized part shows) */
    bool other_px;           /* ...or points always */
    float float_below;       /* the sized part (first) floats over the other when `total` is less than this (0 never) */
    bool *float_open;        /* ...and a click outside it, floating, sets this false (closes it) */
} ui_split_opts;

typedef struct ui_split_info {
    bool side_drawn, other_drawn;   /* built this frame */
    bool squeezed;                  /* the other part on its way out (maximizing, or `over` revealing) */
    float shown;                    /* the sized part's box, along the axis (divider inside counted) */
    float len;                      /* its content's length */
    float other_len;                /* the other's box (0: FILL) */
    bool floating;                  /* the sized part over the other: build the other first (ui_split_part 1, then 0) */
} ui_split_info;

void ui_split_begin(cui_ctx *ui, const ui_split_opts *o, ui_split_info *info);
bool ui_split_part(cui_ctx *ui, int which);   /* 0 the first, 1 the second: true when it is built (then ui_split_part_end) */
void ui_split_part_end(cui_ctx *ui);
void ui_split_end(cui_ctx *ui);
const ui_split_info *ui_split_now(void);   /* the innermost split being built (its info), NULL none */

/* self tests, by the sized part's box id: frames the other was squeezed since the last call; how far the sized
 * part's leading edge moved on them (both reset) */
int ui_split_test_squeezed(const char *side_id);
float ui_split_test_span(const char *side_id);

#endif
