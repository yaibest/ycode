/* The agents' tools start_task and check_task (docs/design/agent/tasks.md TK1): what is asked checked, the call held for a moment, the
 * answer. The tasks themselves are agent/tasks.c's; mcp.c has the call. English: it is for the agent. */
#ifndef YC_TASKTOOL_H
#define YC_TASKTOOL_H
#include "core/core_internal.h"

bool yc_tasktool_is(const char *name);
bool yc_tasktool_offered(const yc_thread *t);   /* listed for it: not one sent to look something up, not where others speak */
const char *yc_tasktool_list(void);             /* ",{...}": as tools/list has it */
const char *yc_tasktool_when(void);             /* for the server's instructions */
bool yc_tasktool_unasked(const yc_thread *t, const char *name);   /* its agent need not ask: the core does (tasks.c), or it only looks; but for what the person always wants to be asked about */
typedef struct { int64_t task; double until, late; bool begins; } yc_taskwait;   /* until: a call is answered then with how it is; late: the person's yes is waited for no longer (its client waits no longer) */
/* true: *text (malloc'd), *error now. false: held; own: the call (owncall.h) */
bool yc_tasktool_call(yc_thread *t, const char *name, yyjson_val *args, unsigned own, yc_taskwait *w, char **text, bool *error);
bool yc_tasktool_poll(yc_thread *t, unsigned own, yc_taskwait *w, char **text, bool *error);   /* each tick */

#endif
