/* Who an event goes to (research/ycode-core拆分设计.html 4): one core, several clients (windows, later remote
 * ones). Each event kind has an audience; the core's yc_emit sends a message whose `to` is 0 by its kind's,
 * and one whose `to` is set to those clients only. A new EV_* must be entered in route.c's table (an
 * unentered kind asserts in debug builds and goes to everyone in release ones). */
#ifndef YC_ROUTE_H
#define YC_ROUTE_H
#include "proto/msg.h"
#include <stdbool.h>
#include <stdint.h>

#define YC_CLIENTS 16   /* clients at once; one more is refused at its hello (core/clients.c) */

enum {
    YC_AUD_NONE = 0,
    YC_AUD_ALL,         /* state every client shows: projects, threads, their summaries */
    YC_AUD_REQUESTER,   /* a command's result (a toast, a commit done): the client that sent it, else everyone */
    YC_AUD_SUBSCRIBERS, /* a resource's data: the clients subscribed to its key (core/res.c sets to) */
    YC_AUD_WATCHERS,    /* a thread's items as they change: the clients looking at them (core/state.c sets to) */
    YC_AUD_ATTACHED,    /* a terminal's output: the clients attached to it (core/term/termhost.c sets to) */
    YC_AUD_ONE,         /* the client being greeted: its hello, its window's state */
};

int yc_audience(int kind);
/* the tray, a client in the core's own process (batch 11): the kinds its menu shows, all others not sent to it */
bool yc_audience_tray(int kind);   /* YC_AUD_*; YC_AUD_NONE: not an event kind, or not in the table */
static inline uint32_t yc_client_bit(uint32_t id) { return id >= 1 && id <= YC_CLIENTS ? 1u << (id - 1) : 0; }

#endif
