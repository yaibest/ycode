/* Driver: Codex over `codex app-server`, JSON-RPC 2.0 as JSON lines without
 * the "jsonrpc" member. One app-server per thread, kept open across turns.
 * Field names follow the schema the installed codex generates
 * (`codex app-server generate-json-schema`), checked against 0.159.2.
 *
 *   initialize -> initialized -> thread/start | thread/resume -> model/list
 *   turn/start ... item/..., turn/plan/updated, thread/tokenUsage/updated ... turn/completed
 *   server requests: item/commandExecution/requestApproval, item/fileChange/requestApproval
 *   revert: thread/revert { beforeTurnId } */
#include "core/agent/acp.h"
#include "core/core_internal.h"
#include "os/env.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PH_INIT = 1, PH_THREAD, PH_READY };

typedef struct {
    yc_rpc *rpc;
    int phase;
    int64_t init_id, thread_req, turn_req, models_req, revert_req;
    char *pending;            /* prompt waiting for the thread */
    yc_files *pending_files;
    char *turn_id;            /* the running turn */
    char *mode, *model;
    char *effort, *tier;      /* chosen in ycode, NULL the model's default; tier "default" is standard speed */
    char *effort_now, *tier_now;   /* in effect when the thread opened (thread/start, resume): shown until one is chosen */
    struct { char *id, *what; } run[YC_BG_TASKS];   /* commands running: those left when the turn ends are background ones */
    int nrun;
    char *models_json;
} cx_sess;

static cx_sess *sess(yc_thread *t) { return t->drv; }

/* modes map to codex's approval policy; the sandbox stays workspace-write */
static const char *MODES[][3] = {
    { "untrusted", YC_T("core-mode-ask"), "untrusted" },
    { "on-request", YC_T("core-mode-agent"), "on-request" },
    { "never", YC_T("core-mode-full-auto"), "never" },
};

static const char *approval_policy(cx_sess *s) {
    for (size_t i = 0; i < sizeof MODES / sizeof MODES[0]; i++)
        if (s->mode && !strcmp(s->mode, MODES[i][0])) return MODES[i][2];
    return "on-request";
}

