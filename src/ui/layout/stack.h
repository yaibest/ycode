/* stack: the sections of a column, each a header and a body (docs/design/product/layout-composition.md, batch 14
 * L3): A's and C's sidebars (Bots, threads), and the workbench's. A section's header is one of two looks:
 *
 *   UI_SEC_FOLD   the outline's: a separator line, a chevron, the title in the small size, what waits, is to review
 *                 and runs beside it, the tools at the right; a click folds the body (kit_fold_*, 160 ms)
 *   UI_SEC_TITLE  a title in the body size, medium weight, the tools after it; never folds
 *
 * and its body's height one of: its own (h), the rest of the column (FILL), or h dragged by the header's top edge
 * (a 4 pt grip while open and settled; the length grows as the pointer goes up, within min and most), or with
 * grip_foot by its foot instead (a separator line under the body; the length grows as the pointer goes down: the
 * edge between it and what follows it, the workbench's threads over its files).
 *
 * A FOLD header with neither open nor closed does not fold: no chevron, no hover, the click does nothing.
 *
 *     if (ui_section_begin(ui, &(ui_section){ ... })) { ...the body...; ui_section_end(ui); }
 *
 * The tools (buttons in the header) are built by the caller's function, given `user`. */
#ifndef YC_UI_STACK_H
#define YC_UI_STACK_H

#include <cui/cui.h>

typedef enum { UI_SEC_FOLD = 0, UI_SEC_TITLE } ui_sec_look;
typedef enum { UI_SEC_OWN = 0, UI_SEC_FILL, UI_SEC_DRAG } ui_sec_height;

typedef struct ui_section {
    ui_sec_look look;
    const char *title;
    const char *head_id;         /* FOLD: the header's id (hovered, clicked) */
    const char *fold_id;         /* FOLD: its clock's id */
    bool *open;                  /* FOLD: where it is open (NULL: always) */
    bool *closed;                /* ...or where it is closed */
    int waiting, review, running;   /* FOLD: beside the title */
    void (*tools)(cui_ctx *ui, void *user);   /* the header's buttons, NULL none */
    void *user;
    ui_sec_height height;
    float h;                     /* OWN, DRAG: the body's height (TITLE and OWN, 0: as high as its content) */
    const char *grip_id;         /* DRAG: the top edge's id */
    float *drag;                 /* DRAG: where a drag puts the height */
    float min, most;             /* DRAG: its bounds (below min: min; else above most: most) */
    bool grip_foot;              /* DRAG: the grip under the body, not on the header's top edge */
    /* a section that may be absent (12-10: the Bots, with bots off): with shown_id, hidden folds the whole of it, the
     * header with the body, away (kit_fold_*, 160 ms; shown_id its clock's and its box's id), and back */
    const char *shown_id;
    bool hidden;
    float gap_after;             /* a gap under it, folding with it */
} ui_section;

bool ui_section_begin(cui_ctx *ui, const ui_section *s);   /* the header; true when the body is built (then ui_section_end) */
void ui_section_end(cui_ctx *ui);
/* the whole section (shown_id, hidden, gap_after) folded in or out around begin..end: false when not built at all */
bool ui_section_shown_begin(cui_ctx *ui, const ui_section *s);
void ui_section_shown_end(cui_ctx *ui, const ui_section *s);

#endif
