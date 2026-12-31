/* ycode's own MCP service for the agents it runs (research/ycode-竞品差距与借鉴.html 11, after t3code's
 * delegate_task and t3_thread_read): Streamable HTTP on 127.0.0.1, a random port, POST /mcp with JSON-RPC,
 * answered with JSON (no event stream: GET is 405, as the spec allows). Each agent launch is given a token
 * of its own thread (Claude Code: --mcp-config, a 0600 file; Codex: -c mcp_servers.ycode.*, the token in its
 * environment), so a call is that thread's: it sees and starts threads of its own project only. Four tools:
 *   list_threads   the project's threads: id, title, agent, status
 *   read_thread    a thread's conversation as text (handoff.c's)
 *   start_thread   a new thread doing a task, in a worktree of its own by default; a thread started this way
 *                  starts none (no fan-out past one level); how many: MCP_STARTS
 *   create_worktree   a worktree for the caller itself, attached to its conversation (treetool.c); held until it is made
 *   start_task, check_task   a command run in the background, or looked at until it is over (tasktool.c, agent/tasks.c)
 *   look_into      agents sent to look something up for the caller (errandtool.c, agent/errand.c); held until all are back
 *   worklist, set_work   the project's list of work: for the conversation that keeps it, which starts no threads beside it (leadtool.c)
 *   set_steps      how far it is: for a conversation that does an item of that list (leadtool.c)
 *   search_threads a bot's: what was said before (searchtool.c); held until the search is back
 *   wait_thread    held until that thread's turn ends (no polling: the agents' one lesson), or a timeout
 * The person still sees every thread, and an agent's MCP calls ask for permission as its other tools do. */
#include "core/core_internal.h"
#include "core/agent/errand.h"
#include "core/agent/roles.h"
#include "core/bot/channel.h"
#include "core/store.h"
#include "core/mcp/http.h"
#include "core/mcp/mcp.h"
#include "core/mcp/errandtool.h"
#include "core/mcp/leadtool.h"
#include "core/lead/leads.h"
#include "core/mcp/searchtool.h"
#include "core/mcp/tasktool.h"
#include "core/agent/intro.h"
#include "core/group/group.h"
#include "core/agent/introtext.h"
#include "core/mcp/owncall.h"
#include "core/mcp/treetool.h"
#include "core/git/wttrees.h"
#include "core/lanes.h"
#include "core/ssh/ssh.h"
#include "os/proc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>
#ifndef _WIN32
#include <sys/stat.h>
#endif

#define MCP_CONNS 64          /* connections at once; past it a new one is closed */
#define MCP_STARTS 8          /* threads one thread has at work at once, and starts before the person speaks in it again: past either refused, and told which. One that lives
                               * long is not used up by what is finished; one that goes on by itself comes to an end. The list of work's are not its own (lead.h has their limits) */
#define MCP_WAIT_DEFAULT 30   /* wait_thread's timeout, seconds, unless asked (at most MCP_WAIT_MAX). G42: short; a thread's end */
#define MCP_WAIT_MAX 45       /* wakes the one that started it (G41), so it does not wait its turn away */
#define MCP_LOOK_SECONDS 45     /* an automation's first look (its check has 60 s): answered without it after this (a client may give a tool a minute) */
#define MCP_MEMORY_SECONDS 30   /* a memory tool's answer (its file written on the IO lane) waits at most this long */
#define MCP_SEARCH_SECONDS 20     /* search_threads: its own deadline is YC_SEARCH_SECS, this one is for a DB lane that is full */
#define MCP_FILES_SECONDS 30     /* files to send looked at (a stat each); past it said so */
#define REPORT_TREES 8            /* plan 25: worktrees a report names, the newest; read_thread and list_threads have the rest */
#define REPORT_REPLY (8u << 10)   /* G43: a report's reply, cut there (read_thread has it whole) */
#define MCP_TREE_SECONDS 1260     /* create_worktree: git's ten minutes and the setup's; past it cancelled, its rollback answers */
#define MCP_READ_MAX (64u << 10)   /* read_thread's text, its newest part kept */

typedef yc_thread token;   /* G40: a token is its thread's own (t->mcp_tok), and its limits with it */

typedef struct conn {
    uv_tcp_t tcp;
    yc_http_conn http;
    bool closing;
    /* a request held (wait_thread, or read_thread while the items are read) */
    int held;                 /* 0 none, 1 wait, 2 read, 3 start (its worktree being made), 4 memory, 5 ask (J57: tell_driver
                               * waiting for its driver's answer; held_thread the one asking), 6 an automation's first look (held_auto),
                               * 7 a server's tool (srv), 8 a worktree being made for the caller (held_wt),
                               * 9 agents it sent to look something up (held_batch), 10 list_projects, the READMEs being read,
                               * 11 a search of the conversations (held_batch), 12 the files it sends, looked at (held_batch), 13 a background task just begun (task) */
    int64_t held_wt, held_batch;
    yc_srvwait srv;
    yc_taskwait task;
    int64_t held_thread;
    int64_t held_auto;        /* 6: the automation */
    int64_t held_by;          /* the thread whose call it is (G47: who waits for whom) */
    int ask;                  /* 5: the question's number (send_to_thread's reply_to) */
    char *answer;             /* 5: the answer come, waiting for a place among the agents at work (G46) */
    double held_until;
    char *held_id;            /* its JSON-RPC id, as JSON */
    int read_before, read_item;   /* read_thread's: the page before this item, or this item whole (G24); 0 none */
    size_t read_offset;
    unsigned own;             /* plan 25: the call being answered, on its row (owncall.h); 0 none */
    struct conn *next;
} conn;

static uv_tcp_t server;
static int port;
static conn *conns;
static int nconns;
static uv_timer_t tick;

int yc_mcp_port(void) { return port; }

/* ---- tokens ---- */

const char *yc_mcp_token(int64_t thread) {
    yc_thread *t = yc_thread_get(thread);
    if (!t) return NULL;
    if (t->mcp_tok[0]) return t->mcp_tok;
    unsigned char r[16];
    if (uv_random(NULL, NULL, r, sizeof r, 0, NULL) != 0) return NULL;   /* no randomness: no tools rather than a guessable token */
    for (int i = 0; i < 16; i++) yb_snprintf(t->mcp_tok + i * 2, 3, "%02x", r[i]);
    return t->mcp_tok;
}

static token *token_of(const char *auth) {
    if (strncmp(auth, "Bearer ", 7)) return NULL;
    const char *v = auth + 7;
    if (strlen(v) != 32) return NULL;
    for (yc_thread *t = CORE.threads; t; t = t->next) {
        if (!t->mcp_tok[0]) continue;
        unsigned diff = 0;   /* compared whole, not stopping at the first difference */
        for (int k = 0; k < 32; k++) diff |= (unsigned)(t->mcp_tok[k] ^ v[k]);
        if (!diff) return t;
    }
    return NULL;
}

/* ---- G45: a started thread's permission mode is the asker's, never wider ---- */

/* the mode for a thread of `agent` started by `caller`, asked (NULL: none) or not: *err a refusal; the result malloc'd
 * ({"mode": value}, the new thread's choices) or NULL to leave it as its agent starts (nothing known of it) */
static char *child_choices(yc_thread *caller, const char *agent, const char *asked, const char **err) {
    *err = NULL;
    char *cap = yc_thread_mode(caller);
    int rank = yc_mode_rank(cap), top = rank >= 0 ? rank : 1;   /* not known: asking for every change */
    bool full = yc_mode_full(cap);
    if (caller->bot_low && top > YC_MODE_LOW) { top = YC_MODE_LOW; full = false; }
    char *out = NULL;
    if (asked && yc_mode_rank(asked) > top) *err = "That permission mode is wider than this thread's own: a started thread may not have more.";
    else if (asked && yc_mode_rank(asked) < 0) *err = "No such permission mode.";
    else {
        char *best = yc_mode_within(agent, asked ? yc_mode_rank(asked) : top, asked ? yc_mode_full(asked) && full : full);
        if (best) out = yb_printf("{\"mode\":\"%s\"}", best);
        else if (caller->agent && !strcmp(caller->agent, agent) && (asked || cap)) out = yb_printf("{\"mode\":\"%s\"}", asked ? asked : cap);
        free(best);   /* (none, another agent: nothing known of its modes: it starts as it does, its own default) */
    }
    free(cap);
    return out;
}

static int at_work_for(int64_t thread) {   /* those it sent out that work, or will when there is room */
    int n = 0;
    for (yc_thread *t = CORE.threads; t; t = t->next)
        n += t->driven == thread && (t->status == TH_RUNNING || t->status == TH_STARTING || t->nqueue || t->wt_wait) && !yc_lead_work_of(t, NULL);
    return n;
}

/* Claude Code's --mcp-config: a file only its owner reads (the token must not show in the process list) */
char *yc_mcp_claude_config(int64_t thread) {
    const char *tok = port ? yc_mcp_token(thread) : NULL;
    if (!tok || !CORE.data_dir) return NULL;
    char *path = yb_printf("%s/mcp/thread-%lld.json", CORE.data_dir, (long long)thread);
    char *text = yb_printf("{\"mcpServers\":{\"ycode\":{\"type\":\"http\",\"url\":\"http://127.0.0.1:%d/mcp\",\"headers\":{\"Authorization\":\"Bearer %s\"}}}}\n",
                           port, tok);
    bool ok = yc_sess_file(thread, YC_SF_MCP, path, text, strlen(text));
    free(text);
    if (!ok) { free(path); return NULL; }
    return path;
}

/* ---- answering ---- */

static void on_closed(uv_handle_t *h) {
    conn *c = h->data;
    yc_http_free(&c->http);
    free(c->held_id);
    free(c->answer);
    free(c);
}

static void close_conn(conn *c) {
    if (c->closing) return;
    c->closing = true;
    if (c->held == 5) {   /* J57: the agent gave up its ask (its turn stopped): not asking any more */
        yc_thread *t = yc_thread_get(c->held_thread);
        if (t && t->asking == c->ask) { t->asking = 0; c->held = 0; }
    }
    if (c->held == 9) { c->held = 0; yc_errands_drop(c->held_batch); }   /* nobody to bring it to: ended */
    if (c->held == 8) { c->held = 0; yc_tree_make_cancel(c->held_wt); }   /* nobody to tell of it: not made */
    yc_owncall_left(c->own);
    c->own = 0;
    for (conn **p = &conns; *p; p = &(*p)->next) if (*p == c) { *p = c->next; break; }
    nconns--;
    uv_close((uv_handle_t *)&c->tcp, on_closed);
}

typedef struct { uv_write_t w; char *data; } write_req;
static void on_written(uv_write_t *w, int status) { (void)status; write_req *r = (write_req *)w; free(r->data); free(r); }

static void send_http(conn *c, int status, const char *body) {
    if (c->closing) return;
    write_req *r = calloc(1, sizeof *r);
    if (!r) abort();
    size_t n = 0;
    r->data = yc_http_response(status, body ? "application/json" : NULL, body, body ? strlen(body) : 0, &n);
    uv_buf_t b = uv_buf_init(r->data, (unsigned)n);
    if (uv_write(&r->w, (uv_stream_t *)&c->tcp, &b, 1, on_written) != 0) { free(r->data); free(r); close_conn(c); }
}

/* {"jsonrpc":"2.0","id":<id>,"result":<result>} */
static void send_result(conn *c, const char *id, const char *result) {
    char *body = yb_printf("{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":%s}", id ? id : "null", result);
    send_http(c, 200, body);
    free(body);
}

static void send_error(conn *c, const char *id, int code, const char *message) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *s = yyjson_mut_str(d, message);
    char *m = yyjson_mut_val_write(s, 0, NULL);
    char *body = yb_printf("{\"jsonrpc\":\"2.0\",\"id\":%s,\"error\":{\"code\":%d,\"message\":%s}}", id ? id : "null", code, m ? m : "\"\"");
    send_http(c, 200, body);
    free(body);
    free(m);
    yyjson_mut_doc_free(d);
}