static void emit_config(yc_thread *t) {
    cx_sess *s = sess(t);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    yyjson_mut_val *mo = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, mo, "id", "mode");
    yyjson_mut_obj_add_str(d, mo, "name", "Approvals");
    yyjson_mut_obj_add_str(d, mo, "category", "mode");
    yyjson_mut_obj_add_str(d, mo, "type", "select");
    yyjson_mut_obj_add_strcpy(d, mo, "currentValue", s->mode ? s->mode : "on-request");
    yyjson_mut_val *mopts = yyjson_mut_arr(d);
    for (size_t i = 0; i < sizeof MODES / sizeof MODES[0]; i++) {
        yyjson_mut_val *o = yyjson_mut_obj(d);
        yyjson_mut_obj_add_str(d, o, "value", MODES[i][0]);
        yyjson_mut_obj_add_str(d, o, "name", MODES[i][1]);
        yyjson_mut_arr_append(mopts, o);
    }
    yyjson_mut_obj_add_val(d, mo, "options", mopts);
    yyjson_mut_arr_append(arr, mo);
    yyjson_doc *md = s->models_json ? yyjson_read(s->models_json, strlen(s->models_json), 0) : NULL;
    yyjson_val *ml = yyjson_doc_get_root(md);
    if (yyjson_arr_size(ml)) {
        yyjson_mut_val *m = yyjson_mut_obj(d);
        yyjson_mut_obj_add_str(d, m, "id", "model");
        yyjson_mut_obj_add_str(d, m, "name", "Model");
        yyjson_mut_obj_add_str(d, m, "category", "model");
        yyjson_mut_obj_add_str(d, m, "type", "select");
        yyjson_mut_val *opts = yyjson_mut_arr(d);
        const char *current = s->model;
        size_t i, n;
        yyjson_val *x;
        yyjson_arr_foreach(ml, i, n, x) {
            const char *id = yc_jstr(x, "id") ? yc_jstr(x, "id") : yc_jstr(x, "model");
            if (!id) continue;
            if (!current && yyjson_get_bool(yyjson_obj_get(x, "isDefault"))) current = id;
            yyjson_mut_val *o = yyjson_mut_obj(d);
            yyjson_mut_obj_add_strcpy(d, o, "value", id);
            yyjson_mut_obj_add_strcpy(d, o, "name", yc_jstr(x, "displayName") ? yc_jstr(x, "displayName") : id);
            yyjson_mut_arr_append(opts, o);
        }
        yyjson_mut_obj_add_strcpy(d, m, "currentValue", current ? current : "");
        yyjson_mut_obj_add_val(d, m, "options", opts);
        yyjson_mut_arr_append(arr, m);
        /* the current model's thinking levels and speeds (model/list: supportedReasoningEfforts,
         * serviceTiers), each with its default; a model without them shows none */
        yyjson_val *cm = NULL;
        yyjson_arr_foreach(ml, i, n, x) {
            const char *id = yc_jstr(x, "id") ? yc_jstr(x, "id") : yc_jstr(x, "model");
            if (id && current && !strcmp(id, current)) { cm = x; break; }
        }
        yyjson_val *efforts = yyjson_obj_get(cm, "supportedReasoningEfforts"), *e;
        size_t k, kn;
        if (yyjson_arr_size(efforts)) {
            const char *now = s->effort ? s->effort : s->effort_now ? s->effort_now : yc_jstr(cm, "defaultReasoningEffort");
            yyjson_mut_val *eo = yyjson_mut_obj(d), *el = yyjson_mut_arr(d);
            yyjson_mut_obj_add_str(d, eo, "id", "thought_level");
            yyjson_mut_obj_add_str(d, eo, "name", YC_T("core-thought-level"));
            yyjson_mut_obj_add_str(d, eo, "category", "thought_level");
            yyjson_mut_obj_add_str(d, eo, "type", "select");
            yyjson_mut_obj_add_strcpy(d, eo, "currentValue", now ? now : "");
            yyjson_arr_foreach(efforts, k, kn, e) {
                const char *lv = yc_jstr(e, "reasoningEffort");
                if (!lv) continue;
                const char *nm = yc_effort_name(lv);
                yyjson_mut_val *o = yyjson_mut_obj(d);
                yyjson_mut_obj_add_strcpy(d, o, "value", lv);
                yyjson_mut_obj_add_strcpy(d, o, "name", nm ? nm : lv);
                if (yc_jstr(e, "description")) yyjson_mut_obj_add_strcpy(d, o, "description", yc_jstr(e, "description"));
                yyjson_mut_arr_append(el, o);
            }
            yyjson_mut_obj_add_val(d, eo, "options", el);
            yyjson_mut_arr_append(arr, eo);
        }
        yyjson_val *tiers = yyjson_obj_get(cm, "serviceTiers");
        if (yyjson_arr_size(tiers)) {   /* standard, then the model's tiers ("Fast": its words, with what it costs) */
            const char *now = s->tier ? s->tier : s->tier_now ? s->tier_now : yc_jstr(cm, "defaultServiceTier") ? yc_jstr(cm, "defaultServiceTier") : "default";
            yyjson_mut_val *so = yyjson_mut_obj(d), *sl = yyjson_mut_arr(d), *std = yyjson_mut_obj(d);
            yyjson_mut_obj_add_str(d, so, "id", "_speed");
            yyjson_mut_obj_add_str(d, so, "name", YC_T("core-speed"));
            yyjson_mut_obj_add_str(d, so, "category", "_speed");
            yyjson_mut_obj_add_str(d, so, "type", "select");
            yyjson_mut_obj_add_strcpy(d, so, "currentValue", now);
            yyjson_mut_obj_add_str(d, std, "value", "default");
            yyjson_mut_obj_add_str(d, std, "name", YC_T("core-speed-standard"));
            yyjson_mut_arr_append(sl, std);
            yyjson_arr_foreach(tiers, k, kn, e) {
                const char *id = yc_jstr(e, "id");
                if (!id || !strcmp(id, "default")) continue;
                yyjson_mut_val *o = yyjson_mut_obj(d);
                yyjson_mut_obj_add_strcpy(d, o, "value", id);
                yyjson_mut_obj_add_strcpy(d, o, "name", yc_jstr(e, "name") ? yc_jstr(e, "name") : id);
                if (yc_jstr(e, "description")) yyjson_mut_obj_add_strcpy(d, o, "description", yc_jstr(e, "description"));
                yyjson_mut_arr_append(sl, o);
            }
            yyjson_mut_obj_add_val(d, so, "options", sl);
            yyjson_mut_arr_append(arr, so);
        }
    }
    yyjson_doc_free(md);
    yyjson_mut_doc_set_root(d, arr);
    char *json = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    yc_ev_config(t, json);
    free(json);
}

