/* J45: an MCP server's OAuth login, done by the CLI that keeps the credentials (ycode never sees or stores them,
 * CLAUDE.md). Codex: its app-server started for the while in the agent's environment: initialize, then
 * mcpServer/oauth/login {name}; the authorizationUrl goes to the MCP page, where the person opens it themselves (the
 * window does not open it); mcpServer/oauthLogin/completed ends it (success, or its error said), the app-server then
 * ended. One login at a time (a new one ends the last); one not finished in OAUTH_SECONDS is ended. Claude: no flow its
 * stream-json drives: the page says to log in with /mcp in claude in a terminal (mcpview.c).
 * State for the page: yc_mcp_oauth_line, a "#login" line of RK_MCP's extra. */
#include "core/core_internal.h"
#include "rpc/acp.h"
#include "core/res.h"
#include "os/env.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>

#define OAUTH_SECONDS 600   /* a login not finished by then: ended, said */

static struct {
    ya_rpc *rpc;
    char *agent, *name, *url, *error;
    int state;               /* YA_MCP_LOGIN_* (msg.h) */
    int64_t init_id, login_id;
    uv_timer_t timer;
    bool timer_made;
} OA;

static void changed(void) { yc_res_invalidate_kind(RK_MCP); }

static void end_rpc(void) {
    if (OA.timer_made) uv_timer_stop(&OA.timer);
    if (OA.rpc) { ya_rpc_set_user(OA.rpc, NULL); ya_rpc_kill(OA.rpc); OA.rpc = NULL; }
}

static void fail(const char *why) {
    OA.state = YC_MCP_LOGIN_FAILED;
    yb_replace(&OA.error, why);
    free(OA.url); OA.url = NULL;
    end_rpc();
    changed();
}

static void on_timeout(uv_timer_t *t) { (void)t; if (OA.state == YC_MCP_LOGIN_WAITING || OA.state == YC_MCP_LOGIN_STARTING) fail(YC_T("core-mcp-login-timeout")); }

static void on_message(ya_rpc *r, yyjson_val *msg, void *u) {
    (void)r;
    if (!u) return;
    const char *method = ya_jstr(msg, "method");
    if (method && !strcmp(method, "mcpServer/oauthLogin/completed")) {   /* the browser's part done */
        yyjson_val *p = yyjson_obj_get(msg, "params");
        const char *nm = ya_jstr(p, "name");
        if (nm && OA.name && strcmp(nm, OA.name)) return;   /* (another's) */
        if (yyjson_get_bool(yyjson_obj_get(p, "success"))) {
            OA.state = YC_MCP_LOGIN_DONE;
            free(OA.url); OA.url = NULL;
            free(OA.error); OA.error = NULL;
            end_rpc();
            changed();
        } else fail(ya_jstr(p, "error") ? ya_jstr(p, "error") : YC_T("core-mcp-login-failed"));
        return;
    }
    yyjson_val *idv = yyjson_obj_get(msg, "id");
    if (!idv || method) return;   /* a request or another notification: not ours */
    int64_t id = yyjson_get_sint(idv);
    yyjson_val *res = yyjson_obj_get(msg, "result"), *err = yyjson_obj_get(msg, "error");
    if (err) { fail(ya_jstr(err, "message") ? ya_jstr(err, "message") : YC_T("core-mcp-login-failed")); return; }
    if (id == OA.init_id) {
        ya_rpc_notify(OA.rpc, "initialized", yyjson_mut_doc_new(NULL), NULL);
        yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
        yyjson_mut_val *p = yyjson_mut_obj(d);
        yyjson_mut_obj_add_strcpy(d, p, "name", OA.name);
        yyjson_mut_obj_add_int(d, p, "timeoutSecs", OAUTH_SECONDS);
        OA.login_id = ya_rpc_request_by(OA.rpc, "mcpServer/oauth/login", d, p, 60);
    } else if (id == OA.login_id) {
        const char *url = ya_jstr(res, "authorizationUrl");
        if (!url || strncmp(url, "http", 4)) { fail(YC_T("core-mcp-login-failed")); return; }
        yb_replace(&OA.url, url);
        OA.state = YC_MCP_LOGIN_WAITING;
        changed();
    }
}

