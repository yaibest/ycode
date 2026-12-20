/* Moving a file or folder to the system's trash, and showing one in the file
 * manager (trash_mac.m, trash_win.c, trash_posix.c). Paths are absolute, UTF-8.
 * Both run on the thread pool. */
#ifndef YB_TRASH_H
#define YB_TRASH_H

#include <stddef.h>

int yb_trash(const char *path, char *err, size_t cap);   /* 0 done; -1 with the reason in err */

/* Tests: YCODE_TRASH_DIR set, a "trash" is a move into that folder (under a name not taken there), never the user's own
 * trash. Each yb_trash calls it first: 1 it was a test's (*r its result), 0 not (trash_test.c). */
int yb_trash_test(const char *path, char *err, size_t cap, int *r);
void yb_reveal(const char *path);                         /* the file manager, the file selected */

#endif
