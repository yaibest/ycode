/* The agents' tool create_worktree (plan 25 AW1; docs/design/worktree/agent-made.md): what is asked checked, the answers'
 * words. mcp.c has the call and holds it until core/git/worktree.c is done; English: it is for the agent. */
#ifndef YC_TREETOOL_H
#define YC_TREETOOL_H
#include "core/git/wttrees.h"
#include <yyjson.h>

bool yc_treetool_offered(const yc_thread *t);   /* listed for it: not in a bot's own folder, not where others speak */
const char *yc_treetool_list(void);             /* ",{...}": as tools/list has it */
int64_t yc_treetool_start(yc_thread *t, yyjson_val *args, char **no);   /* the worktree being made; 0: refused, *no why (malloc'd) */
char *yc_treetool_answer(const yc_thread *t, const yc_tree_made *m);    /* t NULL: it went meanwhile */
char *yc_treetool_of(const yc_thread *t);       /* list_threads' end: this conversation's worktrees; NULL none */
/* start_thread's worktree given as a path: one registered in that project that the caller has (its own folder, or attached to
 * it); as it is registered (malloc'd), NULL and *no why */
char *yc_treetool_existing(const yc_thread *t, int64_t project, const char *path, char **no);
char *yc_treetool_said(const char *err);        /* a core message about a worktree in the agent's words; git's as they are */
#endif
