/* Driver: Claude Code over its stream-json control protocol.
 *
 * One `claude` process per thread, kept open across turns. The flags are the
 * ones the official Agent SDKs pass (see research_notes, "Claude Code CLI
 * stream-json control protocol"). The protocol has no public spec, so this
 * reads it leniently: unknown types and fields are ignored.
 *
 * stdout lines:
 *   system/init                session id, tools, model, permission mode
 *   stream_event               partial text and thinking (--include-partial-messages)
 *   assistant                  whole messages: tool_use blocks are taken from here
 *   user                       tool_result blocks
 *   result                     the turn ended
 *   control_request            can_use_tool (a permission prompt), and others we refuse
 *   control_response           answers to our initialize / interrupt / set_* requests
 *   control_cancel_request     a permission prompt is no longer wanted
 * stdin lines: user messages, control_request, control_response. */
#include "core/agent/acp.h"
#include "core/core_internal.h"
#include "core/agent/tooldetail.h"
#include "core/agent/import.h"
#include "core/mcp/mcp.h"
#include "os/env.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    yc_rpc *rpc;
    int next_req;
    char *model, *mode;           /* current choices, for the config options */
    char *effort;                 /* the thinking level in effect (get_settings' applied.effort), NULL not known yet */
    char *models_json;            /* [{value, name, description}] from initialize */
    char *last_assistant_uuid;    /* the turn's resume point */
    char *resume_at;              /* after a rollback: resume the session at this message */
    bool fork;                    /* ... in a new session */
    bool in_turn;
    int context;                  /* tokens in the latest prompt the model saw */
    int window;                   /* its model's context window (the result's modelUsage), 0 not told yet */
    double cost_seen;             /* J54: total_cost_usd as this process last said (it counts from 0 in each process) */
    char *agents[16];             /* the Agent tools whose sub-agent runs (task_started .. task_notification): their row stays
                                   * running when the tool's result comes first (a sub-agent run in the background); past 16, not kept */
    int nagents;
    bool have_commands;           /* the list with descriptions came (initialize, commands_changed): init's names alone not used */
    bool streamed;                /* text or thinking came streamed for the assistant message on its way (else it is taken whole) */
    int64_t limited_until;        /* rate_limit_event said "rejected": its reset (Unix s); a turn failing now hit that limit */
    bool resumed, inited;         /* started with --resume; its system/init came (G3: an exit before it is a session it could not open) */
    yc_files *first_files;        /* the first message's files, sent again to a new session when the stored one could not be opened */
    struct { char id[48]; char *path; int64_t limit; } bg_out[YC_BG_TASKS];   /* F5: a background shell's output file, from its
                                   * tool result; its time limit (its Bash call's timeout, ms; 0 none given) */
    int nbg_out;                  /* (a ring: the oldest replaced past YC_BG_TASKS) */
#define CL_BG_NOTES 8
    struct { char tool[64]; int64_t ms; } bg_lim[CL_BG_NOTES];   /* a Bash run in the background with a timeout, by its tool
                                   * call's id, until the task it became is known (task_started, its result); a ring */
    int nbg_lim;
    struct { char tool[64]; char *cmd; } bg_cmd[CL_BG_NOTES];   /* a Bash run in the background: its command whole, by its tool
                                   * call's id, for the core once the task it became is known (RK_BGCMD); a ring */
    int nbg_cmd;
    char bg_stopping[CL_BG_NOTES][48], bg_agent_stop[CL_BG_NOTES][48];   /* tasks we asked to stop (stop_task), and the ones
                                   * the agent stopped with its own tool (TaskStop, KillShell): how a "killed" one ended; rings */
    int nbg_stopping, nbg_agent_stop;
    char *bg_base;                /* the last list, "id \t kind \t what" a line: sent again with the paths as they come */
    /* a mode or model switch sent (set_permission_mode, set_model) and not answered yet: the value before it, put back
     * when the CLI refuses (the menu shows what is in effect, not what was asked). A ring of CFG_PENDING: past it the
     * oldest is dropped, and a refusal of that one is only told, not undone */
#define CFG_PENDING 4
    struct { int req; char cid; char *prev; } pend[CFG_PENDING];   /* cid 'm' mode, 'o' model, 0 a free slot */
    int npend;
} cl_sess;

/* F5: "Command running in background with ID: <id>. Output is being written to: <path>" (Claude Code's Bash result): kept */
/* a task's entry (its output file, its limit), made when new: the ring's oldest replaced */
static int bg_entry(cl_sess *s, const char *id, size_t n) {
    for (int k = 0; k < YC_BG_TASKS && k < s->nbg_out; k++) if (strlen(s->bg_out[k].id) == n && !memcmp(s->bg_out[k].id, id, n)) return k;
    int k = s->nbg_out++ % YC_BG_TASKS;
    yc_snprintf(s->bg_out[k].id, sizeof s->bg_out[k].id, "%.*s", (int)n, id);
    free(s->bg_out[k].path);
    s->bg_out[k].path = NULL;
    s->bg_out[k].limit = 0;
    return k;
}

static int64_t bg_limit_of_tool(cl_sess *s, const char *tool) {   /* the timeout its Bash call gave, 0 none */
    for (int k = 0; tool && k < CL_BG_NOTES && k < s->nbg_lim; k++) if (!strcmp(s->bg_lim[k].tool, tool)) return s->bg_lim[k].ms;
    return 0;
}

static const char *bg_cmd_of_tool(cl_sess *s, const char *tool) {   /* the command its Bash call ran, NULL not known */
    for (int k = 0; tool && k < CL_BG_NOTES && k < s->nbg_cmd; k++) if (!strcmp(s->bg_cmd[k].tool, tool)) return s->bg_cmd[k].cmd;
    return NULL;
}

static bool bg_noted(char ring[][48], int n, const char *id) {
    for (int k = 0; id && k < CL_BG_NOTES && k < n; k++) if (!strcmp(ring[k], id)) return true;
    return false;
}

static void bg_note_id(char ring[][48], int *n, const char *id) {
    if (!id || !*id || bg_noted(ring, *n, id)) return;
    yc_snprintf(ring[*n % CL_BG_NOTES], 48, "%s", id);
    (*n)++;
}

/* "Command running in background with ID: <id>. Output is being written to: <path>" (Claude Code's Bash result, tool the
 * call's id): its file kept, and its limit */
static void note_bg_output(yc_thread *t, cl_sess *s, const char *out, const char *tool) {
    const char *a = out ? strstr(out, "with ID: ") : NULL, *b = out ? strstr(out, "Output is being written to: ") : NULL;
    if (!a || !b) return;
    a += 9;
    b += 28;
    size_t an = strcspn(a, ". \n"), bn = strcspn(b, "\n");
    while (bn && (b[bn - 1] == ' ' || b[bn - 1] == '.' || b[bn - 1] == '\r')) bn--;
    if (!an || an >= sizeof s->bg_out[0].id || !bn || bn > 1024 || !yc_path_absolute(b)) return;   /* an absolute path (C:\… on Windows) */
    int k = bg_entry(s, a, an);
    free(s->bg_out[k].path);
    s->bg_out[k].path = yc_strndup(b, bn);
    int64_t lim = bg_limit_of_tool(s, tool);
    if (lim) s->bg_out[k].limit = lim;
    const char *cmd = bg_cmd_of_tool(s, tool);
    if (cmd) yc_ev_bg_command(t, s->bg_out[k].id, cmd);   /* the list says its description: this is what it runs */
}

static const char *bg_output(cl_sess *s, const char *id, int64_t *limit) {
    for (int k = 0; k < YC_BG_TASKS && k < s->nbg_out; k++) if (!strcmp(s->bg_out[k].id, id)) { *limit = s->bg_out[k].limit; return s->bg_out[k].path; }
    *limit = 0;
    return NULL;
}

/* the list as the core takes it: "id \t kind \t what \t flags \t output file \t limit"; flags "s": its stop_task control
 * request (Claude Code 2.1.319 has it, the one its own task list uses); limit its Bash call's timeout (ms, 0 none): a
 * background command is killed at it too (seen 2026-12-08: a watcher killed after exactly its 3600000) */
static void emit_bg(yc_thread *t) {
    cl_sess *s = t->drv;
    yc_buf b = { 0 };
    for (const char *line = s->bg_base; line && *line;) {
        const char *end = strchr(line, '\n');
        size_t n = end ? (size_t)(end - line) : strlen(line);
        char id[48];
        yc_snprintf(id, sizeof id, "%.*s", (int)strcspn(line, "\t"), line);
        int64_t limit;
        const char *path = bg_output(s, id, &limit);
        yc_buf_append(&b, line, n);
        yc_buf_puts(&b, "\ts\t");
        if (path) yc_buf_puts(&b, path);
        char lim[32];
        yc_snprintf(lim, sizeof lim, "\t%lld\n", (long long)limit);
        yc_buf_puts(&b, lim);
        line = end ? end + 1 : NULL;
    }
    yc_ev_background(t, b.p);
    yc_buf_free(&b);
}

static cl_sess *sess(yc_thread *t) { return t->drv; }
static void drv_prompt(yc_thread *t, const char *text, const yc_files *files);
static void report_commands(yc_thread *t, yyjson_val *list);

/* ---- writing ---- */

/* its request number ("yc_<n>"), for matching the answer */
static int send_control(cl_sess *s, const char *subtype, const char *key, const char *value) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(d);
    char id[32];
    int reqn = ++s->next_req;
    yc_snprintf(id, sizeof id, "yc_%d", reqn);
    yyjson_mut_obj_add_str(d, root, "type", "control_request");
    yyjson_mut_obj_add_strcpy(d, root, "request_id", id);
    yyjson_mut_val *req = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, req, "subtype", subtype);
    if (key) yyjson_mut_obj_add_strcpy(d, req, key, value);
    yyjson_mut_obj_add_val(d, root, "request", req);
    yyjson_mut_doc_set_root(d, root);
    yc_rpc_send(s->rpc, d);
    return reqn;
}

