/* What the project Dock's files share (batch 23): dock.c (the rail, the bottom Dock, their tiles), dockdrag.c (what is in
 * the Dock, a tile dragged), spacepop.c (a space's projects as a grid over it), dockdrop.c (where a dragged one goes). */
#ifndef UI_DOCK_INTERNAL_H
#define UI_DOCK_INTERNAL_H
#include "ui/ui_internal.h"
#include "ui/views/dockdrop.h"
#include <ykit/tilefx.h>

#define UI_DOCK_PROJECTS TILE_KEYS                          /* projects shown; past it they are not (the thread list has them all) */
#define DOCK_ENTRIES (UI_DOCK_PROJECTS + YC_SPACES_MAX + 1)

/* ---- what is in the Dock (dockdrag.c): with no space made every project; else the spaces' tiles and the projects in none,
 * or (PREF_DOCK_SPACES one) the space shown: its switch, its projects. While one is dragged, as if it were let go now ---- */
enum { ENT_PROJECT = 0, ENT_SPACE, ENT_SWITCH };
typedef struct { int kind; int64_t id; const ui_project *p; } dock_entry;   /* id: the project's, the space's (ENT_SWITCH: the one shown, 0 none) */
int dock_entries(dock_entry *out, int *line);              /* at most DOCK_ENTRIES; line: the entry a line goes before, -1 none */
int dock_projects(int64_t space, const ui_project **out, int cap);
bool dock_one(void);                                       /* one space at a time */
static inline int64_t dock_key(const dock_entry *e) { return e->kind == ENT_PROJECT ? e->id : e->kind == ENT_SPACE ? -2 * e->id : -1; }
const ui_space_sum *dock_sums(void);                       /* ui_space_sums, once a frame's dock_frame */

/* ---- gliding into a new place (dock.c) ---- */
typedef struct { int64_t key; float at, off; uint64_t frame; } slide_mem;
typedef struct { slide_mem m[DOCK_ENTRIES]; int n; } slide_book;   /* (bounded: a tile a project shown; past it the oldest goes) */
float dock_slide(cui_ctx *ui, slide_book *b, int64_t key, float at, bool snap);
float dock_ease_away(cui_ctx *ui, float v);
void dock_entry_tile(cui_ctx *ui, const dock_entry *e, kit_tile *t, bool hovered, cui_color under);
void dock_tile_paint(cui_ctx *ui, const kit_tile *t, cui_rect r);   /* kit_tile_paint, a project group's edge above it */
void dock_group_edge(cui_ctx *ui, const kit_tile *t, cui_rect r);   /* that edge alone, after its tile */
int dock_project_menu(cui_ctx *ui, const ui_project *p);   /* UI_PICKED_* */

/* ---- dragging (dockdrag.c) ---- */
void dock_frame(cui_ctx *ui);                              /* before anything of the Dock is built in a frame (any of them calls it) */
void dock_put(int kind, int64_t id, int64_t space, cui_rect r);   /* a tile where it is this frame (DT_*): what a dragged one can go to */
void dock_put_area(cui_rect r, bool vertical);             /* the Dock's rectangle: letting go in it counts */
void dock_put_grid(cui_rect r, int64_t space);             /* the open grid's (space 0: the list of spaces) */
void dock_press(cui_ctx *ui, bool space, int64_t id, cui_rect r);   /* the button went down on it, there */
bool dock_held(void);                                      /* pressed, maybe dragged */
bool dock_dragging(void);
bool dock_drag_is(bool space, int64_t id);                 /* that one is dragged */
bool dock_dropped(void);                                   /* one let go this frame: its release is no click */
bool dock_gap(bool space, int64_t id);                     /* its place kept empty: it is painted at the pointer, or on its way back */
bool dock_lit(bool space, int64_t id);                     /* a drag rests on that tile: it would go into it, or a space be made of the two */
bool dock_drag_escaped(void);                              /* Esc this frame ended a drag */
int dock_test_drags(void);                                 /* drops that did something, since the last call */

void dock_leave(void);                                     /* dock.c: gone somewhere from it: the bottom one goes down */

/* "group by folder?", over the Dock, once: many projects, no space made, folders to group by (spacepop.c) */
void dockhint_at(cui_rect dock, bool beside);              /* the Dock is up, there: beside it (the rail) or above */
bool dockhint_has(cui_vec2 m);

/* ---- the grid over a space's tile (spacepop.c) ---- */
#define DOCK_CELL_W 84.0f                                  /* (its height: spacepop.c, by the names in the grid) */
#define DOCK_CELL_TOP KIT_TILE_CELL_TOP
#define DOCK_CELL_ICON 40.0f
void spacepop_show(cui_ctx *ui, int64_t space, bool list, cui_rect tile, bool beside, bool stay);   /* beside: at the tile's right (the rail);
                                                           * list: the spaces to choose from (a drag's); stay: until the pointer has been on it */
void spacepop_name(int64_t space);                         /* its name to be typed in it */
void spacepop_tile(int64_t space, bool list, cui_rect tile);   /* each frame: where that tile is now (the grid's own only) */
bool spacepop_open(void);
int64_t spacepop_space(void);                              /* the open grid's, 0 none */
void spacepop_close(void);
bool spacepop_has(cui_vec2 m);                             /* the pointer on it */
bool spacepop_busy(void);                                  /* its menu, a dialog of it or its name's field: the Dock stays */
#endif
