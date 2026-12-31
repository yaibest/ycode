/* The desk layer (plan 19, docs/design/remote/desktop.md "分层"): the programs of the remote desktop's host side that
 * run beside the core, on libyremote's host and service. base, proto, os and libyremote only; never core or ui.
 *
 *   agent.c   `ycode --desk-agent`: the granted host (libyremote's service/granted.h), started by the core;
 *             `ycode --user-host`: its process for files and the clipboard's files (service/user_host.h), started by it
 *   service.c the service mode (Windows): `--service`, its session process `--agent`, installing and uninstalling it
 *   platpipe.c the session process's pipe on which the core offers the platform's config; platcfg.c what is taken of it
 *
 * and what needs no picture (docs/remote.md "文件和端口"; ycoded and Linux have it too):
 *
 *   tools.c   `--tools-host`: libyremote's process for the files and the ports (service/user_host.h), for the clients that
 *             come over ycode's own connection, started by the core (core/remote/tools.c); ycode's name for libyremote */
#ifndef YC_DESK_H
#define YC_DESK_H
#include "yremote/proto/input.h"

int yc_desk_agent_main(void);   /* `ycode --desk-agent` */
/* agent.c: with the test source, what a viewer does goes to standard error (its log), never into this computer */
void yc_desk_test_input(void *u, const yr_input *e);
int yc_desk_user_host_main(int argc, char **argv);   /* `ycode --user-host ...` */
/* service.c (Windows' service mode, plan 19 D6): --service, --agent, --desk-service-install, --desk-service-uninstall;
 * -1: not one of them */
int yc_desk_service_main(int argc, char **argv);
#include "proto/msg.h"   /* (YC_DESK_SERVICE, YC_DESK_GRANTS_PIPE, YC_DESK_PLATFORM_PIPE) */
/* platpipe.c: from here on offers are answered (its own threads); used: the config this service runs with (NULL none),
 * the caller's until the stop */
void yc_desk_platform_pipe_start(const char *pipe, const char *dir, const char *used, size_t nused);
void yc_desk_platform_pipe_stop(void);

#endif
