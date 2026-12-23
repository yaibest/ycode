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
#define YC_REMOTE_CLIENTS 12   /* of them remote at once (transport.md: 4 channels each of libnpf's 64); one more refused at its CMD_BRIDGE */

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

/* Who may send a command (batch 9, docs/design/remote/remote.md "权限两档"). A client is local (on the core's own machine,
 * its own window or the tray) or remote (by the SSH bridge or the remote host's helper: CMD_BRIDGE), and a remote one
 * is let in "view" or "full". Each CMD_* needs a scope: VIEW any client may send (reading, its own window's state),
 * FULL a local one or a remote one of "full" (everything that changes things: a terminal and an agent run any command
 * as this machine's user, so finer grades would not be a real boundary), LOCAL only a local one (a complete quit, the
 * window raised, the update, the file manager). core/clients.c checks before the core sees it. A new CMD_* must be
 * entered in route.c's table (tests/unit/test_route.c fails for one that is not). */
enum { YC_SCOPE_NONE = 0, YC_SCOPE_VIEW, YC_SCOPE_FULL, YC_SCOPE_LOCAL };
int yc_cmd_scope(int kind);   /* YC_SCOPE_*; NONE: not a command kind, or not in the table */
/* a client's grade: YC_SCOPE_LOCAL (local), FULL or VIEW (a remote one's) -- may it send kind? */
/* a resource kind that is this computer's, whichever environment is current (the in-app update: the window is about
 * this copy of YCode, not a remote host's; the servers an environment may be on): the window asks the home core for it, keeps it across environment
 * switches, takes it only from the home (proto/link.c, ui/res.c) */
static inline bool yc_res_home_kind(int kind) { return kind == RK_UPDATE || kind == RK_HOME_SERVERS; }

static inline bool yc_scope_allows(int client_scope, int kind) {
    int need = yc_cmd_scope(kind);
    return need != YC_SCOPE_NONE && client_scope >= need;
}
/* the tray, a client in the core's own process (batch 11): the kinds its menu shows, all others not sent to it */
bool yc_audience_tray(int kind);   /* YC_AUD_*; YC_AUD_NONE: not an event kind, or not in the table */
static inline uint32_t yc_client_bit(uint32_t id) { return id >= 1 && id <= YC_CLIENTS ? 1u << (id - 1) : 0; }

#endif