static void send_control_response(cl_sess *s, const char *request_id, yyjson_mut_doc *d, yyjson_mut_val *response, const char *error) {
    yyjson_mut_val *root = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, root, "type", "control_response");
    yyjson_mut_val *r = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, r, "subtype", error ? "error" : "success");
    yyjson_mut_obj_add_strcpy(d, r, "request_id", request_id);
    if (error) yyjson_mut_obj_add_strcpy(d, r, "error", error);
    else yyjson_mut_obj_add_val(d, r, "response", response ? response : yyjson_mut_obj(d));
    yyjson_mut_obj_add_val(d, root, "response", r);
    yyjson_mut_doc_set_root(d, root);
    yc_rpc_send(s->rpc, d);
}

/* Images go as base64 blocks; other files as @path mentions, which Claude Code reads itself. */
static void send_user(cl_sess *s, const char *text, const yc_files *files) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, root, "type", "user");
    yyjson_mut_val *msg = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, msg, "role", "user");
    yc_buf body = { 0 };
    yc_buf_puts(&body, text);
    yyjson_mut_val *blocks = yyjson_mut_arr(d);
    for (int i = 0; files && i < files->n; i++) {
        const char *b64 = yc_files_b64(files, i);   /* made on the pool (C3) */
        if (!b64) { yc_buf_puts(&body, "\n@"); yc_buf_puts(&body, files->paths[i]); continue; }
        yyjson_mut_val *img = yyjson_mut_obj(d);
        yyjson_mut_obj_add_str(d, img, "type", "image");
        yyjson_mut_val *src = yyjson_mut_obj(d);
        yyjson_mut_obj_add_str(d, src, "type", "base64");
        yyjson_mut_obj_add_str(d, src, "media_type", yc_image_mime(files->paths[i]));
        yyjson_mut_obj_add_strcpy(d, src, "data", b64);
        yyjson_mut_obj_add_val(d, img, "source", src);
        const char *label = yc_files_label(files, i);
        if (label) {   /* its name in the text, just before it (the vision docs' "Image 1:") */
            yyjson_mut_val *lb = yyjson_mut_obj(d);
            yyjson_mut_obj_add_str(d, lb, "type", "text");
            yyjson_mut_obj_add_strcpy(d, lb, "text", label);
            yyjson_mut_arr_append(blocks, lb);
        }
        yyjson_mut_arr_append(blocks, img);
    }
    yyjson_mut_val *tb = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, tb, "type", "text");
    yyjson_mut_obj_add_strcpy(d, tb, "text", body.p);
    if (files && files->labels) yyjson_mut_arr_append(blocks, tb);   /* named pictures first, then the text that names them */
    else yyjson_mut_arr_insert(blocks, tb, 0);
    yc_buf_free(&body);
    yyjson_mut_obj_add_val(d, msg, "content", blocks);
    yyjson_mut_obj_add_val(d, root, "message", msg);
    yyjson_mut_obj_add_null(d, root, "parent_tool_use_id");
    yyjson_mut_obj_add_str(d, root, "session_id", "");
    yyjson_mut_doc_set_root(d, root);
    yc_rpc_send(s->rpc, d);
}

/* ---- config options, in the ACP shape the UI understands ---- */

/* the options as a session with these choices would report them (mode, model, effort NULL: not chosen; an effort is
 * shown only when known and the model has levels): a session's, and the catalog's for a draft (catalog.c). malloc'd JSON */
char *yc_claude_options(const char *models_json, const char *mode, const char *model, const char *effort, bool literal) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    /* modes Claude Code enforces itself */
    static const char *modes[][2] = { { "default", YC_T("core-mode-ask") }, { "acceptEdits", YC_T("core-mode-accept-edits") }, { "plan", YC_T("core-mode-plan") },
                                      { "bypassPermissions", YC_T("core-mode-full-access") } };
    yyjson_mut_val *mo = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, mo, "id", "mode");
    yyjson_mut_obj_add_str(d, mo, "name", YC_T("core-mode"));
    yyjson_mut_obj_add_str(d, mo, "category", "mode");
    yyjson_mut_obj_add_str(d, mo, "type", "select");
    yyjson_mut_obj_add_strcpy(d, mo, "currentValue", mode ? mode : "default");
    yyjson_mut_val *mopts = yyjson_mut_arr(d);
    for (size_t i = 0; i < sizeof modes / sizeof modes[0]; i++) {
        yyjson_mut_val *o = yyjson_mut_obj(d);
        yyjson_mut_obj_add_str(d, o, "value", modes[i][0]);
        yyjson_mut_obj_add_str(d, o, "name", modes[i][1]);
        yyjson_mut_arr_append(mopts, o);
    }
    yyjson_mut_obj_add_val(d, mo, "options", mopts);
    yyjson_mut_arr_append(arr, mo);
    /* models, when initialize listed them */
    yyjson_doc *md = models_json ? yyjson_read(models_json, strlen(models_json), 0) : NULL;
    yyjson_val *ml = yyjson_doc_get_root(md);
    if (yyjson_arr_size(ml)) {
        yyjson_mut_val *m = yyjson_mut_obj(d);
        yyjson_mut_obj_add_str(d, m, "id", "model");
        yyjson_mut_obj_add_str(d, m, "name", YC_T("core-model"));
        yyjson_mut_obj_add_str(d, m, "category", "model");
        yyjson_mut_obj_add_str(d, m, "type", "select");
        /* init names the model resolved ("claude-haiku-5-5"), the list by alias ("haiku"): the entry it
         * resolves to is the current one (an alias of its own before "default"). Not for a provider profile (literal):
         * agents.c points all three aliases at its first model, and the model is its own id, not "opus" */
        const char *current = model ? model : "default";
        size_t i, n;
        yyjson_val *x;
        bool exact = false;
        yyjson_arr_foreach(ml, i, n, x) exact |= yc_jstr(x, "value") && !strcmp(yc_jstr(x, "value"), current);
        if (!exact && !literal) {
            const char *alias = NULL;
            yyjson_arr_foreach(ml, i, n, x) {
                const char *v = yc_jstr(x, "value"), *rm = yc_jstr(x, "resolvedModel");
                if (v && rm && !strcmp(rm, current) && (!alias || !strcmp(alias, "default"))) alias = v;
            }
            if (alias) current = alias;
        }
        yyjson_mut_obj_add_strcpy(d, m, "currentValue", current);
        yyjson_mut_val *opts = yyjson_mut_arr(d);
        bool has_current = false;
        yyjson_arr_foreach(ml, i, n, x) {
            const char *v = yc_jstr(x, "value") ? yc_jstr(x, "value") : yc_jstr(x, "id");
            const char *name = yc_jstr(x, "displayName") ? yc_jstr(x, "displayName") : yc_jstr(x, "name");
            if (!v) continue;
            yyjson_mut_val *o = yyjson_mut_obj(d);
            yyjson_mut_obj_add_strcpy(d, o, "value", v);
            yyjson_mut_obj_add_strcpy(d, o, "name", name ? name : v);
            yyjson_mut_arr_append(opts, o);
            has_current |= !strcmp(current, v);
        }
        if (!has_current) {   /* the session's model may be outside the list */
            yyjson_mut_val *o = yyjson_mut_obj(d);
            yyjson_mut_obj_add_strcpy(d, o, "value", current);
            yyjson_mut_obj_add_strcpy(d, o, "name", current);
            yyjson_mut_arr_append(opts, o);
        }
        yyjson_mut_obj_add_val(d, m, "options", opts);
        yyjson_mut_arr_append(arr, m);
    }
    /* the thinking level, when the current model has levels (initialize's supportedEffortLevels) and the
     * one in effect is known: a model without them shows none (research/ycode-对话页优化设计.html 2, 11) */
    yyjson_val *cur = NULL, *x;
    size_t i, n;
    yyjson_arr_foreach(ml, i, n, x) {
        const char *v = yc_jstr(x, "value"), *rm = yc_jstr(x, "resolvedModel");
        const char *want = model ? model : "default";
        if ((v && !strcmp(v, want)) || (rm && !strcmp(rm, want))) { cur = x; break; }
    }
    yyjson_val *levels = yyjson_obj_get(cur, "supportedEffortLevels");
    if (effort && yyjson_get_bool(yyjson_obj_get(cur, "supportsEffort")) && yyjson_arr_size(levels)) {
        yyjson_mut_val *e = yyjson_mut_obj(d);
        yyjson_mut_obj_add_str(d, e, "id", "thought_level");
        yyjson_mut_obj_add_str(d, e, "name", YC_T("core-thought-level"));
        yyjson_mut_obj_add_str(d, e, "category", "thought_level");
        yyjson_mut_obj_add_str(d, e, "type", "select");
        yyjson_mut_obj_add_strcpy(d, e, "currentValue", effort);
        yyjson_mut_val *eo = yyjson_mut_arr(d);
        yyjson_arr_foreach(levels, i, n, x) {
            if (!yyjson_is_str(x)) continue;
            const char *lv = yyjson_get_str(x), *nm = yc_effort_name(lv);
            yyjson_mut_val *o = yyjson_mut_obj(d);
            yyjson_mut_obj_add_strcpy(d, o, "value", lv);
            yyjson_mut_obj_add_strcpy(d, o, "name", nm ? nm : lv);
            yyjson_mut_arr_append(eo, o);
        }
        yyjson_mut_obj_add_val(d, e, "options", eo);
        yyjson_mut_arr_append(arr, e);
    }
    yyjson_doc_free(md);
    yyjson_mut_doc_set_root(d, arr);
    char *json = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    return json;
}

