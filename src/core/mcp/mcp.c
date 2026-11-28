/* ycode's own MCP service for the agents it runs (research/ycode-竞品差距与借鉴.html 11, after t3code's
 * delegate_task and t3_thread_read): Streamable HTTP on 127.0.0.1, a random port, POST /mcp with JSON-RPC,
 * answered with JSON (no event stream: GET is 405, as the spec allows). Each agent launch is given a token
 * of its own thread (Claude Code: --mcp-config, a 0600 file; Codex: -c mcp_servers.ycode.*, the token in its
 * environment), so a call is that thread's: it sees and starts threads of its own project only. Four tools:
 *   list_threads   the project's threads: id, title, agent, status
 *   read_thread    a thread's conversation as text (handoff.c's)
 *   start_thread   a new thread doing a task, in a worktree of its own by default; a thread started this way
 *                  starts none (no fan-out past one level), and a thread starts at most MCP_STARTS
 *   wait_thread    held until that thread's turn ends (no polling: the agents' one lesson), or a timeout
 * The person still sees every thread, and an agent's MCP calls ask for permission as its other tools do. */
#include "core/core_internal.h"
#include "core/mcp/http.h"
#include "core/mcp/mcp.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>
#ifndef _WIN32
#include <sys/stat.h>
#endif

#define MCP_TOKENS 256        /* threads with a token this run; past it the oldest is forgotten (its agent's calls get 401) */
#define MCP_CONNS 64          /* connections at once; past it a new one is closed */
#define MCP_STARTS 8          /* threads one thread may start this run */
#define MCP_WAIT_DEFAULT 1800 /* wait_thread's timeout, seconds, unless asked (at most MCP_WAIT_MAX) */
#define MCP_WAIT_MAX 3600
#define MCP_READ_MAX (64u << 10)   /* read_thread's text, its newest part kept */

typedef struct { char tok[33]; int64_t thread; int starts; bool started; } token;
static token tokens[MCP_TOKENS];
static int ntokens;

typedef struct conn {
    uv_tcp_t tcp;
    yc_http_conn http;
    bool closing;
    /* a request held (wait_thread, or read_thread while the items are read) */
    int held;                 /* 0 none, 1 wait, 2 read */
    int64_t held_thread;
    double held_until;
    char *held_id;            /* its JSON-RPC id, as JSON */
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
    for (int i = 0; i < ntokens; i++) if (tokens[i].thread == thread) return tokens[i].tok;
    if (ntokens == MCP_TOKENS) { memmove(&tokens[0], &tokens[1], sizeof tokens[0] * (MCP_TOKENS - 1)); ntokens--; }
    unsigned char r[16];
    if (uv_random(NULL, NULL, r, sizeof r, 0, NULL) != 0) return NULL;   /* no randomness: no tools rather than a guessable token */
    token *t = &tokens[ntokens++];
    memset(t, 0, sizeof *t);
    for (int i = 0; i < 16; i++) snprintf(t->tok + i * 2, 3, "%02x", r[i]);
    t->thread = thread;
    return t->tok;
}

static token *token_of(const char *auth) {
    if (strncmp(auth, "Bearer ", 7)) return NULL;
    const char *v = auth + 7;
    if (strlen(v) != 32) return NULL;
    for (int i = 0; i < ntokens; i++) {
        unsigned diff = 0;   /* compared whole, not stopping at the first difference */
        for (int k = 0; k < 32; k++) diff |= (unsigned)(tokens[i].tok[k] ^ v[k]);
        if (!diff) return &tokens[i];
    }
    return NULL;
}

/* Claude Code's --mcp-config: a file only its owner reads (the token must not show in the process list) */
char *yc_mcp_claude_config(int64_t thread) {
    const char *tok = port ? yc_mcp_token(thread) : NULL;
    if (!tok || !CORE.data_dir) return NULL;
    char *dir = yc_printf("%s/mcp", CORE.data_dir);
    yc_mkdirs(dir);
    char *path = yc_printf("%s/thread-%lld.json", dir, (long long)thread), *tmp = yc_printf("%s.tmp", path);
    free(dir);
    FILE *f = fopen(tmp, "wb");
    bool ok = f != NULL;
    if (f) {
#ifndef _WIN32
        chmod(tmp, 0600);
#endif
        ok = fprintf(f, "{\"mcpServers\":{\"ycode\":{\"type\":\"http\",\"url\":\"http://127.0.0.1:%d/mcp\",\"headers\":{\"Authorization\":\"Bearer %s\"}}}}\n",
                     port, tok) > 0;
        ok = fclose(f) == 0 && ok;
    }
    if (!ok || rename(tmp, path) != 0) { remove(tmp); free(tmp); free(path); return NULL; }
    free(tmp);
    return path;
}

