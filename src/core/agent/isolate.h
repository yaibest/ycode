/* Accounts of one CLI kept apart (docs/design/agent/accounts.md, plan 28). No state of its own: called on the loop and on
 * the pool, tested by tests/unit/test_isolate.c. */
#ifndef YC_ISOLATE_H
#define YC_ISOLATE_H

#include <stdbool.h>

/* AC3: how one CLI keeps an account in a folder of its own, a row of the table in isolate.c. Whether an agent has one:
 * yc_agent.iso (agents.c): agents.json's "cli", else its driver, else its program, else its base's. A CLI more is a row
 * more (AC9) */
typedef struct yc_isolate {
    const char *cli;            /* "claude", "codex", "agy", "grok": what agents.json's "cli" says */
    const char *program;        /* its program, for an agent on a driver several CLIs share; NULL: known by its driver */
    const char *home_env;       /* the variable that names the folder; NULL: an argument does */
    const char *home_arg;       /* that argument, up to the folder ("--gemini-dir=") */
    const char *home_sub;       /* ... and what is put after the folder ("/.gemini") */
    const char *set;            /* NAME=value set with the folder */
    bool command_home;          /* its commands (login, usage) do not take the argument: HOME is the folder for them. Never
                                 * for a session, whose tools (git, ssh) need the person's */
    const char *const *drop;    /* the login shell's variables that would lead to another account, NULL ended */
    bool drop_own_env;          /* they go for any profile with variables of its own too, not only one with a folder */
    const char *def_home;       /* its own folder and the sessions in it, which its accounts share; NULL: each its own */
    const char *sessions;
    const char *serve;          /* the word its server's arguments begin with: cut, with what follows, for a command */
    bool check;                 /* AC4: nothing documents its way: tried in an empty folder before it is relied on (isocheck.h) */
    const char *terminal;       /* what logs it in in a terminal, after its variables */
    /* its login by commands that print text (agent/login.c, logintext.h), NULL ended; NULL: by its driver's own way */
    const char *const *status, *const *login, *const *logout;   /* logout NULL: not from the window */
} yc_isolate;

const yc_isolate *yc_isolate_named(const char *cli);          /* NULL: none */
const yc_isolate *yc_isolate_of_program(const char *cmd);     /* by the command's last part, .exe or not; NULL: none */
/* what a session of the account in home starts with: NAME=value into set (malloc'd each, at most YC_ISOLATE_SET, returns
 * how many), command: for one of its commands; the argument (malloc'd, NULL none) */
#define YC_ISOLATE_SET 4
int yc_isolate_env(const yc_isolate *w, const char *home, bool command, char **set);
char *yc_isolate_arg(const yc_isolate *w, const char *home);
char *yc_isolate_terminal(const yc_isolate *w, const char *home);   /* the line that logs the account in, for a terminal (malloc'd) */
int yc_isolate_serve_at(const yc_isolate *w, char *const *argv);   /* where its server's arguments begin in argv, its length when nowhere */

/* AC2: Claude Code reads neither ~/.claude/CLAUDE.md nor ~/.claude/rules when its config folder is another one (2.1.347 on).
 * home: the account's folder; global: ~/.claude, expanded.
 *
 * missing: the account does not read them though there are some (it has no CLAUDE.md of its own).
 * link: a CLAUDE.md that imports the global one, a link to its rules. What the folder has already is never touched; false
 * and *err (a UV_ code) when something could not be made */
bool yc_claude_instructions_missing(const char *home, const char *global);
bool yc_claude_instructions_link(const char *home, const char *global, int *err);

#endif