/* a tool's answer: its text, isError as said */
static void send_tool(conn *c, const char *id, const char *text, bool error) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *r = yyjson_mut_obj(d), *arr = yyjson_mut_arr(d), *t = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, t, "type", "text");
    yyjson_mut_obj_add_strcpy(d, t, "text", text ? text : "");
    yyjson_mut_arr_append(arr, t);
    yyjson_mut_obj_add_val(d, r, "content", arr);
    yyjson_mut_obj_add_bool(d, r, "isError", error);
    char *json = yyjson_mut_val_write(r, 0, NULL);
    yc_owncall_end(c->own, error);   /* (its row first: sending may close the connection) */
    c->own = 0;
    send_result(c, id, json ? json : "{}");
    free(json);
    yyjson_mut_doc_free(d);
}

/* ---- the tools ---- */

static const char READ_TOOLS[] =
    "{\"name\":\"list_threads\",\"description\":\"List the threads (conversations with coding agents) of this project in ycode, newest first: "
    "id, title, agent, status. project: another project's (from a project group, or a bot's home: those list_projects names).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{"
    "\"project\":{\"type\":[\"integer\",\"string\"],\"description\":\"A project's id or name; default: this thread's.\"}}}},"
    "{\"name\":\"read_thread\",\"description\":\"Read a thread's conversation in this project: the person's messages, the agent's replies, "
    "its tool calls, the newest that fit; where items were left out a line names them. before_item: the items before that one instead "
    "(to page back). item: that one item whole (a long one in parts, from offset).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{"
    "\"thread_id\":{\"type\":\"integer\"},\"before_item\":{\"type\":\"integer\"},\"item\":{\"type\":\"integer\"},"
    "\"offset\":{\"type\":\"integer\"}},\"required\":[\"thread_id\"]}}";

static const char START_TOOL[] =
    ",{\"name\":\"start_thread\",\"description\":\"Start a new thread in this project that works on a task with a coding agent, by default in a "
    "git worktree of its own so its changes stay apart. Returns its id. When its turn ends, a report of it comes to you as a "
    "message (unless notify is false), so there is no need to wait or poll: go on with other work, or end your turn. "
    "A thread started this way cannot start threads itself, and the person does not write in it: you drive it, with "
    "send_to_thread and stop_thread; questions it ends a turn with come to you in its report.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{"
    "\"task\":{\"type\":\"string\",\"description\":\"What to do: the new thread's first message, complete on its own.\"},"
    "\"agent\":{\"type\":\"string\",\"description\":\"An agent id (claude-code, codex-cli, ...); default: this thread's.\"},"
    "\"role\":{\"type\":\"string\",\"description\":\"A role's id (or an agent's): who does it, with its agent, model and background. "
    "The roster is in this server's instructions; list_roles has it whole. When several are named and the order matters, wait "
    "for the first's report before you start the next.\"},"
    "\"worktree\":{\"type\":[\"boolean\",\"string\"],\"description\":\"true: in a new git worktree (the default); false: in the project's folder; "
    "or the folder of a worktree this conversation has (create_worktree), for several threads to work in one.\"},"
    "\"mode\":{\"type\":\"string\",\"description\":\"Its permission mode (as the agent names it); default and at most: this thread's own.\"},"
    "\"model\":{\"type\":\"string\",\"description\":\"The model it starts with, one list_roles names for that agent. Leave it out "
    "for the default (the bot's, or the one the person chose for the agent); change it only when the task is clearly simpler "
    "(a smaller, faster model) or harder than usual.\"},"
    "\"effort\":{\"type\":\"string\",\"description\":\"Its reasoning effort, one list_roles names for that agent; as model, "
    "leave it out unless the task asks for another.\"},"
    "\"notify\":{\"type\":\"boolean\",\"description\":\"Report its turns' ends to you as messages (default true).\"},"
    "\"project\":{\"type\":[\"integer\",\"string\"],\"description\":\"The project it works in, its id or name (a bot's home only: "
    "one list_projects names); default: this thread's.\"}},\"required\":[\"task\"]}}";

/* plan 30: the conversation that keeps the list of work starts none beside it, or the list would not have all there is. A bot does no items */
static const char START_BOT[] =
    ",{\"name\":\"start_thread\",\"description\":\"Ask a bot the person named in their message: it works in its own folder, with its own memory, and its report comes to you as a "
    "message. For bots only: what is to be done in the project is an item of the list (set_work).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{"
    "\"task\":{\"type\":\"string\",\"description\":\"What it is asked, complete on its own.\"},"
    "\"role\":{\"type\":\"string\",\"description\":\"The bot, by the role id given with the person's message.\"}},\"required\":[\"task\",\"role\"]}}";

static const char DRIVE_TOOLS[] =
    ",{\"name\":\"wait_thread\",\"description\":\"Wait a short while for a thread's current turn to end, then return how it ended, "
    "where it worked and its last reply. Returns at once when it is not working or waits for the person. Threads you started "
    "report to you when they end anyway.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"thread_id\":{\"type\":\"integer\"},"
    "\"timeout_seconds\":{\"type\":\"integer\",\"description\":\"At most 45; default 30.\"}},\"required\":[\"thread_id\"]}},"
    "{\"name\":\"send_to_thread\",\"description\":\"Send another message to a thread you started (and drive: the person does not "
    "write in it). Queued: it starts when that thread is idle, after its current turn otherwise; steer: true puts it into the "
    "running turn where the agent can take that (else it is queued, and the answer says so). Its report comes to you when the "
    "turn ends. At most 10 turns in a row without the person speaking here: then ask the person first.\",\"inputSchema\":{"
    "\"type\":\"object\",\"properties\":{\"thread_id\":{\"type\":\"integer\"},\"message\":{\"type\":\"string\"},"
    "\"steer\":{\"type\":\"boolean\"},\"reply_to\":{\"type\":\"integer\",\"description\":\"The number of a question that thread "
    "asks you (tell_driver): the message is its answer, given to it in its running turn (no turn of its own). Without it a "
    "message is queued as usual and the question still waits.\"}},\"required\":[\"thread_id\",\"message\"]}}";

#define ROLES_TOOL(what) ",{\"name\":\"list_roles\",\"description\":\"The roles and agents " what ", with what each runs on and is good at.\"," \
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{}}}"
#define STOP_TOOL(then) ",{\"name\":\"stop_thread\",\"description\":\"Stop the current turn of a thread you started. " then "\"," \
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"thread_id\":{\"type\":\"integer\"}},\"required\":[\"thread_id\"]}}"

/* a bot's home only (docs/design/bot/memory.md M2): its memory's two tools, after the others */
static const char MEM_TOOLS[] =
    ",{\"name\":\"remember\",\"description\":\"Add one line to your MEMORY.md: ycode writes it with today's date (and, in a turn your "
    "owner did not start, where it came from). kind: Rule, Prefers, Decided (your owner's: in a turn they did not start, kept for them "
    "to confirm), Lesson, Fact (the default). Use it rather than editing MEMORY.md.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{"
    "\"text\":{\"type\":\"string\",\"description\":\"The fact, on one line.\"},\"kind\":{\"type\":\"string\"},"
    "\"scope\":{\"type\":\"string\",\"description\":\"What it is about (a project's name), optional.\"}},\"required\":[\"text\"]}},"
    "{\"name\":\"forget\",\"description\":\"Take one line out of your MEMORY.md (lines taken out any other way are put back when your "
    "turn ends). Your owner's lines (rules, preferences, decisions) only in a turn they started.\",\"inputSchema\":{\"type\":\"object\","
    "\"properties\":{\"text\":{\"type\":\"string\",\"description\":\"The line, or enough of its words to tell it.\"}},\"required\":[\"text\"]}}";

/* bot step 3: a bot's home only: a line to where the request came from, before its answer */
static const char REPLY_TOOL[] =
    ",{\"name\":\"reply\",\"description\":\"Send a line now to where this request came from (the chat a channel's message came "
    "from), before your answer: that you are on it, a question back. Only in a turn a channel's message started; at most 5 a turn. Your "
    "last message is still sent as the answer at the end (end it with NO_REPLY to send nothing more).\",\"inputSchema\":{\"type\":"
    "\"object\",\"properties\":{\"text\":{\"type\":\"string\"},\"files\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"description\":"
    "\"Files to send with it, at most 4 paths (in your folder, or absolute). They go as they are: nothing is taken out of them, so look first that "
    "no key or private thing is in one. When others speak in this conversation, only files of your folder's outbox/ go.\"}}}}";

/* batch 21 BT5, BT7: a bot's own conversations only (not the workers it sends out) */
#define WHEN_ARGS "\"schedule\":{\"type\":\"string\",\"description\":\"When it repeats: 5 fields of cron in local time, e.g. 0 9 * * 1-5 (9:00 on weekdays), " \
    "* * * * * with a check (looked at every minute). Without a check, every 5 minutes at most.\"}," \
    "\"at\":{\"type\":\"string\",\"description\":\"One time instead of a schedule, local: 2026-12-24 18:00, 18:00 (the next one), or from now +30m, +2h, +3d.\"}," \
    "\"check\":{\"type\":\"string\",\"description\":\"A shell command run in your folder first, with your login environment, 60 s at most. It costs no tokens. What it prints is given to you.\"}," \
    "\"check_when\":{\"type\":\"string\",\"enum\":[\"success\",\"changed\"],\"description\":\"success (default): you are woken when it exits 0. changed: when it exits 0 and prints something else than " \
    "last time (print only what matters: no times, no counters).\"}," \
    "\"watch\":{\"type\":\"string\",\"description\":\"Instead of a schedule: a shell command kept running in your folder; what it prints wakes you (lines gathered, every 30 s at most). " \
    "It should not end by itself (tail -n 0 -F app.log, a script that loops with a sleep); started again if it does. With once it is run once and you are woken when it ends, with its exit status and last output (a long build, gh run watch). " \
    "Print only what you must see; in a pipe grep needs --line-buffered. No tokens until it prints.\"}," \
    "\"match\":{\"type\":\"string\",\"description\":\"With watch: only lines with these words in them (exact text, not a pattern); with once, the first such line.\"}," \
    "\"hook\":{\"type\":\"boolean\",\"description\":\"Instead of a schedule: woken by a POST to an address of this computer, from a git hook, a script, a build. The answer has the command " \
    "to call it with (its address is a secret, in a file: use the command as it is, do not copy the address). Nothing outside this computer can reach it. Its runs are permission low unless you say same.\"}," \
    "\"once\":{\"type\":\"boolean\",\"description\":\"Over after the first time it wakes you: to wait for something.\"}," \
    "\"until\":{\"type\":\"string\",\"description\":\"When it ends, written as at. With once and a check you are told then that it did not come.\"}," \
    "\"runs_in\":{\"type\":\"string\",\"enum\":[\"main\",\"new\"],\"description\":\"Your main conversation, or a new one each time. Default: main when made there, else new.\"}," \
    "\"permission\":{\"type\":\"string\",\"enum\":[\"same\",\"low\"],\"description\":\"low: its runs may do less than you may. For what strangers can write to (public issues, mail).\"}"
