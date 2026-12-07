/* "Test connection" for a library server (batch 8 step 5, docs/agents-mcp.md): ycode as an MCP client, once. stdio:
 * the server started (its command as a session would get it: ${VAR} expanded, an npm .cmd read on Windows), initialize,
 * notifications/initialized, tools/list, each answer owed within MCP_TEST_SECONDS, then ended. HTTP: the same three
 * posts through curl on the NET lane (headers from a 0600 file: a token never in a command line), the answers read by
 * mcplib.c's yc_mcp_http_reply. The outcome is a "seen" status of thread 0 (RK_MCP), as message ids. */
#include "core/core_internal.h"
#include "core/agent/acp.h"
#include "core/mcp/mcplib.h"
#include "core/sched.h"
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
typedef struct { char name[YC_MCP_NAME_MAX + 1]; char *url, *headers_file, *body_file; int tools; bool ok; char why[200]; } http_test;

/* one POST: the body file's JSON; its answer (headers and body) into *out */
static int post(http_test *h, const char *json, const char *session, char **out) {
    FILE *f = fopen(h->body_file, "wb");
    if (!f) return -1;
    fputs(json, f);
    fclose(f);
    char *sid = session && *session ? yc_printf("Mcp-Session-Id: %s", session) : NULL;
    char *hfile = yc_printf("@%s", h->headers_file);
    char *argv[20];
    int a = 0;
    const char *fixed[] = { "curl", "-sS", "-i", "-m", "20", "-X", "POST", "-H", "Content-Type: application/json", "-H",
                            "Accept: application/json, text/event-stream", "-H" };
    for (size_t k = 0; k < sizeof fixed / sizeof fixed[0]; k++) argv[a++] = (char *)fixed[k];
    argv[a++] = hfile;   /* (the server's own headers, from the file) */
    if (sid) { argv[a++] = "-H"; argv[a++] = sid; }
    argv[a++] = "--data-binary";
    argv[a++] = "@-";
    argv[a++] = h->url;
    argv[a] = NULL;
    int rc = yc_run_stdin(NULL, argv, h->body_file, out, YC_MCP_REPLY_MAX + (64u << 10));
    free(sid);
    free(hfile);
    return rc;
}

/* why it failed, said plainly: curl's exit code (its message went to stderr, not kept) or the HTTP status */
static void curl_why(int rc, char *why, size_t cap) {
    const char *id = rc == 6 ? YC_T("core-mcp-test-no-host") : rc == 7 ? YC_T("core-mcp-test-refused") : rc == 28 ? YC_T("core-mcp-test-timeout")
                   : (rc == 35 || rc == 51 || rc == 58 || rc == 60) ? YC_T("core-mcp-test-tls") : NULL;
    if (id && !why[0]) yc_snprintf(why, cap, "%s", id);
}

static bool http_status_why(const char *out, char *why, size_t cap) {   /* a status of 400 or more said; true then */
    int code = out ? yc_mcp_http_status(out, strlen(out)) : 0;
    if (code < 400) return false;
    if (code == 401 || code == 403) yc_snprintf(why, cap, "%s", YC_T("core-mcp-test-unauthorized"));
    else { char n[16]; yc_snprintf(n, sizeof n, "%d", code); char *t = yc_t("core-mcp-test-status", n, NULL); yc_snprintf(why, cap, "%s", t); free(t); }
    return true;
}

static void http_work(void *u) {
    http_test *h = u;
    char *out = NULL;
    int rc = post(h, "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2025-06-18\",\"capabilities\":{},"
                     "\"clientInfo\":{\"name\":\"ycode\",\"version\":\"0\"}}}", NULL, &out);
    char session[256] = "";
    int tools = -1, got = -1;
    if (rc == 0 && out && http_status_why(out, h->why, sizeof h->why)) got = -1;
    else if (rc == 0 && out) {
        const char *body = strstr(out, "\r\n\r\n");
        size_t hn = body ? (size_t)(body - out) : strlen(out);
        yc_mcp_session_header(out, hn, session, sizeof session);
        got = yc_mcp_http_reply(body ? body + 4 : out, strlen(body ? body + 4 : out), 1, &tools, h->why, sizeof h->why);
    } else if (out && *out) { yc_snprintf(h->why, sizeof h->why, "%s", out); }
    if (rc != 0) curl_why(rc, h->why, sizeof h->why);
    free(out);
    out = NULL;
    if (got != 1) return;
    char *o2 = NULL;
    post(h, "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}", session, &o2);
    free(o2);
    rc = post(h, "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\"}", session, &out);
    if (rc == 0 && out && http_status_why(out, h->why, sizeof h->why)) h->ok = false;
    else if (rc == 0 && out) {
        const char *body = strstr(out, "\r\n\r\n");
        got = yc_mcp_http_reply(body ? body + 4 : out, strlen(body ? body + 4 : out), 2, &tools, h->why, sizeof h->why);
        h->ok = got == 1;
        h->tools = tools;
    }
    free(out);
}

static void http_after(void *u, bool ran) {
    http_test *h = u;
    if (ran) {
        for (char *c = h->why; *c; c++) if (*c == '\n' || *c == '\r' || *c == '\t') *c = ' ';   /* (the lines it goes into; a message id's mark kept) */
        report(h->name, h->ok, h->tools, h->why);
    }
    remove(h->headers_file);
    remove(h->body_file);
    free(h->url);
    free(h->headers_file);
    free(h->body_file);
    free(h);
}

static void test_http(const yc_mcp_server *srv) {
    http_test *h = calloc(1, sizeof *h);
    if (!h) abort();
    yc_snprintf(h->name, sizeof h->name, "%s", srv->name);
    h->url = expanded(srv->url);
    char *dir = yc_printf("%s/run", CORE.data_dir);
    yc_mkdirs(dir);
    h->headers_file = yc_printf("%s/mcp-test-%s.headers", dir, srv->name);
    h->body_file = yc_printf("%s/mcp-test-%s.json", dir, srv->name);
    free(dir);
    FILE *f = fopen(h->headers_file, "wb");
    if (f) {
#ifndef _WIN32
        chmod(h->headers_file, 0600);   /* its values may be tokens (before they are written) */
#endif
        for (int k = 0; k < srv->nheaders; k++) { char *v = expanded(srv->headers[k]); fprintf(f, "%s\n", v); free(v); }
        fclose(f);
    }
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_NET, .prio = YC_PRIO_VISIBLE, .seconds = 70 }, http_work, http_after, h);
}

void yc_mcp_test(const yc_mcp_server *srv) {
    if (!srv) return;
    yc_mcp_seen_set(srv->name, YC_T("core-mcp-testing"), NULL, 0);
    if (srv->transport == YC_MCP_HTTP) test_http(srv);
    else test_stdio(srv);
}