/* ---- requests ---- */

/* images as localImage inputs; other files are named in the text */
static void send_turn(yc_thread *t, const char *text, const yc_files *files) {
    cx_sess *s = sess(t);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *p = yyjson_mut_obj(d);
    yyjson_mut_obj_add_strcpy(d, p, "threadId", t->session);
    yyjson_mut_val *input = yyjson_mut_arr(d);
    yc_buf body = { 0 };
    yc_buf_puts(&body, text);
    for (int i = 0; files && i < files->n; i++) {
        if (!yc_image_mime(files->paths[i])) { yc_buf_puts(&body, "\nAttached file: "); yc_buf_puts(&body, files->paths[i]); continue; }
        yyjson_mut_val *img = yyjson_mut_obj(d);
        yyjson_mut_obj_add_str(d, img, "type", "localImage");
        yyjson_mut_obj_add_strcpy(d, img, "path", files->paths[i]);
        yyjson_mut_arr_append(input, img);
    }
    yyjson_mut_val *blk = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, blk, "type", "text");
    yyjson_mut_obj_add_strcpy(d, blk, "text", body.p);
    yyjson_mut_arr_insert(input, blk, 0);
    yc_buf_free(&body);
    yyjson_mut_obj_add_val(d, p, "input", input);
    yyjson_mut_obj_add_str(d, p, "approvalPolicy", approval_policy(s));
    if (s->model) yyjson_mut_obj_add_strcpy(d, p, "model", s->model);
    if (s->effort) yyjson_mut_obj_add_strcpy(d, p, "effort", s->effort);   /* this turn and the next ones */
    if (s->tier) yyjson_mut_obj_add_strcpy(d, p, "serviceTier", s->tier);
    s->turn_req = yc_rpc_request(s->rpc, "turn/start", d, p);
    yc_ev_turn_started(t);
}

static void send_revert(yc_thread *t, const char *before_turn) {
    cx_sess *s = sess(t);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *p = yyjson_mut_obj(d);
    yyjson_mut_obj_add_strcpy(d, p, "threadId", t->session);
    yyjson_mut_obj_add_strcpy(d, p, "beforeTurnId", before_turn);
    s->revert_req = yc_rpc_request(s->rpc, "thread/revert", d, p);
}

static void open_thread(yc_thread *t) {
    cx_sess *s = sess(t);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *p = yyjson_mut_obj(d);
    yyjson_mut_obj_add_strcpy(d, p, "cwd", yc_thread_cwd(t));
    yyjson_mut_obj_add_str(d, p, "sandbox", "workspace-write");
    yyjson_mut_obj_add_str(d, p, "approvalPolicy", approval_policy(s));
    if (t->session) yyjson_mut_obj_add_strcpy(d, p, "threadId", t->session);
    s->phase = PH_THREAD;
    s->thread_req = yc_rpc_request(s->rpc, t->session ? "thread/resume" : "thread/start", d, p);
}

/* ---- items ---- */

static int item_status(const char *st) {
    if (!st) return -1;
    if (!strcmp(st, "inProgress")) return TS_RUNNING;
    if (!strcmp(st, "completed")) return TS_DONE;
    if (!strcmp(st, "failed")) return TS_FAILED;
    if (!strcmp(st, "declined")) return TS_SKIPPED;
    return -1;
}

/* "/bin/zsh -lc 'git status'" -> "git status": codex wraps every command in a login shell */
static char *display_command(const char *cmd) {
    if (!cmd) return yc_strdup("");
    const char *shells[] = { "/bin/zsh -lc ", "/bin/bash -lc ", "bash -lc ", "zsh -lc ", "/bin/sh -c ", NULL };
    for (int i = 0; shells[i]; i++) {
        size_t n = strlen(shells[i]);
        if (strncmp(cmd, shells[i], n)) continue;
        const char *rest = cmd + n;
        size_t len = strlen(rest);
        if (len >= 2 && (rest[0] == '\'' || rest[0] == '"') && rest[len - 1] == rest[0] && !memchr(rest + 1, rest[0], len - 2))
            return yc_strndup(rest + 1, len - 2);
        return yc_strdup(rest);
    }
    return yc_strdup(cmd);
}

static char *rel_path(yc_thread *t, const char *path) {
    const char *cwd = yc_thread_cwd(t);
    size_t n = strlen(cwd);
    if (path && !strncmp(path, cwd, n) && path[n] == '/') path += n + 1;
    return yc_strdup(path ? path : "");
}

