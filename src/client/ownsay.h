/* What the row of one of ycode's own tools says (plan 25, docs/design/agent/own-tools.md OT4, OT12), in parts and not in a
 * language: text ids (src/ui/lang/locales/<tag>/chat.ftl; the window and the phone apps each put them in their words), the
 * names that go in them, how it ended. From a call read by owntool.h and what the client knows of its conversation now. Pure:
 * nothing kept, no words of its own, every string the caller's room. */
#ifndef YC_CLIENT_OWNSAY_H
#define YC_CLIENT_OWNSAY_H
#include "client/owntool.h"

typedef struct {
    int status;                /* YA_TASK_* */
    const char *title;         /* the row's (a server's command: "web-1 $ make", core/ssh/srvperm.c) */
    const char *output;        /* what came back; why, when it failed */
    bool known;                /* the conversation it is about is there; now: its title now, NULL none */
    const char *now;
    int lines;                 /* yc_own_lines of output when the caller has counted them, -1 not */
} yc_own_row;

typedef struct {
    int tk;                    /* YA_TK_*: its icon */
    int mark;                  /* 1 running, 2 done, 3 failed, 4 done and what it was about is gone */
    const char *verb;          /* a text id with $name and $n in it; NULL none: arg says it all */
    char name[420];            /* $name: a title, a server, a command in short ("" none) */
    const char *name_id;       /* else the name is this text, with name_n as its $n; NULL: name as it is */
    int name_n, n;             /* n: the verb's $n */
    char arg[500];             /* what follows the verb, a line */
    bool arg_name;             /* what follows it is the name */
    const char *how;           /* a text id with $n in it: how it ended; NULL not to be said */
    int how_n;
    long ms;                   /* how long it took, -1 not to be said */
    bool took_first;           /* the time before how it ended ("3m · Done": a wait), else after ("exit 2 · 12s") */
} yc_own_say;

#define YC_OWN_SAID 96         /* bytes of a title in a row's words; longer is cut, with a mark */

bool yc_own_says(int tool);    /* its rows have words of their own (every tool ycode has now) */
void yc_own_say_of(const yc_own *o, const yc_own_row *r, yc_own_say *out);
bool yc_own_failed(const yc_own *o, int status);   /* a wait whose thread's turn failed did not itself fail */
bool yc_own_is_server(int tool);
bool yc_own_is_bot(int tool);
bool yc_own_is_work(int tool);   /* the list of work's */
#endif
