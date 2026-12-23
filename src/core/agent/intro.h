/* What each project is, kept by ycode for its agents (plan 26 step 2, docs/design/group/intro.md): six lines, written by one
 * question to the text tasks' model from what is gathered of the repository, corrected by the person. Bots, and those sent
 * into a project, are given it. Nothing is written into the repository. Loop thread only, the gathering on the pool. */
#ifndef YC_INTRO_H
#define YC_INTRO_H
#include "proto/msg.h"
#include <stdbool.h>
#include <stdint.h>

#define YC_INTRO_QUEUE 16              /* projects waiting for theirs to be written, one at a time; past it refused */
#define YC_INTRO_LOOK 3600.0           /* seconds between two looks at whether one is out of date */
#define YC_INTRO_AGAIN 86400           /* seconds before one is written again by itself */
#define YC_INTRO_WAIT 2.0              /* seconds list_projects waits for READMEs to be read; past them it says what is known */
#define YC_INTRO_READMES 512           /* projects whose README is looked at in one go (a list of projects asked for) */

struct ya_conv;

void yc_intros_load(int64_t project);                 /* 0: every project's, after them; one: come back to the list */
void yc_intros_shutdown(void);
void yc_intro_cmd(const yc_msg *m);                    /* CMD_INTRO */
void yc_intro_project_gone(int64_t project);
const char *yc_intro_what(int64_t project);            /* its first line, else its README's first sentence; NULL none known. Till the next change */
bool yc_intro_known(int64_t project);                  /* a line of its own (not only the README's) */
char *yc_intro_brief(int64_t project);                 /* the whole of it for an agent sent there; NULL none */
/* work goes to the project: looked at whether it is out of date, and (the settings allow it) written when there is none */
void yc_intro_use(int64_t project);
/* the README's first sentence of those with nothing else (a list of them is asked for): true when there is nothing to wait for */
bool yc_intros_ready(bool (*wanted)(const struct ya_conv *t, int64_t project), const struct ya_conv *t);
/* its owner said to a bot what a project is: that line is theirs now ("" : back to what is written by itself); false: too long or empty */
bool yc_intro_say(int64_t project, int line, const char *text);

char *yc_res_intro_now(yc_rkey key, size_t *n, char **err);   /* RK_INTRO */
#define YC_INTROS_LINE 320             /* bytes of each in RK_INTROS; past them cut */
char *yc_res_intros_now(yc_rkey key, size_t *n, char **err);   /* RK_INTROS */

typedef struct { unsigned long asked, written, failed, stopped, refused, looks, stale, dropped, retried, readmes; int kept, waiting; } yc_intro_stats;   /* dropped: lines whose paths are not there */
void yc_intro_get_stats(yc_intro_stats *out);
#endif
