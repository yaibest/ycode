/* Names of variables and headers: which can be one, whose value is a secret by its name. The core (what of an agent's
 * variables the window gets) and the window (what its forms hide and refuse) go by the same. Pure (tests/unit/test_app.c). */
#ifndef YC_PROTO_ENVNAME_H
#define YC_PROTO_ENVNAME_H
#include <stdbool.h>
#include <stddef.h>

#define YC_AGENT_ENV 16          /* an agent's own variables; more are left out (the form takes no more) */
#define YC_MCP_PAIRS 16          /* an MCP server's, and its headers (YAgent's YA_MCP_ITEMS); the same */

/* KEY, TOKEN, SECRET, PASSWORD, AUTH in it, in any case: its value is not shown */
bool yc_env_name_secret(const char *name, size_t n);
/* 1 to 127 bytes, no space, control character, '=' or ':' */
bool yc_env_name_ok(const char *name);
#endif
