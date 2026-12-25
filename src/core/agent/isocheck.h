/* AC4 (docs/design/agent/accounts.md): whether a CLI keeps accounts apart, asked before the first use of one. agy's way
 * hangs on a variable none of its documents names: on the day it goes, an account in a folder of its own would quietly be
 * the person's own login. So a new, empty folder is tried, and one that is logged in already stops every use of an account
 * of this CLI: none is added, started, asked for its state or quota, logged in or out.
 *
 * Asked again when the program is another one (its real path, size, time) and at each start of the core: it takes a second
 * or two. Only of the CLIs whose row says so (isolate.h check). */
#ifndef YC_ISOCHECK_H
#define YC_ISOCHECK_H

#include "core/core_internal.h"

/* true: then(u) is called later, on the loop, once it is known (or could not be found out): the caller goes on there.
 * false: nothing to wait for. a: the CLI's agent or an account of it */
bool yc_isocheck_hold(const yc_agent *a, void (*then)(void *u), void *u);
/* whether an account of a's CLI may be used now; false: *err says why (malloc'd; NULL ok) */
bool yc_isocheck_ok(const yc_agent *a, char **err);
void yc_isocheck_stop(void);                 /* the core ends: the one under way too, what waits is let go of */

#endif