/* What a shell command does, from codex's commandActions (a best-effort parse of it): when every part
 * of it reads files, lists a folder or searches, the tool is that ("Read: a.c, b.c", "List: src",
 * "Search: TODO"), shown with its icon and tense (views/chat.c); otherwise NULL: it stays a command.
 * The kind is ACP's, "list" ycode's own beside them. */
static char *command_action(yc_thread *t, yyjson_val *actions, const char **kind) {
    size_t i, n;
    yyjson_val *a;
    const char *type = NULL;
    yyjson_arr_foreach(actions, i, n, a) {
        const char *ty = yc_jstr(a, "type");
        if (!ty || (strcmp(ty, "read") && strcmp(ty, "listFiles") && strcmp(ty, "search"))) return NULL;
        if (type && strcmp(type, ty)) return NULL;   /* mixed: a command */
        type = ty;
    }
    if (!type) return NULL;
    yc_buf b = { 0 };
    bool read = !strcmp(type, "read"), list = !strcmp(type, "listFiles");
    yc_buf_puts(&b, read ? "Read: " : list ? "List: " : "Search: ");
    int parts = 0;
    yyjson_arr_foreach(actions, i, n, a) {
        char *shown = NULL;
        if (read) shown = yc_strdup(yc_jstr(a, "name") ? yc_jstr(a, "name") : "");
        else if (list) shown = rel_path(t, yc_jstr(a, "path") ? yc_jstr(a, "path") : ".");
        else shown = yc_strdup(yc_jstr(a, "query") ? yc_jstr(a, "query") : yc_jstr(a, "command") ? yc_jstr(a, "command") : "");
        if (shown && *shown && b.len < 400) {   /* a long pipeline: its first parts */
            if (parts++) yc_buf_puts(&b, ", ");
            yc_buf_puts(&b, shown);
        }
        free(shown);
    }
    *kind = read ? "read" : list ? "list" : "search";
    return yc_buf_take(&b);
}

/* the commands still running once the turn is over: the thread's background tasks */
static void report_background(yc_thread *t) {
    cx_sess *s = sess(t);
    if (s->turn_id) return;   /* in a turn they are its tool rows */
    yc_buf b = { 0 };
    for (int i = 0; i < s->nrun; i++) {
        char line[YC_BG_WHAT + 96];
        snprintf(line, sizeof line, "%.40s\tshell\t%.*s\n", s->run[i].id, YC_BG_WHAT, s->run[i].what ? s->run[i].what : "");
        yc_buf_puts(&b, line);
    }
    yc_ev_background(t, b.p);
    yc_buf_free(&b);
}

static void track_command(yc_thread *t, const char *id, const char *what, bool running) {
    cx_sess *s = sess(t);
    int k = 0;
    while (k < s->nrun && strcmp(s->run[k].id, id)) k++;
    if (running && k == s->nrun && s->nrun < YC_BG_TASKS) {
        s->run[s->nrun].id = yc_strdup(id);
        s->run[s->nrun].what = yc_strndup(what ? what : "", what ? strcspn(what, "\n") : 0);
        s->nrun++;
    } else if (!running && k < s->nrun) {
        free(s->run[k].id); free(s->run[k].what);
        s->run[k] = s->run[--s->nrun];
    } else return;
    report_background(t);
}

