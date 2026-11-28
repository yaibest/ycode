/* Driver: Agent Client Protocol, version 1, one agent process per thread.
 *
 * The client advertises no fs or terminal capability, so agents use their own
 * tools. Permission requests become permission items whose token is the
 * JSON-RPC request id; config options arrive in the ACP shape the core uses. */
#include "core/agent/acp.h"
#include "core/core_internal.h"
#include "os/env.h"
#include <stdlib.h>
#include <string.h>

enum { PH_NONE = 0, PH_INIT, PH_SESSION, PH_READY };

typedef struct {
    yc_thread *t;
    yc_rpc *rpc;
    int phase;
    int64_t init_id, session_req, prompt_id, config_req;
    char *pending;          /* prompt waiting for the session */
    yc_files *pending_files;
    bool can_load, can_resume, replaying, images;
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
    char *detail = yc_jwrite(yyjson_obj_get(tc, "rawInput"));
    yc_ev_permission(t, title, detail, options, id_json);
    free(options);
    free(detail);
}

/* text, then each file: an image block when the agent takes images, else a resource link */
static void add_files(acp_sess *s, yyjson_mut_doc *d, yyjson_mut_val *arr, const yc_files *files) {
    for (int i = 0; files && i < files->n; i++) {
        const char *path = files->paths[i];
        char *b64 = s->images ? yc_image_base64(path) : NULL;
        yyjson_mut_val *blk = yyjson_mut_obj(d);
        if (b64) {
            yyjson_mut_obj_add_str(d, blk, "type", "image");
            yyjson_mut_obj_add_str(d, blk, "mimeType", yc_image_mime(path));
            yyjson_mut_obj_add_strcpy(d, blk, "data", b64);
            free(b64);
        } else {
            char *uri = yc_printf("file://%s", path);
            yyjson_mut_obj_add_str(d, blk, "type", "resource_link");
            yyjson_mut_obj_add_strcpy(d, blk, "uri", uri);
            yyjson_mut_obj_add_strcpy(d, blk, "name", yc_basename(path));
            free(uri);
        }
        yyjson_mut_arr_append(arr, blk);
    }
}

static void send_prompt(yc_thread *t, const char *text, const yc_files *files) {
    acp_sess *s = sess(t);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *p = yyjson_mut_obj(d);
    yyjson_mut_obj_add_strcpy(d, p, "sessionId", t->session);
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    yyjson_mut_val *blk = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, blk, "type", "text");
    yyjson_mut_obj_add_strcpy(d, blk, "text", text);
    yyjson_mut_arr_append(arr, blk);
    add_files(s, d, arr, files);
    yyjson_mut_obj_add_val(d, p, "prompt", arr);
    s->prompt_id = yc_rpc_request(s->rpc, "session/prompt", d, p);
    yc_ev_turn_started(t);
}

static void open_session(yc_thread *t) {
    acp_sess *s = sess(t);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *p = yyjson_mut_obj(d);
    yyjson_mut_obj_add_strcpy(d, p, "cwd", yc_thread_cwd(t));
    yyjson_mut_obj_add_val(d, p, "mcpServers", yyjson_mut_arr(d));
    const char *method = "session/new";
    if (t->session && s->can_resume) method = "session/resume";
    else if (t->session && s->can_load) { method = "session/load"; s->replaying = true; }   /* history is already ours */
    if (strcmp(method, "session/new")) yyjson_mut_obj_add_strcpy(d, p, "sessionId", t->session);
    s->phase = PH_SESSION;
    s->session_req = yc_rpc_request(s->rpc, method, d, p);
}

static void take_config(yc_thread *t, yyjson_val *result) {
    yyjson_val *opts = yyjson_obj_get(result, "configOptions");
    if (!yyjson_is_arr(opts)) return;
    char *c = yyjson_val_write(opts, 0, NULL);
    yc_ev_config(t, c);
    free(c);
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
        open_session(t);
    } else if (id == s->session_req) {
        s->session_req = 0;
        s->replaying = false;
        if (error) {
            if (t->session) {   /* the stored session is gone: start a new one */
                free(t->session);
                t->session = NULL;
                yc_add_note(t, IT_INFO, YC_T("core-session-reopen-failed"));
                open_session(t);
                return;
            }
            yc_ev_turn_ended(t, NULL, emsg ? emsg : YC_T("core-session-failed"));
            return;
        }
        yc_ev_session(t, yc_jstr(result, "sessionId"));
        s->phase = PH_READY;   /* before the options: a draft's choices are set as they are reported (yc_ev_config) */
        take_config(t, result);
        if (s->pending) {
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
        if (error) yc_ev_turn_ended(t, NULL, emsg ? emsg : YC_T("core-prompt-failed"));
        else yc_ev_turn_ended(t, yc_jstr(result, "stopReason"), NULL);
    } else if (id == s->config_req) {
        s->config_req = 0;
        if (error) yc_toast(emsg ? emsg : YC_T("core-setting-rejected"), 2);
        else take_config(t, result);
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
    free(s->pending);
    yc_files_free(s->pending_files);
    free(s);
}

static void on_agent_exit(yc_rpc *r, int64_t status, const char *tail, void *u) {
    yc_thread *t = u;
    if (!t) return;   /* shut down on purpose */
    acp_sess *s = sess(t);
    t->drv = NULL;
    bool was_busy = t->status == TH_RUNNING || t->status == TH_STARTING;
    free_sess(s);
    if (CORE.quitting || !was_busy) return;
    char code[24], *more = tail && *tail ? yc_printf("\n\n%s", tail) : NULL;
    snprintf(code, sizeof code, "%lld", (long long)status);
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
    s->init_id = yc_rpc_request(s->rpc, "initialize", d, p);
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
    s->config_req = yc_rpc_request(s->rpc, "session/set_config_option", d, p);
}

static void drv_shutdown(yc_thread *t) {
    acp_sess *s = sess(t);
    if (!s) return;
    t->drv = NULL;
    yc_rpc_set_user(s->rpc, NULL);
    yc_rpc_kill(s->rpc);
    free_sess(s);
}

/* ACP v1 has no stable way to rewind a conversation */
static bool drv_can_rollback(yc_thread *t) { return false; }
static bool drv_rollback(yc_thread *t, int keep) { return false; }

const yc_driver YC_DRIVER_ACP = {
    "acp", drv_prompt, drv_cancel, drv_answer, drv_set_config, drv_shutdown, drv_can_rollback, drv_rollback,
};
