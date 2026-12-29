/* A call of one of ycode's own MCP tools, as its row in a conversation says it (plan 25, docs/design/agent/own-tools.md):
 * which tool, and what it was about -- a thread, a worktree, a server's job, an automation. The core writes it into the
 * row's detail as "own" when the call reaches it (core/mcp/owncall.c); a row from before is read from its words (its
 * title, its arguments, its answer). For the window and the phone apps: no state, no window, nothing kept.
 *
 * Everything here is text an agent wrote or a database gave back, so it is read as outside input (tests/fuzz/
 * fuzz_owntool.c): every string cut to its field at a whole character, every list to its cap, a number that is not one 0. */
#ifndef YC_CLIENT_OWNTOOL_H
#define YC_CLIENT_OWNTOOL_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {   /* the tools by what their rows are; the names are the core's (core/mcp/mcp.c's lists) */
    YC_OWN_NONE,
    YC_OWN_READ, YC_OWN_START, YC_OWN_SEND, YC_OWN_WAIT, YC_OWN_STOP, YC_OWN_TELL,   /* threads */
    YC_OWN_THREADS, YC_OWN_ROLES, YC_OWN_PROJECTS, YC_OWN_SEARCH,                    /* lists (SEARCH: a bot's, the conversations something was said in; count: the places) */
    YC_OWN_WORKTREE,
    YC_OWN_LOOK,   /* plan 26: agents sent to find something out (threads: their conversations, in the order asked) */
    YC_OWN_SSH_HOSTS, YC_OWN_SSH_EXEC, YC_OWN_SSH_WAIT, YC_OWN_SSH_INPUT, YC_OWN_SSH_STOP, YC_OWN_SSH_OUTPUT, YC_OWN_SSH_LIST,
    YC_OWN_SSH_DOWNLOAD, YC_OWN_SSH_UPLOAD,
    YC_OWN_WORKLIST, YC_OWN_SET_WORK,   /* plan 30: the project's list of work */
    YC_OWN_STEPS,   /* how far one that does an item is (name: the step it is at, "" all are done) */
    YC_OWN_TASK, YC_OWN_TASK_CHECK,   /* a background task started, looked at or stopped (name: its title; end: "waiting" for the person, "late" it goes on, "" it never ran) */
    YC_OWN_AUTOS, YC_OWN_AUTO_NEW, YC_OWN_AUTO_CHANGE, YC_OWN_AUTO_DELETE, YC_OWN_ASK, YC_OWN_PURPOSE, YC_OWN_REMEMBER, YC_OWN_FORGET, YC_OWN_INTRO, YC_OWN_REPLY,   /* a bot's */
    YC_OWN_COUNT
};

#define YC_OWN_NAME 120           /* bytes of a thing's title kept with the row (said only once the thing is gone) */
#define YC_OWN_SRV 24             /* a server's id and its NUL (core/ssh/ssh.h) */
#define YC_OWN_ASKS 8              /* look_into's questions kept (its call takes no more) */
#define YC_OWN_IDS 50             /* a list's threads kept; the rest counted (more) */
#define YC_OWN_WORKS 20           /* items added to the list of work in a call (it takes no more changes: core/lead/lead.h YC_WORK_CHANGES), and ... */
#define YC_OWN_WORK_NAME 60       /* ... bytes of each one's title */
#define YC_OWN_JSON_MAX (4u << 10)   /* "own" at most: past it the core shortens the list, then leaves the name out */
#define YC_OWN_INPUT_MAX (256u << 10)   /* arguments longer than this are not read (their row stays the plain one) */

typedef struct {
    int tool;                     /* YC_OWN_* */
    bool told;                    /* the core's word; false: worked out from the row's words */
    int64_t thread;               /* the thread it read, started, wrote to...; 0 none, or not known */
    int64_t threads[YC_OWN_IDS];  /* list_threads' */
    int nthreads, more;
    int64_t wt, job, log, automation, ask;   /* 0 none */
    char host[64], path[256], to[256];       /* a server's name then, a path there (or a worktree's here), where a download went */
    char srv[YC_OWN_SRV];                    /* the server's id */
    char srvs[YC_OWN_IDS][YC_OWN_SRV];       /* ssh_hosts': more counts these too */
    int nsrvs;
    int count;                    /* a folder's entries, how many of what set_work did; -1 not said */
    char did[8];                  /* set_work's, most of all: "add", "return", "pass", "again", "start", "change", "drop", "decide", or how the list goes on: "stop", "go", "hand", "auto"; more: other changes */
    int64_t item;                 /* the item of the list of work it was about, the first when several */
    struct { int64_t id; char name[YC_OWN_WORK_NAME + 1]; } works[YC_OWN_WORKS];   /* those it added */
    int nworks;
    char name[YC_OWN_NAME + 1];   /* the thing's title when it was called */
    char asks[YC_OWN_ASKS][YC_OWN_NAME + 1];   /* look_into's questions, each one's first line; as many as nasks */
    int nasks;
    unsigned web;                 /* ... bit k: the k-th is looked up on the web, not in the code */
    char line[200];               /* what was said, its first line: a message, a task, a question, a fact; "" none */
    char end[16];                 /* how it ended ("done", "error", "stopped", "waiting", "late": still at it); "" not said */
    bool exit_known;
    int exit;                     /* a command's */
    long ms;                      /* how long it took, -1 not said */
} yc_own;

int yc_own_named(const char *name, size_t n);   /* a tool's own name ("read_thread"): YC_OWN_*, 0 none of them */
const char *yc_own_name(int tool);              /* and back */
/* the tool a row's title names: "mcp__ycode__read_thread" (Claude Code), "ycode: read_thread" (Codex), "$ mcp__ycode_read_thread
 * -j ..." (an ACP agent that calls MCP tools as commands); 0 not one of ycode's */
int yc_own_titled(const char *title);

/* what the row was about: from its detail's "own", else from its words. false: not a call of ycode's tools (out zeroed) */
bool yc_own_read(const char *title, const char *input, const char *output, const char *detail, yc_own *out);

/* list_roles' and list_projects' answers: a line for each after the head; what is said under one (an agent's models, indented)
 * and a remark in brackets are not one. The k-th, its bytes in *n; NULL past the last */
int yc_own_lines(const char *output);
const char *yc_own_line(const char *output, int k, size_t *n);
typedef struct { char name[160], id[48], what[64]; bool role; } yc_own_who;   /* "Name (role id) - what it runs on - ..."; role false: an agent */
void yc_own_who_read(const char *line, size_t n, yc_own_who *out);            /* a line that is not so: all of it the name */
typedef struct { int64_t id; char name[160], folder[64]; } yc_own_project;    /* folder: its end when long, cut at a whole character */
void yc_own_project_read(const char *line, size_t n, yc_own_project *out);

/* only which tool (YC_OWN_*, 0 not one of ycode's): kept with a row as its content comes, asked of it every frame */
int yc_own_tool_of(const char *title, const char *detail);
/* a row that is work handed to another conversation (a sub-agent: its text's kind; a thread started: own), a worktree made, what was
 * put on the list of work, or a bot's automation or question (its detail says which one): it stays in sight whatever is folded or left out around it */
bool yc_own_hands_out(const char *text, size_t n, int own, const char *detail);
#endif