static void on_exit_cb(ya_rpc *r, int64_t status, const char *tail, void *u) {
    (void)r; (void)status;
    if (!u) return;
    OA.rpc = NULL;
    if (OA.state == YC_MCP_LOGIN_STARTING || OA.state == YC_MCP_LOGIN_WAITING) fail(tail && *tail ? tail : YC_T("core-mcp-login-failed"));
}

static const ya_rpc_handlers HANDLERS = { on_message, on_exit_cb, NULL };

void yc_mcp_oauth_start(const char *agent, const char *name) {
    const yc_agent *a = agent ? yc_agent_find(agent) : NULL;
    if (!a || a->driver != &YA_DRIVER_CODEX || !name || !*name) return;
    end_rpc();
    yb_replace(&OA.agent, agent);
    yb_replace(&OA.name, name);
    free(OA.url); OA.url = NULL;
    free(OA.error); OA.error = NULL;
    char *err = NULL;
    char **argv = yc_agent_argv(a, &err);
    char **env = argv ? yc_agent_env(a, NULL, &err) : NULL;
    if (!argv || !env) { yc_argv_free(argv); yb_env_free_list(env); fail(err ? err : YC_T("core-mcp-login-failed")); free(err); return; }
    OA.rpc = ya_rpc_spawn(&CORE.loop, argv, NULL, env, &HANDLERS, &OA, &err);   /* (the user pointer: any non-NULL) */
    yb_env_free_list(env);
    yc_argv_free(argv);
    if (!OA.rpc) { fail(err ? err : YC_T("core-mcp-login-failed")); free(err); return; }
    ya_rpc_keep_rest(OA.rpc);   /* (on Linux the browser it opens may be of its group) */
    ya_rpc_set_bare(OA.rpc, true);
    OA.state = YC_MCP_LOGIN_STARTING;
    if (!OA.timer_made) { uv_timer_init(&CORE.loop, &OA.timer); uv_unref((uv_handle_t *)&OA.timer); OA.timer_made = true; }
    uv_timer_start(&OA.timer, on_timeout, (uint64_t)OAUTH_SECONDS * 1000 + 30000, 0);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *p = yyjson_mut_obj(d), *info = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, info, "name", "ycode");
    yyjson_mut_obj_add_str(d, info, "title", "YCode");   /* (the name stays ycode: an identifier) */
    yyjson_mut_obj_add_str(d, info, "version", "0.2.0");
    yyjson_mut_obj_add_val(d, p, "clientInfo", info);
    OA.init_id = ya_rpc_request_by(OA.rpc, "initialize", d, p, 30);
    changed();
}

void yc_mcp_oauth_cancel(void) {
    if (OA.state != YC_MCP_LOGIN_STARTING && OA.state != YC_MCP_LOGIN_WAITING) return;
    end_rpc();
    OA.state = YC_MCP_LOGIN_NONE;
    free(OA.url); OA.url = NULL;
    changed();
}

void yc_mcp_oauth_stop(void) { end_rpc(); if (OA.timer_made) { uv_close((uv_handle_t *)&OA.timer, NULL); OA.timer_made = false; } }   /* at shutdown */

/* "#login \t name \t state \t url \t error" (no tab or newline in them), NULL: none since start */
char *yc_mcp_oauth_line(void) {
    if (OA.state == YC_MCP_LOGIN_NONE || !OA.name) return NULL;
    char err[300] = "";
    yb_snprintf(err, sizeof err, "%s", OA.error ? OA.error : "");
    for (char *c = err; *c; c++) if (*c == '\t' || *c == '\n' || *c == '\r') *c = ' ';
    const char *url = OA.url && !strpbrk(OA.url, "\t\n") ? OA.url : "";
    return yb_printf("#login\t%s\t%d\t%s\t%s\n", OA.name, OA.state, url, err);
}
