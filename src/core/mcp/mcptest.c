/* "Test connection" for a library server (batch 8 step 5, docs/agents-mcp.md): ycode as an MCP client, once. stdio:
 * the server started (its command as a session would get it: ${VAR} expanded, an npm .cmd read on Windows), initialize,
 * notifications/initialized, tools/list, each answer owed within MCP_TEST_SECONDS, then ended. HTTP: the same three
 * posts through core/net on the NET lane (its headers in memory only: a token never in a command line or a file), the
 * answers read by mcplib.c's yc_mcp_http_reply. The outcome is a "seen" status of thread 0 (RK_MCP), as message ids. */
#include "core/core_internal.h"
#include "core/agent/acp.h"
#include "core/mcp/mcplib.h"
#include "core/lanes.h"
#include "core/net/net.h"
#include "base/util.h"
#include "os/env.h"
#include "os/proc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>
#include <sys/stat.h>

#define MCP_TEST_SECONDS 20.0   /* each answer at most; past it the server is ended and the test failed */

void yc_mcp_test(const yc_mcp_server *srv);

static char *expanded(const char *v) { char *missing = NULL; char *s = yc_agent_expand(v, &missing); free(missing); return s ? s : yc_strdup(v); }

static void report(const char *name, bool ok, int tools, const char *why) {
    char n[16];
    yc_snprintf(n, sizeof n, "%d", tools < 0 ? 0 : tools);
    char *st = ok ? yc_t("core-mcp-test-ok", n, NULL) : yc_strdup(YC_T("core-mcp-test-failed"));
    yc_mcp_seen_set(name, st, ok ? NULL : (why && *why ? why : YC_T("core-mcp-test-no-answer")), 0);
    free(st);
}

/* ---- stdio ---- */
typedef struct { char name[YC_MCP_NAME_MAX + 1]; int64_t init_id, list_id; bool done; } stdio_test;

static yyjson_mut_doc *init_params(yyjson_mut_val **params) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *p = yyjson_mut_obj(d), *ci = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, p, "protocolVersion", "2025-06-18");
    yyjson_mut_obj_add_val(d, p, "capabilities", yyjson_mut_obj(d));
    yyjson_mut_obj_add_str(d, ci, "name", "ycode");
    yyjson_mut_obj_add_str(d, ci, "version", "0");
    yyjson_mut_obj_add_val(d, p, "clientInfo", ci);
    *params = p;
    return d;
}

static void on_message(yc_rpc *r, yyjson_val *msg, void *u) {
    stdio_test *s = u;
    yyjson_val *id = yyjson_obj_get(msg, "id");
    if (s->done || !yyjson_is_int(id)) return;
    int64_t got = yyjson_get_sint(id);
    yyjson_val *err = yyjson_obj_get(msg, "error"), *res = yyjson_obj_get(msg, "result");
    if (got != s->init_id && got != s->list_id) return;
    if (err || !yyjson_is_obj(res)) {
        const char *m = yyjson_get_str(yyjson_obj_get(err, "message"));
        s->done = true;
        report(s->name, false, 0, m);
        yc_rpc_kill(r);
        return;
    }
    if (got == s->init_id) {
        yc_rpc_notify(r, "notifications/initialized", yyjson_mut_doc_new(NULL), NULL);
        s->list_id = yc_rpc_request_by(r, "tools/list", yyjson_mut_doc_new(NULL), NULL, MCP_TEST_SECONDS);
        return;
    }
    yyjson_val *t = yyjson_obj_get(res, "tools");
    s->done = true;
    report(s->name, true, yyjson_is_arr(t) ? (int)yyjson_arr_size(t) : 0, NULL);
    yc_rpc_kill(r);
}

static void on_exit_cb(yc_rpc *r, int64_t status, const char *tail, void *u) {
    (void)r; (void)status;
    stdio_test *s = u;
    if (!s->done) {   /* ended (or ended by a deadline) before it answered: what it said last */
        char why[200] = "";
        if (tail) {
            yc_snprintf(why, sizeof why, "%s", tail);
            for (char *c = why; *c; c++) if ((unsigned char)*c < 0x20) *c = ' ';
        }
        report(s->name, false, 0, why[0] ? why : NULL);
    }
    free(s);
}

static void test_stdio(const yc_mcp_server *srv) {
    char **head = yc_env_command(srv->command);
    if (!head) { char *w = yc_t("core-start-failed", srv->command, "not found"); report(srv->name, false, 0, w); free(w); return; }
    char *argv[YC_MCP_ITEMS + 4];
    int n = 0;
    for (int k = 0; head[k] && n < 2; k++) argv[n++] = head[k];
    for (int k = 0; k < srv->nargs && n < YC_MCP_ITEMS + 2; k++) argv[n++] = expanded(srv->args[k]);
    argv[n] = NULL;
    char *extra[YC_MCP_ITEMS + 1];
    int ne = 0;
    for (int k = 0; k < srv->nenv; k++) extra[ne++] = expanded(srv->env[k]);
    extra[ne] = NULL;
    char **env = yc_env_with(extra);
    static const yc_rpc_handlers H = { .on_message = on_message, .on_exit = on_exit_cb };
    stdio_test *s = calloc(1, sizeof *s);
    if (!s) abort();
    yc_snprintf(s->name, sizeof s->name, "%s", srv->name);
    char *err = NULL;
    yc_rpc *r = yc_rpc_spawn(&CORE.loop, argv, NULL, env, &H, s, &err);
    if (!r) { report(srv->name, false, 0, err); free(s); }
    else {
        yyjson_mut_val *p;
        yyjson_mut_doc *d = init_params(&p);
        s->init_id = yc_rpc_request_by(r, "initialize", d, p, MCP_TEST_SECONDS);
    }
    free(err);
    yc_env_free_list(env);
    for (int k = 0; k < ne; k++) free(extra[k]);
    for (int k = 0; k < n; k++) free(argv[k]);
    free(head);   /* (its strings were argv's) */
}

