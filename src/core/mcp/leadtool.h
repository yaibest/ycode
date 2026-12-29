/* The agents' tools of a project's list of work, worklist and set_work, and set_steps for whoever does an item of it (plan 30; docs/design/lead/worklist.md WL4): who has them, what is asked
 * checked and done (lead/lead.c), the answers' words. mcp.c has the call. English: it is for the agent. */
#ifndef YC_LEADTOOL_H
#define YC_LEADTOOL_H
#include "core/core_internal.h"
#include <yyjson.h>

/* ",{...}": as tools/list has it for that one, malloc'd: the conversation that keeps the list; one that does an item (its steps only); another of the project, which
 * may add to it; "" any other */
char *yc_leadtool_list(const yc_thread *t);
bool yc_leadtool_is(const char *name);
char *yc_leadtool_call(yc_thread *t, const char *name, yyjson_val *args, bool *error);
/* the person is not asked each time: it is the main conversation's own list, or the steps of the one that asks, which they see. Unless they want to be ("still ask me") */
bool yc_leadtool_unasked(const yc_thread *t, const char *name);
#endif
