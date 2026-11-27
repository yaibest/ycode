/* Sessions an agent CLI kept before ycode was there (research/ycode-竞品差距与借鉴.html 8): Claude Code's
 * ~/.claude/projects/<folder>/<session>.jsonl and Codex's ~/.codex/sessions/YYYY/MM/DD/rollout-*.jsonl, read
 * into a thread's items so the conversation shows, and the session id kept so the next message goes on
 * with it (claude --resume, codex thread/resume). Neither format has a published spec: lines of a type we
 * do not know are skipped, and so are the agent's own wrappers around the person's words (context,
 * instructions, command output). Outside input: tests/fuzz/fuzz_import.c. No I/O here (import_scan.c
 * finds and reads the files). */
#ifndef YC_IMPORT_H
#define YC_IMPORT_H
#include "base/util.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <yyjson.h>

enum { YC_IMPORT_CLAUDE = 1, YC_IMPORT_CODEX };

#define YC_IMPORT_ITEMS 2000         /* items kept from one session, the newest; an older start is dropped (counted) */
#define YC_IMPORT_TEXT (64u << 10)   /* an item's text, cut there */
#define YC_IMPORT_OUT (8u << 10)     /* a tool's output, cut there (the agent has it whole) */
#define YC_IMPORT_LINE (32u << 20)   /* a longer line is skipped */

typedef struct {
    int kind;                        /* IT_USER, IT_TEXT, IT_THOUGHT, IT_TOOL */
    int status;                      /* tools: TS_DONE or TS_FAILED */
    char *text;                      /* the words; a tool's kind ("read", "execute", ...) */
    char *title, *input, *output;    /* tools */
    char *id;                        /* tools: the call's id, to put its result on */
} yc_import_item;

typedef struct {
    int agent;                       /* YC_IMPORT_* */
    char *session, *cwd, *title;     /* title: the agent's own (Claude's ai-title), else the first message's start */
    yc_import_item *items;
    int n, cap;
    int dropped;                     /* the older items left out (past YC_IMPORT_ITEMS) */
    int turns;                       /* the person's messages kept */
    bool head_only;                  /* stop once the session, folder and title are known (the list's quick look) */
} yc_import;

/* data: the file's bytes (any part: a first line cut short is skipped); true when it was a session */
bool yc_import_parse(yc_import *im, int agent, const char *data, size_t len, bool head_only);
void yc_import_free(yc_import *im);
bool yc_import_known(const yc_import *im);   /* a session id and a folder found */

/* Claude Code's tool names as ACP's kinds (and ycode's "list", "agent"), and a title for the call:
 * "Read: src/main.c" (inside cwd shown relative); shared with drv_claude.c */
const char *yc_claude_tool_kind(const char *name);
char *yc_claude_tool_title(const char *cwd, const char *name, yyjson_val *input);

#endif
