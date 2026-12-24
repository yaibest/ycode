/* Spaces in the window (batch 23, docs/design/product/spaces.md): the core's list (M.spaces), what the window keeps of its
 * own (the projects last used, which space the thread list shows, which are folded), and the commands with what follows them.
 * With no space made nothing of this shows (ui_spaces_on false). */
#ifndef UI_SPACES_H
#define UI_SPACES_H
#include "ui/model.h"
#include <cui/cui.h>

struct yyjson_mut_doc; struct yyjson_mut_val; struct yyjson_val;

void ui_spaces_apply(const yc_msg *m);        /* EV_SPACES */
void ui_space_done(const yc_msg *m);          /* EV_SPACE_DONE */
void ui_spaces_frame(cui_ctx *ui);            /* each frame: the project and thread shown noted; an undo offered, taken */
void ui_spaces_reset(void);                   /* another environment: what the window kept is the old one's */
void ui_spaces_save(struct yyjson_mut_doc *d, struct yyjson_mut_val *root);   /* session.c */
void ui_spaces_load(struct yyjson_val *root);

static inline bool ui_spaces_on(void) { return M.spaces_known && M.nspaces > 0; }
const ui_space *ui_space_get(int64_t id);     /* NULL none such */
/* a project of its own: not a bot's folder, not a project group (both have a section of their own in the sidebar). Those the
 * Dock shows and a space can have */
static inline bool ui_project_plain(const ui_project *p) { return p && !p->bot && !p->group; }
int64_t ui_space_of(const ui_project *p);     /* 0 none (one not known: none) */

/* what its projects are at, their summaries added up; bots' folders and project groups aside */
typedef struct { int running, waiting, review, errors, projects; } ui_space_sum;
void ui_space_sums(ui_space_sum *out);        /* M.nspaces + 1 of them: the spaces in order, then the projects in none */
void ui_every_sum(ui_space_sum *every, ui_space_sum *groups);   /* every project's but the bots' folders; the project groups' alone */
void ui_space_sum_text(const ui_space_sum *s, char *out, size_t cap);   /* "1 waiting · 2 running", in ui_state_order; "" at rest */

/* ---- the projects last used ---- */
#define UI_RECENT_PROJECTS 256                /* past it the one used longest ago is forgotten */
int ui_recent_projects(int64_t *out, int cap);   /* last first, those still there */
bool ui_project_go_back(void);                /* UI_K_LAST_PROJECT: the project before this one, at the thread it showed */

/* ---- which space shows ---- */
#define UI_SPACES_ALL (-1)
int64_t ui_list_space(void);                  /* the thread list's: UI_SPACES_ALL, 0, an id */
void ui_list_space_set(int64_t space);
bool ui_space_folded(int64_t space);          /* its section in the thread list (0 the projects in none) */
void ui_space_fold(int64_t space, bool folded);
bool ui_dock_folded(int64_t space);           /* its row in the Dock's panel */
void ui_dock_fold(int64_t space, bool folded);
bool ui_spaces_tidy_off(void);                /* the hint to group by folder: turned down, for good */
void ui_spaces_tidy_dismiss(void);

/* ---- the commands ---- */
enum { UI_SPACE_QUIET = 0,                    /* the caller asks for the answer (ui_space_answer) */
       UI_SPACE_SAY,                          /* no caller waits: a refusal said */
       UI_SPACE_UNDO,                         /* ...and once made, an undo offered */
       UI_SPACE_OPEN,                         /* ...and once made, the Dock opens it (an empty one: drag projects in) */
       UI_SPACE_NAME };                       /* ...both: made by letting a project go on "new space": its name to be typed, an undo */
int ui_space_new(const char *name, const int64_t *ids, int n, int64_t before, int then);   /* its request number */
int ui_space_rename(int64_t space, const char *name, int then);
void ui_space_move(int64_t space, int64_t before);
int ui_space_set(int64_t space, const int64_t *ids, int n);
void ui_space_disband(int64_t space);         /* nothing of the projects goes, so not asked: an undo offered */
void ui_project_to_space(int64_t project, int64_t space, int64_t before);   /* before 0: last */
bool ui_space_answer(int seq, int *result, int64_t *space);   /* true once it came (YC_SPACE_OK or why not) */
const char *ui_space_refusal(int result);     /* in the current language */
int64_t ui_space_open_wanted(bool *name);     /* taken: the space the Dock is to open (name: its name to be typed), 0 none */
void ui_space_open_ask(int64_t space);        /* the Dock (or its rail) to open it */
void ui_space_name_new(const int64_t *ids, int n, char out[YCS_NAME_CAP]);   /* a name for those together: their folder's, else "New space" */

long ui_spaces_test_undo(void);               /* self test: the undo offered taken; false none */
#endif
