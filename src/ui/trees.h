/* The worktrees attached to a conversation besides its own (EV_TREES, docs/design/worktree/agent-made.md AW2): the window's
 * copy, and what is done with one -- its changes shown, a terminal in it, a conversation on it, its work brought back, its
 * folder deleted. The core decides; these ask it. */
#ifndef YC_UI_TREES_H
#define YC_UI_TREES_H
#include "ui/model.h"
#include <cui/cui.h>

struct ui_tree {
    int64_t id, root;        /* its row (CMD_WORKTREE's ver, RK_TREE's id), its folder's root */
    int state, how;          /* YC_WT_*, YC_TREE_* */
    bool managed, at, merging;   /* ycode cleans it up; the agent works in it now; an update left conflicts in it */
    char *path, *branch, *base;
};

void model_trees_take(ui_thread *t, const char *blob, size_t n);   /* EV_TREES */
void model_trees_free(ui_thread *t);
/* the pointers are the thread's: until its next EV_TREES (a drain), never kept */
const ui_tree *model_tree(int64_t id, ui_thread **on);             /* on: the first conversation it is attached to (may be NULL) */
const ui_tree *model_tree_root(int64_t root, ui_thread **on);
const ui_tree *model_tree_at(const ui_thread *t);                  /* where its agent works now; NULL: its own folder, or not known */
const ui_tree *model_tree_own(const ui_thread *t);                 /* the one it was begun in, as one of these; NULL none, or not there. Good until the next call */
int model_trees_there(const ui_thread *t);                         /* those not deleted */
int64_t model_tree_root_of_path(const char *path);                 /* 0 none */

typedef struct { int files, dirty, ahead, behind; bool known; } ui_tree_now;   /* RK_TREE; -1 a number not known */
void ui_tree_read(int64_t id, int prio, ui_tree_now *out);
void ui_tree_name(const ui_tree *w, char *out, size_t cap);         /* its folder's name; one ycode numbered: its branch's words */

void ui_tree_names(const ui_thread *t, char *out, size_t cap);      /* those there, "a, b, c": the first few, then an ellipsis */

void ui_tree_changes(ui_thread *t, const ui_tree *w);              /* all it changed since it began, in t's diff tab and the Git view */
void ui_tree_terminal(ui_thread *t, const ui_tree *w);             /* a new terminal in t's panel, started in it */
void ui_tree_cmd(const ui_thread *t, int64_t id, int what, bool more);   /* CMD_WORKTREE for it: YC_WT_APPLY (more: its changes not committed too)... */
/* what can be done with it, in an open menu: its work brought back, its path, ycode's from now on, deleted. on_card: without
 * what its card has as links (its changes, a terminal, a conversation, its commits applied) */
void ui_tree_menu_items(cui_ctx *ui, ui_thread *t, const ui_tree *w, bool on_card);
/* what deleting a worktree takes (RK_WTSUMMARY), and it said: the files kept in the snapshot, the branch's own commits with
 * the box that takes the branch too, the ignored files gone for good */
typedef struct { int deletable, changed, ahead, ignored; long long bytes; const char *names; } ui_wt_takes;   /* names: into the blob */
bool ui_wt_takes_read(const char *blob, ui_wt_takes *out);
void ui_wt_takes_list(cui_ctx *ui, const ui_wt_takes *k, const char *branch, bool *with_branch);

void ui_tree_ask_delete(int64_t id, const char *name, const char *branch);   /* the dialog: what goes with it (attached to a conversation or not) */
void ui_tree_delete_dialog(cui_ctx *ui);                           /* each frame (view.c) */

/* views/treecard.c: its card in the conversation; false: this row is not about one */
bool ui_tree_card(cui_ctx *ui, ui_thread *t, const ui_item *it);
void ui_tree_card_draw(cui_ctx *ui, ui_thread *t, const ui_tree *w);
#endif
