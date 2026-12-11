/* Driver: Agent Client Protocol, version 1, one agent process per thread.
 *
 * The client advertises no fs or terminal capability, so agents use their own
 * tools. Permission requests become permission items whose token is the
 * JSON-RPC request id; config options arrive in the ACP shape the core uses. */
#include "core/agent/acp.h"
#include "core/agent/acp_meta.h"
#include "core/mcp/mcp.h"
#include "core/core_internal.h"
#include "core/agent/tooldetail.h"
#include "os/env.h"
#include <stdlib.h>
#include <string.h>

enum { PH_NONE = 0, PH_INIT, PH_SESSION, PH_READY };

/* J59: option requests at once; one more waits in want_config for the next report (apply_wanted sets it then). Each is
 * owed an answer in ACP_CFG_SECS (G5: else the agent is ended, its turn with the reason) */
#define ACP_CFG_INFLIGHT 8
#define ACP_CFG_SECS 30

typedef struct {
    yc_thread *t;
    yc_rpc *rpc;
    int phase;
    int64_t init_id, session_req, prompt_id;
    int64_t cfg_req[ACP_CFG_INFLIGHT];   /* J59: session/set_config_option requests in flight, one id each (0 a free place) */
    int ncfg;
    char *pending;          /* prompt waiting for the session, then for the options asked as it opened (J59) */
    char *auth;             /* G6: the ways it says one logs in (initialize's authMethods' names), NULL none */
    yc_files *pending_files;
    bool can_load, can_resume, replaying, images, mcp_http;   /* mcp_http: it takes HTTP MCP servers (F6) */
    bool fresh;            /* batch 8: a new session (session/new): its first message carries the role's background */
    bool can_steer;        /* batch 15 AM5: initialize said it takes a prompt while a turn runs (acp_meta.c's AM_STEER, omp's) */
    int64_t handover;      /* a prompt steered in: the turn's request from when the running one ends "cancelled" (0 none) */
    char *steer_text;      /* its text: refused, the core queues it (yc_ev_steer_failed) */
} acp_sess;

static acp_sess *sess(yc_thread *t) { return t->drv; }

static int tool_status(const char *s) {
    if (!s) return -1;
    if (!strcmp(s, "pending")) return TS_PENDING;
    if (!strcmp(s, "in_progress")) return TS_RUNNING;
    if (!strcmp(s, "completed")) return TS_DONE;
    if (!strcmp(s, "failed")) return TS_FAILED;
    return -1;
}

/* text of a tool call's content: text blocks joined, diffs and terminals summarized */
static char *content_text(yyjson_val *content) {
    if (!yyjson_is_arr(content)) return NULL;
    yc_buf b = { 0 };
    size_t i, n;
    yyjson_val *c;
    yyjson_arr_foreach(content, i, n, c) {
        const char *type = yc_jstr(c, "type");
        const char *piece = NULL;
        char *owned = NULL;
        if (!type) piece = yc_jstr(c, "text");
        else if (!strcmp(type, "content")) piece = yc_jstr(yyjson_obj_get(c, "content"), "text");
        else if (!strcmp(type, "text")) piece = yc_jstr(c, "text");
        else if (!strcmp(type, "diff")) piece = owned = yc_printf("Edited %s", yc_jstr(c, "path") ? yc_jstr(c, "path") : "a file");
        else if (!strcmp(type, "terminal")) piece = "(terminal output)";
        if (piece) { if (b.len) yc_buf_puts(&b, "\n"); yc_buf_puts(&b, piece); }
        free(owned);
    }
    return b.p ? yc_buf_take(&b) : NULL;
}