static void emit_config(yc_thread *t) {
    cl_sess *s = sess(t);
    const yc_agent *a = yc_agent_find(t->agent);
    char *json = yc_claude_options(s->models_json, s->mode, s->model, s->effort, a && a->url && *a->url);
    yc_ev_config(t, json);
    free(json);
}

/* a flag setting changed in the running session (apply_flag_settings: no model call) */
static void send_flag(cl_sess *s, const char *key, const char *value) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(d);
    char id[32];
    yc_snprintf(id, sizeof id, "yc_%d", ++s->next_req);
    yyjson_mut_obj_add_str(d, root, "type", "control_request");
    yyjson_mut_obj_add_strcpy(d, root, "request_id", id);
    yyjson_mut_val *req = yyjson_mut_obj(d), *set = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, req, "subtype", "apply_flag_settings");
    yyjson_mut_obj_add_strcpy(d, set, key, value);
    yyjson_mut_obj_add_val(d, req, "settings", set);
    yyjson_mut_obj_add_val(d, root, "request", req);
    yyjson_mut_doc_set_root(d, root);
    yc_rpc_send(s->rpc, d);
}

/* ---- reading ---- */

/* the tool names' kinds and titles: shared with the import of Claude Code's own session files */
static const char *tool_kind(const char *name) { return yc_claude_tool_kind(name); }
static char *tool_title(yc_thread *t, const char *name, yyjson_val *input) { return yc_claude_tool_title(yc_thread_cwd(t), name, input); }

static char *result_text(yyjson_val *content) {
    if (yyjson_is_str(content)) return yc_strdup(yyjson_get_str(content));
    yc_buf b = { 0 };
    size_t i, n;
    yyjson_val *c;
    yyjson_arr_foreach(content, i, n, c) {
        const char *x = yc_jstr(c, "text");
        if (x) { if (b.len) yc_buf_puts(&b, "\n"); yc_buf_puts(&b, x); }
    }
    return b.p ? yc_buf_take(&b) : NULL;
}

/* G11: the main agent's output with no turn of ours running: a turn the CLI began itself (after a background task
 * ended it reads the news and goes on; a message written as its turn ended gets a turn of its own). Running until
 * its result. (A sub-agent's output, parent_tool_use_id set, is not one: it runs in the background, no turn) */
static void unasked_turn(yc_thread *t) {
    cl_sess *s = sess(t);
    if (s->in_turn) return;
    s->in_turn = true;
    yc_ev_turn_unasked(t);
}

static void on_stream_event(yc_thread *t, yyjson_val *msg) {
    if (!yyjson_is_null(yyjson_obj_get(msg, "parent_tool_use_id")) && yyjson_obj_get(msg, "parent_tool_use_id")) return;   /* subagents */
    unasked_turn(t);
    yyjson_val *ev = yyjson_obj_get(msg, "event");
    const char *type = yc_jstr(ev, "type");
    if (!type || strcmp(type, "content_block_delta")) return;
    yyjson_val *delta = yyjson_obj_get(ev, "delta");
    const char *dt = yc_jstr(delta, "type");
    if (dt && !strcmp(dt, "text_delta")) {
        const char *x = yc_jstr(delta, "text");
        if (x) { yc_ev_text(t, false, NULL, x, strlen(x)); sess(t)->streamed = true; }
    } else if (dt && !strcmp(dt, "thinking_delta")) {
        const char *x = yc_jstr(delta, "thinking");
        if (x) { yc_ev_text(t, true, NULL, x, strlen(x)); sess(t)->streamed = true; }
    }
}

static void on_assistant(yc_thread *t, yyjson_val *msg) {
    cl_sess *s = sess(t);
    yyjson_val *parent = yyjson_obj_get(msg, "parent_tool_use_id");
    if (parent && !yyjson_is_null(parent)) {   /* a sub-agent's: its tool calls a line each under the Agent tool, all of it in its own conversation */
        const char *row = yyjson_get_str(parent);
        yc_thread *x = yc_sub_thread(t, row, NULL, NULL);
        const char *mid = yc_jstr(yyjson_obj_get(msg, "message"), "id");
        size_t i, n;
        yyjson_val *b;
        yyjson_arr_foreach(yyjson_obj_get(yyjson_obj_get(msg, "message"), "content"), i, n, b) {
            const char *bt = yc_jstr(b, "type");
            if (!bt) continue;
            if (x && !strcmp(bt, "text") && yc_jstr(b, "text")) yc_ev_text(x, false, mid, yc_jstr(b, "text"), strlen(yc_jstr(b, "text")));
            else if (x && !strcmp(bt, "thinking") && yc_jstr(b, "thinking")) yc_ev_text(x, true, mid, yc_jstr(b, "thinking"), strlen(yc_jstr(b, "thinking")));
            if (strcmp(bt, "tool_use")) continue;
            const char *name = yc_jstr(b, "name");
            char *step = tool_title(t, name, yyjson_obj_get(b, "input"));
            yc_ev_tool_note(t, row, step);
            if (x) {
                char *in = yc_jwrite(yyjson_obj_get(b, "input"));
                yc_ev_tool(x, yc_jstr(b, "id"), step, tool_kind(name), TS_RUNNING, in, NULL);
                char *det = yc_detail_claude_use(name, yyjson_obj_get(b, "input"), yc_thread_cwd(t));
                yc_ev_tool_detail(x, yc_jstr(b, "id"), det);
                free(det);
                free(in);
            }
            free(step);
        }
        return;
    }
    unasked_turn(t);
    const char *uuid = yc_jstr(msg, "uuid");
    if (uuid) yc_replace(&s->last_assistant_uuid, uuid);
    yyjson_val *usage = yyjson_obj_get(yyjson_obj_get(msg, "message"), "usage");
    if (usage) s->context = yc_jcount(yyjson_get_num(yyjson_obj_get(usage, "input_tokens")) + yyjson_get_num(yyjson_obj_get(usage, "cache_read_input_tokens")) +
                                  yyjson_get_num(yyjson_obj_get(usage, "cache_creation_input_tokens")));
    yyjson_val *content = yyjson_obj_get(yyjson_obj_get(msg, "message"), "content");
    size_t i, n;
    yyjson_val *b;
    bool whole = !s->streamed;   /* nothing of it streamed (a local command's answer: /context, /cost): its text whole */
    s->streamed = false;
    yyjson_arr_foreach(content, i, n, b) {
        const char *bt = yc_jstr(b, "type");
        if (whole && bt && !strcmp(bt, "text") && yc_jstr(b, "text")) yc_ev_text(t, false, NULL, yc_jstr(b, "text"), strlen(yc_jstr(b, "text")));
        if (!bt || strcmp(bt, "tool_use")) continue;
        const char *name = yc_jstr(b, "name");
        yyjson_val *input = yyjson_obj_get(b, "input");
        if (name && !strcmp(name, "Bash") && yyjson_get_bool(yyjson_obj_get(input, "run_in_background")) && yc_jstr(b, "id")) {
            const char *cmd = yc_jstr(input, "command");
            if (cmd && *cmd) {   /* its command whole (to YC_BG_CMD_MAX and a little: the core cuts and marks it) */
                int k = s->nbg_cmd++ % CL_BG_NOTES;
                yc_snprintf(s->bg_cmd[k].tool, sizeof s->bg_cmd[k].tool, "%s", yc_jstr(b, "id"));
                free(s->bg_cmd[k].cmd);
                s->bg_cmd[k].cmd = yc_strndup(cmd, yc_utf8_cut(cmd, strlen(cmd), YC_BG_CMD_MAX + 4));
            }
            double ms = yyjson_get_num(yyjson_obj_get(input, "timeout"));   /* its limit, in the background too */
            if (ms >= 1 && ms < 1e10) {
                int k = s->nbg_lim++ % CL_BG_NOTES;
                yc_snprintf(s->bg_lim[k].tool, sizeof s->bg_lim[k].tool, "%s", yc_jstr(b, "id"));
                s->bg_lim[k].ms = (int64_t)ms;
            }
        }
        if (name && (!strcmp(name, "TaskStop") || !strcmp(name, "KillShell") || !strcmp(name, "KillBash"))) {   /* the agent stops one */
            const char *id = yc_jstr(input, "task_id");
            if (!id) id = yc_jstr(input, "shell_id");
            if (!id) id = yc_jstr(input, "bash_id");
            bg_note_id(s->bg_agent_stop, &s->nbg_agent_stop, id);
        }
        char *title = tool_title(t, name, input);
        char *in = yc_jwrite(input);
        yc_ev_tool(t, yc_jstr(b, "id"), title, tool_kind(name), TS_RUNNING, in, NULL);
        char *det = yc_detail_claude_use(name, input, yc_thread_cwd(t));
        yc_ev_tool_detail(t, yc_jstr(b, "id"), det);
        free(det);
        if (!strcmp(tool_kind(name), "agent"))   /* its sub-agent's own conversation, its prompt the first message */
            yc_sub_thread(t, yc_jstr(b, "id"), yc_jstr(input, "description"), yc_jstr(input, "prompt"));
        free(title);
        free(in);
    }
}

/* what a message's one tool result was, in the CLI's own fields (tool_use_result: an Edit's patch, a command cut off):
 * into that tool's detail. A message with more results than one does not say whose it is: none */