static const char AUTO_TOOLS[] =
    ",{\"name\":\"list_automations\",\"description\":\"Your automations: id, name, state, when and the next time, check, the last run; what waits for your owner to "
    "agree; and the local time now.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
    "{\"name\":\"create_automation\",\"description\":\"Have yourself woken later: a reminder (at), something repeated (schedule), or something waited for or watched (schedule "
    "and check: woken only when the check says so, no tokens until then; watch: a command kept running, for what must be known within seconds; hook: when a script here says so). ycode keeps it when this session ends, which your CLI's own timers do not: use this, never those, and never sleep "
    "or poll in a turn. Answers with the next time and what the check says now. In a turn your owner did not begin it waits for them to agree.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{"
    "\"name\":{\"type\":\"string\",\"description\":\"A few words your owner knows it by.\"},"
    "\"prompt\":{\"type\":\"string\",\"description\":\"What to do when woken, complete on its own: ids, links, whom to tell.\"}," WHEN_ARGS "},\"required\":[\"name\",\"prompt\"]}},"
    "{\"name\":\"update_automation\",\"description\":\"Change one of your automations: only the fields given. enabled false turns it off (a run may do so to its own automation: "
    "what it waited for has come).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"integer\"},\"name\":{\"type\":\"string\"},\"prompt\":{\"type\":\"string\"},"
    "\"enabled\":{\"type\":\"boolean\"}," WHEN_ARGS "},\"required\":[\"id\"]}},"
    "{\"name\":\"delete_automation\",\"description\":\"Delete one of your automations (a run may delete its own).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{"
    "\"id\":{\"type\":\"integer\"}},\"required\":[\"id\"]}},"
    "{\"name\":\"ask_owner\",\"description\":\"Ask your owner something you may not decide (AGENTS.md says what). They get it wherever they are. It does not wait: end your turn after it; "
    "the answer comes to you here as a message, maybe much later. Decide everything else yourself.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{"
    "\"question\":{\"type\":\"string\",\"description\":\"One sentence they can answer without reading this conversation.\"},"
    "\"options\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"description\":\"2 to 4 short answers to pick from (they may write another); leave it out for an open question.\"},"
    "\"detail\":{\"type\":\"string\",\"description\":\"What they need to decide: what changed, the risk, a link.\"}},\"required\":[\"question\"]}},"
    "{\"name\":\"set_purpose\",\"description\":\"Write who you are: what you are for and how you work, the part of your system prompt that is about you (all of it: it takes the place of "
    "what is there). For when you have learned it from your owner, not for facts (remember) or how-tos (skills/). Where your owner wrote it themselves, or in a turn they did not begin, it is "
    "put to them to agree to.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"purpose\":{\"type\":\"string\",\"description\":\"A few sentences, written to yourself (\\\"You ...\\\"), "
    "1500 characters at most.\"}},\"required\":[\"purpose\"]}}";

/* J57: a thread another drives only */
static const char TELL_TOOL[] =
    ",{\"name\":\"tell_driver\",\"description\":\"Tell the thread that drives you (it started you with start_thread) something "
    "in the middle of your turn. wait false: a word of how it goes, passed on with your report when the turn ends (it is not "
    "woken for it). wait true: a question it is woken for; this call returns its answer (or, after 10 minutes, that no one "
    "answered: then go on with your own judgment). Ask only what you cannot decide yourself; at most 3 calls a turn.\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"message\":{\"type\":\"string\"},\"wait\":{\"type\":\"boolean\","
    "\"description\":\"Wait for its answer (default false).\"}},\"required\":[\"message\"]}}";

/* J55: a bot's home, with its memory's tools; a project group's conversation (plan 26 step 3) */
static const char PROJ_TOOL[] =
    ",{\"name\":\"list_projects\",\"description\":\"The projects you may send work to (start_thread's project) and read (list_threads, "
    "read_thread): in a project group its members, for a bot those the person set: id, name, folder, threads working there now, and under each what it is, where that is known "
    "(it may be out of date: it says where to look first, not what is there).\",\"inputSchema\":{\"type\":\"object\","
    "\"properties\":{}}},"
    "{\"name\":\"set_project_intro\",\"description\":\"Keep what the person you work for told you about what a project is, in ycode, for everyone who works with it (you see it in list_projects). Only "
    "when they said it, in a turn they started. About the project only: what they like and how they work is not (a bot's remember is for that).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{"
    "\"project\":{\"type\":[\"integer\",\"string\"],\"description\":\"Its id or name.\"},"
    "\"text\":{\"type\":\"string\",\"description\":\"One or two sentences; it takes the place of what is there.\"},"
    "\"line\":{\"type\":\"string\",\"enum\":[\"what\",\"parts\",\"offers\",\"needs\",\"run\",\"not\"],\"description\":\"what it is (default); its parts and their folders; what others use of it; what it depends "
    "on; how it is started and tested; what is not there though one may look for it, and where it is.\"}},\"required\":[\"project\",\"text\"]}}";

/* BT10: a bot named with @ in a thread of elsewhere, at work for it: it is still the bot (its memory, its automations, though
 * only to propose: the turn is not its owner's), where a worker sent out from its own home is not */
static bool asked_elsewhere(const yc_thread *t) {
    const yc_thread *d = t && t->driven > 0 ? yc_thread_get(t->driven) : NULL;
    return d && !t->worktree && d->project != t->project && yc_bot_of_project(t->project);
}

static bool group_main(const yc_thread *t) { return t && !t->parent && !t->worktree && yc_group_is(t->project); }   /* plan 26 step 3: it works across its group's members */

char *yc_mcp_tools(const yc_thread *me) {
    const bool mem = me && !me->worktree && yc_bot_of_project(me->project), tell = me && me->driven > 0, own = mem && (!tell || asked_elsewhere(me));
    const bool keeps = me && yc_lead_keeps(me);   /* plan 30: it hands work out by its list, and changes no code itself */
    const yc_role *bots[1];
    char *list = yc_leadtool_list(me);
    const char *const part[] = {
        "{\"tools\":[", READ_TOOLS,
        !keeps ? START_TOOL : yc_bots_on() && yc_bot_defs(bots, 1) ? START_BOT : "",
        DRIVE_TOOLS,
        keeps ? ROLES_TOOL("an item of the list may be given to (set_work's who)") : ROLES_TOOL("work may be handed to (start_thread's role)"),
        keeps ? STOP_TOOL("If it does an item of the list, that is held up then, and waits for what you say of it.") : STOP_TOOL("Its report says you stopped it."),
        list,
        yc_errandtool_offered(me) ? yc_errandtool_list() : "",
        yc_treetool_offered(me) && !keeps ? yc_treetool_list() : "",
        yc_tasktool_offered(me) ? yc_tasktool_list() : "",
        tell ? TELL_TOOL : "",
        mem ? MEM_TOOLS : "",
        mem || group_main(me) ? PROJ_TOOL : "",
        mem ? REPLY_TOOL : "",
        own ? AUTO_TOOLS : "",
        own ? yc_searchtool_list() : "",
        yc_srvtools_offered(me) ? yc_srvtools_list() : "",   /* plan 22: a server open to it */
        "]}",
    };
    yb_buf b = { 0 };
    for (size_t i = 0; i < sizeof part / sizeof part[0]; i++) yb_buf_puts(&b, part[i]);
    free(list);
    return yb_buf_take(&b);
}

/* told as its session starts, no push afterwards (J13): who it may hand work to, made for this thread; when to use what */
char *yc_mcp_instructions(const yc_thread *me) {
    const bool keeps = me && yc_lead_keeps(me);
    char *roster = yc_roles_roster(16);
    char *s = yb_printf("ycode runs this agent; these tools reach the other threads of the project%s:\n%s%s%s%s",
                        keeps ? ", and its list of work, which you keep. Who an item may be given to (set_work's who)" : ". Who work may be handed to (start_thread's role)", roster,
                        yc_errandtool_offered(me) ? yc_errandtool_when(!keeps) : "",
                        yc_treetool_offered(me) && !keeps ? "\nWhen you need another copy of the code, call create_worktree rather than "
                                                            "`git worktree add`: the person can see it then, and the ignored files and the setup it needs are taken care of.\n" : "",
                        yc_tasktool_offered(me) ? yc_tasktool_when() : "");
    free(roster);
    return s;
}

static const char *status_name(const yc_thread *t) {
    switch (t->status) {
    case TH_RUNNING: case TH_STARTING: return "working";
    default: return t->pending ? "waiting for the person" : "idle";
    }
}

/* J55: may the caller see and work in that project: its own; a thread of a bot's home also those the bot may go to (asked
 * now: the person's change counts at the next call) */
static int64_t home_bot(const yc_thread *caller) { return caller && !caller->worktree ? yc_bot_of_project(caller->project) : 0; }
static bool reaches(const yc_thread *caller, int64_t project) {
    if (project == caller->project) return true;
    if (caller->bot_low) return false;   /* BT3: others speak in it: its own folder only */
    if (group_main(caller) && yc_group_has(caller->project, project)) return true;   /* plan 26: a project group's, its members as they are now */
    int64_t bot = home_bot(caller);
    return bot && yc_bot_may_go(bot, project);
}

/* BT3: a thread others speak in sees itself and what it started, not its owner's nor the bot's other conversations */
static bool sees(const yc_thread *caller, const yc_thread *t) { return !caller->bot_low || t->id == caller->id || t->origin == caller->id || t->id == caller->origin; }

/* the thread asked about, if the caller may see it: a project it reaches, not another's sub-agent's conversation */
static yc_thread *visible(const token *me, int64_t id) {
    yc_thread *caller = (yc_thread *)me, *t = yc_thread_get(id);
    if (caller && t && t->parent == caller->id) return t;   /* (one it sent to look something up, its sub-agent's: whole) */
    if (!caller || !t || t->parent || !(reaches(caller, t->project) || t->id == caller->origin)) return NULL;   /* (the thread it was sent from: its background) */
    return sees(caller, t) ? t : NULL;
}

static char *last_reply(const yc_thread *t, bool *failed) {
    *failed = false;
    for (int i = t->nitems - 1; i >= 0 && t->items[i].kind != IT_USER; i--) {
        const yc_item *it = &t->items[i];
        if (it->kind == IT_ERROR) *failed = true;
        if ((it->kind == IT_TEXT || it->kind == IT_ERROR) && it->text.p) {
            size_t n = yb_utf8_cut(it->text.p, it->text.len, 16384);
            return yb_strndup(it->text.p, n);
        }
    }
    return NULL;
}

/* G43: what a thread did, for the one that started it: how its turn ended, where it worked, the files it edited this
 * turn, its last reply (cut at REPORT_REPLY; read_thread has it whole) */
typedef struct { bool known, late; int dirty, ahead; } git_facts;   /* J58: a report's; ahead -1 not known (no worktree) */

/* J58: its git facts as a line of a report */
static char *git_line(const git_facts *g) {
    if (g->late) return yb_strdup("\nGit: its changes could not be counted in time.");
    if (!g->known) return yb_strdup("");
    if (g->ahead >= 0)
        return yb_printf("\nGit: %d file%s changed and not committed; %d commit%s on its branch since it started.", g->dirty, g->dirty == 1 ? "" : "s",
                         g->ahead, g->ahead == 1 ? "" : "s");
    return yb_printf("\nGit: %d file%s changed and not committed in its folder.", g->dirty, g->dirty == 1 ? "" : "s");
}