/* reported as a tool call, at start and at completion */
static void on_item(yc_thread *t, yyjson_val *item, bool done) {
    const char *type = yc_jstr(item, "type");
    const char *id = yc_jstr(item, "id");
    if (!type || !id) return;
    int st = item_status(yc_jstr(item, "status"));
    if (st < 0) st = done ? TS_DONE : TS_RUNNING;
    if (!strcmp(type, "commandExecution")) {
        const char *kind = "execute";
        char *title = command_action(t, yyjson_obj_get(item, "commandActions"), &kind);
        if (!title) {
            char *shown = display_command(yc_jstr(item, "command"));
            title = yc_printf("$ %s", shown);
            free(shown);
        }
        const char *out = yc_jstr(item, "aggregatedOutput");
        char *input = yc_jwrite(item);
        yc_ev_tool(t, id, title, kind, st, done ? NULL : input, out);
        track_command(t, id, title, st == TS_RUNNING);
        free(title);
        free(input);
    } else if (!strcmp(type, "fileChange")) {
        yc_buf names = { 0 }, diffs = { 0 };
        size_t i, n;
        yyjson_val *c;
        yyjson_arr_foreach(yyjson_obj_get(item, "changes"), i, n, c) {
            char *p = rel_path(t, yc_jstr(c, "path"));
            if (names.len) yc_buf_puts(&names, ", ");
            yc_buf_puts(&names, p);
            free(p);
            if (yc_jstr(c, "diff")) { if (diffs.len) yc_buf_puts(&diffs, "\n"); yc_buf_puts(&diffs, yc_jstr(c, "diff")); }
        }
        char *title = yc_printf("Edit: %s", names.p ? names.p : "files");
        yc_ev_tool(t, id, title, "edit", st, NULL, diffs.p);
        free(title);
        yc_buf_free(&names);
        yc_buf_free(&diffs);
    } else if (!strcmp(type, "mcpToolCall")) {
        char *title = yc_printf("%s: %s", yc_jstr(item, "server") ? yc_jstr(item, "server") : "mcp", yc_jstr(item, "tool") ? yc_jstr(item, "tool") : "");
        char *args = yc_jwrite(yyjson_obj_get(item, "arguments"));
        char *res = yc_jwrite(yyjson_obj_get(item, "result"));
        yc_ev_tool(t, id, title, "other", st, args, done ? res : NULL);
        free(title); free(args); free(res);
    } else if (!strcmp(type, "collabAgentToolCall")) {   /* a sub-agent: its spawning is a row (its prompt); the waits and
                                                             * messages to it are not rows of their own */
        const char *tool = yc_jstr(item, "tool"), *prompt = yc_jstr(item, "prompt");
        if (tool && !strcmp(tool, "spawnAgent")) {
            char *title = yc_printf("Agent: %.*s", prompt ? (int)strcspn(prompt, "\n") : 0, prompt ? prompt : "");
            yc_ev_tool(t, id, title, "agent", st, NULL, NULL);
            free(title);
        }
    } else if (!strcmp(type, "webSearch")) {
        char *title = yc_printf("Search: %s", yc_jstr(item, "query") ? yc_jstr(item, "query") : "");
        yc_ev_tool(t, id, title, "fetch", done ? TS_DONE : TS_RUNNING, NULL, NULL);
        free(title);
    } else if (!strcmp(type, "agentMessage") && done) {
        /* when no deltas came for this message, take its whole text */
        bool seen = false;
        for (int i = 0; i < t->nitems && !seen; i++) seen = t->items[i].msg_id && !strcmp(t->items[i].msg_id, id);
        const char *text = yc_jstr(item, "text");
        if (!seen && text) yc_ev_text(t, false, id, text, strlen(text));
    }
}

