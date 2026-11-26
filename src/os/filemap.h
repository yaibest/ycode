/* A file mapped into memory, read only (filemap_posix.c, filemap_win.c): the system's font files,
 * and the editor's files over its in-memory limit. Any thread. */
#ifndef YC_FILEMAP_H
#define YC_FILEMAP_H

#include <stddef.h>

/* The file mapped read-only, NULL when it cannot be; yc_file_unmap gives it back. */
const void *yc_file_map(const char *path, size_t *size);
void yc_file_unmap(const void *data, size_t size);

#endif