/* ---- answering ---- */

static void on_closed(uv_handle_t *h) {
    conn *c = h->data;
    yc_http_free(&c->http);
    free(c->held_id);
    free(c);
}

static void close_conn(conn *c) {
    if (c->closing) return;
    c->closing = true;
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
    char *body = yc_printf("{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":%s}", id ? id : "null", result);
    send_http(c, 200, body);
    free(body);
}

static void send_error(conn *c, const char *id, int code, const char *message) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *s = yyjson_mut_str(d, message);
    char *m = yyjson_mut_val_write(s, 0, NULL);
    char *body = yc_printf("{\"jsonrpc\":\"2.0\",\"id\":%s,\"error\":{\"code\":%d,\"message\":%s}}", id ? id : "null", code, m ? m : "\"\"");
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
    send_result(c, id, json ? json : "{}");
    free(json);
    yyjson_mut_doc_free(d);
}

/* ---- the tools ---- */

static const char TOOLS[] =
    "{\"tools\":["
    "{\"name\":\"list_threads\",\"description\":\"List the threads (conversations with coding agents) of this project in ycode, newest first: "
    "id, title, agent, status.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
    "{\"name\":\"read_thread\",\"description\":\"Read another thread's conversation in this project: the person's messages, the agent's replies, "
    "its tool calls.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"thread_id\":{\"type\":\"integer\"}},\"required\":[\"thread_id\"]}},"
    "{\"name\":\"start_thread\",\"description\":\"Start a new thread in this project that works on a task with a coding agent, by default in a "
    "git worktree of its own so its changes stay apart. Returns its id; call wait_thread to wait for it to finish (do not poll). "
    "A thread started this way cannot start threads itself.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{"
    "\"task\":{\"type\":\"string\",\"description\":\"What to do: the new thread's first message, complete on its own.\"},"
    "\"agent\":{\"type\":\"string\",\"description\":\"An agent id (claude-code, codex-cli, ...); default: this thread's.\"},"
    "\"worktree\":{\"type\":\"boolean\",\"description\":\"In a new git worktree (default true).\"}},\"required\":[\"task\"]}},"
    "{\"name\":\"wait_thread\",\"description\":\"Wait until a thread's current turn ends, then return its status and last reply. "
    "Returns at once when it is not working.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"thread_id\":{\"type\":\"integer\"},"
    "\"timeout_seconds\":{\"type\":\"integer\",\"description\":\"At most 3600; default 1800.\"}},\"required\":[\"thread_id\"]}}"
    "]}";

static const char *status_name(const yc_thread *t) {
    switch (t->status) {
    case TH_RUNNING: case TH_STARTING: return "working";
    default: return t->pending ? "waiting for the person" : "idle";
    }
}

/* the thread asked about, if the caller may see it: same project, not a sub-agent's conversation */
static yc_thread *visible(const token *me, int64_t id) {
    yc_thread *caller = yc_thread_get(me->thread), *t = yc_thread_get(id);
    if (!caller || !t || t->parent || t->project != caller->project) return NULL;
    return t;
}

static char *last_reply(const yc_thread *t, bool *failed) {
    *failed = false;
    for (int i = t->nitems - 1; i >= 0 && t->items[i].kind != IT_USER; i--) {
        const yc_item *it = &t->items[i];
        if (it->kind == IT_ERROR) *failed = true;
        if ((it->kind == IT_TEXT || it->kind == IT_ERROR) && it->text.p) {
            size_t n = it->text.len > 16384 ? 16384 : it->text.len;
            return yc_strndup(it->text.p, n);
        }
    }
    return NULL;
}