static void result_detail(yc_thread *t, yc_thread *into, yyjson_val *msg, yyjson_val *content) {
    yyjson_val *r = yyjson_obj_get(msg, "tool_use_result");
    if (!r) r = yyjson_obj_get(msg, "toolUseResult");
    if (!into || !yyjson_is_obj(r)) return;
    const char *tid = NULL;
    int results = 0;
    size_t i, n;
    yyjson_val *b;
    yyjson_arr_foreach(content, i, n, b) if (yc_jstr(b, "type") && !strcmp(yc_jstr(b, "type"), "tool_result")) { results++; tid = yc_jstr(b, "tool_use_id"); }
    if (results != 1) return;
    char *det = yc_detail_claude_result(r, yc_thread_cwd(t));
    yc_ev_tool_detail(into, tid, det);
    free(det);
}

static void on_user(yc_thread *t, yyjson_val *msg) {
    yyjson_val *parent = yyjson_obj_get(msg, "parent_tool_use_id");
    yyjson_val *content = yyjson_obj_get(yyjson_obj_get(msg, "message"), "content");
    size_t i, n;
    yyjson_val *b;
    result_detail(t, parent && !yyjson_is_null(parent) ? yc_sub_thread_of(t, yyjson_get_str(parent)) : t, msg, content);
    if (parent && !yyjson_is_null(parent)) {   /* a sub-agent's tool results: into its own conversation */
        yc_thread *x = yc_sub_thread_of(t, yyjson_get_str(parent));
        yyjson_arr_foreach(content, i, n, b) {
            const char *bt = yc_jstr(b, "type");
            if (!x || !bt || strcmp(bt, "tool_result")) continue;
            char *out = result_text(yyjson_obj_get(b, "content"));
            yc_ev_tool(x, yc_jstr(b, "tool_use_id"), NULL, NULL, yyjson_get_bool(yyjson_obj_get(b, "is_error")) ? TS_FAILED : TS_DONE, NULL, out ? out : "");
            free(out);
        }
        return;
    }
    yyjson_arr_foreach(content, i, n, b) {
        const char *bt = yc_jstr(b, "type");
        if (!bt || strcmp(bt, "tool_result")) continue;
        char *out = result_text(yyjson_obj_get(b, "content"));
        bool err = yyjson_get_bool(yyjson_obj_get(b, "is_error"));
        const char *tid = yc_jstr(b, "tool_use_id");
        bool sub = false;   /* its sub-agent goes on: the result is only that it started */
        for (int k = 0; tid && k < sess(t)->nagents; k++) sub |= !strcmp(sess(t)->agents[k], tid);
        yc_ev_tool(t, tid, NULL, NULL, err ? TS_FAILED : sub ? TS_RUNNING : TS_DONE, NULL, out ? out : "");
        if (sub && !err) yc_ev_tool_runs_on(t, tid);   /* in the background: the turn may end before it does */
        if (out && strstr(out, "Output is being written to: ")) { note_bg_output(t, sess(t), out, tid); emit_bg(t); }
        if (!sub) yc_sub_thread_end(yc_sub_thread_of(t, tid), err);   /* a sub-agent that ran in the foreground: its result is its end */
        free(out);
    }
}

#define CL_WINDOW_GUESS 200000   /* the context window until the CLI has told it (an older CLI that does not) */
#define CL_WINDOW_MAX 100000000  /* (a larger one read is not believed) */

/* the context window from the result's modelUsage ({"<model>": {contextWindow, ...}}, 2.1.319): the session's model's
 * (its name as init gave it, "[1m]" and the like after it allowed), else the largest told (a background model, Haiku,
 * is there too, with a smaller one); 0 none */
static int result_window(yyjson_val *usage, const char *model) {
    if (!yyjson_is_obj(usage)) return 0;
    int mine = 0, largest = 0;
    size_t i, n;
    yyjson_val *k, *v;
    yyjson_obj_foreach(usage, i, n, k, v) {
        double w = yyjson_get_num(yyjson_obj_get(v, "contextWindow"));
        if (!(w > 0) || w > CL_WINDOW_MAX) continue;
        const char *name = yyjson_get_str(k);
        size_t kn = name ? strlen(name) : 0;
        if (model && kn && !strncmp(model, name, kn) && (model[kn] == 0 || model[kn] == '[')) mine = (int)w;
        if ((int)w > largest) largest = (int)w;
    }
    return mine ? mine : largest;
}

static void on_result(yc_thread *t, yyjson_val *msg) {
    cl_sess *s = sess(t);
    bool ours = s->in_turn || t->status == TH_RUNNING || t->status == TH_STARTING;   /* G11: a result with no turn running ends none */
    s->in_turn = false;
    const char *sid = yc_jstr(msg, "session_id");
    if (sid) yc_ev_session(t, sid);
    if (s->last_assistant_uuid) yc_ev_resume_point(t, s->last_assistant_uuid);
    int used = s->context;
    int window = result_window(yyjson_obj_get(msg, "modelUsage"), s->model);
    if (window > 0) s->window = window;
    double cost = yyjson_get_num(yyjson_obj_get(msg, "total_cost_usd"));
    char *ctext = cost > 0 ? yc_printf("%.2f USD", cost) : NULL;   /* (the words around it are the window's) */
    int window_now = s->window > 0 ? s->window : yc_meta_window(yc_agent_find(t->agent), s->model);   /* a model it does not know: models.dev's */
    if (used > 0) yc_ev_usage(t, used, window_now > 0 ? window_now : CL_WINDOW_GUESS, ctext);
    free(ctext);
    {   /* J54: what this turn spent: its usage (this query's), the money since the last result (the total is the process's) */
        yyjson_val *u = yyjson_obj_get(msg, "usage");
        yc_spent sp = YC_SPENT_NONE;
        sp.in = (int64_t)yyjson_get_num(yyjson_obj_get(u, "input_tokens"));
        sp.out = (int64_t)yyjson_get_num(yyjson_obj_get(u, "output_tokens"));
        sp.cache_read = (int64_t)yyjson_get_num(yyjson_obj_get(u, "cache_read_input_tokens"));
        sp.cache_write = (int64_t)yyjson_get_num(yyjson_obj_get(u, "cache_creation_input_tokens"));
        if (sp.in < 0 || sp.out < 0 || sp.cache_read < 0 || sp.cache_write < 0) sp = YC_SPENT_NONE;   /* (outside input: nonsense left out) */
        if (yyjson_is_num(yyjson_obj_get(msg, "total_cost_usd")) && cost >= s->cost_seen) { sp.usd = cost - s->cost_seen; s->cost_seen = cost; }
        yc_ev_spent(t, &sp);
    }
    if (!ours) return;
    const char *subtype = yc_jstr(msg, "subtype");
    bool is_error = yyjson_get_bool(yyjson_obj_get(msg, "is_error"));
    bool failed = is_error || (subtype && !strncmp(subtype, "error", 5));
    bool during = subtype && !strcmp(subtype, "error_during_execution");
    if (failed && s->limited_until) yc_ev_limit_hit(t, s->limited_until);   /* it goes on at the reset */
    /* a turn the user stopped: 2.1.319 ends it as error_during_execution with is_error true and a line of its own in
     * errors ("prompt_check: …" stopped early, "[ede_diagnostic] …" stopped in a tool): stopped, not failed */
    if (during && (t->cancel_at > 0 || (t->status == TH_RUNNING && !is_error))) {
        yc_ev_turn_ended(t, "cancelled", NULL);
    } else if (failed) {
        yc_buf e = { 0 }, diag = { 0 };   /* the reason; the CLI's own diagnostics, for its developers, kept apart */
        const char *r = yc_jstr(msg, "result");
        if (r) yc_buf_puts(&e, r);
        size_t i, n;
        yyjson_val *x;
        yyjson_arr_foreach(yyjson_obj_get(msg, "errors"), i, n, x) {
            const char *line = yyjson_get_str(x);
            if (!line) continue;
            yc_buf *to = !strncmp(line, "[ede_diagnostic]", 16) || !strncmp(line, "prompt_check:", 13) ? &diag : &e;
            if (to->len) yc_buf_puts(to, "\n");
            yc_buf_puts(to, line);
        }
        if (during && !e.len && !diag.len) yc_ev_turn_ended(t, "cancelled", NULL);
        else if (!e.len && diag.len) {   /* no reason but the diagnostics: said as such, they under it */
            char *why = yc_t("core-turn-ended-no-reason", diag.p, NULL);
            yc_ev_turn_ended(t, NULL, why);
            free(why);
        } else { char *et = yc_buf_take(&e); yc_ev_turn_ended(t, NULL, *et ? et : subtype); free(et); }
        yc_buf_free(&e);
        yc_buf_free(&diag);
    } else {
        yc_ev_turn_ended(t, "end_turn", NULL);
    }
}

/* A permission prompt. The token keeps what the answer needs: the request id,
 * the tool input (echoed back as updatedInput) and the suggested rules. */
