/* The agent transport (core/agent/acp.h) without a process, for the fuzz targets:
 * the drivers talk to it as to a real agent, and the target delivers the
 * agent's side from its input. Request ids count up from 1 per process, so
 * inputs can answer requests (ACP initialize is id 1, session/new id 2, ...). */
#ifndef YC_FAKE_RPC_H
#define YC_FAKE_RPC_H

#include <yyjson.h>

void fake_rpc_deliver(yyjson_val *obj);   /* to the newest agent, as a line from its stdout */
void fake_rpc_exit_all(void);             /* every agent exits; their handles are freed */

#endif
