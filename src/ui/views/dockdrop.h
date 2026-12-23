/* Where a tile dragged over the Dock (the bottom one, the rail) or its open grid would go, and what letting it go does
 * (batch 23, docs/design/product/spaces.md SP5): the table there as a function of the tiles' rectangles, the place it is
 * at and how long it has rested there. Nothing of the window, the core or the clock in it (tests/unit/test_dockdrop.c). */
#ifndef UI_DOCKDROP_H
#define UI_DOCKDROP_H

#include <cui/cui.h>
#include <stdbool.h>
#include <stdint.h>

#define DROP_DWELL 0.5         /* seconds resting on a tile's middle before it opens or a space is made of the two */
#define DROP_EDGE 0.22f        /* this share of a tile at each side puts the dragged one beside it */

enum { DT_PROJECT = 0,         /* a project in the Dock: in none, or (one space at a time) in the one shown */
       DT_SPACE,               /* a space's tile, or its row in the list of spaces */
       DT_CELL,                /* a project in the open grid */
       DT_SWITCH };            /* the tile that chooses which space shows */
typedef struct { int kind; int64_t id; int64_t space; cui_rect r; } drop_tile;   /* space: the one the project is in; a DT_SPACE's own */

typedef struct {
    const drop_tile *t; int n;     /* each place's tiles in their order as shown (the dragged one's place among them) */
    bool vertical;                 /* the Dock's tiles go down (the rail) */
    cui_rect dock;                 /* where letting go means the Dock */
    cui_rect grid;                 /* the open grid (w 0: none), its space */
    int64_t grid_space;
    int64_t dock_space;            /* the space the Dock's projects are in: 0 with the spaces as tiles, or the one shown */
    bool merge;                    /* two in none can be made a space (the spaces as tiles, room for one more) */
    bool space;                    /* a space's tile is dragged (else a project's) */
    int64_t id;                    /* the one dragged */
    float x, y;                    /* its middle */
    int64_t rest_on;               /* the tile it was on last time (drop_out.on), how long since it came there */
    double rested;
} drop_in;

enum { DROP_NONE = 0,          /* nothing here: back to where it was */
       DROP_KEEP,              /* over its own place: as it is shown now */
       DROP_ORDER,             /* into `space`, before the project `before` (0 last) */
       DROP_WAIT,              /* on another's middle, not for long enough: let go, as DROP_ORDER; nothing moves aside yet */
       DROP_MERGE,             /* ...long enough: a space made of it and `over` */
       DROP_INTO,              /* into the space `space`, last */
       DROP_OPEN,              /* ...rested on it: its grid opens (let go, as DROP_INTO) */
       DROP_LIST,              /* rested on the switch: the list of spaces opens (let go, nothing) */
       DROP_SPACES };          /* the space before the space `before` (0 last) */
typedef struct { int kind; int64_t space, before, over; int64_t on; } drop_out;   /* on: what it rests on (rest_on next time), 0 nothing that counts */

drop_out dock_drop(const drop_in *in);

#endif