static void on_notification(yc_thread *t, const char *method, yyjson_val *p) {
    cx_sess *s = sess(t);
    if (!strcmp(method, "item/agentMessage/delta")) {
        const char *x = yc_jstr(p, "delta");
        if (x) yc_ev_text(t, false, yc_jstr(p, "itemId"), x, strlen(x));
    } else if (!strcmp(method, "item/reasoning/summaryTextDelta") || !strcmp(method, "item/reasoning/textDelta")) {
        const char *x = yc_jstr(p, "delta");
        if (x) yc_ev_text(t, true, yc_jstr(p, "itemId"), x, strlen(x));
    } else if (!strcmp(method, "item/started")) {
        on_item(t, yyjson_obj_get(p, "item"), false);
    } else if (!strcmp(method, "item/completed")) {
        on_item(t, yyjson_obj_get(p, "item"), true);
    } else if (!strcmp(method, "turn/started")) {
        const char *tid = yc_jstr(yyjson_obj_get(p, "turn"), "id");
        if (tid) { yc_replace(&s->turn_id, tid); yc_ev_resume_point(t, tid); }
    } else if (!strcmp(method, "turn/plan/updated")) {
        /* to the ACP plan shape */
        yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
        yyjson_mut_val *arr = yyjson_mut_arr(d);
        size_t i, n;
        yyjson_val *x;
        yyjson_arr_foreach(yyjson_obj_get(p, "plan"), i, n, x) {
            const char *st = yc_jstr(x, "status");
            yyjson_mut_val *o = yyjson_mut_obj(d);
            yyjson_mut_obj_add_strcpy(d, o, "content", yc_jstr(x, "step") ? yc_jstr(x, "step") : "");
            yyjson_mut_obj_add_str(d, o, "status", !st ? "pending" : !strcmp(st, "completed") ? "completed" : !strcmp(st, "inProgress") ? "in_progress" : "pending");
            yyjson_mut_arr_append(arr, o);
        }
        yyjson_mut_doc_set_root(d, arr);
        char *json = yyjson_mut_write(d, 0, NULL);
        yyjson_mut_doc_free(d);
        yc_ev_plan(t, json);
        free(json);
    } else if (!strcmp(method, "thread/tokenUsage/updated")) {
        yyjson_val *u = yyjson_obj_get(p, "tokenUsage");
        yyjson_val *last = yyjson_obj_get(u, "last");
        int used = yc_jcount(yyjson_get_num(yyjson_obj_get(last, "inputTokens")) + yyjson_get_num(yyjson_obj_get(last, "cachedInputTokens")));
        int size = yc_jcount(yyjson_get_num(yyjson_obj_get(u, "modelContextWindow")));
        if (used > 0) yc_ev_usage(t, used, size > 0 ? size : 272000, NULL);
    } else if (!strcmp(method, "turn/completed")) {
        yyjson_val *turn = yyjson_obj_get(p, "turn");
        const char *st = yc_jstr(turn, "status");
        free(s->turn_id);
        s->turn_id = NULL;
        report_background(t);   /* what still runs goes on in the background */
        if (st && !strcmp(st, "interrupted")) yc_ev_turn_ended(t, "cancelled", NULL);
        else if (st && !strcmp(st, "failed")) {
            const char *e = yc_jstr(yyjson_obj_get(turn, "error"), "message");
            yc_ev_turn_ended(t, NULL, e ? e : YC_T("core-turn-failed"));
        } else yc_ev_turn_ended(t, "end_turn", NULL);
    } else if (!strcmp(method, "error")) {
        const char *e = yc_jstr(yyjson_obj_get(p, "error"), "message");
        if (e) yc_add_note(t, IT_INFO, e);
    } else if (!strcmp(method, "thread/name/updated")) {
        yc_ev_title(t, yc_jstr(p, "threadName") ? yc_jstr(p, "threadName") : yc_jstr(p, "name"));
    }
}

static void on_approval(yc_thread *t, const char *id_json, const char *method, yyjson_val *p) {
    bool cmd = strstr(method, "commandExecution") != NULL;
    char *title = NULL;
    if (cmd) { char *shown = display_command(yc_jstr(p, "command")); title = yc_printf("Run: %s", shown); free(shown); }
    else {
        /* the file change item names the files */
        const char *iid = yc_jstr(p, "itemId");
        for (int i = t->nitems - 1; i >= 0 && iid && !title; i--)
            if (t->items[i].kind == IT_TOOL && t->items[i].tool_id && !strcmp(t->items[i].tool_id, iid)) title = yc_strdup(t->items[i].title);
        if (!title) title = yc_strdup(YC_T("core-edit-files"));
    }
    static const char *opts =
        "[{\"optionId\":\"accept\",\"name\":\"\\u0001core-allow-once\",\"kind\":\"allow_once\"},"   /* names: message ids (proto/msg.h YC_T) */
        "{\"optionId\":\"acceptForSession\",\"name\":\"\\u0001core-allow-session\",\"kind\":\"allow_always\"},"
        "{\"optionId\":\"decline\",\"name\":\"\\u0001core-reject\",\"kind\":\"reject_once\"}]";
    const char *reason = yc_jstr(p, "reason");
    yc_ev_permission(t, title, reason, opts, id_json);
    free(title);
}

