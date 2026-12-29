/* `git worktree list --porcelain` read, and what a worktree's command names (docs/design/worktree/agent-made.md AW4).
 * Pure: git's output and an agent's commands come from outside (fuzz_wtlist). */
#ifndef YC_WTPARSE_H
#define YC_WTPARSE_H

#include <stdbool.h>
#include <stddef.h>

#define YC_WT_LIST_MAX (1u << 20)   /* git's output read; longer: that look compares nothing, said in the log */
#define YC_WT_LISTED 4096           /* worktrees read of it; past it the rest are not looked at */

typedef struct {
    const char *path;      /* as git prints it (links resolved) */
    const char *branch;    /* its short name; NULL: detached, or bare */
    const char *head;      /* its commit; NULL not said */
    bool bare, locked, prunable;   /* prunable: git finds its folder gone */
} yc_wt_listed;

/* out (n bytes and a NUL after them) is cut up in place; the entries point into it. The first is the main one */
int yc_wt_parse_list(char *out, size_t n, yc_wt_listed *e, int max);

/* a command's text has "worktree add" (blanks between) and the folder's name as a word of a path */
bool yc_wt_cmd_adds(const char *cmd, size_t n, const char *name);
bool yc_wt_cmd_about(const char *cmd, size_t n);   /* ... has "worktree" at all: git's list may change */

/* path is in the folder `dir` (or is it); neither with a slash at its end */
bool yc_wt_within(const char *path, const char *dir);

/* the files text names as they are seen from the worktree `dir`: its folder taken off their paths ("./" it itself), written whole or, NULL
 * for not, as `rel`, from the project's folder. NULL: none of them is in it. malloc'd */
char *yc_wt_seen_from(const char *text, const char *dir, const char *rel);

#endif
