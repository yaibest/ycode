/* The client's link to a core: the only way the UI reaches it. In process today: core/core.c
 * runs the core on a thread of its own with a libuv loop. A remote core would implement the
 * same four calls over a transport (research/ycode-异步资源设计.html, section 18). */
#ifndef YC_LINK_H
#define YC_LINK_H

#include "proto/msg.h"

typedef void (*yc_wake_fn)(void);

/* Starts the core thread. wake is called (from any thread) after events are queued. */
void yc_core_start(yc_wake_fn wake);
void yc_core_stop(void);                 /* ends every agent and joins the thread */
void yc_core_send(yc_msg *cmd);          /* UI -> core; takes ownership */
yc_msg *yc_core_take_events(void);       /* core -> UI; a list linked by next, oldest first */
void yc_core_queue_stats(yc_queue_stats *events, yc_queue_stats *commands);   /* either may be NULL */

#endif