static void on_update(yc_thread *t, yyjson_val *params) {
    yyjson_val *u = yyjson_obj_get(params, "update");
    const char *kind = yc_jstr(u, "sessionUpdate");
    if (!kind || sess(t)->replaying) return;
    if (!strcmp(kind, "agent_message_chunk") || !strcmp(kind, "agent_thought_chunk")) {
        const char *text = yc_jstr(yyjson_obj_get(u, "content"), "text");
        if (text) yc_ev_text(t, kind[6] == 't', yc_jstr(u, "messageId"), text, strlen(text));
    } else if (!strcmp(kind, "tool_call") || !strcmp(kind, "tool_call_update")) {
        char *input = yc_jwrite(yyjson_obj_get(u, "rawInput"));
        char *output = content_text(yyjson_obj_get(u, "content"));
        if (!output) {
            yyjson_val *raw = yyjson_obj_get(u, "rawOutput");
            output = content_text(yyjson_obj_get(raw, "content"));
            if (!output && raw) output = yc_jwrite(raw);
        }
        yc_ev_tool(t, yc_jstr(u, "toolCallId"), yc_jstr(u, "title"), yc_jstr(u, "kind"), tool_status(yc_jstr(u, "status")), input, output);
        /* G11: ACP has no turn the agent begins itself, but an agent may still report a tool after its prompt's answer
         * (one it left running): that row goes on past the turns, until its own end */
        int st = tool_status(yc_jstr(u, "status"));
        if ((st == TS_RUNNING || st == TS_PENDING) && t->status != TH_RUNNING && t->status != TH_STARTING)
            yc_ev_tool_runs_on(t, yc_jstr(u, "toolCallId"));
        char *det = yc_detail_acp(u, yc_thread_cwd(t));
        yc_ev_tool_detail(t, yc_jstr(u, "toolCallId"), det);
        free(det);
        free(input);
        free(output);
    } else if (!strcmp(kind, "plan")) {
        char *entries = yc_jwrite(yyjson_obj_get(u, "entries"));
        yc_ev_plan(t, entries);
        free(entries);
    } else if (!strcmp(kind, "config_option_update")) {
        char *c = yyjson_val_write(yyjson_obj_get(u, "configOptions"), 0, NULL);
        yc_ev_config(t, c);
        free(c);
    } else if (!strcmp(kind, "usage_update")) {
        yyjson_val *cost = yyjson_obj_get(u, "cost");
        char *ctext = cost ? yc_printf("%.2f %s", yyjson_get_num(yyjson_obj_get(cost, "amount")), yc_jstr(cost, "currency") ? yc_jstr(cost, "currency") : "") : NULL;
        yc_ev_usage(t, yc_jcount(yyjson_get_num(yyjson_obj_get(u, "used"))), yc_jcount(yyjson_get_num(yyjson_obj_get(u, "size"))), ctext);
        free(ctext);
    } else if (!strcmp(kind, "available_commands_update")) {   /* [{name, description, input: {hint}}] as yc_cmd_add's */
        yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
        yyjson_mut_val *arr = yyjson_mut_arr(d);
        size_t i, n;
        yyjson_val *c;
        yyjson_arr_foreach(yyjson_obj_get(u, "availableCommands"), i, n, c)
            yc_cmd_add(d, arr, yc_jstr(c, "name"), yc_jstr(c, "description"), yc_jstr(yyjson_obj_get(c, "input"), "hint"), "builtin");
        yyjson_mut_doc_set_root(d, arr);
        char *cmds = yyjson_mut_write(d, 0, NULL);
        yyjson_mut_doc_free(d);
        yc_ev_commands(t, cmds);
        free(cmds);
    } else if (!strcmp(kind, "session_info_update")) {
        yc_ev_title(t, yc_jstr(u, "title"));
    }
}

static void on_permission(yc_thread *t, const char *id_json, yyjson_val *params) {
    yyjson_val *tc = yyjson_obj_get(params, "toolCall");
    const char *title = yc_jstr(tc, "title");
    if (!title) {
        const char *tid = yc_jstr(tc, "toolCallId");
        for (int i = t->nitems - 1; i >= 0 && tid; i--)
            if (t->items[i].kind == IT_TOOL && t->items[i].tool_id && !strcmp(t->items[i].tool_id, tid)) { title = t->items[i].title; break; }
    }
    char *options = yyjson_val_write(yyjson_obj_get(params, "options"), 0, NULL);
    char *input = yc_jwrite(yyjson_obj_get(tc, "rawInput"));
    /* batch 15 AM4: why it came to the person (agy's own review escalated it): the card's reason, the input after it */
    char *why = yc_acp_review_text(yc_acp_meta(AM_REVIEW, AMW_PERMISSION, params));
    char *detail = why ? yc_printf("%s\n\n%s", why, input ? input : "") : input;
    yc_ev_permission(t, title, detail, options, id_json);
    free(options);
    if (detail != input) free(detail);
    free(input);
    free(why);
}

