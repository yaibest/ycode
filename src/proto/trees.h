/* EV_TREES' lines (docs/design/worktree/agent-made.md AW2): the worktrees attached to a conversation besides its own,
 * the first attached first, each "id \t root \t state \t managed \t how \t at \t merging \t branch \t base \t path \n".
 * The core writes them, the window and the phone's client read them. Pure; the reader trusts nothing (fuzz_wire). */
#ifndef YC_PROTO_TREES_H
#define YC_PROTO_TREES_H

#include "base/util.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define YC_TREES_MAX 32   /* attached to one conversation; past it one more is not attached (counted: yc_trees_refused) */

typedef struct { const char *s; size_t n; } yc_tree_text;   /* into the lines, not ended by a NUL */

typedef struct {
    int64_t id;             /* the worktree's row: what CMD_WORKTREE's ver and RK_TREE's id name */
    int root;               /* its folder's root (EV_THREAD i3's kind of number) */
    int state;              /* YC_WT_* */
    int how;                /* YC_TREE_* */
    bool managed;           /* ycode cleans it up; false: it was only found */
    bool at;                /* the conversation's agent works in it now, as far as it said */
    bool merging;           /* an update to its base left conflicts in it */
    yc_tree_text branch, base, path;   /* base: the branch it began from ("" not known) */
} yc_tree_info;

void yc_trees_put(yb_buf *b, const yc_tree_info *t);   /* one line; a tab or a new line in a text becomes a space */
int yc_trees_read(const char *blob, size_t n, yc_tree_info *out, int max);   /* how many; a line that is not one is skipped */

#endif
