/* Where something dragged over the project Dock would go (docs/design/product/spaces.md SP5): a tile of the strip, a
 * project's cell or a space's row of the panel. A function of the rectangles laid out and the place it is at, nothing of
 * the window, the core or the clock in it (tests/unit/test_dockdrop.c). */
#ifndef UI_DOCKDROP_H
#define UI_DOCKDROP_H

#include <cui/cui.h>
#include <stdbool.h>
#include <stdint.h>

enum { DT_PROJECT = 0,         /* a tile of the strip (no panel) */
       DT_CELL,                /* a project in the panel */
       DT_ROW,                 /* a space's whole row in the panel, its cells in it (id 0: the projects in none) */
       DT_HEAD,                /* that row's head: where a space dragged comes from and lands (no target) */
       DT_NEW };               /* the box that makes a space of what is let go in it */
typedef struct { int kind; int64_t id; int64_t space; cui_rect r; } drop_tile;   /* space: a cell's; a DT_ROW's own id */

#define DROP_NO_SPACE (-1)     /* drop_out.space: the strip, where a project keeps the space it is in */

typedef struct {
    const drop_tile *t; int n; /* each kind's in their order as shown now (the dragged one's place among them) */
    bool panel;                /* rows and cells; else the strip */
    bool vertical;             /* the strip's tiles go down (the rail) */
    cui_rect dock;             /* where letting go means the Dock */
    bool space;                /* a space is dragged (else a project) */
    int64_t id;                /* the one dragged */
    float x, y;                /* the strip: its middle; the panel: the pointer (a cell is wide, it is taken anywhere) */
} drop_in;

enum { DROP_NONE = 0,          /* nothing here: back to where it was */
       DROP_KEEP,              /* as it is shown now */
       DROP_ORDER,             /* into `space`, before the project `before` (0 last) */
       DROP_NEW,               /* a space made of it */
       DROP_SPACES };          /* the space before the space `before` (0 last) */
typedef struct { int kind; int64_t space, before; } drop_out;

drop_out dock_drop(const drop_in *in);

#endif