/* text, then each file: an image block when the agent takes images, else a resource link */
static void add_files(acp_sess *s, yyjson_mut_doc *d, yyjson_mut_val *arr, const yc_files *files) {
    for (int i = 0; files && i < files->n; i++) {
        const char *path = files->paths[i];
        const char *b64 = s->images ? yc_files_b64(files, i) : NULL;   /* made on the pool (C3) */
        const char *label = yc_files_label(files, i);
        if (label) {   /* its name in the text, just before it */
            yyjson_mut_val *lb = yyjson_mut_obj(d);
            yyjson_mut_obj_add_str(d, lb, "type", "text");
            yyjson_mut_obj_add_strcpy(d, lb, "text", label);
            yyjson_mut_arr_append(arr, lb);
        }
        yyjson_mut_val *blk = yyjson_mut_obj(d);
        if (b64) {
            yyjson_mut_obj_add_str(d, blk, "type", "image");
            yyjson_mut_obj_add_str(d, blk, "mimeType", yc_image_mime(path));
            yyjson_mut_obj_add_strcpy(d, blk, "data", b64);
        } else {
            char *uri = yc_file_url(path);
            yyjson_mut_obj_add_str(d, blk, "type", "resource_link");
            yyjson_mut_obj_add_strcpy(d, blk, "uri", uri);
            yyjson_mut_obj_add_strcpy(d, blk, "name", yc_basename(path));
            free(uri);
        }
        yyjson_mut_arr_append(arr, blk);
    }
}

static int64_t prompt_request(yc_thread *t, const char *text, const yc_files *files);

static void send_prompt(yc_thread *t, const char *text, const yc_files *files) {
    sess(t)->prompt_id = prompt_request(t, text, files);
    yc_ev_turn_started(t);
}

/* a session/prompt with text and files; its id */
static int64_t prompt_request(yc_thread *t, const char *text, const yc_files *files) {
    acp_sess *s = sess(t);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *p = yyjson_mut_obj(d);
    yyjson_mut_obj_add_strcpy(d, p, "sessionId", t->session);
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    yyjson_mut_val *blk = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, blk, "type", "text");
    /* ACP has no system prompt: a role's background goes before a new session's first message (J2) */
    char *with_role = s->fresh ? yc_role_preamble(t, text) : NULL;
    s->fresh = false;
    yyjson_mut_obj_add_strcpy(d, blk, "text", with_role ? with_role : text);
    free(with_role);
    if (files && files->labels) { add_files(s, d, arr, files); yyjson_mut_arr_append(arr, blk); }   /* named pictures first, then the text */
    else { yyjson_mut_arr_append(arr, blk); add_files(s, d, arr, files); }
    yyjson_mut_obj_add_val(d, p, "prompt", arr);
    return yc_rpc_request(s->rpc, "session/prompt", d, p);
}

static void open_session(yc_thread *t) {
    acp_sess *s = sess(t);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *p = yyjson_mut_obj(d);
    yyjson_mut_obj_add_strcpy(d, p, "cwd", yc_thread_cwd(t));
    /* F6: ycode's own MCP service (core/mcp/mcp.c: other threads' tools), as an HTTP server with this thread's token, to an
     * agent that said it takes HTTP ones (agentCapabilities.mcpCapabilities.http); none to any other */
    yyjson_mut_val *servers = yyjson_mut_arr(d);
    const char *token = s->mcp_http && yc_mcp_port() && yc_setting_bool("agents.ycodeTools", true) ? yc_mcp_token(t->id) : NULL;
    if (token) {
        yyjson_mut_val *srv = yyjson_mut_arr_add_obj(d, servers);
        char *url = yc_printf("http://127.0.0.1:%d/mcp", yc_mcp_port()), *auth = yc_printf("Bearer %s", token);
        yyjson_mut_obj_add_str(d, srv, "type", "http");
        yyjson_mut_obj_add_str(d, srv, "name", "ycode");
        yyjson_mut_obj_add_strcpy(d, srv, "url", url);
        yyjson_mut_val *hs = yyjson_mut_arr(d), *h = yyjson_mut_arr_add_obj(d, hs);
        yyjson_mut_obj_add_str(d, h, "name", "Authorization");
        yyjson_mut_obj_add_strcpy(d, h, "value", auth);
        yyjson_mut_obj_add_val(d, srv, "headers", hs);
        free(url);
        free(auth);
    }
    yc_mcp_lib_acp(t, d, servers, s->mcp_http);   /* batch 8 J41: ycode's library (its role's whitelist) */
    yyjson_mut_obj_add_val(d, p, "mcpServers", servers);
    const char *method = "session/new";
    if (t->session && s->can_resume) method = "session/resume";
    else if (t->session && s->can_load) { method = "session/load"; s->replaying = true; }   /* history is already ours */
    if (strcmp(method, "session/new")) yyjson_mut_obj_add_strcpy(d, p, "sessionId", t->session);
    s->fresh = !strcmp(method, "session/new");
    s->phase = PH_SESSION;
    s->session_req = yc_rpc_request_by(s->rpc, method, d, p, 60);   /* G5: a session that never opens ends the agent */
}

