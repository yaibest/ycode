/* A bot's tool search_threads (plan 29 BR1; docs/design/bot/reach.md): what was said before, in its own conversations and those it
 * sent out, or in all the projects it may work in. mcp.c has the call and holds it until the search is back. English: it is
 * for the agent. */
#ifndef YC_SEARCHTOOL_H
#define YC_SEARCHTOOL_H
#include "core/core_internal.h"
#include <yyjson.h>

const char *yc_searchtool_list(void);   /* ",{...}": as tools/list has it */
/* begun on the pool; reaches, sees: mcp.c's (a project the caller may look into, a thread of it it may see). Its number, which
 * yc_mcp_searched is called with; 0: refused, *no why (malloc'd) */
int64_t yc_searchtool_start(const yc_thread *t, yyjson_val *args, bool (*reaches)(const yc_thread *t, int64_t project),
                            bool (*sees)(const yc_thread *t, const yc_thread *other), char **no);
/* "2026-12-01" as local time's midnight, Unix seconds; -1 not a date (test_bot) */
int64_t yc_search_since(const char *s);
/* a query's words, apart at white space, in place: how many, YC_SEARCH_TERMS + 1 when more (test_bot) */
int yc_search_words(char *query, const char **out);
#endif