/* git_at: where its git facts' line goes (J58: filled in when they come), NULL none */
static char *report(yc_thread *t, yc_card *card, size_t *git_at) {   /* card: J60, the reply's place in the text and the files counted (NULL none) */
    bool failed = false;
    char *reply = t->loaded ? last_reply(t, &failed) : NULL;
    const char *how = t->pending ? "is waiting for the person (a permission to answer)"
                    : t->last_end == YC_END_STOPPED ? "was stopped by the person"
                    : t->last_end == YC_END_ERROR || failed ? "ended with an error" : "finished its turn";
    yb_buf b = { 0 };
    yc_thread *by = t->origin > 0 ? yc_thread_get(t->origin) : NULL;
    yc_project *in = by && by->project != t->project ? yc_project_get(t->project) : NULL;   /* J55: another project's: named */
    char *where = in ? yb_printf(" in the project \"%s\"", in->name ? in->name : "") : yb_strdup("");
    char *head = yb_printf("Thread %lld (\"%s\", %s)%s %s.", (long long)t->id, t->title ? t->title : "", t->agent ? t->agent : "?", where, how);
    free(where);
    yb_buf_puts(&b, head);
    free(head);
    char *facts = yc_thread_facts(t);   /* J54: model, thinking, context, what it spent, how long */
    if (facts) { yb_buf_puts(&b, "\n"); yb_buf_puts(&b, facts); yb_buf_puts(&b, "."); free(facts); }
    if (t->worktree) {
        char *w = yb_printf("\nWorktree: %s%s%s%s", t->worktree, t->branch ? " (branch " : "", t->branch ? t->branch : "", t->branch ? ")" : "");
        yb_buf_puts(&b, w);
        free(w);
    }
    yc_tree *trees[YC_TREES_MAX];   /* plan 25: those its agent made besides (git_facts are of its own folder) */
    int ntrees = yc_trees_any(t) ? yc_trees_of(t, trees, YC_TREES_MAX) : 0, told = 0;
    for (int i = ntrees - 1; i >= 0 && told < REPORT_TREES; i--) {
        if (trees[i]->state != YC_WT_READY) continue;
        char *w = yb_printf("\nWorktree it %s: %s (branch %s)%s", yc_tree_how(trees[i], t->id) == YC_TREE_ENTERED ? "works in" : "made", trees[i]->path,
                            trees[i]->branch, t->at_tree == trees[i]->id ? ", it is in it now" : "");
        yb_buf_puts(&b, w);
        free(w);
        told++;
    }
    if (git_at) *git_at = b.len;
    int users = 0, from = 0;   /* this turn's items: from the last message */
    for (int i = t->nitems - 1; i >= 0 && !users; i--) if (t->items[i].kind == IT_USER) { users = 1; from = i; }
    int files = 0;
    for (int i = from; i < t->nitems && files < 20; i++) {
        const yc_item *it = &t->items[i];
        if (it->kind != IT_TOOL || !it->title || it->text.len < 4 || strncmp(it->text.p, "edit", 4)) continue;
        yb_buf_puts(&b, files++ ? "; " : "\nFiles it edited: ");
        yb_buf_puts(&b, it->title);
    }
    if (reply) {
        size_t n = strlen(reply);
        yb_buf_puts(&b, "\n\nIts last reply:\n\n");
        if (card) { card->body_at = b.len; card->body_len = n > REPORT_REPLY ? 0 : n; card->cut = 0; }
        if (n > REPORT_REPLY) {
            size_t k = REPORT_REPLY;
            while (k && ((unsigned char)reply[k] & 0xC0) == 0x80) k--;
            yb_buf_append(&b, reply, k);
            if (card) { card->body_len = k; card->cut = n; }
            char *more = yb_printf(" […]\n(cut here: read_thread with thread_id %lld has it whole)", (long long)t->id);
            yb_buf_puts(&b, more);
            free(more);
        } else yb_buf_puts(&b, reply);
    }
    free(reply);
    if (card) card->files = files;
    char *r = yb_buf_take(&b);
    yb_buf_free(&b);
    return r;
}

static void answer_wait(conn *c, yc_thread *t, bool timed_out) {
    char *text = !t ? yb_strdup("The thread is gone (it was deleted).")
               : timed_out ? yb_printf("Thread %lld is still %s after the time given. %s", (long long)t->id, status_name(t),
                                       t->report_quiet && !yc_lead_work_of(t, NULL) ? "Wait again later if you need its result."
                                                       : "It will wake you when it finishes: do not wait again or poll; go on with other "
                                                         "work, and if there is none, end this turn.")
               : report(t, NULL, NULL);
    bool failed = t && !timed_out && (t->last_end == YC_END_ERROR);
    yc_owncall_ended(c->own, !t ? "error" : timed_out ? "late" : t->pending ? "waiting" : t->last_end == YC_END_STOPPED ? "stopped" : "done");
    send_tool(c, c->held_id, text, !t || failed);
    free(text);
    c->held = 0;
    free(c->held_id);
    c->held_id = NULL;
}

/* G24: the newest items that fit in MCP_READ_MAX (or those before read_before), whole; or one item from an offset */
static void answer_read(conn *c, yc_thread *t) {
    char *body = NULL, *text;
    if (c->read_item > 0) {
        const yc_item *it = NULL;
        for (int i = 0; i < t->nitems && !it; i++) if (t->items[i].seq == c->read_item) it = &t->items[i];
        body = it ? yc_handoff_item(it, c->read_offset) : yb_printf("Thread %lld has no item %d.", (long long)t->id, c->read_item);
        text = yb_strdup(body);
    } else {
        body = yc_handoff_page(t->items, t->nitems, c->read_before, MCP_READ_MAX);
        text = yb_printf("Thread %lld \"%s\" (%s, %s):\n%s", (long long)t->id, t->title ? t->title : "", t->agent ? t->agent : "?",
                         status_name(t), body);
    }
    send_tool(c, c->held_id, text, false);
    free(text);
    free(body);
    c->held = 0;
    free(c->held_id);
    c->held_id = NULL;
}

static void on_tick(uv_timer_t *h);
static void send_report(yc_thread *t, const git_facts *g);
static void held_free(yc_thread *t);
static void handle(conn *c, const yc_http_req *r);
static void close_conn(conn *c);

static char *started_text(yc_thread *t) {
    const char *setup = t->wt_setup == YC_SETUP_LEFT ? " The project's setup for new worktrees did not run there: the person has not agreed to it yet."
                        : t->wt_setup == YC_SETUP_FAILED ? " The project's setup failed there; it goes on without." : "";
    return yb_printf("Started thread %lld (%s)%s%s.%s %s", (long long)t->id, t->agent, t->worktree ? ", in the worktree " : "",
                     t->worktree ? t->worktree : "", setup,
                     t->report_quiet ? "Call wait_thread to see how it goes." : "Its report comes to you as a message when its turn ends: no need to wait.");
}

/* a start_thread held while its worktree was made: answered. One that could not be made is an error, and the
 * thread goes (docs/design/worktree/model-create.md: an agent's start that fails makes no thread) */
static void answer_start(conn *c, yc_thread *t) {
    bool ok = t && t->wt_state != YC_WT_FAILED && t->wt_state != YC_WT_PREPARING;
    char *why = t && !ok ? yc_treetool_said(t->wt_error) : NULL;
    char *text = ok ? started_text(t) : !t ? yb_strdup("The thread is gone.") : yb_printf("The worktree could not be made: %s", why);
    free(why);
    if (!ok) yc_owncall_thread(c->own, NULL);
    send_tool(c, c->held_id, text, !ok);
    free(text);
    c->held = 0;
    free(c->held_id);
    c->held_id = NULL;
    if (t && !ok) yc_thread_delete(t);
}

/* answered: what came after it on the connection is read now; false: the connection was closed */
static bool drain(conn *c) {
    yc_http_req r;
    int got = 0;
    while (!c->held && (got = yc_http_feed(&c->http, NULL, 0, &r)) == 1) handle(c, &r);
    if (got < 0) { send_http(c, 400, NULL); close_conn(c); return false; }
    return true;
}

void yc_mcp_memory_done(int64_t thread, const char *text, bool error, bool asked) {
    for (conn *c = conns; c; c = c->next)
        if (c->held == 4 && c->held_thread == thread) {
            if (asked && !error) yc_owncall_ended(c->own, "waiting");
            send_tool(c, c->held_id, text, error);
            c->held = 0;
            free(c->held_id);
            c->held_id = NULL;
            drain(c);
            return;
        }
}

static void answer_auto(conn *c, const char *text) {
    send_tool(c, c->held_id, text, false);
    c->held = 0;
    free(c->held_id);
    c->held_id = NULL;
}

void yc_mcp_auto_done(int64_t id, const char *text) {   /* BT5: an automation's check looked at the first time */
    for (conn *c = conns; c; c = c->next) if (c->held == 6 && c->held_auto == id) { answer_auto(c, text); drain(c); return; }
}

void yc_mcp_worktree_settled(yc_thread *t, bool ready) {
    (void)ready;
    for (conn *c = conns; c; c = c->next)
        if (c->held == 3 && c->held_thread == t->id) { answer_start(c, t); drain(c); return; }   /* t may be gone now */
}

void yc_mcp_tree_made(const yc_tree_made *m) {
    for (conn *c = conns; c; c = c->next) {
        if (c->held != 8 || c->held_wt != m->id) continue;
        char *text = yc_treetool_answer(yc_thread_get(c->held_thread), m);
        if (m->err) yc_owncall_about(c->own, YC_OWNCALL_WT, 0);   /* (none after all) */
        else yc_owncall_name(c->own, m->branch);
        send_tool(c, c->held_id, text, m->err != NULL);
        free(text);
        c->held = 0;
        free(c->held_id);
        c->held_id = NULL;
        drain(c);
        return;
    }
}

void yc_mcp_searched(int64_t no, const char *text, bool error, const int64_t *threads, int nthreads, int places) {
    for (conn *c = conns; c; c = c->next) {
        if (c->held != 11 || c->held_batch != no) continue;
        for (int i = 0; i < nthreads; i++) yc_owncall_listed(c->own, threads[i]);
        if (!error) yc_owncall_count(c->own, places);
        send_tool(c, c->held_id, text, error);
        c->held = 0;
        free(c->held_id);
        c->held_id = NULL;
        drain(c);
        return;
    }
}

void yc_mcp_files_done(int64_t no, const char *text, bool error) {
    for (conn *c = conns; c; c = c->next) {
        if (c->held != 12 || c->held_batch != no) continue;
        send_tool(c, c->held_id, text, error);
        c->held = 0;
        free(c->held_id);
        c->held_id = NULL;
        drain(c);
        return;
    }
}

/* a held server's tool, or a look_into, may have its answer now: looked at on the next turn of the loop */
void yc_mcp_poke(void) {
    for (conn *c = conns; c; c = c->next) if ((c->held == 7 || c->held == 9 || c->held == 10) && !uv_is_closing((uv_handle_t *)&tick)) { uv_timer_start(&tick, on_tick, 0, 100); return; }
}

static void hold(conn *c, int what, int64_t thread, double seconds, const char *id) {
    c->held = what;
    c->held_thread = thread;
    c->held_by = 0;
    c->held_until = yb_now() + seconds;
    free(c->held_id);
    c->held_id = yb_strdup(id);
    if (!uv_is_active((uv_handle_t *)&tick)) uv_timer_start(&tick, on_tick, 100, 100);
}

/* G47 (J57): does a wait, through the waits held now, on b? The edges: a wait_thread (its caller on the thread waited for), an
 * ask (the thread asking on its driver). A new wait from x on y that would close a ring is refused */
#define WAIT_DEPTH 16   /* rings longer than this are not looked for (a thread drives one level: two do it) */
static bool waits_on(int64_t a, int64_t b, int depth) {
    if (a == b) return true;
    if (depth >= WAIT_DEPTH) return false;
    for (conn *c = conns; c; c = c->next) {
        int64_t to = 0;
        if (c->held == 1 && c->held_by == a) to = c->held_thread;
        else if (c->held == 5 && c->held_thread == a) { yc_thread *t = yc_thread_get(a); to = t ? t->driven : 0; }
        if (to > 0 && waits_on(to, b, depth + 1)) return true;
    }
    return false;
}

/* J57: tell_driver's progress, kept for the next report (as J53's said): at most YC_SAID_MAX, cut and said so */
static void told_add(yc_thread *t, const char *text) {
    size_t had = t->told ? strlen(t->told) : 0;
    if (had >= YC_SAID_MAX) return;
    size_t room = YC_SAID_MAX - had - (had ? 2 : 0), n = strlen(text);
    size_t take = yb_utf8_cut(text, n, room > 8 ? room - 8 : 0);
    char *both = yb_printf("%s%s%.*s%s", had ? t->told : "", had ? "\n\n" : "", (int)take, text, take < n ? " [\xe2\x80\xa6]" : "");
    free(t->told);
    t->told = both;
}

static double ask_wait(void) {   /* J57: YCODE_ASK_WAIT_SECS in tests */
    const char *e = getenv("YCODE_ASK_WAIT_SECS");
    return e && *e ? atof(e) : YC_ASK_WAIT;
}

/* J57: an ask's end: its answer (or why there is none) to the thread that asked, its place among the agents at work taken back */
static void answer_ask(conn *c, yc_thread *t, const char *text, bool error) {
    if (t && t->asking == c->ask) t->asking = 0;
    send_tool(c, c->held_id, text, error);
    c->held = 0;
    free(c->held_id);
    c->held_id = NULL;
    free(c->answer);
    c->answer = NULL;
}

