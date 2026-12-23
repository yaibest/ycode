/* What a conversation's turns changed in a folder others work in too, and putting just that back (docs/design/group/
 * turn-folders.md TF5). Each turn left a pair of snapshots there, before it (a) and after it (b); a file is put back to what
 * it was before the first of the turns that changed it, and only when nobody else changed it since. Blocking git: the pool's. */
#ifndef YC_TURNBACK_H
#define YC_TURNBACK_H

#include "base/util.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define YC_BACK_FILES 2000         /* files of one folder put back at once; past it none of them is (many) */
#define YC_BACK_OUT (32u << 20)    /* of git's lists read; past it the same */

typedef struct { int turn; int64_t id; } yc_turn_pair;   /* the refs <prefix>/<turn>/<id>/a and /b */
char *yc_turn_ref(const char *prefix, int turn, int64_t id, const char *side);   /* side "a", "b"; NULL: the pair's folder; malloc'd */

typedef struct {
    const char *path;              /* in mem; relative to the repository's top, which is the folder */
    int pair;                      /* the first that changed it: its a has the file as it was */
    bool made;                     /* it was not there before: it goes */
} yc_back_file;

typedef struct {
    yc_back_file *back, *left;     /* to put back; changed by someone else since (or a repository inside this one): left as they are */
    int nback, nleft;
    int commits;                   /* made here since the first of the turns began: they stay */
    bool many;                     /* past YC_BACK_FILES or YC_BACK_OUT: nothing is listed */
    int pairs;                     /* of those asked for, there (both refs) */
    char *mem;
} yc_back_plan;

/* pairs: by turn. now: the folder's files as they are, a tree (yc_git_tree_now). tmp: a file of the caller's to write. An error
 * text (malloc'd) or NULL */
char *yc_back_plan_make(const char *repo, const char *prefix, const yc_turn_pair *pairs, int n, const char *now, const char *tmp, yc_back_plan *out);
char *yc_back_apply(const char *repo, const char *prefix, const yc_turn_pair *pairs, yc_back_plan *plan, int *done);   /* done: files put back */
void yc_back_plan_free(yc_back_plan *p);

bool yc_refs_drop(const char *repo, const char *prefix, const char *tmp);   /* every ref in the folder `prefix`, in one transaction */

/* pure (fuzz_git): `git diff-tree --stdin -z --raw`'s output, a pair of trees after another */
typedef struct { int step; bool was, is, repo; const char *path, *head; } yc_raw_change;   /* step: which pair of trees, from 0; was, is: the file is
                                                                                     * there on that side; repo: a repository in it (a submodule);
                                                                                     * head: the modes and names before the path */
int yc_git_parse_raw(const char *out, size_t n, yc_raw_change *c, int max, int *steps);   /* how many (at most max); steps: pairs seen */
/* ... folded, the steps by turns: a pair's own changes (even steps), what happened after it (odd ones). c is sorted. back, left: room for n each */
void yc_back_fold(yc_raw_change *c, int n, yc_back_file *back, int *nback, yc_back_file *left, int *nleft);

#endif