static void take_config(yc_thread *t, yyjson_val *result) {
    yyjson_val *opts = yyjson_obj_get(result, "configOptions");
    if (!yyjson_is_arr(opts)) return;
    char *c = yyjson_val_write(opts, 0, NULL);
    yc_ev_config(t, c);
    free(c);
}

/* J59: an option request's answer: off the list */
static bool cfg_answered(acp_sess *s, int64_t id) {
    for (int i = 0; id && i < ACP_CFG_INFLIGHT; i++)
        if (s->cfg_req[i] == id) { s->cfg_req[i] = 0; s->ncfg--; return true; }
    return false;
}

/* J59: the first message, held while the options asked as the session opened were set: sent now */
static void send_held(yc_thread *t) {
    acp_sess *s = sess(t);
    if (!s || !s->pending || s->phase != PH_READY || s->ncfg) return;
    char *p = s->pending;
    yc_files *f = s->pending_files;
    s->pending = NULL;
    s->pending_files = NULL;
    send_prompt(t, p, f);
    free(p);
    yc_files_free(f);
}

static void on_response(yc_thread *t, int64_t id, yyjson_val *msg) {
    acp_sess *s = sess(t);
    yyjson_val *result = yyjson_obj_get(msg, "result");
    yyjson_val *error = yyjson_obj_get(msg, "error");
    const char *emsg = error ? yc_jstr(error, "message") : NULL;
    if (id == s->init_id) {
        s->init_id = 0;
        if (error) { yc_ev_turn_ended(t, NULL, emsg ? emsg : YC_T("core-agent-init-refused")); yc_rpc_kill(s->rpc); return; }
        yyjson_val *caps = yyjson_obj_get(result, "agentCapabilities");
        s->can_load = yyjson_get_bool(yyjson_obj_get(caps, "loadSession"));
        s->can_resume = yyjson_obj_get(yyjson_obj_get(caps, "sessionCapabilities"), "resume") != NULL;
        s->images = yyjson_get_bool(yyjson_obj_get(yyjson_obj_get(caps, "promptCapabilities"), "image"));
        s->mcp_http = yyjson_get_bool(yyjson_obj_get(yyjson_obj_get(caps, "mcpCapabilities"), "http"));   /* F6 */
        s->can_steer = yyjson_is_true(yc_acp_meta(AM_STEER, AMW_INIT, result));   /* batch 15 AM5 */
        yc_buf ab = { 0 };   /* G6: what it says to log in with, for when it refuses the session */
        size_t ai, an;
        yyjson_val *am;
        yyjson_arr_foreach(yyjson_obj_get(result, "authMethods"), ai, an, am) {
            const char *nm = yc_jstr(am, "name") ? yc_jstr(am, "name") : yc_jstr(am, "id");
            if (!nm || ab.len > 400) continue;
            if (ab.len) yc_buf_puts(&ab, ", ");
            yc_buf_puts(&ab, nm);
            if (yc_jstr(am, "description")) { yc_buf_puts(&ab, " ("); yc_buf_puts(&ab, yc_jstr(am, "description")); yc_buf_puts(&ab, ")"); }
        }
        free(s->auth);
        s->auth = ab.len ? yc_buf_take(&ab) : NULL;
        yc_buf_free(&ab);
        open_session(t);
    } else if (id == s->session_req) {
        s->session_req = 0;
        s->replaying = false;
        if (error) {
            if (t->session) {   /* the stored session is gone: a new one, told the conversation so far (G3) */
                char *text = yc_session_lost(t, YC_T("core-session-reopen-failed"));
                if (s->pending) { free(s->pending); s->pending = text; } else free(text);   /* no message waiting: nothing to send */
                open_session(t);
                return;
            }
            /* G6: the agent ends with it (its next message starts it again, not waiting for a session that never comes);
             * one that wants a login first says how */
            int64_t code = yyjson_get_sint(yyjson_obj_get(error, "code"));
            char *why = code == -32000 && s->auth ? yc_t("core-acp-login-first", s->auth, NULL) : NULL;
            yc_ev_turn_ended(t, NULL, why ? why : emsg ? emsg : YC_T("core-session-failed"));
            free(why);
            yc_rpc_kill(s->rpc);
            return;
        }
        yc_ev_session(t, yc_jstr(result, "sessionId"));
        s->phase = PH_READY;   /* before the options: a draft's choices are set as they are reported (yc_ev_config) */
        take_config(t, result);
        if (s->pending && s->ncfg > 0) {}   /* J59: the first message after the options it was asked to set (send_held) */
        else if (s->pending) {
            char *p = s->pending;
            yc_files *f = s->pending_files;
            s->pending = NULL;
            s->pending_files = NULL;
            send_prompt(t, p, f);
            free(p);
            yc_files_free(f);
        } else {
            yc_ev_ready(t);
        }
    } else if (id == s->prompt_id) {
        s->prompt_id = 0;
        yyjson_val *u = yyjson_obj_get(result, "usage");   /* J54: the prompt's (omp says it; ACP's draft "usage") */
        if (u) {
            yc_spent sp = YC_SPENT_NONE;
            sp.in = (int64_t)yyjson_get_num(yyjson_obj_get(u, "inputTokens"));
            sp.out = (int64_t)yyjson_get_num(yyjson_obj_get(u, "outputTokens"));
            sp.cache_read = (int64_t)yyjson_get_num(yyjson_obj_get(u, "cachedReadTokens"));
            sp.cache_write = (int64_t)yyjson_get_num(yyjson_obj_get(u, "cachedWriteTokens"));
            if (sp.in >= 0 && sp.out >= 0 && sp.cache_read >= 0 && sp.cache_write >= 0) yc_ev_spent(t, &sp);
        }
        /* AM5 (omp 19.4.8, checked 12-11): a prompt steered in ends the running request "cancelled" and carries the turn on:
         * its request is the turn's from here. A stop meanwhile ends both "cancelled": the turn then ends with the second */
        const char *stop = yc_jstr(result, "stopReason");
        if (s->handover && !error && stop && !strcmp(stop, "cancelled")) {
            s->prompt_id = s->handover;
            s->handover = 0;
            free(s->steer_text);
            s->steer_text = NULL;
            return;
        }
        if (error) yc_ev_turn_ended(t, NULL, emsg ? emsg : YC_T("core-prompt-failed"));
        else yc_ev_turn_ended(t, stop, NULL);
        if (s->handover && t->drv == s) {   /* the turn ended as the message went in: a turn of its own (G11), unless the
                                             * core sent its next queued message just now (that one is the turn then) */
            if (!s->prompt_id) { s->prompt_id = s->handover; yc_ev_turn_unasked(t); }
            s->handover = 0;
            free(s->steer_text);
            s->steer_text = NULL;
        }
    } else if (s->handover && id == s->handover) {   /* answered before it took the turn over: refused, queued */
        s->handover = 0;
        if (error && s->steer_text) yc_ev_steer_failed(t, s->steer_text);
        free(s->steer_text);
        s->steer_text = NULL;
    } else if (cfg_answered(s, id)) {   /* J59: each its own; refused, said (not asked again: apply_wanted took it) */
        if (error) yc_toast(emsg ? emsg : YC_T("core-setting-rejected"), 2);
        else take_config(t, result);
        if (!s->ncfg) send_held(t);
    }
}

