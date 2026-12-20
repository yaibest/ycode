/* A file mapped into memory, read only (filemap_posix.c, filemap_win.c): the system's font files,
 * and the editor's files over its in-memory limit. Any thread. */
#ifndef YB_FILEMAP_H
#define YB_FILEMAP_H

#include <stddef.h>

/* The file mapped read-only, NULL when it cannot be; yb_file_unmap gives it back. */
const void *yb_file_map(const char *path, size_t *size);
void yb_file_unmap(const void *data, size_t size);

#endif