static void answer_wait(conn *c, yc_thread *t, bool timed_out) {
    bool failed = false;
    char *reply = t && t->loaded ? last_reply(t, &failed) : NULL;
    char *text = !t ? yc_strdup("The thread is gone (it was deleted).")
               : timed_out ? yc_printf("Thread %lld is still %s; it did not finish in the time given.", (long long)t->id, status_name(t))
               : yc_printf("Thread %lld %s.%s%s", (long long)t->id, failed ? "ended with an error" : "finished its turn",
                           reply ? "\n\nIts last reply:\n\n" : "", reply ? reply : "");
    send_tool(c, c->held_id, text, !t || failed);
    free(text);
    free(reply);
    c->held = 0;
    free(c->held_id);
    c->held_id = NULL;
}

static void answer_read(conn *c, yc_thread *t) {
    char *full = yc_handoff_text(t->items, t->nitems, 0, NULL, "");
    const char *a = strstr(full, "<conversation>"), *b = a ? strstr(a, "</conversation>") : NULL;   /* the conversation, not the preamble */
    char *text;
    if (a && b) {
        a += strlen("<conversation>");
        size_t n = (size_t)(b - a);
        if (n > MCP_READ_MAX) { a = b - MCP_READ_MAX; n = MCP_READ_MAX; }
        text = yc_printf("Thread %lld \"%s\" (%s, %s):\n%.*s", (long long)t->id, t->title ? t->title : "", t->agent ? t->agent : "?",
                         status_name(t), (int)n, a);
    } else text = yc_strdup(full);
    send_tool(c, c->held_id, text, false);
    free(text);
    free(full);
    c->held = 0;
    free(c->held_id);
    c->held_id = NULL;
}

static void on_tick(uv_timer_t *h);

static void hold(conn *c, int what, int64_t thread, double seconds, const char *id) {
    c->held = what;
    c->held_thread = thread;
    c->held_until = yc_now() + seconds;
    free(c->held_id);
    c->held_id = yc_strdup(id);
    if (!uv_is_active((uv_handle_t *)&tick)) uv_timer_start(&tick, on_tick, 100, 100);
}

