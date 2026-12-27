/* Project groups (plan 26 step 3, docs/design/group/group.md PG1-PG3): a project whose folder is the group's own and whose
 * code is in its members, other projects on the list. A conversation in it reaches them, and is told what they are and how
 * to work across them. Loop thread only; the folder is made on the pool. */
#ifndef YC_GROUP_H
#define YC_GROUP_H
#include "proto/msg.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct ya_conv;
struct yc_project;

void yc_groups_load(void);                              /* at start, after the projects */
void yc_groups_free(void);
void yc_groups_emit(void);                              /* EV_GROUP each (a client's first view) */
void yc_group_cmd(const yc_msg *m);                     /* CMD_GROUP */
bool yc_group_delete(int64_t project);                  /* CMD_REMOVE_PROJECT of one: its conversations go, its folder to the trash. False: not one */

bool yc_group_is(int64_t project);
bool yc_group_has(int64_t group, int64_t project);      /* a member, on the list now */
int yc_group_members(int64_t group, int64_t *out);      /* those, in their order; out: YC_GROUP_MEMBERS */
/* what a session in the group's folder is told at its start (malloc'd, NULL: not in one) */
char *yc_group_brief(struct ya_conv *t);
char *yc_group_told(const struct ya_conv *t);           /* ... of the members, as knows.c keeps it: another one when they changed. malloc'd, NULL */
char *yc_group_news(struct ya_conv *t, bool changed);   /* before a message: the members, as they are now; changed false: all it is told at its start */

char *yc_group_mentions(struct ya_conv *t, const char *text);   /* yc_group_mentions_text with its members; NULL: as it is */

typedef struct { unsigned long made, failed, refused, told; int groups, members; } yc_group_stats;   /* told: changes of the members told before a message */
void yc_group_get_stats(yc_group_stats *out);

/* grouptext.c: pure */
typedef struct { int64_t id; const char *name, *path, *what; } yc_group_member;   /* path NULL: not on the list now; what NULL: not known */
#define YC_GROUP_WHAT 240                               /* of what each is, in the list */
char *yc_group_list_text(const yc_group_member *m, int n, bool what);
/* "@<a member's name>/..." as the composer writes a member's file: with the member's folder in place of its name, for the
 * agent (it is not in that folder). malloc'd; NULL: none in it. At most YC_GROUP_NAMED of them, the rest as written */
#define YC_GROUP_NAMED 64
char *yc_group_mentions_text(const char *text, const yc_group_member *m, int n);
/* keeps: it keeps the group's list of work (plan 30): what is changed is changed by those that do the items */
char *yc_group_brief_text(const char *name, const char *folder, const yc_group_member *m, int n, bool can_look, bool keeps);
#endif