/* J55: the projects the caller reaches, a line each ("id \t name \t folder \t threads working"); its own first */
#define PROJECTS_LISTED 300   /* lines at most (BOT_PROJECTS_MAX and its home fit); past it said so */
static char *reached_text(const yc_thread *caller) {
    yb_buf b = { 0 };
    int n = 0;
    yb_buf_puts(&b, "id\tname\tfolder\tthreads working\n");
    for (int pass = 0; pass < 2; pass++)
        for (yc_project *p = CORE.projects; p; p = p->next) {
            if ((pass == 0) != (p->id == caller->project) || !reaches(caller, p->id)) continue;
            if (++n > PROJECTS_LISTED) { yb_buf_puts(&b, "(more left out)\n"); pass = 2; break; }
            int working = 0;
            for (yc_thread *t = CORE.threads; t; t = t->next) working += t->project == p->id && !t->parent && (t->status == TH_RUNNING || t->status == TH_STARTING);
            char *line = yb_printf("%lld\t%s\t%s\t%d%s\n", (long long)p->id, p->name ? p->name : "", p->path ? p->path : "", working,
                                   p->id != caller->project ? "" : p->group ? "\t(this thread's: the project group's own folder)" : "\t(this thread's: your home)");
            yb_buf_puts(&b, line);
            free(line);
            const char *what = yc_intro_what(p->id);   /* (indented: no line of the list's own, client/owntool.c) */
            if (what) { yb_buf_puts(&b, "  "); yb_buf_puts(&b, what); yb_buf_puts(&b, "\n"); }
        }
    return yb_buf_take(&b);
}

/* J55: a tool's "project" (an id, or a name: one project's, case not minded), the caller's own when not given; 0 and *err
 * (malloc'd: what it may name) when there is none such, or the caller does not reach it */
static int64_t project_arg(const yc_thread *caller, yyjson_val *args, char **err) {
    yyjson_val *v = yyjson_obj_get(args, "project");
    *err = NULL;
    if (!v || yyjson_is_null(v)) return caller->project;
    int64_t id = 0;
    if (yyjson_is_int(v)) id = yyjson_get_sint(v);
    else if (yyjson_is_str(v)) {
        const char *name = yyjson_get_str(v);
        char *end = NULL;
        long long num = strtoll(name, &end, 10);
        if (*name && end && !*end) id = num;
        for (int exact = 1; exact >= 0 && !id; exact--)   /* its name as written first, then with case not minded */
            for (yc_project *p = CORE.projects; p && !id; p = p->next)
                if (p->name && (exact ? !strcmp(p->name, name) : !strcasecmp(p->name, name)) && reaches(caller, p->id)) id = p->id;
    }
    if (id > 0 && yc_project_get(id) && reaches(caller, id)) return id;
    char *list = home_bot(caller) || group_main(caller) ? reached_text(caller) : NULL;
    *err = list ? yb_printf("No such project you may work in. Those you may (the group's members, or as the person set them for you):\n%s", list)
                : yb_strdup("This thread works in its own project only (another project: from a project group, its members; from a bot's home, those the person allows).");
    free(list);
    return 0;
}

/* plan 26: its owner told a bot what a project is */
static char *intro_tool(const yc_thread *t, yyjson_val *args, bool *error) {
    char *no = NULL;
    const char *text = yyjson_get_str(yyjson_obj_get(args, "text")), *line = yyjson_get_str(yyjson_obj_get(args, "line"));
    int k = YC_INTRO_WHAT;
    *error = true;
    if (!home_bot(t) && !group_main(t)) return yb_strdup("set_project_intro is for a project group's conversations and a bot's own.");
    if (!yc_from_owner(t->turn_from) || t->bot_low) return yb_strdup("Only in a turn the person started: what a project is, is theirs to say.");
    if (line && *line) for (k = 0; k < YC_INTRO_LINES && strcasecmp(yc_intro_key(k), line); k++) {}
    if (k == YC_INTRO_LINES) return yb_strdup("line is one of what, parts, offers, needs, run, not.");
    if (!text || !text[strspn(text, " \t\r\n")]) return yb_strdup("A text is needed.");
    if (!yyjson_obj_get(args, "project")) return yb_strdup("Which project? list_projects names them.");
    int64_t project = project_arg(t, args, &no);
    if (!project) return no;
    if (!yc_intro_say(project, k, text)) return yb_strdup("That is your own folder, not a project.");
    *error = false;
    const yc_project *p = yc_project_get(project);
    return yb_printf("Kept: %s, %s. It is the person's word: ycode does not write over it.", p && p->name ? p->name : "", yc_intro_key(k));
}

