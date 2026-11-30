/* A file copied (copy_posix.c, copy_win.c): a worktree's ignored files (.worktreeinclude, core/git/worktree.c).
 * Copy on write when the file system can (macOS clonefile, Linux FICLONE: instant, no space taken until changed),
 * else byte by byte. A symbolic link is copied as a link (not what it points at). The destination must not exist;
 * its folder must. Any thread (the pool's). */
#ifndef YC_COPY_H
#define YC_COPY_H

#include <stdbool.h>

/* 0 done (cloned: *cloned true), -1 not (errno-like reason not kept) */
int yc_copy_file(const char *from, const char *to, bool *cloned);

#endif
