/* What the thread list (threadlist.c) and the activity at its foot (activity.c, batch 23 SP7) share: a thread's row, and
 * which rows a click or the pointer is on. Not for the other views. */
#ifndef UI_THREADLIST_INTERNAL_H
#define UI_THREADLIST_INTERNAL_H
#include "ui/ui_internal.h"
#include <time.h>

#define UI_WAIT_ROW 44.0f      /* a waiting thread's row: its title, and the request under it */

/* where a row is (a thread may be in several at once: each its own ids, its own hover) */
enum { UI_ROW_WAIT = 0,        /* the waiting group's: two lines, answered in place */
       UI_ROW_LIST, UI_ROW_FOUND,
       UI_ROW_MORE,            /* the "N more…" popover's */
       UI_ROW_ACT,             /* the activity's; and one waiting there: two lines, answered in place */
       UI_ROW_ACT_WAIT };
bool ui_thread_row(cui_ctx *ui, ui_thread *t, int group, const char *place, time_t now);   /* place: said before its title (its project, its space), NULL none; true: it was opened */
bool ui_thread_waits(const ui_thread *t);   /* for the person: a request of its own, or of one it drives */
bool ui_line_row(cui_ctx *ui, const char *id, const char *text, float x);   /* a dim line that can be clicked, its text x from the left */

/* the activity: every space's threads waiting, stopped on an error, running, to review (activity.c); most: how high its rows
 * may get. *closed folds it to its line of counts */
void ui_activity(cui_ctx *ui, bool *closed, float most, float roof, time_t now);   /* most: its height until dragged; roof: dragged, at most */

/* n of each kind as colored marks from right to left, "● 2  ! 1"; where they begin (right: none) */
float ui_paint_counts(cui_ctx *ui, cui_rect row, float right, const ui_space_sum *s);
#endif
