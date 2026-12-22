/* The desk layer (plan 19, docs/design/remote/desktop.md "分层"): the programs of the remote desktop's host side that
 * run beside the core, on libyremote's host and service. base, proto, os and libyremote only; never core or ui.
 *
 *   agent.c   `ycode --desk-agent`: the granted host (libyremote's service/granted.h), started by the core */
#ifndef YC_DESK_H
#define YC_DESK_H

int yc_desk_agent_main(void);   /* `ycode --desk-agent` */
void yc_desk_ident_set(void);   /* libyremote's yr_ident for ycode (before any of libyremote runs in this process) */

#endif