static void on_response(yc_thread *t, int64_t id, yyjson_val *msg) {
    cx_sess *s = sess(t);
    yyjson_val *result = yyjson_obj_get(msg, "result");
    yyjson_val *error = yyjson_obj_get(msg, "error");
    const char *emsg = error ? yc_jstr(error, "message") : NULL;
    if (id == s->init_id) {
        s->init_id = 0;
        if (error) { yc_ev_turn_ended(t, NULL, emsg ? emsg : "codex app-server refused to initialize."); yc_rpc_kill(s->rpc); return; }
        yc_rpc_notify(s->rpc, "initialized", yyjson_mut_doc_new(NULL), NULL);
        open_thread(t);
    } else if (id == s->thread_req) {
        s->thread_req = 0;
        if (error) {
            if (t->session) {   /* the stored thread is gone */
                free(t->session);
                t->session = NULL;
                yc_add_note(t, IT_INFO, YC_T("core-codex-reopen-failed"));
                open_thread(t);
                return;
            }
            yc_ev_turn_ended(t, NULL, emsg ? emsg : YC_T("core-codex-thread-failed"));
            return;
        }
        yyjson_val *thread = yyjson_obj_get(result, "thread");
        yc_ev_session(t, yc_jstr(thread, "id"));
        if (yc_jstr(result, "model")) yc_replace(&s->model, yc_jstr(result, "model"));
        yc_replace(&s->effort_now, yc_jstr(result, "reasoningEffort"));   /* the user's codex config may set them */
        yc_replace(&s->tier_now, yc_jstr(result, "serviceTier"));
        s->phase = PH_READY;
        yyjson_mut_doc *md = yyjson_mut_doc_new(NULL);   /* params {}: codex refuses a request without them ("missing field `params`") */
        s->models_req = yc_rpc_request(s->rpc, "model/list", md, yyjson_mut_obj(md));
        emit_config(t);
        if (t->resume_at) {   /* a rollback waited for the thread */
            char *before = t->resume_at;
            t->resume_at = NULL;
            send_revert(t, before);
            free(before);
        }
        if (s->pending) {
            char *p = s->pending;
            yc_files *f = s->pending_files;
            s->pending = NULL;
            s->pending_files = NULL;
            send_turn(t, p, f);
            free(p);
            yc_files_free(f);
        } else {
            yc_ev_ready(t);
        }
    } else if (id == s->turn_req) {
        s->turn_req = 0;
        if (error) yc_ev_turn_ended(t, NULL, emsg ? emsg : YC_T("core-codex-turn-failed"));
        else {
            const char *tid = yc_jstr(yyjson_obj_get(result, "turn"), "id");
            if (tid && !s->turn_id) { s->turn_id = yc_strdup(tid); yc_ev_resume_point(t, tid); }
        }
    } else if (id == s->models_req) {
        s->models_req = 0;
        yyjson_val *data = yyjson_obj_get(result, "data");
        if (yyjson_is_arr(data)) {
            free(s->models_json);
            s->models_json = yyjson_val_write(data, 0, NULL);
            emit_config(t);
        }
    } else if (id == s->revert_req) {
        s->revert_req = 0;
        if (error) yc_toast(emsg ? emsg : YC_T("core-codex-revert-failed"), 2);
    }
}

static void on_message(yc_rpc *r, yyjson_val *msg, void *u) {
    yc_thread *t = u;
    if (!t || !t->drv) return;
    yyjson_val *idv = yyjson_obj_get(msg, "id");
    const char *method = yc_jstr(msg, "method");
    if (method && idv) {
        char *id_json = yyjson_val_write(idv, 0, NULL);
        if (strstr(method, "requestApproval") && (strstr(method, "commandExecution") || strstr(method, "fileChange")))
            on_approval(t, id_json, method, yyjson_obj_get(msg, "params"));
        else yc_rpc_respond_error(r, id_json, -32601, "Not supported by this client");
        free(id_json);
    } else if (method) {
        on_notification(t, method, yyjson_obj_get(msg, "params"));
    } else if (idv && yyjson_is_int(idv)) {
        on_response(t, yyjson_get_int(idv), msg);
    }
}

static void free_sess(cx_sess *s) {
    free(s->pending);
    yc_files_free(s->pending_files); free(s->turn_id); free(s->mode); free(s->model); free(s->effort); free(s->tier); free(s->effort_now); free(s->tier_now); free(s->models_json);
    for (int i = 0; i < s->nrun; i++) { free(s->run[i].id); free(s->run[i].what); }
    free(s);
}

static void on_agent_exit(yc_rpc *r, int64_t status, const char *tail, void *u) {
    yc_thread *t = u;
    if (!t) return;
    cx_sess *s = sess(t);
    t->drv = NULL;
    yc_ev_background(t, NULL);   /* its background tasks went with it */
    free_sess(s);
    if (CORE.quitting || (t->status != TH_RUNNING && t->status != TH_STARTING)) return;
    char *e = yc_printf("codex app-server exited (status %lld).%s%s", (long long)status, tail && *tail ? "\n\n" : "", tail ? tail : "");
    yc_ev_turn_ended(t, NULL, e);
    free(e);
}

static const yc_rpc_handlers RPC = { on_message, on_agent_exit };