static void on_can_use_tool(yc_thread *t, const char *request_id, yyjson_val *req) {
    const char *tool = yc_jstr(req, "tool_name");
    yyjson_val *input = yyjson_obj_get(req, "input");
    yyjson_mut_doc *tok = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *tr = yyjson_mut_obj(tok);
    yyjson_mut_obj_add_strcpy(tok, tr, "request_id", request_id);
    yyjson_mut_obj_add_val(tok, tr, "input", yyjson_val_mut_copy(tok, input));
    yyjson_val *sugg = yyjson_obj_get(req, "permission_suggestions");
    if (sugg) yyjson_mut_obj_add_val(tok, tr, "suggestions", yyjson_val_mut_copy(tok, sugg));
    const char *tuid = yc_jstr(req, "tool_use_id");
    if (tuid) yyjson_mut_obj_add_strcpy(tok, tr, "tool_use_id", tuid);
    yyjson_mut_doc_set_root(tok, tr);
    char *token = yyjson_mut_write(tok, 0, NULL);
    yyjson_mut_doc_free(tok);

    if (tool && !strcmp(tool, "AskUserQuestion")) {   /* questions to the person: the form (Claude Code takes typed answers too) */
        yc_ev_question(t, yyjson_obj_get(input, "questions"), true, token);
        free(token);
        return;
    }
    yyjson_mut_doc *od = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *opts = yyjson_mut_arr(od);
    char *title = tool_title(t, tool, input);
    static const char *base[][3] = { { "allow", YC_T("core-allow-once"), "allow_once" }, { "always", YC_T("core-always-allow"), "allow_always" },
                                          { "deny", YC_T("core-reject"), "reject_once" } };
    for (int i = 0; i < 3; i++) {
        if (i == 1 && !yyjson_arr_size(sugg)) continue;   /* "always" needs a rule the agent suggested */
        yyjson_mut_val *x = yyjson_mut_obj(od);
        yyjson_mut_obj_add_str(od, x, "optionId", base[i][0]);
        yyjson_mut_obj_add_str(od, x, "name", base[i][1]);
        yyjson_mut_obj_add_str(od, x, "kind", base[i][2]);
        yyjson_mut_arr_append(opts, x);
    }
    yyjson_mut_doc_set_root(od, opts);
    char *options = yyjson_mut_write(od, 0, NULL);
    yyjson_mut_doc_free(od);
    char *detail = yc_jwrite(input);
    const char *reason = yc_jstr(req, "decision_reason");
    char *full = reason ? yc_printf("%s\n\n%s", reason, detail ? detail : "") : NULL;
    yc_ev_permission(t, title, full ? full : detail, options, token);
    free(full); free(detail); free(options); free(title); free(token);
}

static void on_control_request(yc_thread *t, yyjson_val *msg) {
    cl_sess *s = sess(t);
    const char *rid = yc_jstr(msg, "request_id");
    yyjson_val *req = yyjson_obj_get(msg, "request");
    const char *subtype = yc_jstr(req, "subtype");
    if (!rid) return;
    if (subtype && !strcmp(subtype, "can_use_tool")) { on_can_use_tool(t, rid, req); return; }
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    send_control_response(s, rid, d, NULL, "Unsupported control request subtype");
}

/* the CLI no longer needs an answer to one of its prompts */
static void on_control_cancel(yc_thread *t, yyjson_val *msg) {
    const char *rid = yc_jstr(msg, "request_id");
    if (!rid) return;
    char *needle = yc_printf("\"request_id\":\"%s\"", rid);
    for (int i = 0; i < t->nitems; i++) {
        yc_item *it = &t->items[i];
        if (it->kind == IT_PERMISSION && !it->resolved && it->token && strstr(it->token, needle)) {
            it->resolved = 2;
            yc_replace(&it->output, "Withdrawn");
            free(it->token);
            it->token = NULL;
            yc_item_emit(t, it);
            yc_permission_settled(t);   /* no longer waiting for you */
        }
    }
    free(needle);
}

static void on_control_response(yc_thread *t, yyjson_val *msg) {
    cl_sess *s = sess(t);
    yyjson_val *r = yyjson_obj_get(msg, "response");
    const char *subtype = yc_jstr(r, "subtype");
    yyjson_val *payload = yyjson_obj_get(r, "response");
    /* the answer to a mode or model switch: taken off the list; refused, the value before put back */
    const char *rid = yc_jstr(r, "request_id");
    long rn = rid && !strncmp(rid, "yc_", 3) ? strtol(rid + 3, NULL, 10) : 0;   /* saturates: an id past int matches none */
    int req = rn > 0 && rn <= s->next_req ? (int)rn : 0, k = 0;
    while (k < CFG_PENDING && !(s->pend[k].cid && s->pend[k].req == req)) k++;
    char cid = k < CFG_PENDING ? s->pend[k].cid : 0, *prev = k < CFG_PENDING ? s->pend[k].prev : NULL;
    if (cid) { s->pend[k].cid = 0; s->pend[k].prev = NULL; }
    if (subtype && !strcmp(subtype, "error")) {
        const char *e = yc_jstr(r, "error");
        if (cid) {   /* in the conversation, where it was asked; the CLI's words as they are */
            yc_replace(cid == 'm' ? &s->mode : &s->model, prev);
            emit_config(t);
            char *note = yc_t(cid == 'm' ? "core-mode-refused" : "core-model-refused", e ? e : "", NULL);
            yc_add_note(t, IT_INFO, note);
            free(note);
        } else if (e && !strstr(e, "nsupported")) yc_toast(e, 2);
        free(prev);
        return;
    }
    free(prev);
    report_commands(t, yyjson_obj_get(payload, "commands"));   /* the initialize answer: its commands, described */
    yyjson_val *models = yyjson_obj_get(payload, "models");
    if (yyjson_is_arr(models)) {
        free(s->models_json);
        s->models_json = yyjson_val_write(models, 0, NULL);
        if (!t->parent) yc_catalog_put(t->agent, s->models_json, NULL, yc_jstr(payload, "claude_code_version"));   /* its catalog, fresh */
        emit_config(t);
        send_control(s, "get_settings", NULL, NULL);   /* the thinking level in effect: not in init */
    }
    const char *effort = yc_jstr(yyjson_obj_get(payload, "applied"), "effort");   /* the get_settings answer */
    if (effort && !t->parent && !s->effort) yc_catalog_put(t->agent, NULL, effort, NULL);   /* the CLI's own default, none chosen */
    if (effort && (!s->effort || strcmp(effort, s->effort))) { yc_replace(&s->effort, effort); emit_config(t); }
}

/* Claude Code's commands ([{name, description, argumentHint}], initialize and commands_changed) as
 * yc_cmd_add's: where one comes from is the description's last "(...)": "(user)", "(project)", a plugin's;
 * none a built-in one */
static void report_commands(yc_thread *t, yyjson_val *list) {
    if (!yyjson_is_arr(list)) return;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    yc_buf rep = { 0 };   /* J30: those not built in, into the Skills page's table */
    size_t i, n;
    yyjson_val *c;
    yyjson_arr_foreach(list, i, n, c) {
        const char *name = yc_jstr(c, "name"), *desc = yc_jstr(c, "description");
        char src[64] = "";
        char text[YC_CMD_DESC + 64] = "";
        yc_snprintf(text, sizeof text, "%s", desc ? desc : "");
        const char *group = "builtin";
        size_t len = strlen(text);
        char *open = len && text[len - 1] == ')' ? strrchr(text, '(') : NULL;
        if (open) {
            yc_snprintf(src, sizeof src, "%.*s", (int)(strlen(open) - 2 < sizeof src - 1 ? strlen(open) - 2 : sizeof src - 1), open + 1);   /* "claude.ai sync" */
            if (!strcmp(open, "(user)")) group = "user";
            else if (!strcmp(open, "(project)")) group = "project";
            else if (strstr(open, "plugin")) group = "plugin";
            else group = "other";
            if (strcmp(group, "other")) { *open = 0; while (open > text && open[-1] == ' ') *--open = 0; }   /* the group says it */
        }
        yc_cmd_add(d, arr, name, text, yc_jstr(c, "argumentHint"), group);
        yyjson_val *bi = yyjson_obj_get(c, "builtin");   /* (2.1.319 says; an older one: none in brackets is built in) */
        bool builtin = yyjson_is_bool(bi) ? yyjson_get_bool(bi) : !strcmp(group, "builtin");
        if (!builtin && name) {   /* user / project: a folder here, or a command (no row of its own) */
            char clean[YC_CMD_DESC + 64];
            yc_snprintf(clean, sizeof clean, "%s", text);
            char *br = src[0] ? strrchr(clean, '(') : NULL;   /* (its source said once, beside it) */
            if (br && !strcmp(br + 1 + strlen(src), ")") && !strncmp(br + 1, src, strlen(src))) { *br = 0; while (br > clean && br[-1] == ' ') *--br = 0; }
            yc_skill_report_add(&rep, name, clean, NULL, src, strcmp(group, "user") && strcmp(group, "project"));
        }
    }
    if (t->agent) yc_skills_reported(t->agent, rep.len ? yc_buf_take(&rep) : NULL);
    yc_buf_free(&rep);
    yyjson_mut_doc_set_root(d, arr);
    char *cmds = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    yc_ev_commands(t, cmds);
    free(cmds);
    sess(t)->have_commands = true;
}

