/* Formatting a document with the formatter installed for its language (format.c). */
#ifndef YC_FORMAT_H
#define YC_FORMAT_H

/* the n-th formatter (from 0) to try for a path, by its extension, in order; NULL past the last */
const char *yc_format_nth(const char *path, int n);
/* argv for formatting `path` with `exe` (argv[0] = exe; the rest allocated, freed by the caller);
 * returns argc, argv NULL-terminated */
int yc_format_argv(const char *path, const char *exe, char **argv, int cap);

#endif