static void on_message(yc_rpc *r, yyjson_val *msg, void *u) {
    yc_thread *t = u;
    if (!t) return;
    yyjson_val *idv = yyjson_obj_get(msg, "id");
    const char *method = yc_jstr(msg, "method");
    if (method && idv) {   /* a request from the agent */
        char *id_json = yyjson_val_write(idv, 0, NULL);
        if (!strcmp(method, "session/request_permission")) on_permission(t, id_json, yyjson_obj_get(msg, "params"));
        else yc_rpc_respond_error(r, id_json, -32601, "Method not supported by this client");
        free(id_json);
    } else if (method) {
        if (!strcmp(method, "session/update")) on_update(t, yyjson_obj_get(msg, "params"));
    } else if (idv && yyjson_is_int(idv)) {
        on_response(t, yyjson_get_int(idv), msg);
    }
}

static void free_sess(acp_sess *s) {
    free(s->steer_text);
    free(s->auth);
    free(s->pending);
    yc_files_free(s->pending_files);
    free(s);
}

static void on_agent_exit(yc_rpc *r, int64_t status, const char *tail, void *u) {
    yc_thread *t = u;
    if (!t) return;   /* shut down on purpose */
    acp_sess *s = sess(t);
    t->drv = NULL;
    yc_config_keep(t);   /* G7: what was in effect, for its next session */
    yc_agent_gone(t);   /* G9 */
    bool was_busy = t->status == TH_RUNNING || t->status == TH_STARTING;
    free_sess(s);
    if (CORE.quitting || !was_busy) return;
    char code[24], *more = tail && *tail ? yc_printf("\n\n%s", tail) : NULL;
    yc_snprintf(code, sizeof code, "%lld", (long long)status);
    char *e = yc_t("core-agent-exited", code, more ? more : "");
    free(more);
    yc_ev_turn_ended(t, NULL, e);
    free(e);
}

