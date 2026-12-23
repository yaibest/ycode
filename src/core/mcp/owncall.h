/* A call of ycode's own tools, on the row it has in the conversation (plan 25 OT2, OT3; owncall.c). The agent's side of a
 * call (its row) and ycode's (the request over HTTP) are told together here, and what the core knows of it -- the thread,
 * the worktree, the job it was about, how it ended -- goes into the row's detail as "own", which the window draws and
 * follows (client/owntool.h reads it). Nothing of it is in the answer: the agent does not see it.
 *
 * A call is a number: its record goes once it has ended and its row is known, so a number may be asked about after. */
#ifndef YC_OWNCALL_H
#define YC_OWNCALL_H
#include <stdbool.h>
#include <stdint.h>
#include <yyjson.h>

struct ya_conv;
struct ya_item;

/* a call come: whose, which tool, its arguments, its _meta (either may be NULL); what the arguments name is on its row now */
unsigned yc_owncall_begin(struct ya_conv *caller, const char *tool, yyjson_val *args, yyjson_val *meta);
void yc_owncall_end(unsigned call, bool error);   /* answered */
void yc_owncall_left(unsigned call);              /* its connection went first: no answer */

/* what it turned out to be about, before its answer */
void yc_owncall_thread(unsigned call, const struct ya_conv *t);   /* NULL: none after all */
void yc_owncall_listed(unsigned call, int64_t thread);            /* one more of a list's threads */
enum { YC_OWNCALL_WT, YC_OWNCALL_JOB, YC_OWNCALL_LOG, YC_OWNCALL_AUTO, YC_OWNCALL_ASK };
void yc_owncall_about(unsigned call, int what, int64_t id);
void yc_owncall_name(unsigned call, const char *name);
void yc_owncall_place(unsigned call, const char *host, const char *path, const char *to);   /* each NULL: as it was */
void yc_owncall_ended(unsigned call, const char *how);            /* "done", "error", "stopped", "waiting", "late" */
void yc_owncall_exit(unsigned call, int code);

/* a row made or changed (yc_ev_tool, before it is sent out): a call that came before its row put on it; title: as the agent
 * gave it (NULL: not this time). true: its detail changed */
bool yc_owncall_row(struct ya_conv *t, struct ya_item *it, const char *title);

void yc_owncall_turn_ended(struct ya_conv *t);   /* the answered calls no row came for: let go */
void yc_owncall_forget(int64_t thread);          /* a thread going */

typedef struct { unsigned long calls, placed, late, dropped; int waiting; } yc_owncall_stats;   /* late: placed on a row that came after the call */
yc_owncall_stats yc_owncall_counts(void);
#endif