static void on_system(yc_thread *t, yyjson_val *msg) {
    cl_sess *s = sess(t);
    const char *sub = yc_jstr(msg, "subtype");
    if (!sub) return;
    if (!strcmp(sub, "session_title_changed")) {   /* its name for the session: at start when it has one, after each rename
                                                      * (not its AI title; checked with 2.1.319). A rename of ours not sent yet wins */
        if (!t->rename_pending) yc_ev_title(t, yc_jstr(msg, "title"));
        return;
    }
    if (!strcmp(sub, "init")) {
        s->inited = true;
        yc_rename_flush(t);
        yc_files_free(s->first_files);
        s->first_files = NULL;
        yc_ev_session(t, yc_jstr(msg, "session_id"));
        yyjson_val *sv;   /* J42: its MCP servers' status ([{name, status}], checked with 2.1.319) */
        size_t si, smax;
        yyjson_arr_foreach(yyjson_obj_get(msg, "mcp_servers"), si, smax, sv) yc_ev_mcp_status(t, yc_jstr(sv, "name"), yc_jstr(sv, "status"), NULL);
        if (yc_jstr(msg, "model")) yc_replace(&s->model, yc_jstr(msg, "model"));
        if (yc_jstr(msg, "permissionMode")) yc_replace(&s->mode, yc_jstr(msg, "permissionMode"));
        if (!s->have_commands) {   /* its slash commands' names, until the list with descriptions comes */
            yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
            yyjson_mut_val *arr = yyjson_mut_arr(d);
            size_t i, n;
            yyjson_val *c;
            yyjson_arr_foreach(yyjson_obj_get(msg, "slash_commands"), i, n, c)
                if (yyjson_is_str(c)) yc_cmd_add(d, arr, yyjson_get_str(c), NULL, NULL, "builtin");
            yyjson_mut_doc_set_root(d, arr);
            char *cmds = yyjson_mut_arr_size(arr) ? yyjson_mut_write(d, 0, NULL) : NULL;
            yyjson_mut_doc_free(d);
            yc_ev_commands(t, cmds);
            free(cmds);
        }
        emit_config(t);
    } else if (!strcmp(sub, "commands_changed")) {
        report_commands(t, yyjson_obj_get(msg, "commands"));
    } else if (!strcmp(sub, "status")) {   /* "compacting", then null with compact_result: its context made smaller */
        const char *st = yc_jstr(msg, "status"), *res = yc_jstr(msg, "compact_result");
        if (st && !strcmp(st, "compacting")) yc_ev_compact(t, 0, NULL, 0, 0);
        else if (res && strcmp(res, "success")) yc_ev_compact(t, 2, NULL, 0, 0);
        const char *pm = yc_jstr(msg, "permissionMode");
        if (pm && (!s->mode || strcmp(pm, s->mode))) { yc_replace(&s->mode, pm); emit_config(t); }
    } else if (!strcmp(sub, "compact_boundary")) {   /* how: manual or auto, the tokens before and after */
        yyjson_val *md = yyjson_obj_get(msg, "compact_metadata");
        int after = yc_jcount(yyjson_get_num(yyjson_obj_get(md, "post_tokens")));
        yc_ev_compact(t, 1, yc_jstr(md, "trigger"), yc_jcount(yyjson_get_num(yyjson_obj_get(md, "pre_tokens"))), after);
        if (after > 0) s->context = after;   /* what the next turn starts from */
    } else if (!strcmp(sub, "background_tasks_changed")) {   /* the whole list, each time it changes */
        yc_buf b = { 0 };
        size_t i, n;
        yyjson_val *task;
        int listed = 0;
        yyjson_arr_foreach(yyjson_obj_get(msg, "tasks"), i, n, task) {
            const char *id = yc_jstr(task, "task_id"), *type = yc_jstr(task, "task_type"), *what = yc_jstr(task, "description");
            if (!id || listed++ == YC_BG_TASKS) continue;
            char line[YC_BG_WHAT + 96];
            yc_snprintf(line, sizeof line, "%.40s\t%s\t%.*s\n", id, type && !strcmp(type, "local_agent") ? "agent" : "shell",
                     what ? (int)yc_utf8_cut(what, strlen(what), YC_BG_WHAT) : 0, what ? what : "");
            for (char *c = line; *c && c[1]; c++) if ((*c == '\n' || *c == '\r') && c[1]) *c = ' ';   /* one line a task */
            yc_buf_puts(&b, line);
        }
        char *was = s->bg_base;
        s->bg_base = b.p ? yc_strdup(b.p) : NULL;
        emit_bg(t);   /* F5: with the output files known */
        for (const char *line = was; line && *line;) {   /* one stopped and dropped with no task_notification (TaskStop's, seen
                                                          * 2026-12-08): how, from who asked */
            const char *end = strchr(line, '\n');
            char id[48];
            yc_snprintf(id, sizeof id, "%.*s", (int)strcspn(line, "\t\n"), line);
            if (bg_noted(s->bg_stopping, s->nbg_stopping, id)) yc_ev_bg_ended(t, id, YC_BG_END_STOPPED);
            else if (bg_noted(s->bg_agent_stop, s->nbg_agent_stop, id)) yc_ev_bg_ended(t, id, YC_BG_END_AGENT);
            line = end ? end + 1 : NULL;
        }
        free(was);
        yc_buf_free(&b);
    } else if (!strcmp(sub, "task_progress")) {   /* a sub-agent's tokens so far */
        yyjson_val *u = yyjson_obj_get(msg, "usage");
        yc_ev_tool_tokens(t, yc_jstr(msg, "tool_use_id"), yc_jcount(yyjson_get_num(yyjson_obj_get(u, "total_tokens"))));
    } else if (!strcmp(sub, "task_started") || !strcmp(sub, "task_notification")) {   /* a sub-agent's run (not a background shell) */
        const char *tid = yc_jstr(msg, "tool_use_id"), *type = yc_jstr(msg, "task_type"), *task = yc_jstr(msg, "task_id");
        if (task && !strcmp(sub, "task_started")) {   /* a background command's limit, by its tool call; its command */
            const char *cmd = bg_cmd_of_tool(s, tid);
            if (cmd) yc_ev_bg_command(t, task, cmd);
            int64_t lim = bg_limit_of_tool(s, tid);
            if (lim) { s->bg_out[bg_entry(s, task, strlen(task))].limit = lim; emit_bg(t); }
        } else if (task) {   /* how it ended: "completed", "failed", "killed" (its limit, a stop: ours or the agent's), "stopped" */
            const char *st = yc_jstr(msg, "status");
            int how = !st ? YC_BG_END_LEFT : !strcmp(st, "completed") ? YC_BG_END_DONE : !strcmp(st, "failed") ? YC_BG_END_FAILED
                    : strcmp(st, "killed") && strcmp(st, "stopped") ? YC_BG_END_LEFT
                    : bg_noted(s->bg_stopping, s->nbg_stopping, task) ? YC_BG_END_STOPPED
                    : bg_noted(s->bg_agent_stop, s->nbg_agent_stop, task) ? YC_BG_END_AGENT : YC_BG_END_KILLED;
            yc_ev_bg_ended(t, task, how);
        }
        if (!tid || (type && strcmp(type, "local_agent") && !strcmp(sub, "task_started"))) return;
        int k = 0;
        while (k < s->nagents && strcmp(s->agents[k], tid)) k++;
        if (!strcmp(sub, "task_notification")) {   /* its tokens; its summary the report when the result only said it started */
            yc_ev_tool_tokens(t, tid, yc_jcount(yyjson_get_num(yyjson_obj_get(yyjson_obj_get(msg, "usage"), "total_tokens"))));
            const char *summary = yc_jstr(msg, "summary");
            const yc_item *row = NULL;
            for (int i = t->nitems - 1; i >= 0 && !row; i--)
                if (t->items[i].kind == IT_TOOL && t->items[i].tool_id && !strcmp(t->items[i].tool_id, tid)) row = &t->items[i];
            if (summary && *summary && row && (!row->output || !*row->output || !strncmp(row->output, "Async agent launched", 20)))
                yc_ev_tool(t, tid, NULL, NULL, -1, NULL, summary);
        }
        if (!strcmp(sub, "task_started")) {
            if (k == s->nagents && s->nagents < 16) s->agents[s->nagents++] = yc_strdup(tid);
            yc_ev_tool(t, tid, NULL, NULL, TS_RUNNING, NULL, NULL);
            if (yyjson_get_bool(yyjson_obj_get(msg, "is_backgrounded"))) yc_ev_tool_runs_on(t, tid);   /* (or its result says so, on_user) */
        } else if (k < s->nagents) {   /* done: its row says how it ended */
            free(s->agents[k]);
            s->agents[k] = s->agents[--s->nagents];
            const char *st = yc_jstr(msg, "status");
            yc_ev_tool(t, tid, NULL, NULL, st && strcmp(st, "completed") ? TS_FAILED : TS_DONE, NULL, NULL);
            yc_sub_thread_end(yc_sub_thread_of(t, tid), st && strcmp(st, "completed"));
        }
    } else if (!strcmp(sub, "api_retry")) {
        const char *cat = yc_jstr(msg, "error");
        if (cat && !strcmp(cat, "rate_limit")) yc_toast(YC_T("core-rate-limited"), 0);
    }
}

/* rate_limit_event (every request): the account's windows as msg.h's limits ("five_hour" is 5h, "seven_day" a week);
 * "rejected": a limit hit, its reset kept for the turn's end */
static void on_rate_limit(yc_thread *t, yyjson_val *msg) {
    yyjson_val *info = yyjson_obj_get(msg, "rate_limit_info"), *wins = yyjson_obj_get(info, "unifiedWindows"), *k, *v;
    size_t i, n;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    if (yyjson_is_obj(wins)) yyjson_obj_foreach(wins, i, n, k, v) {
        const char *key = yyjson_get_str(k);
        if (!key || !yyjson_is_obj(v) || yyjson_mut_arr_size(arr) >= 8) continue;
        yyjson_mut_val *o = yyjson_mut_obj(d);
        yyjson_mut_obj_add_strcpy(d, o, "name", !strcmp(key, "five_hour") ? "5h" : !strcmp(key, "seven_day") ? "week" : key);
        double u = yyjson_get_num(yyjson_obj_get(v, "utilization"));
        yyjson_mut_obj_add_int(d, o, "used", u > 0 && u < 100 ? (int)(u * 100 + 0.5) : u >= 100 ? 100 : 0);
        yyjson_mut_obj_add_int(d, o, "resets", yc_jcount(yyjson_get_num(yyjson_obj_get(v, "resetsAt"))));
        yyjson_mut_arr_append(arr, o);
    }
    yyjson_mut_doc_set_root(d, arr);
    char *json = yyjson_mut_arr_size(arr) ? yyjson_mut_write(d, 0, NULL) : NULL;
    yyjson_mut_doc_free(d);
    yc_ev_limits(t, json);
    free(json);
    const char *st = yc_jstr(info, "status");
    if (st && !strcmp(st, "rejected")) sess(t)->limited_until = yc_jcount(yyjson_get_num(yyjson_obj_get(info, "resetsAt")));
    else sess(t)->limited_until = 0;
}