static const yc_rpc_handlers RPC = { on_message, on_agent_exit };

static bool start(yc_thread *t) {
    const yc_agent *a = yc_agent_find(t->agent);
    char *err = NULL;
    char **argv = a ? yc_agent_argv(a, &err) : NULL;
    if (!argv) { yc_ev_turn_ended(t, NULL, err ? err : YC_T("core-unknown-agent")); free(err); return false; }
    acp_sess *s = calloc(1, sizeof *s);
    s->t = t;
    t->drv = s;
    char **env = yc_agent_env(a, NULL, &err);   /* a profile's variables; NULL: one it uses is not set (err) */
    s->rpc = env ? yc_rpc_spawn(&CORE.loop, argv, yc_thread_cwd(t), env, &RPC, t, &err) : NULL;
    yc_env_free_list(env);
    yc_argv_free(argv);
    if (!s->rpc) {
        t->drv = NULL;
        free_sess(s);
        yc_ev_turn_ended(t, NULL, err ? err : YC_T("core-agent-start-failed"));
        free(err);
        return false;
    }
    s->phase = PH_INIT;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *p = yyjson_mut_obj(d);
    yyjson_mut_obj_add_int(d, p, "protocolVersion", 1);
    yyjson_mut_val *caps = yyjson_mut_obj(d);
    yyjson_mut_val *fs = yyjson_mut_obj(d);
    yyjson_mut_obj_add_bool(d, fs, "readTextFile", false);
    yyjson_mut_obj_add_bool(d, fs, "writeTextFile", false);
    yyjson_mut_obj_add_val(d, caps, "fs", fs);
    yyjson_mut_obj_add_bool(d, caps, "terminal", false);
    yyjson_mut_obj_add_val(d, p, "clientCapabilities", caps);
    yyjson_mut_val *info = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, info, "name", "ycode");
    yyjson_mut_obj_add_str(d, info, "version", "0.2.0");
    yyjson_mut_obj_add_val(d, p, "clientInfo", info);
    s->init_id = yc_rpc_request_by(s->rpc, "initialize", d, p, 30);   /* G5 */
    return true;
}

/* ---- the driver interface ---- */

