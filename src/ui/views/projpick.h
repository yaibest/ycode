/* Projects chosen (docs/design/ui/surfaces.md "选项目"): one part for every place that chooses them, so they are found,
 * drawn and counted the same way. Several: ui_projpick, a search, the sections at the left, the rows with their boxes, a
 * whole section at once. One of many: ui_projpick_one, in a popover. One of a few: a menu's items (ui_project_item).
 * Sections are the spaces; with none made, the folders the projects are in. */
#ifndef YCODE_UI_PROJPICK_H
#define YCODE_UI_PROJPICK_H

#include "ui/ui_internal.h"

typedef struct {
    int64_t *ids;              /* ticked, in the order ticked: the caller's array */
    int n, cap;                /* at `cap` no more are ticked, `full` says so */
    bool full, focus;          /* focus: the search takes the keyboard, once */
    char query[128];
    int64_t section;           /* the one shown alone, UI_PROJPICK_ALL every one */
    int only;                  /* 1: the ticked ones alone */
    int at;                    /* the row the keys are on, -1 none */
} ui_projpick_state;

#define UI_PROJPICK_ALL INT64_MIN

typedef struct {
    int _;
    bool groups;               /* project groups can be ticked too, in a section of their own */
    bool folders;              /* sections are the folders although there are spaces (a space's own projects) */
    int64_t space;             /* folders: the space being chosen for; one in another says "now in ..." instead of its folder */
    const ui_project *gone_of; /* a project group: its members that are no longer on the list come first */
    void (*line)(int64_t id, bool on, char *out, size_t cap);   /* a second line under each, NULL none */
    float height;              /* in a page: its list at most that high in a box; 0: fills a dialog (kit_dialog's .fill) */
} ui_projpick_opts;

void ui_projpick_init(ui_projpick_state *s, int64_t *ids, int cap);   /* nothing ticked, nothing searched */
bool ui_projpick_has(const ui_projpick_state *s, int64_t id);
void ui_projpick_tick(ui_projpick_state *s, int64_t id, bool on);
void ui_projpick_escape(cui_ctx *ui, ui_projpick_state *s);          /* before the dialog it is in: Escape clears the search first */
bool ui_projpick_ex(cui_ctx *ui, const char *id, ui_projpick_state *s, const ui_projpick_opts *o);   /* true: ticks changed */
#define ui_projpick(ui, id, s, ...) ui_projpick_ex((ui), (id), (s), &(ui_projpick_opts){ ._ = 0, __VA_ARGS__ })
void ui_projpick_count(cui_ctx *ui, ui_projpick_state *s);           /* "3 chosen", "Clear": first in the dialog's footer */

/* one of many, in a popover: the search, the last used, the sections; the one clicked (or Enter's), 0 none. cur: ticked,
 * once. bots, groups: those sections too. sums: what each project's threads are at, at the right */
typedef struct { int _; int64_t cur; bool bots, groups, sums; float max_height; } ui_projpick_one_opts;
int64_t ui_projpick_one_ex(cui_ctx *ui, const char *id, ui_projpick_state *s, const ui_projpick_one_opts *o);
#define ui_projpick_one(ui, id, s, ...) ui_projpick_one_ex((ui), (id), (s), &(ui_projpick_one_opts){ ._ = 0, __VA_ARGS__ })

/* one of a few (a group's members): a menu's item with the project's tile; p NULL: gone, `name` its last */
bool ui_project_item(cui_ctx *ui, const ui_project *p, const char *name, bool checked, bool disabled, const char *right);

enum { UI_PROJPICK_ROW = 1, UI_PROJPICK_HEAD, UI_PROJPICK_SIDE, UI_PROJPICK_FIELD };
cui_rect ui_projpick_test_at(int what, int64_t id);   /* self test: where a project's row, a section's title or its name at the left is (w 0: not built) */
int ui_projpick_test(int *built, int *ticks);   /* self test: rows of the last one built, how many of them were built, ticks painted */

#endif
