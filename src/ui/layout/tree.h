/* The layouts' geometry as data (docs/design/product/layout-composition.md, batch 14 L5): which parts, in which
 * containers, where. A layout is a tree of these nodes (presets.c), built each frame by ui_layout_build. What a
 * node needs that changes from frame to frame (a split's lengths and progress, a section's counts) its function
 * gives, filling the options; the arrangement itself never changes. No conditions, no loops: a layout that shows
 * a part two ways says so in that part's options. */
#ifndef YC_UI_TREE_H
#define YC_UI_TREE_H

#include <cui/cui.h>
#include "ui/layout/split.h"
#include "ui/layout/stack.h"

typedef enum {
    LN_SEQ = 0,    /* its children one after the other, no box of its own */
    LN_BOX,        /* a box (its function gives it, id too; none: a column filling its place), its children inside */
    LN_SPLIT,      /* split.h: kids[0] the first part, kids[1] the second */
    LN_SECTION,    /* stack.h: a header, kids[0] the body */
    LN_LEAF,       /* a part of the window: its function builds it */
    LN_GAP,        /* empty space of `gap` points */
} ui_lnode_kind;

#define UI_LNODE_KIDS 6

typedef struct ui_lnode {
    const char *id;                                        /* what it is (self tests; a box's default id) */
    ui_lnode_kind kind;
    void (*box)(cui_ctx *ui, cui_box *b);                  /* LN_BOX */
    void (*split)(cui_ctx *ui, ui_split_opts *o);          /* LN_SPLIT */
    void (*section)(cui_ctx *ui, ui_section *s);           /* LN_SECTION */
    void (*leaf)(cui_ctx *ui);                             /* LN_LEAF */
    float gap;                                             /* LN_GAP */
    const struct ui_lnode *kids[UI_LNODE_KIDS];            /* in order, NULL ends them */
} ui_lnode;

void ui_layout_build(cui_ctx *ui, const ui_lnode *n);
int ui_layout_test_built(const char *id);   /* self test: times the node of this id was built since the last call */

#endif