static void on_message(yc_rpc *r, yyjson_val *msg, void *u) {
    yc_thread *t = u;
    if (!t || !t->drv) return;
    const char *type = yc_jstr(msg, "type");
    if (!type) return;
    if (!strcmp(type, "stream_event")) on_stream_event(t, msg);
    else if (!strcmp(type, "assistant")) on_assistant(t, msg);
    else if (!strcmp(type, "user")) on_user(t, msg);
    else if (!strcmp(type, "result")) on_result(t, msg);
    else if (!strcmp(type, "system")) on_system(t, msg);
    else if (!strcmp(type, "control_request")) on_control_request(t, msg);
    else if (!strcmp(type, "control_response")) on_control_response(t, msg);
    else if (!strcmp(type, "control_cancel_request")) on_control_cancel(t, msg);
    else if (!strcmp(type, "rate_limit_event")) on_rate_limit(t, msg);
}

static void free_sess(cl_sess *s) {
    free(s->model); free(s->mode); free(s->effort); free(s->models_json);
    for (int k = 0; k < YC_BG_TASKS; k++) free(s->bg_out[k].path);
    for (int k = 0; k < CL_BG_NOTES; k++) free(s->bg_cmd[k].cmd);
    free(s->bg_base);
    for (int k = 0; k < CFG_PENDING; k++) free(s->pend[k].prev);
    for (int k = 0; k < s->nagents; k++) free(s->agents[k]); free(s->last_assistant_uuid); free(s->resume_at);
    yc_files_free(s->first_files);
    free(s);
}

static void on_agent_exit(yc_rpc *r, int64_t status, const char *tail, void *u) {
    yc_thread *t = u;
    if (!t) return;
    cl_sess *s = sess(t);
    t->drv = NULL;
    yc_config_keep(t);   /* G7: what was in effect, for its next session */
    yc_agent_gone(t);   /* G9: its background tasks, sub-agents, rows and requests settled */
    bool busy = s->in_turn || t->status == TH_RUNNING || t->status == TH_STARTING;
    bool lost = s->resumed && !s->inited && t->session;   /* G3: gone before its init: the stored session could not be opened */
    yc_files *files = s->first_files;
    s->first_files = NULL;
    free_sess(s);
    if (!CORE.quitting && busy && lost) {   /* the same message to a new session, with the conversation so far */
        char *text = yc_session_lost(t, YC_T("core-claude-resume-failed"));
        drv_prompt(t, text, files);
        free(text);
        yc_files_free(files);
        return;
    }
    yc_files_free(files);
    if (CORE.quitting || !busy) return;
    char code[24], *more = tail && *tail ? yc_printf("\n\n%s", tail) : NULL;
    yc_snprintf(code, sizeof code, "%lld", (long long)status);
    char *e = yc_t("core-agent-exited", code, more ? more : "");
    free(more);
    yc_ev_turn_ended(t, NULL, e);
    free(e);
}

static const yc_rpc_handlers RPC = { on_message, on_agent_exit };

/* ---- the catalog's probe (catalog.c): the CLI started only to answer initialize (its models, each model's thinking
 * levels) and get_settings (the level it uses when none is chosen); no message written, so no model is called. None
 * of the person's settings are read (--setting-sources= ): their SessionStart hook does not run, and no session file
 * is made (checked with 2.1.319, 2026-12-04; the models are the same with or without them) ---- */
typedef struct { char *agent; } cl_probe;

static void probe_control(yc_rpc *r, const char *id, const char *subtype) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(d), *req = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, root, "type", "control_request");
    yyjson_mut_obj_add_str(d, root, "request_id", id);
    yyjson_mut_obj_add_str(d, req, "subtype", subtype);
    yyjson_mut_obj_add_val(d, root, "request", req);
    yyjson_mut_doc_set_root(d, root);
    yc_rpc_send(r, d);
}

static void probe_message(yc_rpc *r, yyjson_val *msg, void *u) {
    cl_probe *p = u;
    const char *type = yc_jstr(msg, "type");
    if (!p || !type || strcmp(type, "control_response")) return;
    yyjson_val *resp = yyjson_obj_get(msg, "response"), *payload = yyjson_obj_get(resp, "response");
    const char *rid = yc_jstr(resp, "request_id");
    if (!rid) return;
    if (!strcmp(rid, "yc_probe_init")) {
        yyjson_val *models = yyjson_obj_get(payload, "models");
        char *json = yyjson_is_arr(models) ? yyjson_val_write(models, 0, NULL) : NULL;
        if (json) yc_catalog_put(p->agent, json, NULL, yc_jstr(payload, "claude_code_version"));
        free(json);
        if (!json) yc_rpc_kill(r);   /* an error, or no models: nothing more to learn */
    } else if (!strcmp(rid, "yc_probe_set")) {
        const char *effort = yc_jstr(yyjson_obj_get(payload, "applied"), "effort");
        if (effort) yc_catalog_put(p->agent, NULL, effort, NULL);
        yc_rpc_kill(r);   /* done */
    }
}

static void probe_exit(yc_rpc *r, int64_t status, const char *tail, void *u) {
    (void)r; (void)status; (void)tail;
    cl_probe *p = u;
    if (p) { free(p->agent); free(p); }
    yc_catalog_probe_done();
}

static const yc_rpc_handlers PROBE_RPC = { probe_message, probe_exit, NULL };

bool yc_claude_probe(const yc_agent *a) {
    char *err = NULL;
    char **base = a ? yc_agent_argv(a, &err) : NULL;
    if (!base) { free(err); return false; }
    char *argv[16];
    int n = 0;
    for (int i = 0; base[i] && n < 8; i++) argv[n++] = base[i];
    argv[n++] = "--output-format=stream-json";
    argv[n++] = "--input-format=stream-json";
    argv[n++] = "--verbose";
    argv[n++] = "--permission-prompt-tool=stdio";
    argv[n++] = "--setting-sources=";
    argv[n] = NULL;
    char *extra[] = { "CLAUDE_CODE_ENTRYPOINT=ycode", "YCODE_PROBE_RUN=1", NULL };
    char **env = yc_agent_env(a, extra, &err);
    cl_probe *p = calloc(1, sizeof *p);
    if (!p) abort();
    p->agent = yc_strdup(a->id);
    yc_rpc *r = env ? yc_rpc_spawn(&CORE.loop, argv, yc_home_dir(), env, &PROBE_RPC, p, &err) : NULL;
    yc_env_free_list(env);
    yc_argv_free(base);
    free(err);
    if (!r) { free(p->agent); free(p); return false; }
    yc_catalog_probe_started(r);
    probe_control(r, "yc_probe_init", "initialize");
    probe_control(r, "yc_probe_set", "get_settings");
    return true;
}

static bool start(yc_thread *t, const char *resume_at, bool fork) {
    const yc_agent *a = yc_agent_find(t->agent);
    char *err = NULL;
    char **base = a ? yc_agent_argv(a, &err) : NULL;
    if (!base) { yc_ev_turn_ended(t, NULL, err ? err : YC_T("core-unknown-agent")); free(err); return false; }
    char *argv[36];   /* base 8, fixed 7, resume 3, choices 3, MCP 2, role 2, library 3, skills 4, NULL */
    int n = 0;
    for (int i = 0; base[i] && n < 8; i++) argv[n++] = base[i];
    argv[n++] = "--output-format=stream-json";
    argv[n++] = "--input-format=stream-json";
    argv[n++] = "--verbose";
    argv[n++] = "--include-partial-messages";
    argv[n++] = "--permission-prompt-tool=stdio";
    argv[n++] = "--setting-sources=user,project,local";
    /* full access is in the modes offered: without this the CLI refuses a switch to it once started (checked 2.1.319).
     * It only allows the switch; the session starts in the mode asked. A policy that turns it off still refuses it */
    argv[n++] = "--allow-dangerously-skip-permissions";
    char *resume = NULL, *at = NULL;
    if (t->session) { resume = yc_printf("--resume=%s", t->session); argv[n++] = resume; }
    if (t->session && resume_at) { at = yc_printf("--resume-session-at=%s", resume_at); argv[n++] = at; }
    if (t->session && fork) argv[n++] = "--fork-session";
    /* a draft's choices, from the first turn: as the CLI's own flags (its control requests come after the prompt). Read, not
     * taken: each goes from want_config once the session reports it in effect (J59: a CLI that ends before that, a resume
     * that fails, starts the next one with them all the same) */
    char *want_mode = yc_want_get(t, "mode"), *want_model = yc_want_get(t, "model"), *want_effort = yc_want_get(t, "thought_level");
    if (!want_model) want_model = yc_agent_start_model(a, t->config_json);   /* a provider: its own model, a resumed session too */
    char *a_mode = want_mode ? yc_printf("--permission-mode=%s", want_mode) : NULL, *a_model = want_model ? yc_printf("--model=%s", want_model) : NULL,
         *a_effort = want_effort ? yc_printf("--effort=%s", want_effort) : NULL;
    if (a_mode) argv[n++] = a_mode;
    if (a_model) argv[n++] = a_model;
    if (a_effort) argv[n++] = a_effort;
    /* ycode's tools (core/mcp/mcp.c): a config file of its own token; the wait may be long (MCP_TOOL_TIMEOUT, ms) */
    char *mcp = yc_setting_bool("agents.ycodeTools", true) ? yc_mcp_claude_config(t->id) : NULL;
    if (mcp) { argv[n++] = "--mcp-config"; argv[n++] = mcp; }
    /* batch 8 J2: a role's background, from a file (0600; not on the command line: long, and seen in the process
     * list), rebuilt on each start: a resumed session gets the background as it is now */
    char *role_bg = yc_role_background_file(t);
    if (role_bg) { argv[n++] = "--append-system-prompt-file"; argv[n++] = role_bg; }
    bool strict = false;
    char *lib_mcp = yc_mcp_lib_claude_config(t, &strict);   /* batch 8 J41: ycode's MCP library (its role's whitelist), a file of its own */
    if (lib_mcp) { argv[n++] = "--mcp-config"; argv[n++] = lib_mcp; }
    if (strict) argv[n++] = "--strict-mcp-config";   /* J44: only those (and ycode's own); J43: Claude's own that stay are in the file */
    /* J32, J33: the skills off for this session (this session's settings only: no file of Claude's written), and the
     * role's own skills as a plugin folder (checked with 2.1.319) */
    char *sk_settings = yc_skills_claude_settings(t), *sk_plugin = yc_skills_claude_plugin(t);
    if (sk_settings) { argv[n++] = "--settings"; argv[n++] = sk_settings; }
    if (sk_plugin) { argv[n++] = "--plugin-dir"; argv[n++] = sk_plugin; }
    argv[n] = NULL;
    char *extra[] = { "CLAUDE_CODE_ENTRYPOINT=ycode", "CLAUDE_CODE_SDK_READS_SESSION_STATE=1", mcp ? "MCP_TOOL_TIMEOUT=3700000" : NULL, NULL };
    char **env = yc_agent_env(a, extra, &err);   /* a profile's home and variables; NULL: one it uses is not set (err) */
    cl_sess *s = calloc(1, sizeof *s);
    t->drv = s;
    s->rpc = env ? yc_rpc_spawn(&CORE.loop, argv, yc_thread_cwd(t), env, &RPC, t, &err) : NULL;
    yc_env_free_list(env);
    yc_argv_free(base);
    free(resume);
    free(at);
    free(a_mode); free(a_model); free(a_effort);
    free(mcp);
    free(role_bg);
    free(lib_mcp);
    free(sk_settings);
    free(sk_plugin);
    s->resumed = resume != NULL;
    s->mode = want_mode;      /* shown as chosen until the session reports its own */
    s->model = want_model;
    s->effort = want_effort;
    if (!s->rpc) {
        t->drv = NULL;
        free_sess(s);
        yc_ev_turn_ended(t, NULL, err ? err : YC_T("core-claude-start-failed")
);
        free(err);
        return false;
    }
    send_control(s, "initialize", NULL, NULL);
    yc_rpc_expect(s->rpc, "initialize", 30);   /* G5: a CLI that never answers ends, with the reason */
    return true;
}

