/* A list in one string ("a\nb\n", "a,b"), a part at a time. Not strtok: the place it is at is the whole process's, so two pool
 * threads each going through a list took parts of each other's (2026-12-31: a project group's repositories committed at once,
 * one without a file it was asked to commit). Here the place is the caller's. */
#ifndef YC_PARTS_H
#define YC_PARTS_H

#include <stddef.h>
#include <string.h>

/* the next part that is not empty, ended in place; *rest: what comes after it. NULL: no more (or *rest NULL) */
static inline char *yc_next_part(char **rest, char sep) {
    char *s = *rest;
    while (s && *s == sep) s++;
    if (!s || !*s) { *rest = NULL; return NULL; }
    char *end = strchr(s, sep);
    if (end) *end++ = 0;
    *rest = end;
    return s;
}

#endif
