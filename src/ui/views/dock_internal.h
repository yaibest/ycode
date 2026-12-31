/* What the project Dock's files share: dock.c (the rail, the bottom Dock, the strip's tiles), dockpanel.c (the projects by
 * space: over the status bar, or out of the rail), dockdrag.c (what is in the Dock, a drag), dockdrop.c (where a dragged
 * one goes), dockhint.c ("group by folder?"). docs/design/product/spaces.md SP3-SP6 */
#ifndef UI_DOCK_INTERNAL_H
#define UI_DOCK_INTERNAL_H
#include "ui/ui_internal.h"
#include "ui/views/dockdrop.h"
#include "ui/views/threadlist_internal.h" 
#include "ui/views/statemark.h"
#include <ykit/tilefx.h>

#define UI_DOCK_PROJECTS TILE_KEYS                         /* projects shown; past it they are not (the thread list has them all) */

/* ---- what is in the Dock (dockdrag.c). While something is dragged, as if it were let go now ---- */
bool dock_panel(void);                                     /* by space (spaces made, PREF_DOCK_SPACES); else one strip of every project */
int dock_strip(const ui_project **out, int cap);           /* the strip's */
int dock_spaces(int64_t *out);                             /* the panel's spaces, at most YC_SPACES_MAX */
int dock_projects(int64_t space, const ui_project **out, int cap);   /* one's projects; 0 those in none */
const ui_space_sum *dock_sums(void);                       /* ui_space_sums, once a frame's dock_frame */

/* ---- tiles (dock.c) ---- */
void dock_tile(cui_ctx *ui, const ui_project *p, kit_tile *t, bool hovered, cui_color under);         /* its animations noted too */
void dock_plain_tile(cui_ctx *ui, const ui_project *p, kit_tile *t, cui_color under);   /* its picture or letters alone, no state, no animation */
void dock_space_tile(cui_ctx *ui, int64_t space, kit_tile *t, bool hovered, cui_color under);         /* a space as one tile (0: those in none) */
bool dock_current(const ui_project *p);   /* marked: the current project; with a project group in front, each of its members (the Dock does not change with it, it says who is in) */
int dock_project_menu(cui_ctx *ui, const ui_project *p);   /* UI_PICKED_* */
int dock_own_menu(cui_ctx *ui, bool *add);                 /* what to add, the panel on or off. *add: a project, the caller's to do */

#define DOCK_RAIL_TOP (KIT_TOP_INSET + KIT_TOP_BAR)         /* under the sidebar's top bar (the window's buttons are up there) */

/* gliding into a new place: the strip's, in slots */
typedef struct { int64_t key; float at, off; uint64_t frame; } slide_mem;
typedef struct { slide_mem m[UI_DOCK_PROJECTS]; int n; } slide_book;   /* (bounded: a tile a project shown; past it the oldest goes) */
float dock_slide(cui_ctx *ui, slide_book *b, int64_t key, float at, bool snap);
float dock_ease_away(cui_ctx *ui, float v);                /* what is left this frame of a glide with v left the last */

/* ---- dragging (dockdrag.c) ---- */
void dock_frame(cui_ctx *ui);                              /* before anything of the Dock is built in a frame (any of them calls it) */
void dock_put(int kind, int64_t id, int64_t space, cui_rect r);   /* where one is this frame (DT_*): what a dragged one can go to */
void dock_put_area(cui_rect r, bool vertical, bool panel); /* the Dock's rectangle: letting go in it counts */
void dock_press(cui_ctx *ui, bool space, int64_t id, cui_rect r);   /* the button went down on it, there */
bool dock_held(void);                                      /* pressed, maybe dragged */
bool dock_dragging(void);
int64_t dock_dragged(bool space);                          /* the space, the project dragged; 0 none */
bool dock_drag_is(bool space, int64_t id);                 /* that one is dragged */
bool dock_dropped(void);                                   /* one let go this frame: its release is no click */
bool dock_gap(bool space, int64_t id);                     /* its place kept empty: it is painted at the pointer, or on its way back */
bool dock_over(int kind, int64_t space);                   /* a project let go now: DROP_* there */
int dock_test_drags(void);                                 /* drops that did something, since the last call */

/* ---- what the projects are at (dock.c; the sums dockdrag.c) ---- */
const ui_space_sum *dock_every(ui_space_sum *groups);      /* all of them added up, the project groups' too (and theirs alone), once a frame's dock_frame */
bool dock_sum_line(const char *s, size_t len, long long *thread, char *kind, long long *when, char *title, size_t cap);   /* a line of sum_list */
void dock_time(int state, long long when, time_t now, char *out, size_t cap);   /* running: 03:25, 1:02:07; else how long ago */

/* ---- the live row (docklive.c): over the panel's rows, or in a card over the strip ---- */
#define DOCKLIVE_ROW 34.0f                                 /* one line of it */
#define DOCKLIVE_SEP 9.0f                                  /* the line under it, in the panel */
float docklive_shown(cui_ctx *ui);                         /* 0..1: something goes on (first in a frame) */
float docklive_layout(cui_ctx *ui, float room);            /* its chips in lines `room` wide at most; how wide they are */
float docklive_high(cui_ctx *ui);                          /* and how high (after docklive_layout) */
bool docklive_build(cui_ctx *ui, float w, float title_x, float chips_x, bool line);   /* true: gone to a thread */
bool docklive_list(cui_ctx *ui);                           /* the list behind "+N", in the window's scope; true: gone to a thread */
bool docklive_busy(void);                                  /* that list is open: the Dock stays */
void docklive_closed(cui_ctx *ui);

/* ---- the panel (dockpanel.c): one, wherever it shows ---- */
typedef struct { bool side; float width, room, wide; } dockpanel_at;   /* width: the most it may take across; room: the most it may be high;
                                                            * side: one column of rows, wide 0..1: from the rail's icons to their names too */
enum { DOCKPANEL_NONE = 0, DOCKPANEL_WENT, DOCKPANEL_ADD, DOCKPANEL_MENU, DOCKPANEL_DIALOG };   /* gone to a project; "add a project"; a
                                                            * menu's item picked; one that opened a dialog */
void dockpanel_layout(cui_ctx *ui, const dockpanel_at *at, float *w, float *h);   /* first in a frame: how large it is now */
int dockpanel_build(cui_ctx *ui, const dockpanel_at *at, cui_rect r);   /* its content, in a box of that size laid out at r */
void dockpanel_opened(bool field);                        /* it comes up: as high as it is now, the filter empty; field: the keyboard goes to it */
void dockpanel_closed(void);
bool dockpanel_menu(void);                                 /* a menu of it is open */
bool dockpanel_busy(void);                                 /* that, a space's name being typed, one to be shown: it stays */
bool dockpanel_has_esc(void);                              /* a name, the filter being typed: Esc is its own */
bool dockpanel_reveal(int64_t space, bool name);   /* that space unfolded, in view; name: its name to be typed */
const ui_project *dockpanel_nth(int place);                /* 1..: the project at that place, folded spaces left out */

void dockpanel_side(cui_ctx *ui, float rail);              /* the rail's: a layer from the window's left edge, `rail` wide now */
void dockpanel_side_key(void);                             /* UI_K_DOCK: opens it, the filter with the keyboard; closes it */

/* "group by folder?", over the Dock, once: many projects, no space made, folders to group by (dockhint.c) */
void dockhint_at(cui_rect dock, bool beside);              /* the Dock is up, there: beside it (the rail) or above */
bool dockhint_has(cui_vec2 m);
void dock_leave(void);                                     /* dock.c: gone somewhere from it: the bottom one goes down */
#endif