/* ---- HTTP ---- */
#define MCP_TEST_HEADERS 16
typedef struct {
    char name[YC_MCP_NAME_MAX + 1];
    char *url;
    char *hnames[MCP_TEST_HEADERS], *hvalues[MCP_TEST_HEADERS];   /* the server's own (expanded: tokens maybe) */
    int nh, tools;
    bool ok;
    char why[200];
} http_test;

/* one POST of json through core/net (on the pool: its bridge); the reply (yc_net_reply_free) */
static void post(http_test *h, const char *json, const char *session, yc_net_reply *r) {
    yc_http_header hs[MCP_TEST_HEADERS + 3];
    int n = 0;
    hs[n++] = (yc_http_header){ "Content-Type", "application/json", false };
    hs[n++] = (yc_http_header){ "Accept", "application/json, text/event-stream", false };
    for (int k = 0; k < h->nh; k++) hs[n++] = (yc_http_header){ h->hnames[k], h->hvalues[k], true };
    if (session && *session) hs[n++] = (yc_http_header){ "Mcp-Session-Id", session, false };
    yc_net_fetch(&(yc_net_req){ .method = "POST", .url = h->url, .headers = hs, .nheaders = n, .body = json, .nbody = strlen(json),
                                .total_ms = 20000, .idle_ms = 20000, .max_body = YC_MCP_REPLY_MAX, .allow_lan_http = true }, r);
}

/* why it failed, said plainly: the class of a network failure, or the HTTP status. true: it failed */
static bool failed_why(const yc_net_reply *r, char *why, size_t cap) {
    if (r->err != YC_NET_OK) {
        const char *id = r->err == YC_NET_DNS ? YC_T("core-mcp-test-no-host") : r->err == YC_NET_CONNECT ? YC_T("core-mcp-test-refused")
                       : r->err == YC_NET_TIMEOUT ? YC_T("core-mcp-test-timeout") : r->err == YC_NET_TLS ? YC_T("core-mcp-test-tls") : NULL;
        yc_snprintf(why, cap, "%s", id ? id : yc_net_reply_why(r));
        return true;
    }
    if (r->status < 400) return false;
    if (r->status == 401 || r->status == 403) yc_snprintf(why, cap, "%s", YC_T("core-mcp-test-unauthorized"));
    else { char n[16]; yc_snprintf(n, sizeof n, "%d", r->status); char *t = yc_t("core-mcp-test-status", n, NULL); yc_snprintf(why, cap, "%s", t); free(t); }
    return true;
}

static void http_work(void *u) {
    http_test *h = u;
    yc_net_reply r;
    post(h, "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2025-06-18\",\"capabilities\":{},"
            "\"clientInfo\":{\"name\":\"ycode\",\"version\":\"0\"}}}", NULL, &r);
    char session[256] = "";
    int tools = -1, got = -1;
    if (!failed_why(&r, h->why, sizeof h->why)) {
        if (r.head) yc_mcp_session_header(r.head, r.nhead, session, sizeof session);
        got = yc_mcp_http_reply(r.body ? r.body : "", r.nbody, 1, &tools, h->why, sizeof h->why);
    }
    yc_net_reply_free(&r);
    if (got != 1) return;
    post(h, "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}", session, &r);
    yc_net_reply_free(&r);
    post(h, "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\"}", session, &r);
    if (!failed_why(&r, h->why, sizeof h->why)) {
        got = yc_mcp_http_reply(r.body ? r.body : "", r.nbody, 2, &tools, h->why, sizeof h->why);
        h->ok = got == 1;
        h->tools = tools;
    }
    yc_net_reply_free(&r);
}

static void http_after(void *u, bool ran) {
    http_test *h = u;
    if (ran) {
        for (char *c = h->why; *c; c++) if (*c == '\n' || *c == '\r' || *c == '\t') *c = ' ';   /* (the lines it goes into; a message id's mark kept) */
        report(h->name, h->ok, h->tools, h->why);
    }
    for (int k = 0; k < h->nh; k++) {
        memset(h->hvalues[k], 0, strlen(h->hvalues[k]));
        free(h->hnames[k]);
        free(h->hvalues[k]);
    }
    free(h->url);
    free(h);
}

static void test_http(const yc_mcp_server *srv) {
    http_test *h = calloc(1, sizeof *h);
    if (!h) abort();
    yc_snprintf(h->name, sizeof h->name, "%s", srv->name);
    h->url = expanded(srv->url);
    for (int k = 0; k < srv->nheaders && h->nh < MCP_TEST_HEADERS; k++) {   /* "Name: value" each */
        char *v = expanded(srv->headers[k]);
        char *c = strchr(v, ':');
        if (c && c > v) {
            h->hnames[h->nh] = yc_strndup(v, (size_t)(c - v));
            c++;
            while (*c == ' ') c++;
            h->hvalues[h->nh++] = yc_strdup(c);
        }
        memset(v, 0, strlen(v));
        free(v);
    }
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_NET, .prio = YC_PRIO_VISIBLE, .seconds = 70 }, http_work, http_after, h);
}

void yc_mcp_test(const yc_mcp_server *srv) {
    if (!srv) return;
    yc_mcp_seen_set(srv->name, YC_T("core-mcp-testing"), NULL, 0);
    if (srv->transport == YC_MCP_HTTP) test_http(srv);
    else test_stdio(srv);
}
