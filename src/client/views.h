/* The views a phone app reads (plan 17; docs/mobile.md "视图"): the client's read model and its catalog written out as
 * JSON, one document per view key. Keys go by screen, not by resource:
 *
 *   app                   the link, the host's hello, toasts, attached pictures
 *   envs                  the environment catalog (client/store.h) and the current one
 *   projects              the projects with their counts
 *   threads:<project>     a project's threads (not the sub-agents' own conversations)
 *   thread:<id>           one thread: its state, the request waiting, its options, its queue, how many items (pages)
 *   page:<id>:<n>         the entries of items n*64 .. n*64+63: seq, kind, status (no text)
 *   item:<id>:<seq>       one item's content
 *   agents                the agent catalog (RK_AGENTS)
 *
 * Each document is an object with "v": YCC_VIEW_FORMAT. Fields are only added; one taken away or changed in meaning
 * raises YCC_VIEW_FORMAT. The client's thread only. */
#ifndef YC_CLIENT_VIEWS_H
#define YC_CLIENT_VIEWS_H
#include <stdbool.h>
#include <stddef.h>

#define YCC_VIEW_FORMAT 1
#define YCC_THREADS_LISTED 2000   /* threads:<project> lists the latest this many; "more" says how many were left out */

/* the key's document (malloc'd, NUL ended, *n bytes); an unknown key: {"v":1,"error":"ycc-view-unknown"} */
char *ycc_view_build(const char *key, size_t *n);
/* what a view key asks of the model and res while it is used (each tick, between res' frame begin and end) */
void ycc_view_use(const char *key);
/* the link's state for "app": the step and whether it gave up (client/link_npf.h's), the current environment */
void ycc_views_link(const char *status, bool failed, const char *env);

#endif
