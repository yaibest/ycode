/* ycode's MCP service for the agents it runs (mcp.c): start once the loop runs, stop at quit. The drivers
 * pass yc_mcp_claude_config / the port and token to the agents they start, unless the setting
 * agents.ycodeTools is off. */
#ifndef YC_MCP_H
#define YC_MCP_H
#include <stdint.h>

void yc_mcp_start(void);
void yc_mcp_stop(void);
int yc_mcp_port(void);                     /* 0: not listening */
const char *yc_mcp_token(int64_t thread);  /* this run's token for the thread's agent; NULL none */
char *yc_mcp_claude_config(int64_t thread);   /* the --mcp-config file for it (malloc'd path), NULL none */
struct yc_thread;
void yc_mcp_turn_ended(struct yc_thread *t);  /* a wait for it answered */
void yc_mcp_forget(struct yc_thread *t);      /* J58: a thread going: its report held for its git facts dropped */

#endif
