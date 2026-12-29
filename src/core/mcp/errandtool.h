/* The agents' tool look_into (plan 26 ER2; docs/design/group/errand.md): what is asked checked and sent out. The errands themselves
 * are agent/errand.c's; mcp.c has the call and holds it until they are back. English: it is for the agent. */
#ifndef YC_ERRANDTOOL_H
#define YC_ERRANDTOOL_H
#include "core/core_internal.h"
#include <yyjson.h>

bool yc_errandtool_offered(const yc_thread *t);   /* listed for it: an agent to send is here; not where others speak */
const char *yc_errandtool_list(void);             /* ",{...}": as tools/list has it */
const char *yc_errandtool_when(bool changes);     /* for the server's instructions: when to send out; changes: it changes files itself (plan 30: one that keeps the list does not) */
/* its questions sent (own: the call, owncall.h). project_of: a "project" argument read as the other tools' (mcp.c), 0 and *err
 * (malloc'd) when it is none the caller may see. The batch (errand.h); 0: refused, *no why (malloc'd) */
int64_t yc_errandtool_start(yc_thread *t, yyjson_val *args, unsigned own, int64_t (*project_of)(const yc_thread *t, yyjson_val *args, char **err), char **no);
/* how long the caller's client waits for a tool (s): past it answered with "later" */
double yc_errandtool_wait(const yc_thread *t);
char *yc_errandtool_later(void);
#endif
