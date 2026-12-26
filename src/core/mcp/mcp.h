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
struct yc_tree_made;
void yc_mcp_tree_made(const struct yc_tree_made *m);   /* plan 25: a worktree an agent asked for: made, or not */
struct ya_conv;
char *yc_mcp_tools(const struct ya_conv *t);          /* tools/list's result for that one, and what `initialize` tells it; malloc'd */
char *yc_mcp_instructions(const struct ya_conv *t);
void yc_mcp_turn_ended(struct ya_conv *t);  /* a wait for it answered */
void yc_mcp_forget(struct ya_conv *t);      /* J58: a thread going: its report held for its git facts dropped */
/* plan 29 BR1: search_threads' search is back (searchtool.c): its words, the conversations found in (each once), how many places */
void yc_mcp_searched(int64_t no, const char *text, bool error, const int64_t *threads, int nthreads, int places);
void yc_mcp_poke(void);                    /* plan 22: a held call to a server's tool may have its answer */

#endif
