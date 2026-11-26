/* Moving a file or folder to the system's trash, and showing one in the file
 * manager (trash_mac.m, trash_win.c, trash_posix.c). Paths are absolute, UTF-8.
 * Both run on the thread pool. */
#ifndef YC_TRASH_H
#define YC_TRASH_H

#include <stddef.h>

int yc_trash(const char *path, char *err, size_t cap);   /* 0 done; -1 with the reason in err */
void yc_reveal(const char *path);                         /* the file manager, the file selected */

#endif
