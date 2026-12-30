/* The marks of what a project's threads are at, the same wherever they are counted: the Dock's handle, its live row, cells
 * and cards, the thread list's sections. A state is a TILE_* (ykit/tilefx.h). */
#ifndef UI_STATEMARK_H
#define UI_STATEMARK_H
#include "ui/spaces.h"
#include <ykit/tilefx.h>

#define UI_STATES 4
#define UI_STATE_FPS 30.0f     /* a running one's arc turns this often */
extern const int ui_state_order[UI_STATES];   /* the order they are said in: stopped on an error, waiting, to review, running */
int ui_sum_state(const ui_space_sum *s, int state);   /* how many are at it */

void ui_state_icon(cui_ctx *ui, int state, cui_vec2 at, float size, float alpha);   /* its middle at `at`; running: a turning arc */
/* n of each as its icon and a number, up to `right`; where they begin (right: none) */
float ui_paint_counts(cui_ctx *ui, cui_rect row, float right, const ui_space_sum *s, float alpha);
float ui_counts_width(cui_ctx *ui, const ui_space_sum *s);   /* how wide that is */
void ui_counts_fit(cui_ctx *ui, ui_space_sum *s, float room);   /* the least pressing left out until they take no more than that (one stays) */
void ui_counts_wake(cui_ctx *ui, const ui_space_sum *s);     /* in the build of what paints them: the arc's next frame, while any runs */
#endif
