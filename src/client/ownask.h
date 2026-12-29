/* The request to call one of ycode's own tools (plan 25, docs/design/agent/own-tools.md OT10, OT12), read into what a person
 * is shown before they allow it: what is asked, of whom or what, and a row for every argument the agent gave. The rows are
 * made by going through the arguments themselves, so one this file has no words for is there under its own name: nobody
 * allows an argument they were not shown. Text ids and the agent's own words, no language (as client/ownsay.h); the window
 * (ui/views/ownask.c) and the phone apps (client/views.c) draw them. What an agent wrote, so taken as outside input
 * (tests/fuzz/fuzz_owntool.c). */
#ifndef YC_CLIENT_OWNASK_H
#define YC_CLIENT_OWNASK_H
#include "base/util.h"
#include "client/owntool.h"
#include <yyjson.h>

typedef struct {
    int tool;                  /* YC_OWN_*; 0: not one of ycode's */
    bool cut;                  /* the arguments are not here whole (longer than a summary takes): args NULL */
    yyjson_val *args;          /* an object, NULL none given */
} yc_own_asked;
/* the arguments in a request's words (Claude Code's reason may come first, then a blank line); *doc: what they are in, the
 * caller's to free with yyjson_doc_free (NULL none) */
yc_own_asked yc_own_ask_read(const char *title, const char *text, size_t len, yyjson_doc **doc);

/* in short: what it asks for (a text id; "chat-own-ask-other" has the tool's name as its $name), and of what: a
 * conversation (thread > 0, its title the client's to say), else the start of what it is to do or its name ("" none) */
typedef struct { const char *kind, *tool; int64_t thread; char what[200]; } yc_own_ask_short;
void yc_own_ask_short_of(const yc_own_asked *a, yc_own_ask_short *out);
/* it only looks, or stops a turn that can be seen: its short words say all of it */
bool yc_own_ask_plain(int tool);

/* what the client knows and the arguments do not say; any may be NULL (then an id is said as it is) */
typedef struct {
    void *u;
    const char *(*thread)(void *u, int64_t id);                        /* a conversation's title */
    const char *(*role)(void *u, const char *id, const char **agent);  /* a role's name; *agent: the id of what it runs on */
    const char *(*agent)(void *u, const char *id);                     /* an agent's name */
    const char *(*mode)(void *u, const char *id);                      /* a permission mode's name */
    const char *self;          /* the agent of the conversation that asks: it does what nobody else is named for */
    const char *branch;        /* create_worktree: the branch it will be; NULL not known: the name asked for is said */
    const char *from;          /* the branch it starts from when none is given; NULL its folder's last commit */
    const char *setup;         /* what runs in it, NULL none or not known; agreed: the person allowed it before */
    bool agreed;
    const char *(*project)(void *u, int64_t id);                       /* a project's name */
} yc_own_ask_know;

#define YC_OWN_ASK_ROWS 32     /* arguments with a row each; past it the whole of them as the agent wrote it */
#define YC_OWN_ASK_LONG 120    /* bytes: a value longer, or with a line break, is a block under its name */
typedef struct {
    const char *label;         /* a text id; NULL: key, the agent's own name for it */
    char key[72];
    const char *text;          /* the value is this text id, with the value below as its $<var> (var NULL: none in it) */
    const char *var;
    size_t at;                 /* the value, NUL-ended, in the pool */
    bool block, code, path;    /* code: a command, to be shown as one; path: a folder's (the window says the home folder in short) */
    int64_t thread;            /* the value is this conversation's title */
} yc_own_ask_row;
typedef struct { yc_own_ask_row r[YC_OWN_ASK_ROWS]; int n; yb_buf pool; } yc_own_ask_rows;   /* made again each time, its memory kept */
/* what fits a line first, then what may be long: an argument is not to be found only by scrolling past the task */
void yc_own_ask_rows_of(const yc_own_asked *a, const yc_own_ask_know *k, yc_own_ask_rows *out);
#endif