static void call_tool(conn *c, token *me, const char *id, yyjson_val *params) {
    const char *name = yyjson_get_str(yyjson_obj_get(params, "name"));
    yyjson_val *args = yyjson_obj_get(params, "arguments");
    yc_thread *caller = yc_thread_get(me->thread);
    if (!name || !caller) { send_error(c, id, -32602, "unknown tool or thread"); return; }
    if (!strcmp(name, "list_threads")) {
        yc_buf b = { 0 };
        for (yc_thread *t = CORE.threads; t; t = t->next) {
            if (t->parent || t->project != caller->project) continue;
            char *line = yc_printf("%lld\t%s\t%s\t%s%s\n", (long long)t->id, t->title ? t->title : "", t->agent ? t->agent : "?", status_name(t),
                                   t->id == caller->id ? "\t(this thread)" : "");
            yc_buf_puts(&b, line);
            free(line);
        }
        char *text = yc_printf("id\ttitle\tagent\tstatus\n%s", b.p ? b.p : "");
        send_tool(c, id, text, false);
        free(text);
        yc_buf_free(&b);
        return;
    }
    int64_t tid = (int64_t)yyjson_get_sint(yyjson_obj_get(args, "thread_id"));
    if (!tid) tid = (int64_t)yyjson_get_uint(yyjson_obj_get(args, "thread_id"));
    if (!strcmp(name, "read_thread")) {
        yc_thread *t = visible(me, tid);
        if (!t) { send_tool(c, id, "No such thread in this project.", true); return; }
        hold(c, 2, t->id, 30, id);
        if (t->loaded) answer_read(c, t);
        else yc_thread_load(t);   /* the timer answers once its items are here */
        return;
    }
    if (!strcmp(name, "wait_thread")) {
        yc_thread *t = visible(me, tid);
        if (!t) { send_tool(c, id, "No such thread in this project.", true); return; }
        if (t->id == caller->id) { send_tool(c, id, "A thread cannot wait for itself.", true); return; }
        int64_t secs = yyjson_get_sint(yyjson_obj_get(args, "timeout_seconds"));
        if (secs <= 0) secs = MCP_WAIT_DEFAULT;
        if (secs > MCP_WAIT_MAX) secs = MCP_WAIT_MAX;
        hold(c, 1, t->id, (double)secs, id);
        bool working = t->status == TH_RUNNING || t->status == TH_STARTING || t->nqueue;
        if (!working) {
            if (t->loaded) answer_wait(c, t, false);
            else yc_thread_load(t);
        }
        return;
    }
    if (!strcmp(name, "start_thread")) {
        const char *task = yyjson_get_str(yyjson_obj_get(args, "task")), *agent = yyjson_get_str(yyjson_obj_get(args, "agent"));
        yyjson_val *wt = yyjson_obj_get(args, "worktree");
        bool worktree = !yyjson_is_bool(wt) || yyjson_get_bool(wt);
        if (!task || !*task) { send_tool(c, id, "A task is needed.", true); return; }
        if (me->started) { send_tool(c, id, "A thread started by another one cannot start threads.", true); return; }
        if (me->starts >= MCP_STARTS) { send_tool(c, id, "This thread has started as many threads as it may.", true); return; }
        if (agent && !yc_agent_find(agent)) { send_tool(c, id, "No such agent.", true); return; }
        yc_thread *t = yc_new_thread(caller->project, agent ? agent : caller->agent, worktree, task);
        if (!t) { send_tool(c, id, "The thread could not be made.", true); return; }
        me->starts++;
        yc_mcp_token(t->id);
        for (int i = 0; i < ntokens; i++) if (tokens[i].thread == t->id) tokens[i].started = true;
        char *text = yc_printf("Started thread %lld (%s)%s%s. Call wait_thread with thread_id %lld to wait for it to finish.", (long long)t->id,
                               t->agent, t->worktree ? ", in the worktree " : "", t->worktree ? t->worktree : "", (long long)t->id);
        send_tool(c, id, text, false);
        free(text);
        return;
    }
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
        char *res = yc_printf("{\"protocolVersion\":\"%s\",\"capabilities\":{\"tools\":{\"listChanged\":false}},"
                              "\"serverInfo\":{\"name\":\"ycode\",\"version\":\"1\"},"
                              "\"instructions\":\"ycode runs this agent; these tools reach the other threads of the project.\"}",
                              v && strlen(v) < 32 && !strchr(v, '"') && !strchr(v, '\\') ? v : "2025-06-18");
        send_result(c, id, res);
        free(res);
    } else if (!strcmp(method, "ping")) send_result(c, id, "{}");
    else if (!strcmp(method, "tools/list")) send_result(c, id, TOOLS);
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
    double now = yc_now();
    for (conn *c = conns; c; c = c->next) {
        if (!c->held) continue;
        yc_thread *t = yc_thread_get(c->held_thread);
        if (!t) { if (c->held == 1) answer_wait(c, NULL, false); else { send_tool(c, c->held_id, "The thread is gone.", true); c->held = 0; } continue; }
        bool working = t->status == TH_RUNNING || t->status == TH_STARTING || t->nqueue;
        if (c->held == 2 && t->loaded) answer_read(c, t);
        else if (c->held == 1 && !working && t->loaded) answer_wait(c, t, false);
        else if (now > c->held_until) {
            if (c->held == 1) answer_wait(c, t, true);
            else { send_tool(c, c->held_id, "The thread could not be read in time.", true); c->held = 0; }
        }
        if (!c->held) {   /* answered: what came after it on the connection is read now */
            yc_http_req r;
            int got;
            while (!c->held && (got = yc_http_feed(&c->http, NULL, 0, &r)) == 1) handle(c, &r);
            if (got < 0) { send_http(c, 400, NULL); close_conn(c); break; }
        }
        any |= c->held != 0;
    }
    if (!any) uv_timer_stop(&tick);
}

void yc_mcp_turn_ended(yc_thread *t) {
    (void)t;
    if (!uv_is_active((uv_handle_t *)&tick)) return;
    on_tick(&tick);   /* a wait for it answered at once */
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
    while (conns) close_conn(conns);
    if (port) uv_close((uv_handle_t *)&server, NULL);
    if (!uv_is_closing((uv_handle_t *)&tick)) uv_close((uv_handle_t *)&tick, NULL);
    port = 0;
    if (CORE.data_dir) {   /* the configs written for Claude Code: their tokens are dead now */
        char *dir = yc_printf("%s/mcp", CORE.data_dir);
        uv_fs_t req;
        if (uv_fs_scandir(NULL, &req, dir, 0, NULL) >= 0) {
            uv_dirent_t e;
            while (uv_fs_scandir_next(&req, &e) != UV_EOF) { char *p = yc_printf("%s/%s", dir, e.name); remove(p); free(p); }
        }
        uv_fs_req_cleanup(&req);
        free(dir);
    }
}