static void drv_prompt(yc_thread *t, const char *text, const yc_files *files) {
    if (t->drv && sess(t)->phase == PH_READY) { send_prompt(t, text, files); return; }
    if (!t->drv && !start(t)) return;
    yc_replace(&sess(t)->pending, text);
    yc_files_free(sess(t)->pending_files);
    sess(t)->pending_files = yc_files_copy(files);
}

static void drv_answer(yc_thread *t, yc_item *it, const char *option) {
    acp_sess *s = sess(t);
    if (!s || !it->token) return;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *res = yyjson_mut_obj(d);
    yyjson_mut_val *out = yyjson_mut_obj(d);
    if (option) {
        yyjson_mut_obj_add_str(d, out, "outcome", "selected");
        yyjson_mut_obj_add_strcpy(d, out, "optionId", option);
    } else {
        yyjson_mut_obj_add_str(d, out, "outcome", "cancelled");
    }
    yyjson_mut_obj_add_val(d, res, "outcome", out);
    yc_rpc_respond(s->rpc, it->token, d, res);
}

static void drv_cancel(yc_thread *t) {
    acp_sess *s = sess(t);
    if (!s || !t->session) return;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *p = yyjson_mut_obj(d);
    yyjson_mut_obj_add_strcpy(d, p, "sessionId", t->session);
    yc_rpc_notify(s->rpc, "session/cancel", d, p);
}

static void drv_set_config(yc_thread *t, const char *cid, const char *value) {
    acp_sess *s = sess(t);
    if (!s || s->phase != PH_READY) { yc_want_put(t, cid, value); return; }   /* set once it reports its options */
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *p = yyjson_mut_obj(d);
    yyjson_mut_obj_add_strcpy(d, p, "sessionId", t->session);
    yyjson_mut_obj_add_strcpy(d, p, "configId", cid);
    yyjson_mut_obj_add_strcpy(d, p, "value", value);
    int k = 0;
    while (k < ACP_CFG_INFLIGHT && s->cfg_req[k]) k++;
    if (k == ACP_CFG_INFLIGHT) { yyjson_mut_doc_free(d); yc_want_put(t, cid, value); return; }   /* full: set at the next report */
    s->cfg_req[k] = yc_rpc_request_by(s->rpc, "session/set_config_option", d, p, ACP_CFG_SECS);
    if (s->cfg_req[k]) s->ncfg++;
}

static void drv_shutdown(yc_thread *t) {
    acp_sess *s = sess(t);
    if (!s) return;
    t->drv = NULL;
    yc_rpc_set_user(s->rpc, NULL);
    yc_rpc_kill(s->rpc);
    free_sess(s);
}

/* batch 15 AM5: a prompt into the running turn, for an agent that said it takes one (AM_STEER); none other: the core queues it */
static bool drv_steer(yc_thread *t, const char *text, const yc_files *files) {
    acp_sess *s = sess(t);
    if (!s || !s->can_steer || s->phase != PH_READY || !s->prompt_id || s->handover) return false;
    s->handover = prompt_request(t, text, files);
    yc_replace(&s->steer_text, text);
    return s->handover != 0;
}

bool yc_acp_can_steer(const yc_thread *t) {
    const acp_sess *s = t && t->driver == &YC_DRIVER_ACP ? t->drv : NULL;
    return s && s->can_steer;
}

/* ACP v1 has no stable way to rewind a conversation */
static bool drv_can_rollback(yc_thread *t) { return false; }
static int drv_rollback(yc_thread *t, int keep) { (void)t; (void)keep; return YC_ROLLBACK_FAILED; }

const yc_driver YC_DRIVER_ACP = {
    "acp", drv_prompt, drv_cancel, drv_answer, drv_set_config, drv_shutdown, drv_can_rollback, drv_rollback, drv_steer, NULL, NULL,
};

/* J12: whether this thread's ACP agent takes ycode's MCP service over HTTP (F6); not known before its session: yes */
bool yc_acp_takes_mcp(const yc_thread *t) {
    const acp_sess *s = t && t->driver && !strcmp(t->driver->id, "acp") ? t->drv : NULL;
    return !s || s->phase < PH_SESSION || s->mcp_http;
}
