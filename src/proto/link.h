/* The client's link to a core: the only way the UI reaches it (research/ycode-core拆分设计.html 3). Two kinds:
 * in process (core/core.c: the core on a thread of its own with a libuv loop; tests, benchmarks, the fallback) and a
 * socket to `ycode --core` (ui/link_socket.c: a core of its own process, which outlives the window). main.c picks
 * one with yc_link_use before yc_core_start; the five calls go to it. */
#ifndef YC_LINK_H
#define YC_LINK_H

#include "proto/msg.h"

typedef void (*yc_wake_fn)(void);

/* yc_link_state: DOWN after it was up (reconnecting), STUCK the core connected but not answering (no frame for
 * LINK_STUCK_AFTER seconds although asked: ui/link_socket.c), LOCAL the core in process */
enum { YC_LINK_DOWN = 0, YC_LINK_UP, YC_LINK_CONNECTING, YC_LINK_LOCAL, YC_LINK_STUCK };

typedef struct {
    bool (*start)(yc_wake_fn wake);              /* false: it could not (a socket's core not reached): use another */
    /* the window made: true once connected (waits for it, to a deadline), or when a core has the data folder and is
     * tried on; false: never connected, stopped, and *held the commands sent meanwhile, in order, for another link (the
     * data folder's lock is this process's then: no second core on it). NULL: nothing to wait for */
    bool (*settle)(yc_msg **held);
    void (*stop)(void);
    void (*send)(yc_msg *cmd);
    yc_msg *(*take_events)(void);
    void (*queue_stats)(yc_queue_stats *events, yc_queue_stats *commands);
    int (*state)(void);                          /* YC_LINK_* */
    void (*end_core)(void);                      /* NULL: nothing to end (in process) */
} yc_link_impl;

extern const yc_link_impl YC_LINK_INPROC;       /* core/core.c */
extern const yc_link_impl YC_LINK_SOCKET;       /* ui/link_socket.c */
/* core/core.c: the resident process's (batch 11): `ycode --core` with the tray. start() takes the data folder's lock and
 * serves the windows on the core's thread; the caller (the tray, ui/tray/tray.c) is a client in process, id 1. start()
 * false: not started, yc_core_resident_status() the exit status (3: another core has the data folder). stop() asks the
 * core to quit (when it has not) and waits for it. EV_LINK YC_LINK_DOWN when the core ended by itself. */
extern const yc_link_impl YC_LINK_RESIDENT;
int yc_core_resident_status(void);
void yc_link_use(const yc_link_impl *impl);     /* before yc_core_start; in process when none is picked */
const yc_link_impl *yc_link_current(void);

/* Starts the link. wake is called (from any thread) after events are queued. */
void yc_core_start(yc_wake_fn wake);
void yc_core_settle(void);               /* after the window is made: a core started meanwhile answered, or in process */
void yc_core_stop(void);                 /* in process: ends every agent and joins the thread; a socket: leaves the core running */
void yc_core_send(yc_msg *cmd);          /* UI -> core; takes ownership */
yc_msg *yc_core_take_events(void);       /* core -> UI; a list linked by next, oldest first */
void yc_core_queue_stats(yc_queue_stats *events, yc_queue_stats *commands);   /* either may be NULL */
int yc_link_state(void);                 /* YC_LINK_* */
void yc_link_end_core(void);             /* a socket link: the core that does not answer ended (its pid), another started */
/* batch 9: the current environment's link when it is a remote one (the home link stays: link.c). yc_core_send goes to it,
 * yc_core_take_events is its events and the home's that are this computer's (marked from = YC_FROM_HOME) */
#define YC_FROM_HOME 0x80000000u
bool yc_link_remote_start(const yc_link_impl *r);   /* started (a previous one stopped first); false: it could not */
void yc_link_remote_stop(void);                     /* the remote one ended: the home is current again */
bool yc_link_remote_on(void);
void yc_home_send(yc_msg *cmd);                     /* to this computer's core, whichever environment is current */
int yc_core_serve(void);                 /* core/core.c: `ycode --core`, a core of its own process; its exit status */
int yc_bridge_main(void);                /* core/remote/bridge.c: `ycode --bridge`, what an SSH client runs on the host; its exit status */
bool yc_sshpty_wanted(void);   /* core/ssh/askpass.c: this program started as a server's terminal (YCODE_SSH_PTY): it becomes that ssh */
int yc_sshpty_main(void);
int yc_askpass_main(const char *endpoint, const char *question);   /* core/ssh/askpass.c: this program as ssh's SSH_ASKPASS (YCODE_ASKPASS); its exit status */
int yc_remote_cli(int argc, char **argv);   /* core/remote/cli.c: `ycode remote …` */
int yc_service_cli(int argc, char **argv);  /* core/remote/service.c: `ycoded service …` */
int yc_remote_host_main(void);           /* core/remote/host.c: `ycode --remote-host`, the remote host's helper (YCODE_NPF builds) */
void yc_desk_ident_set(void);            /* desk/tools.c: libyremote's yr_ident for ycode (before any of libyremote runs in this process) */
int yc_tools_host_main(void);            /* desk/tools.c: `--tools-host`, a remote client's files and ports (YC_HAVE_TOOLS builds: with libnpf) */
int yc_desk_agent_main(void);            /* desk/agent.c: `ycode --desk-agent`, the remote desktop's host (YC_HAVE_DESK builds, plan 19) */
int yc_desk_user_host_main(int argc, char **argv);   /* ... `ycode --user-host`: the files' process beside it, started by it */
int yc_desk_service_main(int argc, char **argv);   /* desk/service.c: --service, --agent, --desk-service-install/-uninstall; -1 not one */

#endif
