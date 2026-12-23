/* The folders a conversation's turns work in besides its own (docs/design/group/turn-folders.md): a project group's members,
 * the worktrees attached to it. Each is looked at before and after a turn (a pair of hidden refs in its own repository), what
 * the turn changed there is kept (turn_folders), and going back puts just that back (turnback.h). The loop's; git on the pool. */
#ifndef YC_TURNFOLDERS_H
#define YC_TURNFOLDERS_H

#include "core/core_internal.h"

#define YC_TURN_MEMBERS YC_GROUP_MEMBERS   /* of a group: all it may have */
#define YC_TURN_TREES 16           /* attached worktrees; past them the newest ones are not looked at (counted: left_out) */
#define YC_TURN_WAIT 3.0           /* seconds a message waits for the looks before it (YCODE_TURN_WAIT in tests); those later: missed */
#define YC_TURNS_KEPT 100          /* a conversation's turns whose changes elsewhere are kept; older ones cannot be gone back over there */
#define YC_UNDO_DAYS 30            /* a going back can be undone this long */
#define YC_BACK_NAMED 40           /* files named of those left as they are, a folder; past them counted */

/* the "before" of turn t->turn, its own folder's checkpoint with it; then() once the agent may start (always called: the
 * thread may be gone by then). With no other folder: yc_job_checkpoint's, nothing more */
void yc_turns_before(yc_thread *t, void (*then)(int64_t thread, void *u), void *u);
void yc_turns_after(yc_thread *t, int turn);      /* it ended: before yc_job_turn_end */
/* what the turn changed in its own folder (jobs.c), told with the others' when they are counted. false: there are none */
bool yc_turns_own(int64_t thread, int turn, int files, int added, int removed, int problems, const char *list);

bool yc_turns_back(yc_thread *t, int turn, bool keep_files);   /* the conversation went back to after `turn`: the files too, its own folder's with them, unless kept. false: no other folder has any (yc_job_restore's) */
void yc_turns_undo(yc_thread *t);                 /* CMD_REVERT seq 4 */
void yc_turns_drop(yc_thread *t);                 /* it is deleted: its refs in those folders go */
void yc_turns_gone(int64_t thread);               /* out of memory: nothing more is told of it */
void yc_turns_start(void);                        /* once git can run: turns cut off are finished, old undos let go */
void yc_turns_free(void);

const char *yc_turn_folder(int64_t row);          /* a row's folder as it is now (its worktree, or its project, moved: there); NULL no such row. The roots' own string */
char *yc_turn_refs(int64_t row);                  /* RK_CHANGES', RK_DIFFFILE's with n YC_TURN_FOLDER: "a \t b"; malloc'd */
char *yc_turnback_extra(int64_t thread, int turn);   /* RK_TURNBACK's */

char *yc_turnmine_extra(int64_t thread, int64_t project);   /* RK_TURNMINE's */

typedef struct { unsigned long looks, missed, left_out, back, left, undone; double longest; } yc_turns_stats;   /* longest: a message waited, seconds */
void yc_turns_get_stats(yc_turns_stats *out);

#endif