/* ---- the driver interface ---- */

static void drv_prompt(yc_thread *t, const char *text, const yc_files *files) {
    if (!t->drv) {
        /* after a rollback: resume at that turn's last message, in a fork */
        char *at = t->resume_at;
        t->resume_at = NULL;
        yc_save_resume(t);
        bool ok = start(t, at, at != NULL);
        free(at);
        if (!ok) return;
        if (sess(t)->resumed) sess(t)->first_files = yc_files_copy(files);   /* for a new session, should this one not open */
    }
    cl_sess *s = sess(t);
    s->in_turn = true;
    send_user(s, text, files);
    yc_rpc_expect(s->rpc, "the message", 60);   /* its first output (system/init), not the turn: a turn may think for long */
    yc_ev_turn_started(t);
}

static void drv_cancel(yc_thread *t) { if (t->drv) send_control(sess(t), "interrupt", NULL, NULL); }

static void drv_answer(yc_thread *t, yc_item *it, const char *option) {
    cl_sess *s = sess(t);
    if (!s || !it->token) return;
    yyjson_doc *td = yyjson_read(it->token, strlen(it->token), 0);
    yyjson_val *tok = yyjson_doc_get_root(td);
    const char *rid = yc_jstr(tok, "request_id");
    if (!rid) { yyjson_doc_free(td); return; }
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *res = yyjson_mut_obj(d);
    bool allow = option && strcmp(option, "deny");   /* (YC_QUESTION_SKIP is "deny": a question not answered) */
    if (allow) {
        yyjson_mut_obj_add_str(d, res, "behavior", "allow");
        yyjson_mut_val *input = yyjson_val_mut_copy(d, yyjson_obj_get(tok, "input"));
        yyjson_doc *ad = yc_question_answers(it, option);
        if (ad) {   /* AskUserQuestion: each question (its text the id) to its answer, several joined by ", " as Claude Code does */
            yyjson_mut_val *answers = yyjson_mut_obj(d);
            size_t i, n, j, m;
            yyjson_val *k, *v, *x;
            yyjson_obj_foreach(yyjson_doc_get_root(ad), i, n, k, v) {
                yc_buf b = { 0 };
                if (yyjson_is_str(v)) yc_buf_puts(&b, yyjson_get_str(v));
                yyjson_arr_foreach(v, j, m, x) if (yyjson_is_str(x)) { if (b.len) yc_buf_puts(&b, ", "); yc_buf_puts(&b, yyjson_get_str(x)); }
                char *one = yc_buf_take(&b);
                yyjson_mut_obj_add(answers, yyjson_mut_strcpy(d, yyjson_get_str(k)), yyjson_mut_strcpy(d, one));
                free(one);
            }
            yyjson_mut_obj_add_val(d, input, "answers", answers);
            yyjson_doc_free(ad);
        }
        yyjson_mut_obj_add_val(d, res, "updatedInput", input ? input : yyjson_mut_obj(d));   /* required before CLI 2.1.207 */
        if (!strcmp(option, "always")) yyjson_mut_obj_add_val(d, res, "updatedPermissions", yyjson_val_mut_copy(d, yyjson_obj_get(tok, "suggestions")));
    } else {
        yyjson_mut_obj_add_str(d, res, "behavior", "deny");
        yyjson_mut_obj_add_str(d, res, "message", yc_answer_reason ? yc_answer_reason : option ? "The user rejected this." : "The user cancelled.");
        if (!option) yyjson_mut_obj_add_bool(d, res, "interrupt", true);
    }
    if (yc_jstr(tok, "tool_use_id")) yyjson_mut_obj_add_strcpy(d, res, "toolUseID", yc_jstr(tok, "tool_use_id"));
    send_control_response(s, rid, d, res, NULL);
    yyjson_doc_free(td);
}

static void drv_set_config(yc_thread *t, const char *cid, const char *value) {
    cl_sess *s = sess(t);
    if (!s) return;
    if (!strcmp(cid, "mode") || !strcmp(cid, "model")) {   /* shown at once; put back if the CLI refuses (on_control_response) */
        bool mode = !strcmp(cid, "mode");
        char **cur = mode ? &s->mode : &s->model;
        int k = s->npend++ % CFG_PENDING;
        free(s->pend[k].prev);
        s->pend[k].prev = *cur ? yc_strdup(*cur) : NULL;
        s->pend[k].cid = mode ? 'm' : 'o';
        s->pend[k].req = send_control(s, mode ? "set_permission_mode" : "set_model", cid, value);
        yc_replace(cur, value);
    }
    else if (!strcmp(cid, "thought_level")) { send_flag(s, "effortLevel", value); yc_replace(&s->effort, value); }   /* in effect at once (checked 2.1.319) */
    emit_config(t);
}

static void drv_shutdown(yc_thread *t) {
    cl_sess *s = sess(t);
    if (!s) return;
    t->drv = NULL;   /* (its background tasks: the core's caller says they ended, yc_bg_gone) */
    yc_rpc_set_user(s->rpc, NULL);
    yc_rpc_kill(s->rpc);
    free_sess(s);
}

static bool drv_can_rollback(yc_thread *t) { return !t->handoff_turn || t->turn > t->handoff_turn + 1; }   /* G20: its own turns since a switch (core.c refuses the older ones) */

/* The conversation restarts from the end of turn `keep`: the next prompt
 * resumes the session at that turn's last message, in a fork, so the
 * original session file stays as it was. keep 0 starts a new session. */
static int drv_rollback(yc_thread *t, int keep) {
    const char *at = keep > 0 ? yc_turn_resume_point(t, keep) : NULL;
    if (keep > 0 && !at) return YC_ROLLBACK_FAILED;
    char *point = yc_strdup(at);
    if (t->drv) drv_shutdown(t);
    if (keep == 0) { free(t->session); t->session = NULL; yc_save_thread(t); free(point); return YC_ROLLBACK_DONE; }
    free(t->resume_at);
    t->resume_at = point;
    yc_save_resume(t);   /* G8: after a restart the agent still does not remember the turns rewound */
    return YC_ROLLBACK_DONE;
}

/* A message written while a turn runs is read by that turn (2.1.319, checked 2026-11-27: one result, the
 * reply following both); none runs: the core queues it. */
static bool drv_steer(yc_thread *t, const char *text, const yc_files *files) {
    if (!t->drv || !sess(t)->in_turn) return false;
    send_user(sess(t), text, files);
    return true;
}

/* F5: a background task stopped (control_request stop_task); its end comes as task_notification and background_tasks_changed */
static bool drv_bg_stop(yc_thread *t, const char *task) {
    cl_sess *s = sess(t);
    if (!s || !s->rpc || !task || !*task) return false;
    send_control(s, "stop_task", "task_id", task);
    bg_note_id(s->bg_stopping, &s->nbg_stopping, task);   /* its "killed" is ours */
    return true;
}

/* renamed in ycode: the session's name in the CLI too (control_request rename_session; it says session_title_changed back) */
static bool drv_rename(yc_thread *t, const char *title) {
    cl_sess *s = sess(t);
    if (!s || !s->rpc || !title || !*title) return false;
    send_control(s, "rename_session", "title", title);
    return true;
}

const yc_driver YC_DRIVER_CLAUDE = {
    "claude", drv_prompt, drv_cancel, drv_answer, drv_set_config, drv_shutdown, drv_can_rollback, drv_rollback, drv_steer, drv_bg_stop,
    drv_rename,
};
