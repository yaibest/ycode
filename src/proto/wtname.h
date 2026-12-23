/* A new worktree's branch: its name from a few words, the prefix a setting. The core names it; a window says the name in the
 * request to make one. Pure (tests/unit/test_ignorepat.c). */
#ifndef YC_PROTO_WTNAME_H
#define YC_PROTO_WTNAME_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* a branch prefix that git takes: letters, digits, - _ . /, not starting with - / or ., no "..", "//", "@{", at most 40
 * bytes; "" (the default "ycode/") counts as fine */
bool yc_wt_prefix_ok(const char *p);
/* <prefix (ycode/)><words>-<thread>: the first English words, at most 24 characters of them; none: t<thread>
 * (docs/design/worktree/model-create.md). One there already: the core puts -2, -3... after it */
void yc_wt_branch_name(const char *prefix, const char *words, int64_t thread, char *out, size_t cap);
#endif
