/* Accounts of one CLI kept apart (docs/design/agent/accounts.md, plan 28). No state of its own: called on the loop and on
 * the pool, tested by tests/unit/test_isolate.c. */
#ifndef YC_ISOLATE_H
#define YC_ISOLATE_H

#include <stdbool.h>

/* AC2: Claude Code reads neither ~/.claude/CLAUDE.md nor ~/.claude/rules when its config folder is another one (2.1.347 on).
 * home: the account's folder; global: ~/.claude, expanded.
 *
 * missing: the account does not read them though there are some (it has no CLAUDE.md of its own).
 * link: a CLAUDE.md that imports the global one, a link to its rules. What the folder has already is never touched; false
 * and *err (a UV_ code) when something could not be made */
bool yc_claude_instructions_missing(const char *home, const char *global);
bool yc_claude_instructions_link(const char *home, const char *global, int *err);

#endif