static void call_tool(conn *c, token *me, const char *id, yyjson_val *params) {
    const char *name = yyjson_get_str(yyjson_obj_get(params, "name"));
    yyjson_val *args = yyjson_obj_get(params, "arguments");
    yc_thread *caller = me;
    if (!name || !caller) { send_error(c, id, -32602, "unknown tool or thread"); return; }
    c->own = yc_owncall_begin(caller, name, args, yyjson_obj_get(params, "_meta"));
    if (yc_srvtool_is(name)) {   /* plan 22 (ssh/srvtools.c) */
        char *text = NULL;
        bool error = false;
        yc_srvwait w;
        bool now = yc_srvtool_call(caller, name, args, &w, &text, &error);
        yc_srvtool_own(caller, name, &w, c->own);
        if (now) { send_tool(c, id, text, error); free(text); }
        else { hold(c, 7, caller->id, 3600, id); c->srv = w; }
        return;
    }
    if (yc_tasktool_is(name)) {   /* (agent/tasks.c) */
        char *text = NULL;
        bool error = false;
        yc_taskwait w;
        if (yc_tasktool_call(caller, name, args, c->own, &w, &text, &error)) { send_tool(c, id, text, error); free(text); }
        else { hold(c, 13, caller->id, 3600, id); c->task = w; }
        return;
    }
    if (yc_leadtool_is(name)) {   /* plan 30: the project's list of work */
        bool error = false;
        yc_owncall_now(c->own);
        char *text = yc_leadtool_call(caller, name, args, &error);
        yc_owncall_now(0);
        send_tool(c, id, text, error);
        free(text);
        return;
    }
    if (!strcmp(name, "list_projects")) {   /* J55: a bot's home */
        if (!home_bot(caller) && !group_main(caller)) { send_tool(c, id, "list_projects is for a project group's conversations and a bot's own (this thread works in its own project only).", true); return; }
        if (!yc_intros_ready(reaches, caller)) { hold(c, 10, caller->id, YC_INTRO_WAIT, id); return; }   /* (READMEs are being read: a moment) */
        char *text = reached_text(caller);
        send_tool(c, id, text, false);
        free(text);
        return;
    }
    if (!strcmp(name, "set_project_intro")) {
        bool error = false;
        char *text = intro_tool(caller, args, &error);
        send_tool(c, id, text, error);
        free(text);
        return;
    }
    if (!strcmp(name, "list_threads")) {
        char *perr = NULL;
        int64_t where = project_arg(caller, args, &perr);
        if (!where) { send_tool(c, id, perr, true); free(perr); return; }
        yb_buf b = { 0 };
        for (yc_thread *t = CORE.threads; t; t = t->next) {
            if (t->parent || t->project != where || !sees(caller, t)) continue;
            yc_owncall_listed(c->own, t->id);
            char *facts = t->origin == caller->id ? yc_thread_facts(t) : NULL;   /* J54: of the ones it started: model, spending */
            char *line = yb_printf("%lld\t%s\t%s\t%s%s%s%s\n", (long long)t->id, t->title ? t->title : "", t->agent ? t->agent : "?", status_name(t),
                                   t->id == caller->id ? "\t(this thread)" : t->driven == caller->id ? "\t(you drive it)" : "",
                                   facts ? "\t" : "", facts ? facts : "");
            free(facts);
            yb_buf_puts(&b, line);
            free(line);
        }
        char *mine = where == caller->project ? yc_treetool_of(caller) : NULL;   /* plan 25: found again after its context was compacted */
        char *text = yb_printf("id\ttitle\tagent\tstatus\n%s%s", b.p ? b.p : "", mine ? mine : "");
        free(mine);
        send_tool(c, id, text, false);
        free(text);
        yb_buf_free(&b);
        return;
    }
    int64_t tid = (int64_t)yyjson_get_sint(yyjson_obj_get(args, "thread_id"));
    if (!tid) tid = (int64_t)yyjson_get_uint(yyjson_obj_get(args, "thread_id"));
    if (!strcmp(name, "read_thread")) {
        yc_thread *t = visible(me, tid);
        if (!t) { send_tool(c, id, "No such thread in this project.", true); return; }
        hold(c, 2, t->id, 30, id);
        c->read_before = (int)yyjson_get_int(yyjson_obj_get(args, "before_item"));
        c->read_item = (int)yyjson_get_int(yyjson_obj_get(args, "item"));
        int64_t off = yyjson_get_int(yyjson_obj_get(args, "offset"));
        c->read_offset = off > 0 ? (size_t)off : 0;
        if (t->loaded) answer_read(c, t);
        else yc_thread_load(t);   /* the timer answers once its items are here */
        return;
    }
    if (!strcmp(name, "create_worktree")) {   /* plan 25 AW1 */
        char *no = NULL;
        int64_t wt = yc_treetool_start(caller, args, &no);
        if (!wt) { send_tool(c, id, no, true); free(no); return; }
        yc_owncall_about(c->own, YC_OWNCALL_WT, wt);
        hold(c, 8, caller->id, MCP_TREE_SECONDS, id);
        c->held_wt = wt;
        return;
    }
    if (!strcmp(name, "look_into")) {   /* plan 26 ER2 */
        char *no = NULL;
        int64_t batch = yc_errandtool_start(caller, args, c->own, project_arg, &no);
        if (!batch) { send_tool(c, id, no, true); free(no); return; }
        hold(c, 9, caller->id, yc_errandtool_wait(caller), id);
        c->held_batch = batch;
        return;
    }
    if (!strcmp(name, "wait_thread")) {
        yc_thread *t = visible(me, tid);
        if (!t) { send_tool(c, id, "No such thread in this project.", true); return; }
        if (t->id == caller->id) { send_tool(c, id, "A thread cannot wait for itself.", true); return; }
        if (waits_on(t->id, caller->id, 0)) {   /* G47: it waits for this one (its question, J57): a ring */
            send_tool(c, id, t->asking && t->driven == caller->id
                ? "That thread is waiting for you: it asked you a question (tell_driver). Answer it with send_to_thread and its reply_to; do not wait for it."
                : "That thread is waiting for this one: waiting for it would wait forever.", true);
            return;
        }
        int64_t secs = yyjson_get_sint(yyjson_obj_get(args, "timeout_seconds"));
        if (secs <= 0) secs = MCP_WAIT_DEFAULT;
        if (secs > MCP_WAIT_MAX) secs = MCP_WAIT_MAX;
        hold(c, 1, t->id, (double)secs, id);
        c->held_by = caller->id;
        bool working = t->status == TH_RUNNING || t->status == TH_STARTING || (t->nqueue && !t->queue_held);   /* G48: a held queue is not work */
        if (t->pending && t->loaded) { answer_wait(c, t, false); return; }   /* G42: it waits for the person: said at once */
        if (!working) {
            if (t->loaded) answer_wait(c, t, false);
            else yc_thread_load(t);
        }
        return;
    }
    if (!strcmp(name, "remember") || !strcmp(name, "forget")) {   /* a bot's memory: answered when its file is written */
        char *now = NULL;
        if (yc_memory_tool(caller, name, yyjson_get_str(yyjson_obj_get(args, "text")), yyjson_get_str(yyjson_obj_get(args, "kind")),
                           yyjson_get_str(yyjson_obj_get(args, "scope")), &now)) hold(c, 4, caller->id, MCP_MEMORY_SECONDS, id);
        else send_tool(c, id, now ? now : "?", true);
        free(now);
        return;
    }
    if (!strcmp(name, "search_threads")) {   /* plan 29 BR1 */
        char *no = NULL;
        bool worker = caller->driven > 0 && !asked_elsewhere(caller);
        int64_t search = !home_bot(caller) || worker ? 0 : yc_searchtool_start(caller, args, reaches, sees, &no);
        if (!search) { send_tool(c, id, no ? no : "search_threads is for a bot's own conversations.", true); free(no); return; }
        hold(c, 11, caller->id, MCP_SEARCH_SECONDS, id);
        c->held_batch = search;
        return;
    }
    if (strstr(name, "_automation") || !strcmp(name, "ask_owner") || !strcmp(name, "set_purpose")) {   /* BT5, BT7, BT9: a bot's own conversations */
        static const char *const NAMES[] = { "list_automations", "create_automation", "update_automation", "delete_automation", "ask_owner", "set_purpose" };
        size_t k = 0;
        while (k < sizeof NAMES / sizeof NAMES[0] && strcmp(NAMES[k], name)) k++;
        if (k < sizeof NAMES / sizeof NAMES[0]) {
            bool worker = caller->driven > 0 && !asked_elsewhere(caller);
            if (!home_bot(caller) || worker) {
                send_tool(c, id, worker ? "That is for the thread that drives you: ask it with tell_driver." : "That is for a bot's own conversations.", true);
                return;
            }
            char *now = NULL;
            bool error = false, later = false;
            int64_t aid = 0;
            yc_owncall_now(c->own);   /* (what they make reaches its row: asks.c, autotool.c) */
            if (!strcmp(name, "ask_owner")) now = yc_ask_tool(caller, args, &error);
            else if (!strcmp(name, "set_purpose")) now = yc_purpose_tool(caller, args, &error);
            else later = yc_auto_tool(caller, name, args, &now, &error, &aid);
            yc_owncall_now(0);
            if (later) { hold(c, 6, caller->id, MCP_LOOK_SECONDS, id); c->held_auto = aid; return; }
            send_tool(c, id, now, error);
            free(now);
            return;
        }
    }
    if (!strcmp(name, "reply")) {   /* bot step 3: a line to the channel's chat now */
        int64_t chan = 0;
        static int64_t looks;
        char *why = NULL;
        int r = home_bot(caller) ? yc_botchan_reply_tool(caller, yyjson_get_str(yyjson_obj_get(args, "text")), yyjson_obj_get(args, "files"), ++looks, &chan, &why) : 1;
        if (chan) yc_owncall_name(c->own, yc_ch_name(yc_chan_kind(chan)));
        if (r == 4) { hold(c, 12, caller->id, MCP_FILES_SECONDS, id); c->held_batch = looks; return; }
        if (why) { send_tool(c, id, why, true); free(why); return; }
        send_tool(c, id, r == 0 ? "Sent." : r == 1 ? "This turn was not started by a channel's message: there is nowhere to send it."
                       : r == 2 ? "At most 5 replies a turn: put the rest in your answer." : "A text or files are needed.", r != 0);
        return;
    }
    if (!strcmp(name, "tell_driver")) {   /* J57: to the thread that drives this one */
        yc_thread *d = caller->driven > 0 ? yc_thread_get(caller->driven) : NULL;
        const char *msg = yyjson_get_str(yyjson_obj_get(args, "message"));
        bool wait = yyjson_is_true(yyjson_obj_get(args, "wait"));
        if (!d) { send_tool(c, id, "No thread drives this one (tell_driver is for a thread another started).", true); return; }
        if (!msg || !*msg) { send_tool(c, id, "A message is needed.", true); return; }
        if (caller->tells >= YC_TELLS_MAX) {
            send_tool(c, id, "You have told your driver 3 times this turn: decide the rest yourself, and put it in your reply at the end of the turn.", true);
            return;
        }
        if (wait && waits_on(d->id, caller->id, 0)) {   /* G47: it holds a wait_thread for this one: it cannot answer now */
            char *no = yb_printf("Thread %lld is waiting for this thread right now (wait_thread), so it cannot answer: end this turn and "
                                 "put the question in your reply.", (long long)d->id);
            send_tool(c, id, no, true);
            free(no);
            return;
        }
        caller->tells++;
        if (!wait) {
            told_add(caller, msg);
            char *ok = yb_printf("Passed on: thread %lld gets it with your report when this turn ends (it is not woken for it). Go on with the task.", (long long)d->id);
            send_tool(c, id, ok, false);
            free(ok);
            return;
        }
        static int asks;   /* the questions' numbers, this run's (an ask does not outlive the process: J50 then) */
        int q = ++asks;
        char *head = yb_printf("[From ycode: thread %lld (\"%s\"), which you drive, asks you this in the middle of its turn and waits for "
                               "the answer (question %d). Answer with send_to_thread: thread_id %lld, reply_to %d, the answer as the "
                               "message. If no answer comes in 10 minutes it goes on with its own judgment. It is not a message of the "
                               "person.]\n\n", (long long)caller->id, caller->title ? caller->title : "", q, (long long)caller->id, q);
        char *text = yb_printf("%s%s", head, msg);
        yc_card card = { .kind = YC_CARD_ASK, .from = caller, .end = -1, .files = -1, .body_at = strlen(head), .body_len = strlen(msg) };
        caller->asking = q;
        hold(c, 5, caller->id, ask_wait(), id);
        c->held_by = caller->id;
        c->ask = q;
        yc_queue_ask(d, text, &card);
        yc_queue_room();   /* G46: its place among the agents at work, while it waits */
        free(head);
        free(text);
        return;
    }
    if (!strcmp(name, "list_roles")) {   /* J13: the whole roster, as it is now */
        char *roster = yc_roles_roster_ex(1000, true);
        char *text = yb_printf("Roles and agents %s:\n%s", yc_lead_keeps(caller) ? "an item may be given to (set_work's who)" : "work may be handed to (start_thread's role)", roster);
        send_tool(c, id, text, false);
        free(text);
        free(roster);
        return;
    }
    if ((!strcmp(name, "start_thread") || !strcmp(name, "send_to_thread")) && yc_autos_chain_capped(caller)) {   /* J51: its run's cap */
        send_tool(c, id, "This automation's run reached its limit (turns, time or tokens), so no more work may be sent out. Do not "
                         "start or send to threads: end your turn and say where things stand.", true);
        return;
    }
    if (!strcmp(name, "start_thread")) {
        const char *task = yyjson_get_str(yyjson_obj_get(args, "task")), *agent = yyjson_get_str(yyjson_obj_get(args, "agent"));
        const char *role = yyjson_get_str(yyjson_obj_get(args, "role"));   /* J14: a role's id, or an agent's (its implicit role) */
        if (role && !*role) role = NULL;
        int64_t bot = yc_role_is_bot(role) ? yc_bot_id_of(role) : 0;   /* BT10: a bot the person named: in its own folder, whatever is asked */
        if (!bot && yc_lead_keeps(caller)) {   /* plan 30: two ways to hand work out, and the list has not all there is */
            send_tool(c, id, "This conversation keeps the project's list of work: what is to be done goes on the list (set_work, with who for the one who does it), and is started there when "
                             "the person says so.", true);
            return;
        }
        char *perr = NULL;
        int64_t where = bot ? caller->project : project_arg(caller, args, &perr);   /* J55: another project (a bot's home, as the person allows) */
        if (!where) { send_tool(c, id, perr, true); free(perr); return; }
        if (role || agent) {   /* J13: who may be called (the person's naming always may) */
            const char *who = role ? role : agent;
            const char *no = yc_role_may_call(caller, who, yc_thread_named(caller, who));
            if (no) { send_tool(c, id, no, true); return; }
        }
        if (bot && !(where = yc_bot_project(bot))) { send_tool(c, id, "That bot is not ready yet: its folder is being made. Try again in a moment.", true); return; }
        if (role && !yc_role_exists(role) && yc_agent_find(role)) { agent = role; role = NULL; }   /* an agent's id: its implicit role */
        else if (role && yc_role_agent(role)) agent = yc_role_agent(role);   /* (none of its own: the one asked for, or the caller's) */
        yyjson_val *wt = yyjson_obj_get(args, "worktree");
        bool worktree = bot ? false : yyjson_is_bool(wt) ? yyjson_get_bool(wt) : role ? yc_role_worktree(role) : true;
        if (!task || !*task) { send_tool(c, id, "A task is needed.", true); return; }
        if (me->origin) { send_tool(c, id, "A thread started by another one cannot start threads.", true); return; }
        if (at_work_for(me->id) >= MCP_STARTS || me->starts >= MCP_STARTS) {
            char *no = me->starts >= MCP_STARTS ? yb_printf("You have started %d threads since the person last spoke here, as many as you may without them. Say how things stand, and what more you would start.", me->starts)
                                                : yb_printf("%d threads you started are still at work, as many as may be at once. Go on once one of them ends: you are told, or wait_thread.", MCP_STARTS);
            send_tool(c, id, no, true);
            free(no);
            return;
        }
        if (agent && !yc_agent_find(agent)) { send_tool(c, id, "No such agent.", true); return; }
        if (!role && yc_bot_of_project(where) && yc_bot_agent(where)) agent = yc_bot_agent(where);   /* (in a bot's home with no role: it is the bot, on its agent) */
        const char *refusal = NULL;
        char *choices = child_choices(caller, agent ? agent : caller->agent, yyjson_get_str(yyjson_obj_get(args, "mode")), &refusal);
        if (refusal) { send_tool(c, id, refusal, true); free(choices); return; }
        if (bot && !yc_bot_full_access(bot)) {   /* the lower of the asker's and its own */
            bool answer;
            char *own = yc_bot_start_mode(bot, agent ? agent : caller->agent, &answer), *now = NULL;
            yyjson_doc *cd = choices ? yyjson_read(choices, strlen(choices), 0) : NULL;
            now = yb_strdup(yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(cd), "mode")));
            yyjson_doc_free(cd);
            if (own && (!now || yc_mode_rank(own) < yc_mode_rank(now) || (yc_mode_full(now) && !yc_mode_full(own)))) { char *with = yc_json_with(choices, "mode", own); free(choices); choices = with; }
            free(own); free(now);
        }
        /* its model and effort: asked for (one the agent reported; a bot's own, when set, only if it lets them be
         * changed), else an agent's defaults (the person's, "agent itself" in Settings); a bot's own come in
         * cmd_new_thread (yc_role_want: under what is asked) */
        static const struct { const char *arg, *key; } pick[] = { { "model", "model" }, { "effort", "thought_level" } };
        for (size_t k = 0; k < sizeof pick / sizeof pick[0]; k++) {
            char *no = NULL;
            const char *v = yc_role_start_choice(role, agent ? agent : caller->agent, pick[k].key, yyjson_get_str(yyjson_obj_get(args, pick[k].arg)), &no);
            if (no) { send_tool(c, id, no, true); free(no); free(choices); return; }
            if (v) { char *with = yc_json_with(choices, pick[k].key, v); free(choices); choices = with; }
        }
        const char *in = bot ? NULL : yyjson_get_str(wt);   /* plan 25 AW1: one the caller has already */
        char *existing = NULL;
        if (in && *in) {
            char *no = NULL;
            existing = yc_treetool_existing(caller, where, in, &no);
            if (!existing) { send_tool(c, id, no, true); free(no); free(choices); return; }
            worktree = false;
        }
        /* G43: in a worktree, the result is to be on its branch */
        yc_project *home = where != caller->project ? yc_project_get(caller->project) : NULL;
        char *from_where = home ? yb_printf(" (in the project \"%s\")", home->name ? home->name : "") : yb_strdup("");
        char *full = yb_printf("%s\n\n(This task comes from thread %lld%s: read_thread it for more background.%s)", task, (long long)caller->id,
                               from_where, existing ? " Other threads may work in this worktree too: commit only your own changes, to its branch." : worktree ? " When you are done, commit your changes to this worktree's branch." : "");
        free(from_where);
        /* its start: the HEAD of the folder the caller works in (its worktree, if it has one), without its changes */
        yyjson_mut_doc *od = yyjson_mut_doc_new(NULL);
        yyjson_mut_val *oo = yyjson_mut_obj(od);
        if (existing) yyjson_mut_obj_add_strcpy(od, oo, "existing", existing);
        else if (where == caller->project) yyjson_mut_obj_add_strcpy(od, oo, "from", yc_thread_cwd(caller));   /* (another project: its own HEAD) */
        yyjson_mut_doc_set_root(od, oo);
        char *wt_opts = yyjson_mut_write(od, 0, NULL);
        yyjson_mut_doc_free(od);
        if (role) {   /* J14: the role's own choices under the caller's cap (cmd_new_thread: yc_role_want lowers to its ceiling) */
            char *with = yc_json_with(choices, "role", role);
            free(choices);
            choices = with;
        }
        free(existing);
        yc_thread *t = yc_new_thread(where, agent ? agent : caller->agent, worktree, full, caller->id, choices, wt_opts);
        free(wt_opts);
        free(full);
        free(choices);
        if (!t) { send_tool(c, id, "The thread could not be made.", true); return; }
        if (where != caller->project) yc_intro_use(where);   /* plan 26 IN3: work goes there: what it is, written when nobody has */
        t->driven = caller->id;   /* J15: sent out: the caller drives it */
        me->starts++;
        yc_owncall_thread(c->own, t);
        yc_thread_named_started(caller, role ? role : agent);   /* J12: one the person named: done as asked */
        yc_store_set_driven(t->id, t->driven);
        yc_emit_thread(t);
        yc_emit_summary(caller);
        yyjson_val *nf = yyjson_obj_get(args, "notify");
        t->report_quiet = yyjson_is_bool(nf) && !yyjson_get_bool(nf);
        yc_mcp_token(t->id);
        if (t->wt_state == YC_WT_PREPARING) { hold(c, 3, t->id, 660, id); return; }   /* answered when its worktree is made (or not) */
        char *text = started_text(t);
        send_tool(c, id, text, false);
        free(text);
        return;
    }
    if (!strcmp(name, "send_to_thread") || !strcmp(name, "stop_thread")) {   /* J16: only the threads it drives */
        yc_thread *t = visible(me, tid);
        if (!t || t->driven != caller->id) { send_tool(c, id, "That is not a thread you drive (start it with start_thread; one the person took over is theirs).", true); return; }
        const yc_work *item = yc_lead_work_of(t, NULL);   /* plan 30: it does an item of the list */
        if (!strcmp(name, "stop_thread")) {
            const bool waited = t->cap_wait;   /* G46: no turn of it to stop, and no report to come */
            const long long number = item ? (long long)item->id : 0;
            yc_lead_stop(t);
            yc_driven_stop(t);
            char *text = number && waited ? yb_printf("Thread %lld was not at work: it waited for a place among the agents at work. It does not begin by itself now, no report comes, and #%lld, which it does, "
                                                      "is held up. With set_work: judge it with return and how to go on (it is told that after what it was sent before), start it again (another conversation), "
                                                      "or drop it.", (long long)t->id, number)
                              : number ? yb_printf("Thread %lld is being stopped: #%lld, which it does, is held up then. With set_work: judge it with return and how to go on, start it again (another "
                                          "conversation, in the same worktree), or drop it.", (long long)t->id, number)
                              : waited ? yb_printf("Thread %lld was not at work: it waited for a place among the agents at work. It does not go on by itself now, and no report comes. What it was sent is kept "
                                                   "in its queue: if you send it something, that goes first and what is kept goes after it.", (long long)t->id)
                              : yb_printf("Thread %lld is being stopped; its report comes to you.", (long long)t->id);
            send_tool(c, id, text, false);
            free(text);
            return;
        }
        const char *msg = yyjson_get_str(yyjson_obj_get(args, "message"));
        if (!msg || !*msg) { send_tool(c, id, "A message is needed.", true); return; }
        int64_t reply_to = yyjson_get_sint(yyjson_obj_get(args, "reply_to"));
        if (!reply_to) reply_to = (int64_t)yyjson_get_uint(yyjson_obj_get(args, "reply_to"));
        if (reply_to) {   /* J57: the answer to its question, into its running turn */
            conn *a = NULL;
            for (conn *k = conns; k && !a; k = k->next) if (k->held == 5 && k->held_thread == t->id && k->ask == reply_to && !k->answer) a = k;
            if (!a) {
                char *no = yb_printf("Thread %lld has no question %lld waiting (it was answered, timed out, or its turn ended). Send it "
                                     "without reply_to if it still matters: it is queued for its next turn.", (long long)t->id, (long long)reply_to);
                send_tool(c, id, no, true);
                free(no);
                return;
            }
            a->answer = yb_printf("The answer from thread %lld, which drives you:\n\n%s", (long long)caller->id, msg);
            yc_chain_answered();
            if (yc_agents_room(t)) { answer_ask(a, t, a->answer, false); drain(a); }
            /* else (G46) it waits for a place: the tick gives it then */
            char *ok = yb_printf("Answered: thread %lld goes on with it in its running turn%s.", (long long)t->id,
                                 a->held == 5 ? " (once an agent at work ends: as many work at once as the settings allow)" : "");
            send_tool(c, id, ok, false);
            free(ok);
            return;
        }
        char *stays = yc_lead_stays(t, caller);
        if (stays) { send_tool(c, id, stays, true); free(stays); return; }
        if (!yc_driven_may_send(t)) {   /* J17: the person is asked first */
            yc_add_note(caller, IT_INFO, YC_T("core-driven-cap"));
            send_tool(c, id, "It has run 10 turns in a row on your messages: ask the person before you go on.", true);
            return;
        }
        bool steer = yyjson_is_true(yyjson_obj_get(args, "steer"));
        bool busy = t->status == TH_RUNNING || t->status == TH_STARTING;
        bool can_steer = steer && busy && t->driver && t->driver->steer && (t->driver != &YA_DRIVER_ACP || ya_acp_can_steer(t));
        if (!item) t->report_quiet = false;   /* (one of the list's: the list tells of it, with what it changed) */
        else yc_lead_goes(t);
        yc_driven_send(t, msg, steer);
        char *text = yb_printf("Sent to thread %lld%s. Its report comes to you when the turn ends.", (long long)t->id,
                               !busy ? t->cap_wait ? "; it waits for a place among the agents at work, and goes after what the thread was sent before" : "; it starts now" : can_steer ? " into its running turn" : steer ? "; this agent cannot be steered, so it is queued after the running turn" : "; queued after its running turn");
        send_tool(c, id, text, false);
        free(text);
        return;
    }
    yc_owncall_left(c->own);
    c->own = 0;
    send_error(c, id, -32602, "unknown tool");
}

