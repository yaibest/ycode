/* Spaces (batch 23, docs/design/product/spaces.md): the parts with no state and no window, for the desktop window and later
 * the phone apps: EV_SPACES read, the projects grouped by the folder they are in, a name not taken. */
#ifndef YC_CLIENT_SPACES_H
#define YC_CLIENT_SPACES_H
#include "proto/msg.h"
#include <stdbool.h>
#include <stddef.h>

#define YCS_NAME_CAP (4 * YC_SPACE_NAME + 1)

typedef struct { int64_t id; char name[YCS_NAME_CAP]; } ycs_space;

/* EV_SPACES' blob: how many read into out (cap at most; a line that is not one left out) */
int ycs_read(const char *blob, size_t n, ycs_space *out, int cap);

/* the folder a project's folder is in, as its own piece of the path; false: none to group by (the disk's root) */
bool ycs_parent(const char *path, size_t *len);
/* that folder's own name, cut to a space's length; "" none */
void ycs_parent_name(const char *path, char out[YCS_NAME_CAP]);

typedef struct { char name[YCS_NAME_CAP]; int count, first; } ycs_group;   /* first: the first project in it */
/* The projects with no space grouped by the folder they are in: groups of two and more only, in the order of their first.
 * in_space[i] true: left out. group_of[i]: its group, -1 none. taken: names there already (a group's gets a number). How
 * many groups (cap at most: a project of one more stays with none) */
int ycs_tidy(const char *const *paths, const bool *in_space, int n, const char *const *taken, int ntaken, int *group_of, ycs_group *out, int cap);

/* want, or "want 2", "want 3"... : not among taken (ASCII case aside), within a space's length */
void ycs_free_name(const char *want, const char *const *taken, int ntaken, char out[YCS_NAME_CAP]);
bool ycs_same_name(const char *a, const char *b);
int ycs_chars(const char *s);

/* a space's name short enough for its tile, YCS_SHORT_COLS wide at most (a character past ASCII counts two): whole where it
 * fits; of several words their first characters, a number whole ("client-a" CA, "New space 2" NS2); of one, its start */
#define YCS_SHORT_COLS 6
#define YCS_SHORT_CAP 28
void ycs_short(const char *name, char out[YCS_SHORT_CAP]);

/* the space most of the projects beside this folder are in (a tie: none); 0 none */
int64_t ycs_beside(const char *path, const char *const *paths, const int64_t *spaces, int n);
#endif
