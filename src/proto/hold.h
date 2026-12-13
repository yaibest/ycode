/* What waits for a slow remote client (docs/design/remote/transport.md "慢客户端不拖别人"): past its budget the core stops
 * writing to it and holds its events here, merged so that what it gets once it reads again is the latest, not every step
 * in between -- the agents' output is read on whatever that client's network does.
 *
 *   EV_APPEND to the item the last held event of its thread is (EV_ITEM or EV_APPEND of the same seq): its text joined on
 *   EV_ITEM: the held EV_ITEM / EV_APPEND of the same item since the thread's last held EV_TRUNCATE are dropped
 *   EV_RES RES_SNAP: every held EV_RES of the same key dropped (a delta after it chains on in order)
 *   a thread's or project's state (EV_THREAD, EV_STATUS, EV_SUMMARY, ...): the held one of the same kind and object
 *     replaced where it is (its place kept: an item after a thread's first EV_THREAD must not come before it)
 *   anything else: after the rest
 *
 * Pure (base only); one owner (core/clients.c, on the loop). tests/unit/test_hold.c. */
#ifndef YC_HOLD_H
#define YC_HOLD_H
#include "proto/msg.h"
#include <stddef.h>

#define YC_HOLD_MAX (16u << 20)   /* bytes held for one client (after merging): past it the client is closed (yc_hold_push false) */

typedef struct {
    yc_msg *head, *tail;
    size_t bytes, count;
    size_t merged;   /* events merged into others or dropped as superseded, so far (counted: the self tests assert it) */
} yc_hold;

/* m (owned from now on) held, merged with what is there. False when the hold is over YC_HOLD_MAX after it. */
bool yc_hold_push(yc_hold *h, yc_msg *m);
/* the oldest held, taken out (NULL none) */
yc_msg *yc_hold_take(yc_hold *h);
void yc_hold_free(yc_hold *h);

#endif