static void handle(conn *c, const yc_http_req *r) {
    if (strcmp(r->path, "/mcp")) { send_http(c, 404, NULL); return; }
    token *me = token_of(r->auth);
    if (!me) { send_http(c, 401, NULL); return; }
    if (strcmp(r->method, "POST")) { send_http(c, 405, NULL); return; }   /* no event stream (GET), no session to end (DELETE) */
    if (c->held) { send_http(c, 400, NULL); return; }   /* one at a time on a connection */
    yyjson_doc *d = yyjson_read(r->body, r->nbody, 0);
    yyjson_val *o = yyjson_doc_get_root(d);
    if (!yyjson_is_obj(o)) { send_error(c, NULL, -32700, "parse error"); yyjson_doc_free(d); return; }
    const char *method = yyjson_get_str(yyjson_obj_get(o, "method"));
    yyjson_val *idv = yyjson_obj_get(o, "id");
    char *id = idv ? yyjson_val_write(idv, 0, NULL) : NULL;
    if (!id) send_http(c, 202, NULL);   /* a notification (initialized, cancelled): nothing to answer */
    else if (!method) send_error(c, id, -32600, "invalid request");
    else if (!strcmp(method, "initialize")) {
        const char *v = yyjson_get_str(yyjson_obj_get(yyjson_obj_get(o, "params"), "protocolVersion"));
        yyjson_mut_doc *rd = yyjson_mut_doc_new(NULL);
        char *ins = yc_mcp_instructions(me);
        char *ins_json = yyjson_mut_val_write(yyjson_mut_strcpy(rd, ins), 0, NULL);   /* (quoted, escaped) */
        yyjson_mut_doc_free(rd);
        char *res = yb_printf("{\"protocolVersion\":\"%s\",\"capabilities\":{\"tools\":{\"listChanged\":false}},"
                              "\"serverInfo\":{\"name\":\"ycode\",\"version\":\"1\"},\"instructions\":%s}",
                              v && strlen(v) < 32 && !strchr(v, '"') && !strchr(v, '\\') ? v : "2025-06-18", ins_json ? ins_json : "\"\"");
        free(ins);
        free(ins_json);
        send_result(c, id, res);
        free(res);
    } else if (!strcmp(method, "ping")) send_result(c, id, "{}");
    else if (!strcmp(method, "tools/list")) { char *all = yc_mcp_tools(me); send_result(c, id, all); free(all); }
    else if (!strcmp(method, "tools/call")) call_tool(c, me, id, yyjson_obj_get(o, "params"));
    else send_error(c, id, -32601, "method not found");
    free(id);
    yyjson_doc_free(d);
}

static void on_alloc(uv_handle_t *h, size_t want, uv_buf_t *b) { (void)h; (void)want; static char buf[16384]; *b = uv_buf_init(buf, sizeof buf); }

static void on_read(uv_stream_t *s, ssize_t n, const uv_buf_t *b) {
    conn *c = s->data;
    if (n < 0) { close_conn(c); return; }
    yc_http_req r;
    int got = yc_http_feed(&c->http, b->base, (size_t)n, &r);
    while (got == 1 && !c->closing) {
        handle(c, &r);
        if (c->held) return;   /* the next request waits for this answer (it is read once that is sent) */
        got = yc_http_feed(&c->http, NULL, 0, &r);
    }
    if (got < 0) { send_http(c, 400, NULL); close_conn(c); }
}

static void on_connection(uv_stream_t *srv, int status) {
    if (status < 0) return;
    conn *c = calloc(1, sizeof *c);
    if (!c) abort();
    uv_tcp_init(&CORE.loop, &c->tcp);
    c->tcp.data = c;
    if (uv_accept(srv, (uv_stream_t *)&c->tcp) != 0 || nconns >= MCP_CONNS) { uv_close((uv_handle_t *)&c->tcp, on_closed); return; }
    c->next = conns;
    conns = c;
    nconns++;
    uv_read_start((uv_stream_t *)&c->tcp, on_alloc, on_read);
}

