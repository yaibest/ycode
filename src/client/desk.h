/* The phone apps' way into the computer's remote desktop and files (docs/mobile.md "远程桌面和文件"): what the current
 * computer can be asked for (RK_DESK, its hello), the one-time grant asked of its core (CMD_DESK_OPEN -> EV_DESK), and
 * the grant kept until the app takes it, once. The picture and the files themselves are yremote-kit's engine, which has
 * a libnpf node of its own: nothing of it is here, and the link to the core is not touched by it.
 *
 * One ask at a time, the latest: a new one replaces the one before. It waits for the link and for RK_DESK when they are
 * not there yet, asks again when the link went down meanwhile, and ends in YCC_DESK_ASK_S whatever comes.
 *
 * The grant is a secret (libyremote docs/grants.md): never in a view, the display cache, a log or a file; wiped when
 * taken, replaced, or YCC_DESK_KEEP_S old. It is shared between the client's loop (which puts it in) and the app's
 * thread (which takes it) under this file's one lock; everything else here is the loop's. */
#ifndef YC_CLIENT_DESK_H
#define YC_CLIENT_DESK_H
#include "proto/msg.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <yyjson.h>

#define YCC_DESK_ASK_S 25.0    /* the core gives up on its agent at 20 */
#define YCC_DESK_KEEP_S 50.0   /* a grant is good for 60 from when it was made */

/* {"op":"desk_open"}: seq the app's own count (given back in the view and to ycc_desk_take), files: for the files only */
void ycc_desk_ask(int seq, bool files);
void ycc_desk_cancel(void);    /* {"op":"desk_cancel"}: nobody waits any more */
void ycc_desk_reset(void);     /* another computer, or closing: what was asked is refused, a grant wiped */
/* EV_DESK. route: the current environment's; platform: its platform's config, NULL a direct one */
void ycc_desk_event(const yc_msg *m, const char *route, const char *platform);
/* each tick, between res' frame begin and end: what the ask needs of res */
void ycc_desk_use(void);
/* ... after it: the command to send now (NULL none), *due the seconds until it must be looked at again (< 0: not) */
yc_msg *ycc_desk_step(bool linked, const char *name, double now, double *due);
/* the "desk" view */
void ycc_desk_view(yyjson_mut_doc *d, yyjson_mut_val *o);

/* any thread: include/ycode_client.h ycc_desk_take */
char *ycc_desk_take_give(int seq, size_t *n);

#endif