static bool start(yc_thread *t) {
    const yc_agent *a = yc_agent_find(t->agent);
    char *err = NULL;
    char **argv = a ? yc_agent_argv(a, &err) : NULL;
    if (!argv) { yc_ev_turn_ended(t, NULL, err ? err : YC_T("core-unknown-agent")); free(err); return false; }
    cx_sess *s = calloc(1, sizeof *s);
    t->drv = s;
    s->mode = yc_want_take(t, "mode");   /* a draft's choices: thread/start and the first turn/start carry them */
    s->model = yc_want_take(t, "model");
    s->effort = yc_want_take(t, "thought_level");
    s->tier = yc_want_take(t, "_speed");
    s->rpc = yc_rpc_spawn(&CORE.loop, argv, yc_thread_cwd(t), yc_env_list(), &RPC, t, &err);
    yc_argv_free(argv);
    if (!s->rpc) {
        t->drv = NULL;
        free_sess(s);
        yc_ev_turn_ended(t, NULL, err ? err : YC_T("core-codex-start-failed")
);
        free(err);
        return false;
    }
    yc_rpc_set_bare(s->rpc, true);
    s->phase = PH_INIT;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *p = yyjson_mut_obj(d);
    yyjson_mut_val *info = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, info, "name", "ycode");
    yyjson_mut_obj_add_str(d, info, "title", "ycode");
    yyjson_mut_obj_add_str(d, info, "version", "0.2.0");
    yyjson_mut_obj_add_val(d, p, "clientInfo", info);
    s->init_id = yc_rpc_request(s->rpc, "initialize", d, p);
    return true;
}

/* ---- the driver interface ---- */

static void drv_prompt(yc_thread *t, const char *text, const yc_files *files) {
    if (t->drv && sess(t)->phase == PH_READY) { send_turn(t, text, files); return; }
    if (!t->drv && !start(t)) return;
    yc_replace(&sess(t)->pending, text);
    yc_files_free(sess(t)->pending_files);
    sess(t)->pending_files = yc_files_copy(files);
}

static void drv_cancel(yc_thread *t) {
    cx_sess *s = sess(t);
    if (!s || !s->turn_id || !t->session) return;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *p = yyjson_mut_obj(d);
    yyjson_mut_obj_add_strcpy(d, p, "threadId", t->session);
    yyjson_mut_obj_add_strcpy(d, p, "turnId", s->turn_id);
    yc_rpc_request(s->rpc, "turn/interrupt", d, p);
}

static void drv_answer(yc_thread *t, yc_item *it, const char *option) {
    cx_sess *s = sess(t);
    if (!s || !it->token) return;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *res = yyjson_mut_obj(d);
    yyjson_mut_obj_add_strcpy(d, res, "decision", option ? option : "cancel");
    yc_rpc_respond(s->rpc, it->token, d, res);
}

static void drv_set_config(yc_thread *t, const char *cid, const char *value) {
    cx_sess *s = sess(t);
    if (!s) return;
    /* both take effect with the next turn/start */
    if (!strcmp(cid, "mode")) yc_replace(&s->mode, value);
    else if (!strcmp(cid, "model")) {   /* the new model's default level */
        yc_replace(&s->model, value);
        free(s->effort); free(s->effort_now);
        s->effort = s->effort_now = NULL;
    }
    else if (!strcmp(cid, "thought_level")) yc_replace(&s->effort, value);
    else if (!strcmp(cid, "_speed")) yc_replace(&s->tier, value);
    emit_config(t);
}

static void drv_shutdown(yc_thread *t) {
    cx_sess *s = sess(t);
    if (!s) return;
    t->drv = NULL;
    yc_ev_background(t, NULL);
    yc_rpc_set_user(s->rpc, NULL);
    yc_rpc_kill(s->rpc);
    free_sess(s);
}

static bool drv_can_rollback(yc_thread *t) { return true; }

/* Keeps turns 1..keep: everything from turn keep+1 on goes, by its turn id. */
static bool drv_rollback(yc_thread *t, int keep) {
    const char *before = yc_turn_resume_point(t, keep + 1);
    if (!before || !t->session) return false;
    if (t->drv && sess(t)->phase == PH_READY) { send_revert(t, before); return true; }
    yc_replace(&t->resume_at, before);   /* sent once the thread is open again */
    return true;
}

const yc_driver YC_DRIVER_CODEX = {
    "codex", drv_prompt, drv_cancel, drv_answer, drv_set_config, drv_shutdown, drv_can_rollback, drv_rollback,
};
