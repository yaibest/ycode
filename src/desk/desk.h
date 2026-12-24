/* The desk layer (plan 19, docs/design/remote/desktop.md "分层"): the programs of the remote desktop's host side that
 * run beside the core, on libyremote's host and service. base, proto, os and libyremote only; never core or ui.
 *
 *   agent.c   `ycode --desk-agent`: the granted host (libyremote's service/granted.h), started by the core;
 *             `ycode --user-host`: its process for files and the clipboard's files (service/user_host.h), started by it
 *   service.c the service mode (Windows): `--service`, its session process `--agent`, installing and uninstalling it */
#ifndef YC_DESK_H
#define YC_DESK_H

int yc_desk_agent_main(void);   /* `ycode --desk-agent` */
int yc_desk_user_host_main(int argc, char **argv);   /* `ycode --user-host ...` */
/* service.c (Windows' service mode, plan 19 D6): --service, --agent, --desk-service-install, --desk-service-uninstall;
 * -1: not one of them */
int yc_desk_service_main(int argc, char **argv);
#include "proto/msg.h"   /* (YC_DESK_SERVICE, YC_DESK_GRANTS_PIPE) */
void yc_desk_ident_set(void);   /* libyremote's yr_ident for ycode (before any of libyremote runs in this process) */

#endif