/* every 100 ms while something is held: read items that came, waits that timed out */
static void on_tick(uv_timer_t *h) {
    (void)h;
    bool any = false;
    double now = yb_now();
    for (conn *c = conns; c; c = c->next) {
        if (!c->held) continue;
        yc_thread *t = yc_thread_get(c->held_thread);
        if (!t) { if (c->held == 1) answer_wait(c, NULL, false); else { send_tool(c, c->held_id, "The thread is gone.", true); c->held = 0; } continue; }
        if (c->held == 3) {   /* a start: its worktree's end answers it (yc_mcp_worktree_settled); this for one too slow */
            if (t->wt_state != YC_WT_PREPARING) answer_start(c, t);
            else if (now > c->held_until) { yc_wt_cancel(t); c->held_until = now + 60; }   /* the rollback's end answers */
        } else if (c->held == 8) {   /* plan 25: its end answers (yc_mcp_tree_made); this for one too slow */
            if (now > c->held_until) { yc_tree_make_cancel(c->held_wt); c->held_until = now + 60; }
        } else if (c->held == 9) {   /* plan 26: all back; or its client waits no longer: a message then */
            char *text = NULL;
            bool error = false;
            if (yc_errands_back(c->held_batch)) text = yc_errands_take(c->held_batch, &error);
            else if (now > c->held_until) { yc_errands_later(c->held_batch); yc_owncall_ended(c->own, "late"); text = yc_errandtool_later(); }
            if (text) { send_tool(c, c->held_id, text, error); free(text); c->held = 0; }
        } else if (c->held == 10) {   /* plan 26: list_projects: the READMEs read, or as it is */
            if (now > c->held_until || yc_intros_ready(reaches, t)) { char *text = reached_text(t); send_tool(c, c->held_id, text, false); free(text); c->held = 0; }
        } else if (c->held == 6) {   /* BT5: a first look too slow for a client's own limit */
            if (now > c->held_until) { char *late = yc_auto_tool_late(c->held_auto); answer_auto(c, late); free(late); }
        } else if (c->held == 5) {   /* J57: an ask: its answer when there is a place (G46), its turn gone, or its time up */
            if (c->answer) { if (yc_agents_room(t)) answer_ask(c, t, c->answer, false); }
            else if (t->status != TH_RUNNING && t->status != TH_STARTING) answer_ask(c, t, "Your turn ended before an answer came.", true);
            else if (now > c->held_until)
                answer_ask(c, t, "No one answered in time: go on with your own judgment, and say in your reply what you assumed.", false);
        } else if (c->held == 7) {
            char *text = NULL;
            bool error = false;
            if (yc_srvtool_poll(t, &c->srv, &text, &error)) { yc_srvtool_own(t, NULL, &c->srv, c->own); send_tool(c, c->held_id, text, error); free(text); c->held = 0; }
        } else if (c->held == 13) {
            char *text = NULL;
            bool error = false;
            if (yc_tasktool_poll(t, c->own, &c->task, &text, &error)) { send_tool(c, c->held_id, text, error); free(text); c->held = 0; }
        } else {
            bool working = t->status == TH_RUNNING || t->status == TH_STARTING || t->nqueue;
            if (c->held == 2 && t->loaded) answer_read(c, t);
            else if (c->held == 2 && t->load_failed) { send_tool(c, c->held_id, "The thread's messages could not be read from the database.", true); c->held = 0; }
            else if (c->held == 1 && !working && (t->loaded || t->load_failed)) answer_wait(c, t, false);
            else if (now > c->held_until) {
                if (c->held == 1) answer_wait(c, t, true);
                else { send_tool(c, c->held_id, c->held == 11 ? "The conversations could not be searched in time. Try again in a moment."
                                                : c->held == 12 ? "The files could not be looked at in time: the disk is slow, or not there. They may still be sent." : "The thread could not be read in time.", true); c->held = 0; }
            }
        }
        if (!c->held && !drain(c)) break;
        any |= c->held != 0;
    }
    for (yc_thread *t = CORE.threads; t; t = t->next)   /* J58: reports whose git facts did not come in time: sent without */
        if (t->facts_waiting) {
            if (now > t->facts_until) { git_facts late = { .late = true, .ahead = -1 }; send_report(t, &late); }
            else any = true;
        }
    if (!any) uv_timer_stop(&tick);
}

/* J53, J57, G41: what the person said to it, what it told along the way, then its report (one message: one wake, not three),
 * made as its turn ends (its last reply then, its facts then: its next turn may start before they go). J58: held for its git
 * facts (YC_FACTS_WAIT at most), their line put into the report then */
#define HELD_MAX 3
typedef struct { char *text[HELD_MAX], *card[HELD_MAX]; int n; size_t git_at; } held_report;

static void held_add(held_report *h, char *text, const yc_card *card) {
    h->text[h->n] = text;
    h->card[h->n++] = yc_card_json(card, 0);
}

static void held_free(yc_thread *t) {
    held_report *h = t->held_report;
    if (!h) return;
    for (int i = 0; i < h->n; i++) { free(h->text[i]); free(h->card[i]); }
    free(h);
    t->held_report = NULL;
}

static void held_build(yc_thread *t) {
    held_free(t);
    held_report *h = calloc(1, sizeof *h);
    if (!h) abort();
    if (t->said) {   /* J53: what the person said to it, first */
        char *sh = yb_printf("[From ycode: the person said this to thread %lld (\"%s\"), which you drive; it has it too. It is not a "
                             "message to you.]\n\n", (long long)t->id, t->title ? t->title : "");
        yc_card sc = { .kind = YC_CARD_SAID, .from = t, .end = -1, .files = -1, .body_at = strlen(sh), .body_len = strlen(t->said) };
        held_add(h, yb_printf("%s%s", sh, t->said), &sc);
        free(sh);
        free(t->said);
        t->said = NULL;
    }
    if (t->told) {   /* J57: what it told along the way (tell_driver, wait false) */
        char *th = yb_printf("[From ycode: thread %lld (\"%s\"), which you drive, told you this during its turn.]\n\n", (long long)t->id,
                             t->title ? t->title : "");
        yc_card tc = { .kind = YC_CARD_PROGRESS, .from = t, .end = -1, .files = -1, .body_at = strlen(th), .body_len = strlen(t->told) };
        held_add(h, yb_printf("%s%s", th, t->told), &tc);
        free(th);
        free(t->told);
        t->told = NULL;
    }
    yc_card card = { .kind = YC_CARD_REPORT, .from = t, .end = t->last_end, .waiting = t->pending > 0, .files = -1 };
    size_t git_at = 0;
    char *r = report(t, &card, &git_at);
    char *head = yb_printf("[A report from ycode: thread %lld, which you started, ended its turn. It is not a message of the person.]\n",
                           (long long)t->id);
    card.body_at += strlen(head);   /* J60: the reply's place in the whole text */
    h->git_at = git_at + strlen(head);
    held_add(h, yb_printf("%s%s", head, r), &card);
    free(head);
    free(r);
    t->held_report = h;
}

/* J58: the git facts into the report's card: dirty, ahead (or git_late), its body after the line put in */
static char *card_git(const char *json, const git_facts *g, size_t line) {
    yyjson_doc *d = yyjson_read(json, strlen(json), 0);
    yyjson_mut_doc *m = d ? yyjson_doc_mut_copy(d, NULL) : NULL;
    yyjson_doc_free(d);
    yyjson_mut_val *o = m ? yyjson_mut_doc_get_root(m) : NULL;
    if (!yyjson_mut_is_obj(o)) { yyjson_mut_doc_free(m); return yb_strdup(json); }
    if (g->late) yyjson_mut_obj_add_bool(m, o, "git_late", true);
    else if (g->known) {
        yyjson_mut_obj_add_int(m, o, "dirty", g->dirty);
        if (g->ahead >= 0) yyjson_mut_obj_add_int(m, o, "ahead", g->ahead);
    }
    yyjson_mut_val *at = yyjson_mut_obj_get(o, "body_at"), *len = yyjson_mut_obj_get(o, "body_len");
    if (at && len && yyjson_mut_get_uint(len) > 0) yyjson_mut_set_uint(at, yyjson_mut_get_uint(at) + line);
    char *r = yyjson_mut_write(m, 0, NULL);
    yyjson_mut_doc_free(m);
    return r ? r : yb_strdup(json);
}

static void send_report(yc_thread *t, const git_facts *g) {
    t->facts_waiting = false;
    held_report *h = t->held_report;
    yc_thread *o = t->origin > 0 && !t->report_quiet ? yc_thread_get(t->origin) : NULL;
    if (!h || !o) { held_free(t); return; }
    for (int i = 0; i < h->n; i++) {
        if (i == h->n - 1) {   /* the report: its git line put in */
            char *line = git_line(g), *text = h->text[i];
            size_t at = h->git_at <= strlen(text) ? h->git_at : strlen(text);
            char *full = yb_printf("%.*s%s%s", (int)at, text, line, text + at);
            char *card = card_git(h->card[i], g, strlen(line));
            yc_queue_report_json(o, full, card);
            free(full);
            free(card);
            free(line);
        } else yc_queue_report_json(o, h->text[i], h->card[i]);
    }
    held_free(t);
}

void yc_mcp_forget(yc_thread *t) { held_free(t); t->facts_waiting = false; }

/* J58: a report's git facts, on the GIT lane (30 s, GIT_OPTIONAL_LOCKS=0 as every git of ycode's): the files changed and not
 * committed, the commits since its worktree started */
#define FACTS_OUT (1u << 20)   /* git status's output read at most: past it counted as far as read (the count then is a floor) */
typedef struct { int64_t thread; unsigned gen; char *cwd, *base; git_facts g; } facts_job;

static void facts_work(void *u) {
    facts_job *j = u;
    char *st[] = { "git", "status", "--porcelain", NULL }, *out = NULL;
    if (yb_run(j->cwd, st, NULL, &out, FACTS_OUT) != 0) { free(out); return; }
    int n = 0;
    for (const char *p = out; p && *p; p++) if (*p == '\n') n++;
    free(out);
    j->g.dirty = n;
    j->g.ahead = -1;
    if (j->base) {
        char *range = yb_printf("%s..HEAD", j->base), *rl[] = { "git", "rev-list", "--count", range, NULL }, *cnt = NULL;
        if (yb_run(j->cwd, rl, NULL, &cnt, 64) == 0 && cnt) j->g.ahead = atoi(cnt);
        free(cnt);
        free(range);
    }
    j->g.known = true;
}

static void facts_after(void *u, bool ran) {
    facts_job *j = u;
    yc_thread *t = yc_thread_get(j->thread);
    if (t && t->facts_waiting && t->facts_gen == j->gen) {   /* else sent already (its time was up) or the thread went */
        if (!ran) j->g.late = true;
        send_report(t, &j->g);
    }
    free(j->cwd);
    free(j->base);
    free(j);
}

void yc_mcp_turn_ended(yc_thread *t) {
    if (t->facts_waiting) { git_facts late = { .late = true, .ahead = -1 }; send_report(t, &late); }   /* (a turn before it: sent now) */
    bool waited = false;   /* G41: someone holds a wait for it: answered now; else its origin gets the report in its queue */
    for (conn *c = conns; c && !waited; c = c->next) waited = c->held == 1 && c->held_thread == t->id;
    if (waited) { on_tick(&tick); return; }
    yc_thread *o = t->origin > 0 && !t->report_quiet ? yc_thread_get(t->origin) : NULL;
    if (!o || !t->loaded) return;
    held_build(t);
    facts_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->thread = t->id;
    j->gen = ++t->facts_gen;
    j->cwd = yb_strdup(yc_thread_cwd(t));
    j->base = t->worktree && t->wt_base ? yb_strdup(t->wt_base) : NULL;
    t->facts_waiting = true;
    t->facts_until = yb_now() + YC_FACTS_WAIT;
    if (!uv_is_active((uv_handle_t *)&tick)) uv_timer_start(&tick, on_tick, 100, 100);
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_GIT, .prio = YC_PRIO_BACKGROUND, .seconds = 30 }, facts_work, facts_after, j);
}

void yc_mcp_start(void) {
    uv_timer_init(&CORE.loop, &tick);
    uv_unref((uv_handle_t *)&tick);
    if (uv_tcp_init(&CORE.loop, &server) != 0) return;
    struct sockaddr_in a;
    uv_ip4_addr("127.0.0.1", 0, &a);   /* this computer only, a port the system picks */
    if (uv_tcp_bind(&server, (const struct sockaddr *)&a, 0) != 0 || uv_listen((uv_stream_t *)&server, 16, on_connection) != 0) {
        uv_close((uv_handle_t *)&server, NULL);
        return;
    }
    struct sockaddr_storage got;
    int len = sizeof got;
    if (uv_tcp_getsockname(&server, (struct sockaddr *)&got, &len) == 0) port = ntohs(((struct sockaddr_in *)&got)->sin_port);
    uv_unref((uv_handle_t *)&server);
}

void yc_mcp_stop(void) {
    for (yc_thread *t = CORE.threads; t; t = t->next)   /* J58: reports waiting for their git facts: sent without (kept in the queue) */
        if (t->facts_waiting) { git_facts late = { .late = true, .ahead = -1 }; send_report(t, &late); }
    while (conns) close_conn(conns);
    if (port) uv_close((uv_handle_t *)&server, NULL);
    if (!uv_is_closing((uv_handle_t *)&tick)) uv_close((uv_handle_t *)&tick, NULL);
    port = 0;
    if (CORE.data_dir) {   /* the configs written for Claude Code: their tokens are dead now */
        char *dir = yb_printf("%s/mcp", CORE.data_dir);
        uv_fs_t req;
        if (uv_fs_scandir(NULL, &req, dir, 0, NULL) >= 0) {
            uv_dirent_t e;
            while (uv_fs_scandir_next(&req, &e) != UV_EOF) { char *p = yb_printf("%s/%s", dir, e.name); yb_fs_remove(p, NULL); free(p); }
        }
        uv_fs_req_cleanup(&req);
        free(dir);
    }
}
