/* Patterns in gitignore's syntax (a worktree's .worktreeinclude, docs/design/worktree/model-create.md): a pattern a
 * line; '#' a comment, a blank line nothing, '!' first takes a path back out, '/' last only folders, a '/' anywhere
 * else ties it to the root (else it matches a name at any depth), '*' '?' '[...]' within a name, '**' across
 * folders. The last pattern that matches decides. Pure: the text is the repository's, so not trusted: its size,
 * its lines and their length are bounded (YC_IGNORE_*), longer ones left out. */
#ifndef YB_IGNOREPAT_H
#define YB_IGNOREPAT_H

#include <stdbool.h>
#include <stddef.h>

#define YB_IGNORE_TEXT_MAX (64u << 10)   /* the file read: past this, the rest left out */
#define YB_IGNORE_PATTERNS 512           /* patterns kept: past this, the rest left out */
#define YB_IGNORE_LINE_MAX 1024          /* a pattern longer than this is left out */

typedef struct {
    char *pat;       /* its text: no '!', no trailing '/', no leading '/' */
    bool negate, dir_only, anchored;
} yb_ignore_pat;

typedef struct {
    yb_ignore_pat *p;
    int n;
    int dropped;     /* lines left out (too long, too many, past the size) */
} yb_ignore;

void yb_ignore_parse(yb_ignore *ig, const char *text, size_t n);
void yb_ignore_free(yb_ignore *ig);
/* path relative to the root, '/' between folders; is_dir: it is a folder. A file is also taken by a pattern that
 * takes one of the folders it is in */
bool yb_ignore_match(const yb_ignore *ig, const char *path, bool is_dir);
bool yb_ignore_glob(const char *pat, const char *s);   /* one pattern on a path: '*' '?' '[...]' in a name, '**' across */

#endif
